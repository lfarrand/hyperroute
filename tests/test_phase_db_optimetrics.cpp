// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_optimetrics.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"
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
    // Discretize an open stub into identical LC pi sections. The per-cell
    // phase is 2 asin(beta dx / 2). The normalized admittance approaches
    // j tan(beta l) as the mesh gets finer.
    const double beta = std::numbers::pi * std::sqrt(dk(text) / 4) / 5300;
    const unsigned cells = mesh == Em3dMesh::fine ? 128 : 32;
    const double x = beta * length(text) / (2 * cells);
    const double b = std::sqrt(1 - x*x) * std::tan(2 * cells * std::asin(x));
    const double reflection = std::abs(b) / std::hypot(2.0, b);
    return {reflection < 0.1 ? Status::pass : Status::miss, {reflection, std::abs(dk(text)-4)}, {}, cells};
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
        REQUIRE(result.verified->result.elements == 128);
        REQUIRE(result.verified == optimize(s, method, {1, 1}, clear, filter).verified);
        REQUIRE(20 * std::log10(result.verified->result.objectives[0]) < -20);
    }
    auto s = stub();
    REQUIRE_FALSE(optimize(s, Search::pattern, {1, 1}, clear, [](auto b, auto data, auto mesh) {
        return mesh == Em3dMesh::fine ? Evaluation{} : filter(b, data, mesh);
    }).verified);
    REQUIRE_FALSE(optimize(s, Search::pattern, {1, 1}, [](auto) { return false; }, filter).verified);
    REQUIRE_FALSE(optimize(s, Search::pattern, {1}, clear, [](auto, auto, auto) {
        return Evaluation{Status::pass, {1}};  // Missing mesh evidence.
    }).verified);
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
        REQUIRE(one.manifest_json == four.manifest_json);
        REQUIRE(one.manifest_sha256 == four.manifest_sha256);
        REQUIRE(one.manifest_json == sweep(s, p, clear, measure).manifest_json);
        REQUIRE(one.manifest_sha256 == kr::input_sha256(one.manifest_json));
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
    REQUIRE(radius.limits().eps_r == 0.02);
    REQUIRE(radius.limits().tan_delta == 0.002);
    REQUIRE_THROWS(tune(m, d, radius, NAN, 0));
    auto changed = d;
    changed.eps_r.s[0][1] += 1.0;
    REQUIRE_THROWS(tune(m, changed, radius, 0.001, 0));
    REQUIRE_THROWS(tune(solve(4.1, 0.01), d, radius, 0.001, 0));
    REQUIRE_THROWS(verify_radius(m, d, {0, 0.001}, 1, 1, replay));
    REQUIRE_THROWS(verify_radius(m, d, {0.001, 0.1}, 1, 1, replay));
    REQUIRE_NOTHROW(tune(m, d, radius, -0.01, 0.001));
    m.fields[1].clear();
    REQUIRE_THROWS(adjoint(m));
}

TEST_CASE("The sweep manifest identifies rejected draws, bound bytes and solver failures") {
    auto s = stub();
    const Plan plan{Design::grid, 0, {{4000.25, 7000}, {4, 5}}};
    std::string captured;
    auto solve = [&](Backend, std::string_view data, Em3dMesh) -> Evaluation {
        if (dk(data) == 5) throw std::domain_error("bad \"field\"\n");
        captured = data;
        return {Status::pass, {1, 2}};
    };
    const auto r = sweep(s, plan, clear, solve);
    REQUIRE(r.yield() == 0.25);
    REQUIRE(r.trials.front().cutout_sha256 == kr::input_sha256(captured));
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(r.manifest_json).parse(root, error));
    REQUIRE(root.obj_val.at("backend").str_val == "palace");
    REQUIRE(root.obj_val.at("cutout_sha256").str_val == kr::input_sha256(s.cutout));
    const auto& rows = root.obj_val.at("trials").arr_val;
    REQUIRE(rows.size() == 4);
    REQUIRE(rows[0].obj_val.at("draw").arr_val[0].num_val == 4000.25);
    REQUIRE(rows[0].obj_val.at("point").arr_val[0].num_val == 4000);
    REQUIRE(rows[1].obj_val.at("reason").str_val == "bad \"field\"\n");
    REQUIRE(rows[2].obj_val.at("status").str_val == "censored");
    REQUIRE(rows[3].obj_val.at("draw").arr_val[1].num_val == 5);
    REQUIRE(r.trials[2].cutout_sha256 != r.trials[3].cutout_sha256);
    auto changed = plan;
    changed.values[0].back() = 8000;
    REQUIRE(sweep(s, changed, clear, solve).manifest_sha256 != r.manifest_sha256);
    REQUIRE(sweep(s, plan, clear, filter).manifest_sha256 != r.manifest_sha256);
    s.backend = Backend::fdtd;
    REQUIRE(sweep(s, plan, clear, solve).manifest_sha256 != r.manifest_sha256);
    auto bad = sweep(s, {Design::list, 0, {{NAN, 4}, {1000, -INFINITY}}}, clear, solve);
    REQUIRE(bad.yield() == 0);
    REQUIRE(kr::detail::StrictJsonParser(bad.manifest_json).parse(root, error));
}

TEST_CASE("A failed half of a tolerance population halves conservative yield") {
    auto s = stub();
    s.axes.erase(s.axes.begin());
    s.budget = 1024;
    for (auto design : {Design::sobol, Design::latin}) {
        const Plan plan{design, s.budget, {}, 32};
        const auto result = sweep(s, plan, clear, [](Backend, std::string_view data, Em3dMesh) {
            if (dk(data) < 2.5) throw std::runtime_error("no convergence");
            if (dk(data) < 4) return Evaluation{Status::pass, {NAN}};
            return Evaluation{Status::pass};
        });
        REQUIRE(result.trials.size() == 1024);
        REQUIRE(result.yield() == 0.5);
    }
}

TEST_CASE("The item 559 adapter audits bound KiCad cutouts before scoring all four backends") {
    constexpr std::string_view board = R"((kicad_pcb (version 20260206)
      (layers (0 "F.Cu" signal) (2 "B.Cu" power))
      (setup (stackup
        (layer "F.Cu" (type "copper") (thickness 0.035))
        (layer "dielectric 1" (type "core") (material "FR4")
          (thickness 0.2) (epsilon_r 4) (loss_tangent 0.01))
        (layer "B.Cu" (type "copper") (thickness 0.035))))
      (footprint "Fixture" (layer "F.Cu") (at 1 1)
        (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 0.4 0.2) (layers "F.Cu") (net "A"))
        (pad "2" smd rect (at 0 1) (size 0.4 0.2) (layers "F.Cu") (net "GND")))))";
    kr::Em3dCutout request;
    request.box_um = kr::Box{0, 0, 3000, 3000};
    request.ports.push_back({"in", {{"J1", "1"}, "F.Cu", "A"}, {{"J1", "2"}, "F.Cu", "GND"}});
    Study s{kr::export_em3d_cutout(board, request),
            {{"/geometry/0/size/0", 200000, 600000, true}, {"/stackup/1/dk", 2, 6},
             {"/stackup/1/df", 0, 0.1}}, Backend::fdtd, 12};
    const kr::Em3dCheck check{"reflection", 0.01, 1e-6, std::nullopt};
    int calls = 0, scores = 0;
    bool invalid = false, refine = true;
    auto run = [&](std::string_view text, Em3dMesh mesh, const kr::Em3dCheck& rules) {
        ++calls;
        REQUIRE(rules.metric == check.metric);
        REQUIRE(number(text, "\"size\":[") >= 200000);
        kr::Em3dRun r;
        r.solver_version = "fixture 1";
        r.threads = 1;
        r.runtime_s = 0;
        r.elements = mesh == Em3dMesh::fine && refine ? 200 : 100;
        r.invalid_elements = invalid ? 1 : 0;
        r.ports = {{"in", 50}};
        r.min_dc_resistance_ohm = 1;
        r.metric = 0.05;
        r.samples = {{1e9, {{0.05}}}};
        return r;
    };
    auto score = [&](const kr::Em3dRun& r) {
        ++scores;
        return Evaluation{Status::pass, {*r.metric}};
    };
    const Plan plan{Design::list, 0, {{350000, 3.75, 0.005}}};
    auto allow = [](std::string_view) { return true; };
    for (auto backend : {Backend::fdtd, Backend::palace, Backend::openems, Backend::pypeec}) {
        s.backend = backend;
        auto solve = bind_solver(backend, check, run, score);
        auto result = sweep(s, plan, [](std::string_view text) {
            return number(text, "\"size\":[") == 350000 && dk(text) == 3.75 && number(text, "\"df\":") == 0.005;
        }, solve);
        REQUIRE(result.yield() == 1);
        REQUIRE(result.trials[0].result.elements == 100);
        const auto best = optimize(s, Search::pattern, {1}, allow, solve);
        REQUIRE(best.verified);
        REQUIRE(best.verified->result.elements == 200);
    }
    const auto solve = bind_solver(s.backend, check, run, score);
    refine = false;
    REQUIRE_FALSE(optimize(s, Search::pattern, {1}, allow, solve).verified);
    invalid = true;
    REQUIRE(sweep(s, plan, allow, solve).yield() == 0);
    REQUIRE(calls == scores + 1);
    s.backend = Backend::fdtd;
    REQUIRE(sweep(s, plan, allow, solve).yield() == 0);
    REQUIRE(calls == scores + 1);
    REQUIRE_THROWS(bind_solver(s.backend, check, {}, score));
}

TEST_CASE("An invalid clearance result stops the final holdout before the solve") {
    auto s = stub();
    s.budget = 5;
    int checks = 0;
    auto result = optimize(s, Search::pattern, {1}, [&](auto) {
        if (++checks == 5) throw std::invalid_argument("DRC unavailable");
        return true;
    }, [](auto, auto, auto mesh) {
        REQUIRE(mesh == Em3dMesh::coarse);
        return Evaluation{Status::pass, {1}};
    });
    REQUIRE(checks == 5);
    REQUIRE(result.solves == 4);
    REQUIRE_FALSE(result.verified);
    REQUIRE(result.diagnostic.find("DRC unavailable") != std::string::npos);
}

TEST_CASE("One asymmetric two-port field solve gives both slopes in each of two materials") {
    // Two shunt capacitors with a series resistor between them. Solve the
    // nodal equations (I + Z0 Y) V = 2 sqrt(Z0) I for both incident waves.
    // A closed mode samples the two dielectrics with volume fractions 1:3.
    int solves = 0;
    auto network = [&](const Point& p) {
        ++solves;
        const Complex e0(p[0], -p[0] * p[1]), e1(p[2], -p[2] * p[3]);
        const Complex scale(0, 2 * std::numbers::pi * 1e9 * 8.8541878128e-12 * 50);
        const Complex a = 1.5 + scale * 0.02 * e0, c = 1.5 + scale * 0.04 * e1;
        const auto k = 2.0 / (a * c - 0.25);
        return Response{{{k * c - 1.0, 0.5 * k}, {0.5 * k, k * a - 1.0}},
                        1e9 / std::sqrt(0.25 * e0 + 0.75 * e1)};
    };
    const Point p{3, 0.01, 5, 0.02};
    const auto nominal = network(p);
    const auto& s = nominal.s;
    const Complex effective(4.5, -(0.25 * p[0] * p[1] + 0.75 * p[2] * p[3]));
    // Split the second material into two equal quadrature cells.
    std::vector<Region> regions{
        {{{1.0 + s[0][0]}, {s[0][1]}}, p[0], p[1], 0.25 / effective},
        {{{s[1][0], s[1][0]}, {1.0 + s[1][1], 1.0 + s[1][1]}}, p[2], p[3], 0.75 / effective}};
    const kr::Em3dSample sample{1e9, s};
    const auto gradients = adjoint(sample, nominal.mode_hz, regions);
    REQUIRE(gradients.size() == 2);
    REQUIRE(solves == 1);
    for (std::size_t n = 0; n < p.size(); ++n) {
        const auto& d = n % 2 ? gradients[n / 2].tan_delta : gradients[n / 2].eps_r;
        auto hi = p, lo = p;
        constexpr double h = 1e-5;
        hi[n] += h;
        lo[n] -= h;
        const auto plus = network(hi), minus = network(lo);
        auto check = [](Complex slope, Complex upper, Complex lower) {
            const auto fd = (upper - lower) / (2 * h);
            REQUIRE(std::abs(fd - slope) < 1e-7 * std::abs(fd));
        };
        check(d.mode_hz, plus.mode_hz, minus.mode_hz);
        for (std::size_t i = 0; i < 2; ++i)
            for (std::size_t j = 0; j < 2; ++j)
                check(d.s[i][j], plus.s[i][j], minus.s[i][j]);
    }
    REQUIRE_THROWS(adjoint(sample, nominal.mode_hz, {}));
    regions[1].fields[1][0] = NAN;
    REQUIRE_THROWS(adjoint(sample, nominal.mode_hz, regions));
}
}  // namespace
