// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/spice_sim.hpp"
#include "sparse_lu.hpp"
#include "strict_json.hpp"

#include <cmath>
#include <numbers>
#include <sstream>

namespace {
using Complex = std::complex<double>;
using Catch::Approx;

kr::detail::JsonValue convergence(const kr::SpiceResult& result) {
    kr::detail::JsonValue report;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(result.json).parse(report, error));
    REQUIRE(result.passed);
    REQUIRE(result.json.find("\"solver\":\"sparse-lu\"") != std::string::npos);
    const auto& stats = report.obj_val.at("convergence");
    CHECK(stats.obj_val.at("max_scaled_residual").num_val <= 1);
    CHECK(stats.obj_val.at("solves").num_val == result.axis.size());
    return stats;
}

// These isolated shunts move the same circuit above the dense limit.
std::string shunts() {
    std::ostringstream out;
    for (int i = 0; i < 1024; ++i) out << "Rpad" << i << " pad" << i << " 0 1k\n";
    return out.str();
}
}  // namespace

TEST_CASE("Sparse LU checks the pattern and every coefficient before reuse", "[sparse_lu]") {
    kr::SpiceSparseLU<double> lu;
    auto matrix = [](bool upper, double g) {
        return kr::SpiceCsc<double>(2, [&](auto add) {
            add(0, 0, g);
            add(1, 1, 1);
            add(upper ? 0 : 1, upper ? 1 : 0, 2);
            add(1, 1, 1);
        });
    };
    const auto a = matrix(true, 2);
    CHECK(lu.solve(a, {6, 4}, 0) == std::vector<double>{1, 2});
    CHECK(lu.solve(a, {8, 2}, 1) == std::vector<double>{3, 1});
    CHECK(lu.stats().factorizations == 1);
    CHECK(lu.solve(matrix(true, 4), {8, 4}, 2) == std::vector<double>{1, 2});
    CHECK(lu.stats().analyses == 1);
    CHECK(lu.stats().factorizations == 2);
    CHECK(lu.solve(matrix(false, 4), {8, 4}, 3) == std::vector<double>{2, 0});
    CHECK(lu.stats().analyses == 2);
    CHECK(lu.stats().factorizations == 3);
    CHECK(lu.stats().solves == 4);
    CHECK(lu.stats().nonzeros == 3);
}

TEST_CASE("Sparse LU retries a weak pivot once and discards failed factors", "[sparse_lu]") {
    auto matrix = [](double d) {
        return kr::SpiceCsc<double>(2, [&](auto add) {
            add(0, 0, d);
            add(0, 1, 1);
            add(1, 0, 1);
            add(1, 1, 1);
        });
    };
    kr::SpiceSparseLU<double> lu;
    CHECK(lu.solve(matrix(2), {3, 2}, 0)[0] == 1);
    CHECK(lu.solve(matrix(.001), {1.001, 2}, 1)[0] == Approx(1));
    CHECK(lu.stats().retries == 1);
    CHECK(lu.stats().factorizations == 3);
    CHECK_THROWS_WITH(lu.solve(matrix(1), {2, 2}, 7), "Singular SPICE matrix at sample 7, row 1");
    CHECK(lu.stats().retries == 2);
    CHECK(lu.stats().factorizations == 5);
    CHECK(lu.solve(matrix(2), {3, 2}, 8)[0] == 1);
    CHECK(lu.stats().factorizations == 6);
}

TEST_CASE("Sparse LU keeps the source current for milliohm RC branches", "[sparse_lu]") {
    kr::SpiceSparseLU<double> lu;
    for (double resistance : {.001, .0001}) {
        const double g = 1/resistance;
        const double h = 1e-12/1e-9;
        kr::SpiceCsc<double> a(3, [&](auto add) {
            add(0, 0, g);
            add(0, 1, -g);
            add(1, 0, -g);
            add(1, 1, g+h);
            add(0, 2, 1);
            add(2, 0, 1);
        });
        const auto x = lu.solve(a, {0, 0, 1}, 0, {2});
        CHECK(x[0] == Approx(1).margin(1e-14));
        CHECK(x[1] == Approx(g/(g+h)).epsilon(1e-13));
        CHECK(x[2] == Approx(-g*h/(g+h)).margin(5e-12));
    }
    CHECK(lu.stats().analyses == 1);
    CHECK(lu.stats().factorizations == 2);
}

TEST_CASE("Sparse LU limits fill and rejects invalid equations", "[sparse_lu]") {
    kr::SpiceSparseLU<double> lu(0);
    kr::SpiceCsc<double> a(2, [](auto add) {
        add(0, 0, 2);
        add(0, 1, 1);
        add(1, 0, 1);
    });
    CHECK_THROWS_WITH(lu.solve(a, {1, 1}, 4), "SPICE fill limit at sample 4, row 1");
    CHECK_THROWS_AS(lu.solve(a, {1}, 0), std::invalid_argument);
    CHECK_THROWS_AS(kr::SpiceCsc<double>(1, [](auto add) { add(1, 0, 1); }), std::out_of_range);
    CHECK_THROWS_AS(kr::SpiceCsc<double>(250001, [](auto) {}), std::runtime_error);
    const kr::SpiceCsc<double> zero(1, [](auto add) { add(0, 0, 1); add(0, 0, -1); });
    CHECK_THROWS_WITH(lu.solve(zero, {1}, 9), "Singular SPICE matrix at sample 9, row 0");
    const kr::SpiceCsc<double> tiny(1, [](auto add) { add(0, 0, 1e-300); });
    CHECK_THROWS_WITH(lu.solve(tiny, {1e300}, 2), "Non-finite SPICE solution at sample 2, row 0");
}

TEST_CASE("Sparse complex LU solves the ordinary transpose with the same factors", "[sparse_lu]") {
    const kr::SpiceCsc<Complex> a(2, [](auto add) {
        add(0, 1, Complex(1, 2));
        add(1, 0, Complex(2, -1));
        add(1, 1, 3);
    });
    kr::SpiceSparseLU<Complex> lu;
    const std::vector<Complex> x{{1, 1}, {2, 0}};
    CHECK(lu.solve(a, {{2, 4}, {9, 1}}, 0) == x);
    CHECK(lu.solve(a, {{4, -2}, {5, 3}}, 1, {}, true) == x);
    CHECK(lu.stats().factorizations == 1);
    kr::SpiceSparseLU<double> real_lu;
    kr::SpiceCsc<double> empty_offsets(1, [](auto&&) {});
    empty_offsets.offsets.clear();
    CHECK_THROWS_WITH(real_lu.solve(empty_offsets, {}, 0), Catch::Matchers::ContainsSubstring("Invalid SPICE right side"));
}

TEST_CASE("Sparse and dense MNA agree on ideal and controlled sources and coupled coils", "[sparse_lu]") {
    const std::string parts = "V1 in 0 1 ac 1 pulse(0 1 0 2n 2n 1n 6n)\n"
        "R1 in a 1m\nR2 a b .1m\nC1 b 0 1p\nE1 d 0 b 0 2\nG1 0 out b 0 .002\n"
        "L1 d out 2n\nL2 y 0 3n\nK1 L1 L2 .3\nR3 y out 10\nR4 out 0 50\n";
    for (const auto* command : {".dc V1 -1 1 .5\n.probe out b", ".ac lin 5 1k 1meg\n.probe out b",
                                ".tran 1n 7.5n\n.probe out b", ".noise v(out) V1 lin 5 1k 1meg"}) {
        CAPTURE(command);
        const auto dense = kr::simulate_spice(parts + command);
        const auto sparse = kr::simulate_spice(parts + shunts() + command);
        const auto stats = convergence(sparse);
        REQUIRE(dense.axis == sparse.axis);
        REQUIRE(dense.probes.size() == sparse.probes.size());
        const double floor = std::string_view(command).starts_with(".noise") ? 1e-18 : 1e-12;
        for (std::size_t p = 0; p < dense.probes.size(); ++p)
            for (std::size_t i = 0; i < dense.axis.size(); ++i) {
                const auto expected = dense.probes[p].samples.at(i);
                CHECK(std::abs(sparse.probes[p].samples.at(i)-expected) <= floor + 1e-9*std::abs(expected));
            }
        if (std::string_view(command).starts_with(".dc")) CHECK(stats.obj_val.at("factorizations").num_val == 1);
        if (std::string_view(command).starts_with(".tran")) {
            CHECK(sparse.axis.back() == Approx(7.5e-9));
            CHECK(stats.obj_val.at("factorizations").num_val == 3);
        }
    }
}

TEST_CASE("A 4096-section RC ladder agrees with the open-end recurrence", "[sparse_lu]") {
    std::ostringstream deck;
    deck << "V1 n0 0 ac 1\n";
    for (int i = 1; i <= 4096; ++i)
        deck << "R" << i << " n" << i-1 << " n" << i << " 1k\nC" << i << " n" << i << " 0 1p\n";
    deck << ".probe n4096\n.ac lin 3 1 30";
    const auto result = kr::simulate_spice(deck.str());
    const auto stats = convergence(result);
    CHECK(stats.obj_val.at("nonzeros").num_val < 5*4096);
    CHECK(stats.obj_val.at("fill").num_val < 5*4096);
    CHECK(stats.obj_val.at("symbolic_analyses").num_val == 1);
    CHECK(stats.obj_val.at("factorizations").num_val == 3);
    for (std::size_t i = 0; i < result.axis.size(); ++i) {
        Complex v = 1, current = 0;
        const Complex y(0, 2*std::numbers::pi*result.axis[i]*1e-12);
        for (int j = 0; j < 4096; ++j) {
            current += y*v;
            v += 1000.*current;
        }
        CHECK(std::abs(result.probes[0].samples.at(i)-1./v) < 1e-8);
    }
}
