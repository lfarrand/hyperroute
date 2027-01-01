// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_optimetrics.hpp"
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <set>
#include <stdexcept>

namespace {
using namespace kr::optimetrics;
using kr::Em3dMesh;

Study stub() {
    return {R"({"schema":"kr.em3d.cutout","schema_version":1,"units":"nm","y_axis":"down",
        "stackup":[{"dk":4,"df":0.01}],"geometry":[{"end":[4000,0],"width_nm":200}]})",
        {{"/geometry/0/end/0", 100, 10000, true}, {"/stackup/0/dk", 1, 7}},
        Backend::palace, 128, 1};
}

double number(std::string_view text, std::string_view key) {
    return std::stod(std::string(text.substr(text.find(key) + key.size())));
}
double length(std::string_view text) { return number(text, "\"end\":["); }
double dk(std::string_view text) { return number(text, "\"dk\":"); }
bool clear(std::string_view text) { return length(text) + 100 + 150 <= 6250; }

Evaluation filter(Backend, std::string_view text, Em3dMesh mesh) {
    // Shunt open stub on a matched through line, susceptance j tan(beta*l).
    const double beta = std::numbers::pi * std::sqrt(dk(text) / 4) / 5300;
    const double b = std::tan(beta * (length(text) + (mesh == Em3dMesh::fine ? 5 : 0)));
    const double reflection = std::abs(b) / std::hypot(2.0, b);
    return {reflection < 0.1 ? Status::pass : Status::miss, {reflection, std::abs(dk(text)-4)}};
}

TEST_CASE("Optimetrics stub tuning reserves a fine mesh solve behind the clearance barrier") {
    for (auto method : {Search::pattern, Search::powell, Search::nelder_mead}) {
        auto s = stub();
        std::size_t rejected = 0, fine = 0;
        const auto result = optimize(s, method, {1, 1}, [&](auto data) {
            if (!clear(data)) ++rejected;
            return clear(data);
        }, [&](auto backend, auto data, auto mesh) {
            REQUIRE(clear(data));
            REQUIRE(backend == Backend::palace);
            if (mesh == Em3dMesh::fine) ++fine;
            return filter(backend, data, mesh);
        });
        REQUIRE(result.attempts == s.budget);
        REQUIRE(result.solves + rejected <= s.budget);
        REQUIRE(rejected > 0);
        REQUIRE(fine == 1);
        REQUIRE(result.verified);
        REQUIRE(20 * std::log10(result.verified->result.objectives[0]) < -20);
    }
    auto s = stub();
    REQUIRE_FALSE(optimize(s, Search::pattern, {1, 1}, clear, [](auto b, auto data, auto mesh) {
        return mesh == Em3dMesh::fine ? Evaluation{} : filter(b, data, mesh);
    }).verified);
    REQUIRE_FALSE(optimize(s, Search::pattern, {1, 1}, [](auto) { return false; }, filter).verified);
    REQUIRE_THROWS(optimize(s, Search::pattern, {1}, clear, filter));
    REQUIRE_THROWS(optimize(s, Search::pattern, {0}, clear, filter));
    s.budget = 3;
    REQUIRE_THROWS(optimize(s, Search::pattern, {1, 1}, clear, filter));
}

TEST_CASE("Optimetrics counts censored draws and failed solves, in exact input order") {
    auto s = stub();
    const Plan grid{Design::grid, 0, {{4000, 5000, 6000, 7000}, {3, 5}}};
    for (auto backend : {Backend::fdtd, Backend::palace, Backend::openems, Backend::pypeec}) {
        s.backend = backend;
        auto r = sweep(s, grid, clear, [&](auto b, auto data, auto) -> Evaluation {
            REQUIRE(b == backend);
            if (length(data) == 4000) throw std::runtime_error("solver failed");
            if (length(data) == 5000) return {Status::censored};
            return {Status::pass};
        });
        REQUIRE(r.trials.size() == 8);
        REQUIRE(r.trials[0].result.reason == "solver failed");
        REQUIRE(r.trials[1].point == Point{4000, 5});
        REQUIRE(r.trials.back().point.empty());
        REQUIRE(r.yield() == 0.25);
    }
    auto r = sweep(s, {Design::list, 0, {{5400.4, 4}, {12, 3}}}, clear, filter);
    REQUIRE(r.trials.front().point.front() == 5400);
    REQUIRE(r.yield() == 0.5);
    REQUIRE(sweep(s, {Design::list, 0, {{5000, 4}}}, clear, [](auto, auto, auto) {
        return Evaluation{Status::pass, {INFINITY}};
    }).yield() == 0);
    s.budget = 4;
    int calls = 0;
    REQUIRE_THROWS(sweep(s, grid, [&](auto) { ++calls; return true; }, filter));
    REQUIRE(calls == 0);
    REQUIRE_THROWS(sweep(s, {Design::list, 0, {{4}}}, clear, filter));
    REQUIRE_THROWS(sweep(s, {Design::latin, 5}, clear, filter));
    REQUIRE_THROWS(sweep(s, grid, {}, filter));
    s.axes[1] = s.axes.front();
    REQUIRE_THROWS(sweep(s, grid, clear, filter));
    s.cutout = "{";
    REQUIRE_THROWS(sweep(s, grid, clear, filter));
}

TEST_CASE("Sobol and Latin normal yield retain tails and replay across worker counts") {
    auto s = stub();
    s.axes.front() = {"/geometry/0/end/0", 100, 5500, true, 1000};
    s.axes.back().sigma = 1;
    s.budget = 4096;
    auto measure = [](Backend, std::string_view data, Em3dMesh) -> Evaluation {
        return {std::abs(dk(data)-4) <= 1 ? Status::pass : Status::miss};
    };
    for (auto d : {Design::sobol, Design::latin}) {
        const Plan p{d, s.budget, {}, 35};
        s.workers = 1;
        auto one = sweep(s, p, clear, measure);
        s.workers = 4;
        auto four = sweep(s, p, clear, measure);
        REQUIRE(one.trials == four.trials);
        auto cdf = [](double z) { return 0.5 * std::erfc(-z/std::numbers::sqrt2); };
        const double expected = (cdf(1.5)-cdf(-3.9)) * (cdf(1)-cdf(-1));
        REQUIRE(std::abs(one.yield()-expected) < (d == Design::sobol ? 0.002 : 0.015));
        REQUIRE(one.yield() < 0.67);
    }
    s.axes.push_back({"/stackup/0/df", 0, 0.02});
    auto three = sweep(s, {Design::sobol, 16}, clear, measure);
    REQUIRE(three.trials.size() == 16);
    s.axes.pop_back();
    s.axes.erase(s.axes.begin());
    s.axes.front().sigma = 0;
    auto lhs = sweep(s, {Design::latin, 64}, clear, measure);
    std::set<int> strata;
    for (const auto& t : lhs.trials) strata.insert(static_cast<int>((t.point[0]-1)*64/6));
    REQUIRE(strata.size() == 64);
}

TEST_CASE("Reciprocity sensitivities match independent two-port shunt and eigenfrequency solves") {
    // Lumped parallel plate shunt. Both unit incident drives have the same capacitor voltage.
    auto solve = [](double er, double loss) {
        const Complex eps(er, -er*loss);
        const Complex y = Complex(0, 2 * std::numbers::pi * 1e9 * 8.8541878128e-12 * 0.01 * 50) * eps;
        const auto t = 2.0 / (2.0+y);
        const auto field = std::sqrt(50.0*0.01) * t;
        return Nominal{{1e9, {{t-1.0, t}, {t, t-1.0}}}, {{field}, {field}},
                       er, loss, 2e9 / std::sqrt(eps), 1.0 / eps};
    };
    auto m = solve(4, 0.01);
    const auto d = adjoint(m);
    for (bool loss : {false, true}) {
        const double h = 1e-5;
        auto plus = solve(4 + (loss ? 0 : h), 0.01 + (loss ? h : 0));
        auto minus = solve(4 - (loss ? 0 : h), 0.01 - (loss ? h : 0));
        const auto& slope = loss ? d.tan_delta : d.eps_r;
        auto check = [h](Complex value, Complex a, Complex b) {
            auto fd = (a-b)/(2*h);
            REQUIRE(std::abs(value-fd) < 0.01 * std::abs(fd));
        };
        check(slope.mode_hz, plus.mode_hz, minus.mode_hz);
        for (std::size_t i = 0; i < 2; ++i)
            for (std::size_t j = 0; j < 2; ++j)
                check(slope.s[i][j], plus.sample.s[i][j], minus.sample.s[i][j]);
    }
    int replays = 0;
    auto replay = [&](double er, double loss) {
        ++replays;
        auto point = solve(er, loss);
        return Response{point.sample.s, point.mode_hz};
    };
    const auto radius = verify_radius(m, d, {0.02, 0.002}, 1e-5, 1e-4, replay);
    REQUIRE(replays == 4);
    REQUIRE_THROWS(verify_radius(m, d, radius.limits(), 0, 1e-4, replay));
    REQUIRE_THROWS(verify_radius(m, d, radius.limits(), 1e-5, 0, replay));
    const auto tuned = tune(m, d, radius, 0.001, 0.0001);
    REQUIRE(std::abs(tuned.s[0][0] - solve(4.001, 0.0101).sample.s[0][0]) < 1e-7);
    REQUIRE_THROWS_AS(tune(m, d, radius, 0.02, 0.001), std::out_of_range);
    REQUIRE_THROWS(tune(m, d, {}, 0, 0));
    m.fields[1].clear();
    REQUIRE_THROWS(adjoint(m));
}
}  // namespace
