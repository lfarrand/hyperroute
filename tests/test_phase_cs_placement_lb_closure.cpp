// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/placement_closure.hpp"

#include <algorithm>
#include <cstdlib>
#include <future>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;
using Snapshot = PlacementSnapshot;
using P = PlacementPoint;
using I = PlacementNm;
using F = PinFunction;
using Model = RotationModel;
using Arm = ClosureArm;

PlacementPolygon rect(I x, I y, I u, I v) { return {{x, y}, {u, y}, {u, v}, {x, v}}; }
Snapshot board() {
    Snapshot b;
    b.outline = rect(-100, -100, 100, 100);
    return b;
}
PlacementFootprint& put(Snapshot& b, std::string ref, I x, I y = 0, bool locked = false) {
    auto& p = b.parts[ref];
    p.pose.origin = {x, y};
    p.locked = locked;
    return p;
}
void pin(PlacementFootprint& p, std::string id, std::string name, P offset = {}, F fn = F::Other) {
    p.pins[id] = {name, offset, fn};
}

TEST_CASE("LP dual weights a chain and an anchored star on both axes", "[placement][855]") {
    auto b = board();
    pin(put(b, "L", -10, 3, true), "1", "left");
    auto& c = put(b, "M", 5, 8);
    pin(c, "1", "left", {-2, 0});
    pin(c, "2", "right", {2, 0});
    pin(put(b, "R", 10, 1, true), "1", "right");
    b.weights = {{"left", 2}, {"right", 3}};
    auto r = placement_lower_bound(b, Model::Fixed);
    CHECK(r.x == 32);
    CHECK(r.y == 4);
    CHECK(r.lower_bound == 36);
    CHECK(r.weights_used == b.weights);
    REQUIRE(r.gap);
    CHECK(r.gap->numerator == 30);
    CHECK(r.gap->denominator == 36);
    c.pose.origin = {8, 1};
    CHECK(placement_hpwl(b) == 36);
    pin(c, "3", "top");
    pin(put(b, "T", 0, 20, true), "1", "top");
    b.weights["top"] = 6;
    // The third arm outweighs the other two together.
    c.pose.origin = {0, 20};
    r = placement_lower_bound(b, Model::Fixed);
    CHECK(r.x == 40);
    CHECK(r.y == 91);
    CHECK(r.lower_bound == placement_hpwl(b));
    // Pin offset envelopes include flips even when rotation is forbidden.
    c.rotations = 1;
    c.allow_flip = true;
    c.pins["1"].local.x = 2;
    CHECK(placement_lower_bound(b, Model::Any).x == 40);
    CHECK(placement_lower_bound(b, Model::Fixed).x == 48);
}

TEST_CASE("Reject corrupt flow, cost, weights and gap in a placement certificate", "[855]") {
    auto b = board();
    pin(put(b, "L", -10, 5, true), "1", "n");
    pin(put(b, "R", 10, 0, true), "1", "n");
    pin(put(b, "M", 30), "1", "n");
    b.weights["n"] = 3;
    const auto good = placement_lower_bound(b, Model::Fixed);
    REQUIRE(verify_placement_bound(b, Model::Fixed, good));
    auto reject = [&](auto edit) {
        auto bad = good;
        edit(bad);
        CHECK_FALSE(verify_placement_bound(b, Model::Fixed, bad));
    };
    reject([](auto& r) { r.flow_y.pop_back(); });
    reject([](auto& r) { r.flow_x.front() = -1; });
    reject([](auto& r) { r.flow_y.front() = 4; });
    reject([](auto& r) { r.flow_x.front() = 2; });
    reject([](auto& r) { ++r.x; --r.y; });
    reject([](auto& r) { ++r.lower_bound; });
    reject([](auto& r) { ++r.achieved_hpwl; });
    reject([](auto& r) { r.x = std::numeric_limits<I>::max(); });
    reject([](auto& r) { r.gap.reset(); });
    reject([](auto& r) { ++r.gap->numerator; });
    reject([](auto& r) { r.weights_used.clear(); });
    CHECK_FALSE(verify_placement_bound(b, static_cast<Model>(42), good));
    b.weights["n"] = -1;
    CHECK_FALSE(verify_placement_bound(b, Model::Fixed, good));
}

TEST_CASE("LP reports omitted nets and handles floating components and large integers", "[855]") {
    auto b = board();
    b.weights = {{"off", 0}, {"absent", 4}};
    auto& a = put(b, "A", -5000000000LL);
    auto& z = put(b, "Z", 7000000000LL);
    pin(a, "1", "off");
    pin(z, "1", "off");
    pin(a, "2", "single");
    pin(a, "3", "");
    auto r = placement_lower_bound(b, Model::Any);
    CHECK(r.unconstrained);
    CHECK_FALSE(r.gap);
    CHECK(r.zero_weight == std::vector<std::string>{"off"});
    CHECK(r.omitted == std::vector<std::string>{"absent", "single"});
    b.weights["off"] = 1000000;
    r = placement_lower_bound(b, Model::Fixed);
    CHECK_FALSE(r.unconstrained);
    CHECK_FALSE(r.gap);
    CHECK(r.achieved_hpwl == 12000000000000000LL);
    a.locked = z.locked = true;
    CHECK(placement_lower_bound(b, Model::Any).lower_bound == r.achieved_hpwl);
    b.weights["off"] = std::numeric_limits<I>::max();
    CHECK_THROWS_AS(placement_hpwl(b), std::overflow_error);
    b.weights["off"] = -1;
    CHECK_THROWS_AS(placement_hpwl(b), std::invalid_argument);
    CHECK_THROWS_AS(placement_world({{1, 0}}, {std::numeric_limits<I>::max(), 0}), std::overflow_error);
    CHECK_THROWS_AS(placement_world({{}, 0, true}, {std::numeric_limits<I>::min(), 0}), std::overflow_error);
    CHECK_THROWS_AS(placement_world({{}, 4}, {}), std::invalid_argument);
    b.weights.clear();
    a.locked = false;
    a.rotations = 2;
    CHECK_THROWS_AS(placement_lower_bound(b, Model::Any), std::invalid_argument);
}

TEST_CASE("LP equals independent integer enumeration with shared hyperedges", "[855]") {
    std::uint32_t seed = 123;
    auto draw = [&]() -> I {
        seed = 1664525u * seed + 1013904223u;
        return static_cast<I>((seed >> 16) % 5) - 2;
    };
    for (int trial = 0; trial < 72; ++trial) {
        auto b = board();
        auto& a = put(b, "A", draw() * 3);
        auto& c = put(b, "C", draw() * 3);
        const I l = draw(), r = draw(), u = draw(), v = draw(), s = draw(), t = draw();
        const I w = draw() + 3, z = draw() + 3;
        pin(put(b, "L", l, 0, true), "1", "left");
        pin(put(b, "R", r, 0, true), "1", "right");
        pin(a, "1", "left", {u, 0});
        pin(a, "2", "span", {s, 0});
        pin(c, "1", "right", {v, 0});
        pin(c, "2", "span", {t, 0});
        pin(put(b, "O", 0, 0, true), "1", "span");
        b.weights = {{"left", w}, {"right", z}, {"span", 3}};
        I exact = std::numeric_limits<I>::max(), relaxed = exact;
        for (I x = -12; x <= 12; ++x) {
            for (I y = -12; y <= 12; ++y) {
                I width = std::max({x + s, y + t, I{0}}) - std::min({x + s, y + t, I{0}});
                exact = std::min(exact, w * std::abs(x + u - l) + z * std::abs(y + v - r) + 3 * width);
                I envelope = std::max({x - std::abs(s), y - std::abs(t), I{0}}) -
                             std::min({x + std::abs(s), y + std::abs(t), I{0}});
                relaxed =
                    std::min(relaxed, w * std::max(I{0}, std::abs(x - l) - std::abs(u)) +
                                          z * std::max(I{0}, std::abs(y - r) - std::abs(v)) + 3 * envelope);
            }
        }
        CHECK(placement_lower_bound(b, Model::Fixed).lower_bound == exact);
        CHECK(placement_lower_bound(b, Model::Any).lower_bound == relaxed);
        for (int i = 0; i < 12; ++i) {
            const I x = draw() * 12, y = draw() * 12;
            auto& p = put(b, "U" + std::to_string(i), x, y, i % 4 == 0);
            p.pose.turns = static_cast<unsigned>(i % 4);
            p.pose.back = i % 2;
            p.allow_flip = true;
            pin(p, "1", "bus" + std::to_string(i % 3), {draw(), draw()});
            pin(p, "2", "bus" + std::to_string((i + 1) % 3), {draw(), draw()});
            pin(p, "3", "span", {draw(), draw()});
        }
        const auto fixed = placement_lower_bound(b, Model::Fixed);
        const auto any = placement_lower_bound(b, Model::Any);
        CHECK(any.lower_bound >= 0);
        CHECK(any.lower_bound <= fixed.lower_bound);
        CHECK(fixed.lower_bound <= fixed.achieved_hpwl);
    }
}

TEST_CASE("Frozen roles preserve targets, pin membership and overrides", "[855]") {
    auto b = board();
    pin(put(b, "U1", 0), "p", "rail", {}, F::Regulator);
    pin(put(b, "U2", 20), "p", "rail", {}, F::Regulator);
    pin(put(b, "C1", 2), "1", "rail", {}, F::Bypass);
    pin(put(b, "C2", 18), "1", "rail", {}, F::Bypass);
    pin(put(b, "Y", -10), "a", "clk", {2, 0}, F::Crystal);
    pin(put(b, "CL", -8), "a", "clk", {}, F::Load);
    pin(put(b, "D", 10), "a", "usb", {}, F::Protection);
    pin(put(b, "J", 12), "a", "usb", {}, F::Connector);
    PlacementRoleRules rules{"r1", {}};
    const auto frozen = freeze_placement_roles(b, rules);
    CHECK(frozen.targets.at({"D", "a"}).ref == "J");
    CHECK(frozen.reference_cost == 6);
    auto supply = b;
    supply.parts.at("U1").pins.at("p").function = F::Supply;
    CHECK(freeze_placement_roles(supply, rules).targets == frozen.targets);
    std::swap(b.parts["C1"].pose, b.parts["C2"].pose);
    auto r = compare_placement_roles(frozen, b, rules);
    REQUIRE(r.status == RoleMapStatus::Ok);
    CHECK(r.denominator == 4);
    CHECK(r.fixed_role_delta == 32);
    CHECK(r.free_role_delta == 0);
    CHECK(r.free_targets.at({"C1", "1"}).ref == "U2");
    std::swap(b.parts["U1"].pose, b.parts["U2"].pose);
    b.parts["Y"].pose.turns = 1;
    Snapshot reordered;
    for (auto it = b.parts.rbegin(); it != b.parts.rend(); ++it) reordered.parts.insert(*it);
    r = compare_placement_roles(frozen, reordered, rules);
    CHECK(r.free_targets == frozen.targets);
    CHECK(r.fixed_role_delta == 4);
    CHECK(r.free_role_delta == 4);
    CHECK(r.denominator == 4);
    const auto stale = RoleMapStatus::StaleTopologyMismatch;
    rules.overrides[{"C1", "1"}] = {"U2", "p"};
    CHECK(compare_placement_roles(frozen, b, rules).status == stale);
    const auto forced = freeze_placement_roles(b, rules);
    b.parts["C1"].pose.origin = {19, 0};
    r = compare_placement_roles(forced, b, rules);
    CHECK(r.free_targets.at({"C1", "1"}).ref == "U2");
    CHECK(r.fixed_role_delta == r.free_role_delta);
    auto changed = b;
    std::swap(changed.parts["C1"].pins["1"].net, changed.parts["CL"].pins["a"].net);
    CHECK(compare_placement_roles(forced, changed, rules).status == stale);
    changed = b;
    changed.parts["D"].pins["a"].local.x += 1;
    CHECK(compare_placement_roles(forced, changed, rules).status == stale);
    auto damaged = forced;
    damaged.targets.at({"C1", "1"}) = {"U1", "p"};
    CHECK(compare_placement_roles(damaged, b, rules).status == stale);
    damaged = forced;
    damaged.targets.at({"D", "a"}) = {"Y", "a"};
    CHECK(compare_placement_roles(damaged, b, rules).status == stale);
    damaged.targets.at({"D", "a"}).pin = "missing";
    CHECK(compare_placement_roles(damaged, b, rules).status == stale);
    damaged.targets.clear();
    CHECK(compare_placement_roles(damaged, b, rules).status == stale);
    changed = b;
    changed.parts["D"].pins["a"].identity = "other pad";
    CHECK(compare_placement_roles(forced, changed, rules).status == stale);
    changed = b;
    auto node = changed.parts["D"].pins.extract("a");
    node.key() = "b";
    changed.parts["D"].pins.insert(std::move(node));
    CHECK(compare_placement_roles(forced, changed, rules).status == stale);
    rules.revision = "r2";
    CHECK(compare_placement_roles(forced, b, rules).status == stale);
    rules.overrides[{"C1", "1"}] = {"Y", "a"};
    CHECK_THROWS_AS(freeze_placement_roles(b, rules), std::invalid_argument);
}

TEST_CASE("Finite search agrees with all simultaneous subsets for two through six parts", "[855]") {
    for (int n = 2; n <= 6; ++n) {
        auto b = board();
        PlacementGrid grid;
        for (int i = 0; i < n; ++i) {
            std::string ref = std::to_string(i);
            auto& p = put(b, ref, 5 * i);
            p.rotations = 1;
            pin(p, "1", ref);
            grid[ref] = {{5 * ((i + 1) % n), 0}, {101, 0}};
            pin(put(b, "T" + ref, 5 * ((i + 1) % n), 5, true), "1", ref);
        }
        // Each single move runs into the next courtyard. All can move together.
        I best = placement_hpwl(b);
        for (int mask = 1; mask < (1 << n); ++mask) {
            auto copy = b;
            for (int i = 0; i < n; ++i)
                if (mask & (1 << i)) copy.parts.at(std::to_string(i)).pose.origin = {5 * ((i + 1) % n), 0};
            if (placement_legal(copy)) best = std::min(best, placement_hpwl(copy));
        }
        const auto r = certify_placement_group(b, grid, 1000);
        CHECK(r.search_complete);
        CHECK(r.hpwl == best);
        CHECK(best == 5 * n);
        CHECK(best < placement_hpwl(b));
        CHECK(r.poses.size() == grid.size());
        CHECK(r.pruned_branches > 0);
        const auto capped = certify_placement_group(b, grid, 1);
        CHECK_FALSE(capped.search_complete);
        CHECK(capped.explored_leaves == 1);
        const auto none = certify_placement_group(b, grid, 0);
        CHECK_FALSE(none.search_complete);
        CHECK(none.hpwl == placement_hpwl(b));
    }
}

TEST_CASE("Local bounds preserve the exhaustive optimum over coupled rotations and faces", "[855]") {
    for (unsigned count = 2; count <= 6; ++count) {
        auto b = board();
        PlacementGrid grid;
        for (unsigned i = 0; i < count; ++i) {
            std::string ref = std::to_string(i);
            auto& p = put(b, ref, 4 * i);
            p.rotations = 3;
            p.allow_flip = true;
            pin(p, "1", "chain", {2, 1});
            pin(p, "2", ref, {0, 1});
            pin(put(b, ref + "T", 4 * i, 4, true), "1", ref);
            grid[ref] = {p.pose.origin};
        }
        b.weights["chain"] = 3;
        b.keepouts.push_back({rect(3, -2, 5, 2), true});
        I exact = placement_hpwl(b);
        for (unsigned mask = 0; mask < (1u << (2 * count)); ++mask) {
            auto test = b;
            for (unsigned i = 0; i < count; ++i) {
                auto& pose = test.parts.at(std::to_string(i)).pose;
                pose.turns = (mask >> (2 * i)) & 1u;
                pose.back = (mask >> (2 * i + 1)) & 1u;
            }
            if (placement_legal(test)) exact = std::min(exact, placement_hpwl(test));
        }
        const auto cert = certify_placement_group(b, grid, 5000);
        REQUIRE(cert.search_complete);
        REQUIRE(cert.hpwl == exact);
        for (const auto& [ref, pose] : cert.poses) b.parts.at(ref).pose = pose;
        CHECK(placement_legal(b));
        CHECK(placement_hpwl(b) == exact);
    }
}

TEST_CASE("Local search retains ties and respects locked parts, sides and restricted angles", "[855]") {
    auto b = board();
    auto& a = put(b, "A", -10);
    auto& z = put(b, "Z", 10);
    pin(a, "p", "n", {2, 0});
    pin(put(b, "L", 0, 0, true), "p", "n", {0, -2});
    PlacementGrid grid{{"A", {{0, 0}, {100, 0}}}, {"Z", {{30, 0}}}};
    CHECK_THROWS_AS(certify_placement_group(b, {}, 100), std::invalid_argument);
    z.locked = true;
    CHECK_THROWS_AS(certify_placement_group(b, grid, 100), std::invalid_argument);
    z.locked = false;
    auto r = certify_placement_group(b, grid, 1000);
    CHECK(r.poses.at("A") == a.pose);
    CHECK(r.poses.at("Z") == z.pose);
    a.allow_flip = true;
    r = certify_placement_group(b, grid, 1000);
    CHECK(r.hpwl == 0);
    CHECK(r.poses.at("A").back);
    CHECK(r.poses.at("A").turns == 1);
    CHECK(r.poses == certify_placement_group(b, grid, 1000).poses);
    b.keepouts.push_back({rect(-90, -90, 90, 90), std::nullopt});
    r = certify_placement_group(b, grid, 1000);
    CHECK(r.search_complete);
    CHECK_FALSE(r.hpwl);
}

TEST_CASE("Owned zones follow rigid poses and block neighboring copper on their own face", "[856]") {
    auto b = board();
    auto& owner = put(b, "RF", 0);
    owner.local_keepouts.push_back(rect(3, 1, 7, 4));
    auto& other = put(b, "X", 5, 2);
    CHECK_FALSE(placement_legal(b));
    owner.pose = {{10, 10}, 1, true};
    const auto zone = placement_keepout(owner, 0);
    CHECK(zone.back == true);
    CHECK(zone.vertices == PlacementPolygon{{9, 7}, {9, 3}, {6, 3}, {6, 7}});
    CHECK(placement_legal(b));
    other.pose.origin = {8, 5};
    CHECK(placement_legal(b));
    other.pose.back = true;
    CHECK_FALSE(placement_legal(b));
    other.pose.origin = {0, 0};
    other.local_copper = {rect(-8, 4, -7, 5)};
    CHECK_FALSE(placement_legal(b));
    other.local_copper.clear();
    pin(other, "1", "sig", {-8, 5});
    CHECK_FALSE(placement_legal(b));
    other.pins.at("1").local = {-9, 7};
    CHECK_FALSE(placement_legal(b));
    other.pins.at("1").local = {100, 10};
    CHECK_FALSE(placement_legal(b));
    other.pins.at("1").local = {101, 10};
    CHECK_FALSE(placement_legal(b));
    other.pins.clear();
    other.rotations = 2;
    CHECK_FALSE(placement_legal(b));
    other.rotations = 15;
    b.copper = {{rect(5, 2, 10, 8), false}};
    CHECK(placement_legal(b));
    b.copper.front().back.reset();
    CHECK_FALSE(placement_legal(b));
    b.copper.clear();
    owner.pose.origin.y = -95;
    CHECK_FALSE(placement_legal(b));
    owner.pose.origin.y = 10;
    b.keepouts = {{rect(3, -1, 6, 1), true}};
    pin(other, "1", "sig", {-5, 0});
    CHECK_FALSE(placement_legal(b));
    other.pins.at("1").local = {};
    other.local_copper = {rect(-5, -1, -4, 1)};
    CHECK_FALSE(placement_legal(b));
    b.keepouts.clear();
    b.outline = {{-20, -20}, {20, -20}, {20, 20}, {0, 20}, {0, 0}, {-20, 0}};
    CHECK_FALSE(placement_legal(b));
    b.outline.clear();
    CHECK_THROWS_AS(placement_legal(b), std::invalid_argument);
}

TEST_CASE("Decoupling hinge follows the nearest compatible moving supply and return pair", "[856]") {
    auto b = board();
    auto& c = put(b, "C", 0);
    pin(c, "1", "v", {1, 0});
    pin(c, "2", "g", {-1, 0});
    auto& a = put(b, "A", 10);
    auto& d = put(b, "B", 30);
    for (auto p : {&a, &d}) {
        pin(*p, "v", "v", {1, 0}, F::Supply);
        pin(*p, "g", "g", {-1, 0}, F::Ground);
        pin(*p, "alt", "v", {-50, 0}, F::Supply);
    }
    DecapHinge h{{{"C", "1"}, {"C", "2"}}, std::nullopt, 8, 4};
    for (I i = 4; i <= 15; ++i) {
        a.pose.origin.x = i;
        auto r = evaluate_decap_hinge(b, h);
        CHECK(r.parent.supply == PlacementPinId{"A", "v"});
        CHECK(r.energy == std::max(I{0}, i - 8));
        CHECK(r.standoff_met);
    }
    a.pose.origin.x = 3;
    CHECK_FALSE(evaluate_decap_hinge(b, h).standoff_met);
    ClosureOptions o;
    o.decaps = {h};
    CHECK_THROWS_AS(run_placement_closure(b, o, {}, {}), std::invalid_argument);
    a.pose.origin.x = 29;
    a.pose.turns = 1;
    CHECK(evaluate_decap_hinge(b, h).parent.supply.ref == "B");
    a.pose.turns = 0;
    a.pose.back = true;
    CHECK(evaluate_decap_hinge(b, h).parent.supply.ref == "B");
    h.binding = DecapPins{{"A", "v"}, {"A", "g"}};
    CHECK(evaluate_decap_hinge(b, h).distance_nm == 31);
    h.binding->supply.pin = "alt";
    CHECK(evaluate_decap_hinge(b, h).distance_nm == 78);
    a.pins["g"].net = "other";
    CHECK_THROWS_AS(evaluate_decap_hinge(b, h), std::invalid_argument);
    h.binding.reset();
    h.hold_nm = 3;
    CHECK_THROWS_AS(evaluate_decap_hinge(b, h), std::invalid_argument);
}

Snapshot boxed() {
    auto b = board();
    put(b, "pad", 0, 0, true);
    put(b, "E", 4);
    put(b, "W", -4);
    put(b, "N", 0, 4);
    put(b, "S", 0, -4);
    for (auto& [id, p] : b.parts) {
        p.rotations = 1;
        if (!p.locked) p.allow_flip = true;
    }
    return b;
}
ClosureOptions options() {
    ClosureOptions o;
    o.step_nm = 3;
    o.room_radius_nm = 5;
    o.max_trials = 8;
    return o;
}
std::string session(const Snapshot& b) {
    std::string bytes("route\0", 6);
    for (const auto& [ref, p] : b.parts) {
        bytes += ref + "/" + std::to_string(p.pose.origin.x) + "/" + std::to_string(p.pose.origin.y) + "/" +
                 std::to_string(p.pose.turns) + (p.pose.back ? "B" : "F");
    }
    return bytes;
}
ClosureScore verify_box(const Snapshot& b, std::string_view data) {
    if (data != session(b) || !placement_legal(b)) throw std::logic_error("mismatched session");
    // This pad needs a clear central escape square in both axes.
    for (const auto& [ref, p] : b.parts)
        if (!p.locked && std::max(std::abs(p.pose.origin.x), std::abs(p.pose.origin.y)) < 7)
            return {1, 1, 0, 2, 100};
    return {1, 0, 0, 2, 100};
}

TEST_CASE("Room opens all four exits while keeping the central pad locked", "[856]") {
    auto b = boxed();
    auto r = run_placement_closure(b, options(), session, verify_box);
    REQUIRE(r.trace.size() == 5);
    CHECK(r.trace.back().arm == Arm::Room);
    CHECK(r.trace.back().accepted);
    CHECK(r.score.opens == 0);
    CHECK(r.score.new_drc == 0);
    CHECK(r.board.parts.at("pad").pose == b.parts.at("pad").pose);
    CHECK(placement_legal(r.board));
    CHECK(r.session == session(r.board));
    CHECK(r.board.parts.at("N").pose.origin == P{0, 7});
    CHECK(r.board.parts.at("W").pose.origin == P{-7, 0});
    CHECK(verify_box(b, session(b)).opens == 1);
}

TEST_CASE("Verification refuses bad sessions, changed denominators and dominated moves", "[856]") {
    const auto b = boxed();
    const auto original = session(b);
    auto o = options();
    o.max_trials = 1;
    auto run = [&](std::optional<ClosureScore> next) {
        return run_placement_closure(b, o, session, [&](const Snapshot&, std::string_view data) {
            return data == original ? ClosureScore{4, 2, 0, 3, 100} : next;
        });
    };
    for (auto s :
         {ClosureScore{4, 0, 1, 0, 0}, ClosureScore{3, 1, 0, 1, 1}, ClosureScore{4, 3, 0, 0, 0},
          ClosureScore{4, 2, 0, 4, 90}, ClosureScore{4, 2, 0, 3, 100}, ClosureScore{4, 2, 0, 2, 110}}) {
        auto r = run(s);
        REQUIRE(r.trace.at(0).routed);
        CHECK_FALSE(r.trace.at(0).accepted);
        CHECK(r.session == original);
        CHECK(session(r.board) == original);
    }
    CHECK(run(std::nullopt).session == original);
    CHECK(run(ClosureScore{4, 2, 0, 2, 99}).trace.at(0).accepted);
    CHECK(run(ClosureScore{4, 1, 0, 3, 100}).trace.at(0).accepted);
    const ClosureRoute fail = [](const Snapshot&) { return std::nullopt; };
    CHECK_THROWS_AS(run_placement_closure(b, o, fail, verify_box), std::invalid_argument);
    const ClosureVerify bad = [](const Snapshot&, std::string_view) { return ClosureScore{1, 1, 1}; };
    CHECK_THROWS_AS(run_placement_closure(b, o, session, bad), std::invalid_argument);
    auto partial = [&](const Snapshot& c) -> std::optional<std::string> {
        if (session(c) == original) return original;
        return std::nullopt;
    };
    CHECK(run_placement_closure(b, o, partial, verify_box).session == original);
    o.max_trials = 0;
    CHECK(run(std::nullopt).trace.empty());
}

TEST_CASE("Closure checks keepouts before routing and handles empty movement domains", "[856]") {
    auto b = boxed();
    b.parts["E"].local_keepouts = {rect(2, -1, 4, 1)};
    b.copper = {{rect(9, -1, 10, 1), false}};
    auto o = options();
    o.max_trials = 1;
    auto r = run_placement_closure(b, o, session, verify_box);
    CHECK_FALSE(r.trace.at(0).routed);
    CHECK(r.session == session(b));
    for (auto& [ref, p] : b.parts) p.locked = true;
    auto constant = [](const Snapshot&, std::string_view) { return ClosureScore{1, 1}; };
    CHECK_FALSE(run_placement_closure(b, o, session, constant).trace.at(0).routed);
    b.parts["N"].locked = false;
    b.parts["N"].allow_flip = false;
    o.max_trials = 8;
    o.replacement_sites = {{0, 0}};
    r = run_placement_closure(b, o, session, constant);
    for (std::size_t i : {1, 2, 3, 4, 6, 7}) CHECK_FALSE(r.trace.at(i).routed);
    o.stall_after = 0;
    CHECK_THROWS_AS(run_placement_closure(b, o, session, constant), std::invalid_argument);
}

TEST_CASE("Window commits a certified simultaneous HPWL improvement only after verification", "[855][856]") {
    auto b = board();
    auto& a = put(b, "A", -3);
    auto& z = put(b, "Z", 3);
    a.rotations = z.rotations = 1;
    pin(a, "1", "a");
    pin(z, "1", "z");
    pin(put(b, "L", -3, 5, true), "1", "z");
    pin(put(b, "R", 3, 5, true), "1", "a");
    auto o = options();
    o.step_nm = 6;
    o.max_trials = 1;
    o.prior = parse_closure_prior(R"({"Shift":[1,0],"Rotate":[1,0],"Swap":[1,0],"Flip":[1,0],
                                       "Room":[1,0],"Far":[1,0]})");
    auto r = run_placement_closure(b, o, session, [](const Snapshot& c, std::string_view) {
        return ClosureScore{2, placement_hpwl(c) == 10 ? 0u : 2u};
    });
    CHECK(r.trace.at(0).arm == Arm::Window);
    REQUIRE(r.trace.at(0).window);
    CHECK(r.trace.at(0).window->search_complete);
    CHECK(r.trace.at(0).window->explored_leaves > 0);
    o.window_leaves = 0;
    const auto capped = run_placement_closure(b, o, session, [](const Snapshot&, std::string_view) {
        return ClosureScore{2, 2};
    });
    REQUIRE(capped.trace.at(0).window);
    CHECK_FALSE(capped.trace.at(0).window->search_complete);
    CHECK_FALSE(capped.trace.at(0).routed);
    CHECK(r.trace.at(0).accepted);
    CHECK(r.score.opens == 0);
    CHECK(r.board.parts.at("A").pose.origin == P{3, 0});
    CHECK(r.board.parts.at("Z").pose.origin == P{-3, 0});
}

TEST_CASE("Replace respects standoff and uses hinge energy to choose a legal site", "[856]") {
    auto b = board();
    auto& cap = put(b, "C", -20);
    cap.rotations = 1;
    pin(cap, "1", "v");
    pin(cap, "2", "g");
    auto& parent = put(b, "U", 0, 0, true);
    pin(parent, "v", "v", {}, F::Supply);
    pin(parent, "g", "g", {}, F::Ground);
    auto o = options();
    o.max_trials = 1;
    o.prior.fill({1, 0});
    o.prior[7] = {};
    o.decaps.push_back({{{"C", "1"}, {"C", "2"}}, std::nullopt, 8, 4});
    // The closest site is inside the hard standoff. The two legal sites
    // have equal HPWL weights (zero) but different excess spans.
    b.weights = {{"v", 0}, {"g", 0}};
    o.replacement_sites = {{-15, 0}, {3, 0}, {7, 0}};
    auto r = run_placement_closure(b, o, session, [](const Snapshot& c, std::string_view) {
        return ClosureScore{1, c.parts.at("C").pose.origin.x == 7 ? 0u : 1u};
    });
    CHECK(r.trace.at(0).arm == Arm::Replace);
    CHECK(r.trace.at(0).accepted);
    CHECK(r.board.parts.at("C").pose.origin.x == 7);
}

TEST_CASE("Fixed-point UCB1 honors priors, explores every arm and escalates reproducibly", "[856]") {
    for (auto json : {"[]", "{", "{\"Room\":[0,1]}", "{\"No\":[1,1]}", "{\"Room\":[-1,0]}",
                      "{\"Room\":[1.1,1]}", "{\"Room\":[4294967296,0]}", "{\"Room\":[1]}"})
        CHECK_THROWS_AS(parse_closure_prior(json), std::invalid_argument);
    auto b = boxed();
    auto o = options();
    o.prior.fill({4, 0});
    o.prior[4] = {4, 4};
    auto first = run_placement_closure(b, o, session, verify_box);
    REQUIRE(first.trace.size() == 1);
    CHECK(first.trace.front().arm == Arm::Room);
    CHECK(first.history[4] == ClosureHistory{5, 5});
    b.parts["E"].rotations = 15;
    o.prior = {};
    o.max_trials = 48;
    o.stall_after = 8;
    auto repeat = [&] {
        return run_placement_closure(b, o, session,
                                     [](const Snapshot&, std::string_view) { return ClosureScore{1, 1}; });
    };
    auto one = repeat();
    REQUIRE(one.trace.size() == 48);
    for (unsigned i = 0; i < 8; ++i) {
        CHECK(one.history[i].trials == 6);
        CHECK(one.trace[i].arm == static_cast<Arm>(i));
        CHECK(one.trace[i + 8].scale == 2);
    }
    CHECK(one.trace.at(1).routed);
    CHECK(one.trace.at(7).routed);
    CHECK(one.trace.back().scale == 16);
    std::vector<std::future<ClosureResult>> many;
    for (int i = 0; i < 4; ++i) many.push_back(std::async(std::launch::async, repeat));
    for (auto& f : many) {
        auto parallel = f.get();
        CHECK(parallel.session == one.session);
        CHECK(parallel.trace == one.trace);
        CHECK(parallel.history == one.history);
    }
    o.prior.fill({4294967295u, 4294967295u});
    o.max_trials = 1;
    CHECK(repeat().trace.at(0).arm == Arm::Shift);
}
}  // namespace

TEST_CASE("Closure does not exchange an old open for a newly broken net", "[856]") {
    auto b = boxed();
    auto o = options();
    o.max_trials = 1;
    auto verify = [&](const Snapshot&, std::string_view text) {
        if (text == session(b)) return ClosureScore{3, 2, 0, 1, 100, {{"A", 2}}};
        return ClosureScore{3, 1, 0, 0, 50, {{"B", 1}}};
    };
    auto result = run_placement_closure(b, o, session, verify);
    CHECK_FALSE(result.trace.at(0).accepted);
    CHECK(result.session == session(b));
    for (const auto& trial : {ClosureScore{3, 1}, ClosureScore{3, 1, 0, 0, 0, {{"A", 2}}},
                              ClosureScore{3, 2, 0, 0, 0, {{"A", 1}}}}) {
        auto incomplete = [&](const Snapshot&, std::string_view text) {
            return text == session(b) ? verify(b, text) : trial;
        };
        CHECK(run_placement_closure(b, o, session, incomplete).session == session(b));
    }
    CHECK_THROWS_AS(parse_closure_prior(R"({"Room":[1,0],"Room":[1,1]})"), std::invalid_argument);
    CHECK_THROWS_AS(parse_closure_prior(R"({"Room":[true,0]})"), std::invalid_argument);
}
