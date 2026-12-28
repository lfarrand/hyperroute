// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/bus_guidance.hpp"
#include "kr/placement_crossing_cost.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <future>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>

using namespace kr;

namespace {

PlacerBoard reversed_bus() {
    PlacerBoard board;
    board.outline_um = {{0, 0}, {30000, 0}, {30000, 20000}, {0, 20000}};
    board.nets.push_back({"GND", 0.0});
    for (int end : {0, 1}) {
        auto& p = board.parts.emplace_back();
        p.ref = end ? "U2" : "U1";
        p.pos_um = {end ? 24000.0 : 4000.0, 10000};
        p.locked = !end;
        p.allowed_rotations_deg = {0, 180};
        p.local_courtyard_um = {-1500, -1000, 1500, 1000};
        for (int i = 0; i < 3; ++i) {
            const auto num = std::to_string(i + 1);
            const auto net = "DATA" + num;
            if (!end) board.nets.push_back({net});
            p.pins.push_back({num, net, {end ? -1200.0 : 1200.0, (end ? 1 - i : i - 1) * 600.0}});
        }
        // Opposite edge of the pad field. A duplicate pad number must not alias a bus pin.
        p.pins.insert(p.pins.begin(), {"1", "GND", {end ? 1200.0 : -1200.0, 0}});
    }
    return board;
}

PlacerOptions rotation_only() {
    PlacerOptions options;
    options.placement_grid_um = 100000;  // All nonzero grid steps leave the board.
    return options;
}

auto poses(const PlacerBoard& board) {
    std::map<std::string, std::tuple<std::uint64_t, std::uint64_t, std::uint64_t, PlacerSide>> result;
    for (const auto& p : board.parts)
        result[p.ref] = {std::bit_cast<std::uint64_t>(p.pos_um.x), std::bit_cast<std::uint64_t>(p.pos_um.y),
                         std::bit_cast<std::uint64_t>(p.angle_deg), p.side};
    return result;
}

BusPlan plan_for(const PlacerBoard& board) {
    const auto ids = resolve_placer_identities(board);
    std::vector<BusNetInput> nets;
    for (const auto& net : board.nets) {
        auto& input = nets.emplace_back();
        input.net_name = net.name;
        for (std::size_t i = 0; i < board.parts.size(); ++i)
            for (const auto& pin : board.parts[i].pins)
                if (pin.net_name == net.name)
                    input.pads.push_back({ids.parts[i].key, pin.name, placer_part_pin_world(board.parts[i], pin)});
    }
    return cluster_buses(nets);
}

}  // namespace

TEST_CASE("Only proper interior bus intersections count at nanometer resolution", "[placer][item350]") {
    using S = PlacerBusSegment;
    const auto lo = std::numeric_limits<std::int64_t>::min();
    const auto hi = std::numeric_limits<std::int64_t>::max();
    const S horizontal{{lo, 0}, {hi, 0}};
    CHECK(count_placement_crossings({}) == 0);
    for (const auto& other : {S{{lo, 0}, {0, 1}}, S{{0, 0}, {0, 1}}, S{{0, 0}, {1, 0}},
                              S{{0, 0}, {0, 0}}, S{{lo, 1}, {hi, 1}}}) {
        CHECK(count_placement_crossings(std::array{horizontal, other}) == 0);
    }
    CHECK(count_placement_crossings(std::array{horizontal, S{{hi - 1, -1}, {hi - 1, 1}}}) == 1);
    std::array bus{S{{lo, lo}, {hi, hi}}, S{{lo, hi}, {hi, lo}}, horizontal};
    CHECK(count_placement_crossings(bus) == 3);
    std::reverse(bus.begin(), bus.end());
    for (auto& s : bus) std::swap(s.a_nm, s.b_nm);
    CHECK(count_placement_crossings(bus) == 3);
}

TEST_CASE("Bus membership stays fixed across rotations and side changes", "[placer][item350]") {
    auto board = reversed_bus();
    const auto ids = resolve_placer_identities(board);
    auto plan = plan_for(board);
    REQUIRE(plan.clusters.size() == 1);
    const PlacerCrossingCost cost(board, ids, plan);
    auto opt = rotation_only();
    opt.crossing_weight = 5000;
    opt.pin_side_weight = 10;
    auto score = cost.evaluate(board, opt);
    CHECK(score.crossings == 3);
    CHECK(score.pin_side_penalty == 0);
    CHECK(score.cost(100, opt) == 15100);
    auto& p = board.parts.back();
    p.angle_deg = 180;
    score = cost.evaluate(board, opt);
    CHECK(score.crossings == 0);
    CHECK(score.pin_side_penalty == 180);
    CHECK(score.cost(100, opt) == 1900);
    p.side = PlacerSide::Back;
    CHECK(cost.evaluate(board, opt).pin_side_penalty == 0);
    p.angle_deg = 90;
    CHECK(cost.evaluate(board, opt).pin_side_penalty == 90);
    p.pos_um = board.parts.front().pos_um;
    CHECK(cost.evaluate(board, opt).pin_side_penalty == 0);
    CHECK_THROWS_AS(PlacerCrossingCost(board, ids, plan), std::invalid_argument);
}

TEST_CASE("A group across opposite edges has no pin-side cost", "[placer][item350]") {
    auto board = reversed_bus();
    auto& p = board.parts.back();
    p.pins[2].local_pos_um.x = 1200;
    p.angle_deg = 180;
    const auto plan = plan_for(board);
    REQUIRE(plan.clusters.size() == 1);
    const PlacerCrossingCost cost(board, resolve_placer_identities(board), plan);
    PlacerOptions opt;
    opt.pin_side_weight = 1;
    CHECK(cost.evaluate(board, opt).pin_side_penalty == 0);
}

TEST_CASE("A vertical bus uses pad centers and a legal nudge reduces the angle", "[placer][item350]") {
    auto board = reversed_bus();
    for (auto& part : board.parts) {
        for (auto& pin : part.pins) {
            std::swap(pin.local_pos_um.x, pin.local_pos_um.y);
            pin.local_pos_um.x += 200;
        }
        part.local_courtyard_um = {-1000, -1500, 1000, 1500};
        part.allowed_rotations_deg = {0};
    }
    board.parts[0].pos_um = {10000, 3000};
    board.parts[1].pos_um = {11000, 17000};
    for (auto& net : board.nets) net.weight = 0;
    PlacerOptions opt;
    opt.pin_side_weight = 100;
    const auto plan = plan_for(board);
    REQUIRE(plan.clusters.size() == 1);
    const PlacerCrossingCost cost(board, resolve_placer_identities(board), plan);
    REQUIRE(cost.evaluate(board, opt).pin_side_penalty > 8);
    CHECK(refine_placement(board, {}, opt).nudges_improved == 1);
    CHECK(cost.evaluate(board, opt).pin_side_penalty == 0);
    CHECK(verify_placement_legality(board, {}, opt).ok);
}

TEST_CASE("Unlisted ordinary swaps can uncross a bus with equal wirelength cost", "[placer][item350]") {
    auto board = reversed_bus();
    board.parts.pop_back();
    for (auto& net : board.nets) net.weight = 0;
    for (int i = 0; i < 3; ++i) {
        auto& p = board.parts.emplace_back();
        p.ref = "R" + std::to_string(i + 1);
        p.pos_um = {24000, 10000 + (1 - i) * 1400.0};
        p.allowed_rotations_deg = {0};
        p.pins.push_back({"1", board.nets[i + 1].name, {0, 0}});
    }
    auto opt = rotation_only();
    opt.crossing_weight = 100;
    REQUIRE(verify_placement_legality(board, {}, opt).ok);
    const auto stats = refine_placement(board, {}, opt);
    REQUIRE(stats.bus_airline_crossings.size() == 1);
    CHECK(stats.bus_airline_crossings[0].before == 3);
    CHECK(stats.bus_airline_crossings[0].after == 0);
    CHECK(stats.swaps_improved > 0);
    CHECK(verify_placement_legality(board, {}, opt).ok);
}

TEST_CASE("The refiner can trade legal wirelength for three fewer crossings", "[placer][item350]") {
    auto board = reversed_bus();
    const auto initial = board;
    auto opt = rotation_only();
    REQUIRE(verify_placement_legality(board, {}, opt).ok);
    const auto hpwl = compute_weighted_hpwl(board);
    opt.crossing_weight = 5000;
    const auto stats = refine_placement(board, {}, opt);
    REQUIRE(stats.bus_airline_crossings.size() == 1);
    CHECK(stats.bus_airline_crossings[0].before == 3);
    CHECK(stats.bus_airline_crossings[0].after == 0);
    CHECK(stats.rotations_improved == 1);
    CHECK(board.parts.back().angle_deg == 180);
    CHECK(compute_weighted_hpwl(board) == hpwl + 4800);
    CHECK(verify_placement_legality(board, {}, opt, &initial).ok);

    // With no wirelength incentive, only the pin-side term turns the part back.
    for (auto& net : board.nets) net.weight = 0;
    opt.crossing_weight = 0;
    opt.pin_side_weight = 10;
    CHECK(refine_placement(board, {}, opt).rotations_improved == 1);
    CHECK(board.parts.back().angle_deg == 0);
}

TEST_CASE("An illegal turn cannot remove a crossing and an illegal board stays unchanged", "[placer][item350]") {
    auto board = reversed_bus();
    board.parts.back().local_courtyard_um.x1 = 3500;
    auto& block = board.parts.emplace_back();
    block.ref = "R1";
    block.pos_um = {21000, 10000};
    block.locked = true;
    auto opt = rotation_only();
    opt.crossing_weight = 1e6;
    REQUIRE(verify_placement_legality(board, {}, opt).ok);
    const auto initial = poses(board);
    CHECK(refine_placement(board, {}, opt).rotations_improved == 0);
    CHECK(poses(board) == initial);
    board.parts[1].angle_deg = 180;
    REQUIRE_FALSE(verify_placement_legality(board, {}, opt).ok);
    const auto illegal = poses(board);
    CHECK(refine_placement(board, {}, opt).passes == 0);
    CHECK(poses(board) == illegal);
}

TEST_CASE("Zero weights preserve the wirelength poses and report bytes", "[placer][item350]") {
    const auto initial = reversed_bus();
    auto board = initial;
    auto opt = rotation_only();
    REQUIRE(opt.crossing_weight == 0);
    REQUIRE(opt.pin_side_weight == 0);
    const auto baseline = place_board(initial, {}, opt);
    REQUIRE(baseline.report.ok);
    opt.crossing_weight = opt.pin_side_weight = 0.0;
    CHECK(refine_placement(board, {}, opt).bus_airline_crossings.empty());
    CHECK(poses(board) == poses(initial));
    CHECK(compute_weighted_hpwl(board) == 55200);
    const auto result = place_board(initial, {}, opt);
    CHECK(result.report.to_json() == baseline.report.to_json());
    CHECK(poses(result.board) == poses(baseline.board));
    opt.crossing_weight = 5000;
    opt.bus_swap_pairs.emplace();
    CHECK(refine_placement(board, {}, opt).bus_airline_crossings.at(0).after == 3);
    CHECK(poses(board) == poses(initial));
}

TEST_CASE("Refinement refuses invalid weights", "[placer][item350]") {
    auto board = reversed_bus();
    PlacerOptions opt;
    for (double bad : {-1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        opt.crossing_weight = bad;
        CHECK_FALSE(validate_placer_board(board, opt));
        CHECK(refine_placement(board, {}, opt).passes == 0);
        opt.crossing_weight = 0;
        opt.pin_side_weight = bad;
        CHECK_FALSE(validate_placer_board(board, opt));
        opt.pin_side_weight = 0;
    }
}

TEST_CASE("One and four workers produce identical poses and counts in every input order", "[placer][item350]") {
    // The refiner is serial. Give each worker its own placement, as for independent seeds.
    auto run = [](unsigned order) {
        auto board = reversed_bus();
        if (order & 1) std::reverse(board.parts.begin(), board.parts.end());
        if (order & 2) std::reverse(board.nets.begin(), board.nets.end());
        if (order & 4)
            for (auto& part : board.parts) std::reverse(part.pins.begin(), part.pins.end());
        auto opt = rotation_only();
        opt.crossing_weight = 5000;
        opt.pin_side_weight = 10;
        const auto stats = refine_placement(board, {}, opt);
        const auto& row = stats.bus_airline_crossings.at(0);
        return std::tuple{poses(board), row.nets, row.before, row.after, stats.passes, stats.rotations_improved};
    };
    const auto serial = run(0);
    REQUIRE(std::get<3>(serial) == 0);
    for (unsigned first : {0u, 4u}) {
        std::array<std::future<decltype(run(0))>, 4> workers;
        for (unsigned i = 0; i < workers.size(); ++i)
            workers[i] = std::async(std::launch::async, run, first + i);
        for (auto& worker : workers) CHECK(worker.get() == serial);
    }
}
