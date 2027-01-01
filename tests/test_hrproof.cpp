// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/hrproof.hpp"
#include "hrproof_wide.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr::hrproof;

Layout slotted() {
    return {20'000'000, 20'000'000, 1'600'000, 1'000'000,
            {10'000, 15'000, 5'000, 50'000},
            {"HV", "LV", "SNUB", "RETURN"},
            {{7'000'000, 4'000'000, 9'000'000, 16'000'000}},
            {{0, {3'000'000, 9'000'000, 4'000'000, 11'000'000}, 0},
             {1, {12'000'000, 9'000'000, 13'000'000, 11'000'000}, 0},
             {2, {1'000'000, 9'000'000, 2'000'000, 11'000'000}, 0},
             {3, {14'000'000, 9'000'000, 15'000'000, 11'000'000}, 0}},
            {{"Csnub", 0, 2, false}, {"Rlink", 1, 3, true}},
            {{0, 1, 7'940'000, 12'000'000}, {2, 3, 7'940'000, 12'000'000}}};
}

Layout two() {
    auto b = slotted();
    b.nets.resize(2);
    b.copper.resize(2);
    b.barriers.resize(1);
    b.components.clear();
    return b;
}

// The standalone CLI test reads the complete certificates from this case.
TEST_CASE("Proof files for independent verification", "[hrproof][hrproof-files]") {
    auto b = slotted();
    const auto first = compile(b);
    for (unsigned threads : {1u, 4u, 4u}) REQUIRE(compile(b, threads) == first);
    std::cout << first << '\n';
    for (auto& p : b.copper) {
        std::swap(p.area.x0, p.area.y0);
        std::swap(p.area.x1, p.area.y1);
    }
    b.slots[0] = {4'000'000, 7'000'000, 16'000'000, 9'000'000};
    std::reverse(b.copper.begin(), b.copper.end());
    std::cout << compile(b) << '\n';
    b = two();
    b.copper[1].z = b.thickness;
    b.copper[1].area = b.copper[0].area;
    b.barriers = {{0, 1, b.thickness, 7'440'000}};
    std::cout << compile(b) << '\n';
    b.slots.clear();
    b.copper[1].area = {16'000'000, 16'000'000, 17'000'000, 17'000'000};
    std::cout << compile(b) << '\n';
    b = two();
    b.copper.push_back(b.copper[0]);
    b.slots.clear();
    b.barriers[0].creepage = 7'940'000;
    std::cout << compile(b) << '\n';
    b = slotted();
    b.copper[2].area = {10'000'000, 9'000'000, 11'000'000, 11'000'000};
    b.barriers = {{0, 1, 940'000, 940'000}};
    std::cout << compile(b) << '\n';
    b.barriers[0].clearance++;
    REQUIRE_THROWS_WITH(compile(b), "Csnub short HV/LV clearance below limit");
    b.barriers[0] = {0, 1, 940'000, 940'001};
    REQUIRE_THROWS_WITH(compile(b), "Csnub short HV/LV creepage below limit");
    b.components[0].b = 1;
    REQUIRE_THROWS_WITH(compile(b), "Csnub short HV/LV domains merge");
}

TEST_CASE("A fabrication error of one nanometer can remove the barrier", "[hrproof]") {
    auto b = two();
    b.tolerance = {};
    b.barriers[0].clearance = 8'000'000;
    REQUIRE_NOTHROW(compile(b));
    for (Tolerances t : {Tolerances{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}) {
        b.tolerance = t;
        REQUIRE_THROWS_WITH(compile(b), "normal HV/LV clearance below limit");
    }
    b.tolerance = {};
    b.barriers[0].creepage = 12'806'248;
    REQUIRE_NOTHROW(compile(b));
    b.tolerance.milling = 1;
    REQUIRE_THROWS_WITH(compile(b), "normal HV/LV creepage below limit");
    b.min_slot_width = 2'000'000;
    REQUIRE_THROWS_WITH(compile(b), "Slot too narrow after milling");
}

TEST_CASE("Reject incomplete and out of range proof inputs", "[hrproof]") {
    auto b = slotted();
    REQUIRE_THROWS_AS(compile(b, 0), std::invalid_argument);
    b.slots.push_back(b.slots.front());
    REQUIRE_THROWS_WITH(compile(b), "Slot envelopes intersect");
    b = slotted();
    b.copper[1].area = b.copper[0].area;
    REQUIRE_THROWS_WITH(compile(b, 4), "Different copper domains touch after expansion");
    b.copper[1].area.x0 = std::numeric_limits<Nm>::min();
    REQUIRE_THROWS_WITH(compile(b), "Invalid rectangle or edge gap");
    b = slotted();
    b.components[0].reference = "C\"";
    REQUIRE_THROWS_WITH(compile(b), "Invalid or duplicate identifier");
    b = slotted();
    b.copper.pop_back();
    REQUIRE_THROWS_WITH(compile(b), "Missing domain copper");
    b = slotted();
    b.tolerance.etch = -1;
    REQUIRE_THROWS_WITH(compile(b), "Invalid fabrication tolerance");
}

TEST_CASE("The exact products retain all high bits and signs", "[hrproof]") {
    using namespace kr::hrproof::wide;
    constexpr U max = std::numeric_limits<U>::max();
    REQUIRE(multiply(max, max) == UInt128{max - 1, 1});
    constexpr I min = std::numeric_limits<I>::min();
    REQUIRE(product(min, min).absolute == UInt128{U{1} << 62, 0});
    REQUIRE(product(min, 2) < product(min, 1));
    REQUIRE(product(min, 1) < product(0, -1));
    REQUIRE(product(1, 2) < product(-2, -2));
}
} // namespace
