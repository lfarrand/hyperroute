// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/drc_refill_repair.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr::refill;

Copper wire(std::string id, int x, int u, int pads = 3) {
    return {id, "SIG", "F.Cu", "F.Cu", {x, 0}, {u, 0}, 200000, 0, true, true, 0, pads};
}

Finding hit(const Copper& c) { return {{c.id, c.net, c.layer, c.a}}; }

Check fail(const Tracks&, int) { return {"Forced retry failure", {}}; }

TEST_CASE("Refuse an ambiguous or changed KiCad object", "[refill]") {
    Tracks input{wire("a", 0, 1000000)};
    auto h = hit(input.front());
    std::string reason;
    SECTION("Duplicate UUID") {
        input.push_back(input.front());
        reason = "Ambiguous object ID a";
    }
    SECTION("No UUID match") {
        h.front().id = "absent";
        reason = "Unknown object ID absent";
    }
    SECTION("The layer changed") {
        h.front().layer = "B.Cu";
        reason = "The object geometry or net changed for a";
    }
    SECTION("The position changed") {
        h.front().position.x = 51;
        reason = "The object geometry or net changed for a";
    }
    SECTION("The net changed") {
        h.front().net = "other";
        reason = "The object geometry or net changed for a";
    }
    SECTION("The pair is protected") {
        input.front().movable = false;
        reason = "The finding has no movable copper";
    }
    SECTION("The width is invalid") {
        input.front().width = 0;
        reason = "Invalid copper a";
    }
    auto before = input;
    auto result = repair(input, {h}, {}, fail);
    REQUIRE_FALSE(result.accepted);
    REQUIRE(result.reasons == std::vector<std::string>{reason});
    REQUIRE(input == before);
}

TEST_CASE("A split plane leaves a loose end on the selected branch only", "[refill]") {
    auto via = wire("v", 0, 0, 0);
    via.drill = 300000;
    via.width = 600000;
    via.end_layer = "B.Cu";
    via.movable = false;
    auto other = wire("other", 3000000, 4000000, 0);
    other.net = "OTHER";
    Tracks input{via, wire("tail", 0, 1000, 0), wire("end", 1000, 2000, 0), other};
    auto bad = repair(input, {hit(via)}, {}, fail);
    REQUIRE_FALSE(bad.accepted);
    auto result = repair(input, {hit(input[1])}, {}, [](const Tracks&, int) { return Check{}; });
    REQUIRE(result.accepted);
    REQUIRE(result.expansions == 2);
    REQUIRE(input == Tracks{other, via});
}

TEST_CASE("Retry a via and its two loose tracks across layers", "[refill]") {
    auto via = wire("via", 500000, 500000, 0);
    via.drill = 300000;
    via.width = 600000;
    via.end_layer = "B.Cu";
    auto b = wire("b", 500000, 1000000, 2);
    b.layer = b.end_layer = "B.Cu";
    Tracks input{wire("a", 0, 500000, 1), via, b};
    auto result = repair(input, {hit(via)}, {}, [](const Tracks& trial, int window) {
        if (window == 1) return fail(trial, window);
        REQUIRE(trial.size() == 3);
        REQUIRE(trial[0].a == Point{});
        REQUIRE(trial[1].b == Point{1000000, 0});
        REQUIRE(trial[0].b == trial[2].a);
        REQUIRE(trial[1].a == trial[2].a);
        return Check{};
    });
    REQUIRE(result.accepted);
    REQUIRE(result.reasons.size() == 4);
    REQUIRE(input.back().a.y == 1500000);
}

TEST_CASE("The pad window admits only a movable blocker from a finding", "[refill]") {
    auto a = wire("a", 0, 500000), b = wire("b", 700000, 900000);
    auto c = wire("c", 0, 200000);
    c.net = "OTHER";
    Tracks target{a, b, c};
    auto result = repair(target, {hit(a)}, {}, [&](const Tracks& trial, int window) {
        REQUIRE(std::count(trial.begin(), trial.end(), c) == 1);
        if (window == 1) {
            REQUIRE(std::count(trial.begin(), trial.end(), b) == 1);
            return Check{"Custom clearance area", {hit(b), hit(c)}};
        }
        REQUIRE(std::count(trial.begin(), trial.end(), b) == 0);
        return Check{};
    });
    REQUIRE(result.accepted);
    REQUIRE(result.expansions == 6);
}

TEST_CASE("A failed retry does not change the target", "[refill]") {
    auto a = wire("a", 0, 1000000);
    Tracks input{a};
    auto finding = hit(a);
    std::vector<Finding> findings{finding};
    Limits limits;
    std::string reason;
    SECTION("Round limit") { reason = "Round limit"; }
    SECTION("Expansion limit") {
        limits.expansions = 1;
        reason = "Expansion limit";
    }
    SECTION("Net limit") {
        limits.nets = 1;
        auto b = wire("b", 0, 1000000);
        b.net = "OTHER";
        input.push_back(b);
        findings.push_back(hit(b));
        reason = "Net limit";
    }
    SECTION("Invalid radius") {
        limits.radius = 0;
        reason = "Invalid repair limits";
    }
    SECTION("Repeated state") {
        input[0].pads = 0;
        reason = "Repeated copper state";
        input[0].anchors = 3;
        limits.radius = 2;
    }
    SECTION("No new finding") {
        findings.clear();
        reason = "No new finding";
    }
    SECTION("No pad") {
        input[0].pads = 0;
        input[0].anchors = 3;
        reason = "No open pad in the second window";
    }
    SECTION("The pad window is too small") {
        input[0].pads = 1;
        input[0].anchors = 2;
        limits.radius = 900000;
        reason = "The branch is outside the pad window";
    }
    auto before = input;
    auto result = repair(input, findings, limits, fail);
    REQUIRE_FALSE(result.accepted);
    REQUIRE(result.reasons.back() == reason);
    REQUIRE(input == before);
    REQUIRE_THROWS_AS(repair(input, {finding}, {}, [](const Tracks&, int) -> Check {
        throw std::runtime_error("Failed check");
    }), std::runtime_error);
    REQUIRE(input == before);
}
}  // namespace
