// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/em3d_floquet_array.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <limits>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Pol = FloquetPolarization;
constexpr double frequency = 29979245800.;
constexpr FloquetScan broadside{frequency, 0, 0};

FloquetCell lattice(double offset = 0) {
    FloquetCell cell;
    cell.pitch_x_m = .01;
    cell.pitch_y_m = std::sqrt(.0001 - offset * offset);
    cell.offset_x_m = offset;
    cell.top_attribute = 5;
    cell.bottom_attribute = 6;
    cell.orders = {{}, {-1, 0}, {1, 0}};
    const FloquetPoint x{.01, 0, 0}, y{offset, cell.pitch_y_m, 0};
    for (int side : {0, 1}) {
        auto& [a, b] = cell.sides[side];
        auto edge = side ? x : y, shift = side ? y : x;
        a.attribute = 1 + 2 * side;
        a.vertices_m = {{0, 0, 0}, edge, {0, 0, .004}, {edge[0], edge[1], .004}};
        a.triangles = {{0, 1, 2}, {1, 2, 3}};
        b = a;
        ++b.attribute;
        for (auto& p : b.vertices_m) {
            p[0] += shift[0];
            p[1] += shift[1];
        }
    }
    return cell;
}

TEST_CASE("Palace applies the tangential wave vector to both periodic translations", "[floquet931]") {
    auto c = lattice(.005);
    for (auto [pol, name] : {std::pair{Pol::TE, "TE"}, {Pol::TM, "TM"},
                             {Pol::RHCP, "RHC"}, {Pol::LHCP, "LHC"}}) {
        c.orders[0].polarization = pol;
        auto req = prepare_floquet(c, {frequency, 30, 45});
        auto& json = req.palace_json;
        CHECK(json.find(R"("Periodic":{"BoundaryPairs":[{"DonorAttributes":[1],"ReceiverAttributes":[2])")
              != std::string::npos);
        CHECK(json.find(R"("IncidentPolarization":")" + std::string(name) + '"') != std::string::npos);
        CHECK(json.find(R"("MaxOrder":1},{"Index":2,"Attributes":[6])") != std::string::npos);
        const auto start = json.find(R"("FloquetWaveVector":[)");
        REQUIRE(start != std::string::npos);
        std::istringstream vector(json.substr(json.find('[', start) + 1));
        double kx = 0, ky = 0;
        char comma;
        REQUIRE(vector >> kx >> comma >> ky);
        const double expected = std::numbers::pi * 100 / std::sqrt(2.);
        CHECK(std::abs(kx - expected) < 1e-10);
        CHECK(std::abs(ky - expected) < 1e-10);
        CHECK(std::abs(req.channels[1].ky - ky - std::numbers::pi / c.pitch_y_m) < 1e-10);
    }
}

TEST_CASE("No mesh mismatch or grazing source reaches the solver", "[floquet931]") {
    int calls = 0;
    auto solve = [&](const FloquetRequest&) {
        ++calls;
        return std::vector<FloquetS>(3);
    };
    for (double offset : {0., .005}) {
        auto c = lattice(offset);
        c.sides[1].receiver.triangles = {{0, 1, 3}, {0, 2, 3}};
        CHECK_THROWS(sweep_floquet(c, {broadside}, solve));
        c = lattice(offset);
        c.sides[0].receiver.vertices_m[0][1] += 1e-10;
        CHECK_THROWS(sweep_floquet(c, {broadside}, solve));
        c = lattice(offset);
        CHECK_THROWS(sweep_floquet(c, {{frequency, 89.999999, 0}}, solve));
        c.orders.back().m = std::numeric_limits<int>::min();
        CHECK_THROWS(sweep_floquet(c, {broadside}, solve));
    }
    CHECK(calls == 0);
}

TEST_CASE("Only open diffraction channels carry power through the Palace adapter", "[floquet931]") {
    auto c = lattice();
    auto results = sweep_floquet(c, {broadside, {frequency, 30, 0}}, [](const auto& req) {
        std::istringstream input(req.palace_json + "\n0 0 TE 0.3 0 0 -0.8\n-1 0 TE 0 0.5 0 0\n");
        return read_floquet_waves(req, input);
    });
    CHECK_FALSE(results[0].grating_lobe);
    CHECK(std::abs(results[0].outgoing_power - .73) < 1e-12);
    CHECK(results[1].grating_lobe);
    CHECK(std::abs(results[1].outgoing_power - .98) < 1e-12);
    CHECK(std::abs(results[1].ipd_deg.value() - 90) < 1e-10);
    auto req = prepare_floquet(c, broadside);
    for (auto rows : {"", "0 0 TE nan 0 0 0", "0 0 TM 0 0 0 0",
                      "0 0 TE 0 0 0 0\n0 0 TE 0 0 0 0"}) {
        std::istringstream input(req.palace_json + "\n" + rows);
        CHECK_THROWS(read_floquet_waves(req, input));
    }
    std::istringstream stale("wrong scan\n0 0 TE 0 0 0 0");
    CHECK_THROWS(read_floquet_waves(req, stale));
}

TEST_CASE("Array memory limits include the fields and the full S matrix", "[floquet931]") {
    using Catch::Matchers::ContainsSubstring;
    const auto bytes = finite_array_bytes(8, 8, 1000);
    CHECK(finite_array_bytes(8, 8, 1000, bytes) == bytes);
    CHECK_THROWS_WITH(finite_array_bytes(8, 8, 1000, bytes - 1), ContainsSubstring("Floquet"));
    CHECK_THROWS_WITH(finite_array_bytes(2, 2, std::numeric_limits<std::size_t>::max()),
                      ContainsSubstring("Floquet"));
    CHECK_THROWS_WITH(finite_array_bytes(2, 9, 1), ContainsSubstring("Floquet"));
    for (std::size_t columns : {3, 8}) {
        FiniteArray a;
        a.rows = 8;
        a.columns = columns;
        const auto n = a.rows * columns;
        a.positions_m.resize(n);
        a.taper.assign(n, 1.);
        a.taper[columns] = 0;
        a.embedded.emplace_back(n, .5);
        a.scattering.assign(n * n, 0.);
        a.scattering[1] = a.scattering[n] = .2;
        auto r = synthesize_active_array(a, broadside);
        CHECK(std::abs(r.vswr_at(0, 1).value() - 1.5) < 1e-12);
        CHECK_FALSE(r.vswr_at(1, 0));
        CHECK_THROWS(r.vswr_at(0, columns));
        CHECK_THROWS(r.vswr_at(8, 0));
        a.memory_cap_bytes = finite_array_bytes(8, columns, 1) - 1;
        CHECK_THROWS_WITH(synthesize_active_array(a, broadside), ContainsSubstring("Floquet"));
    }
}
}  // namespace
