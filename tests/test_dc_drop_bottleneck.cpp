// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/dc_drop_bottleneck.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <numbers>

namespace {
using namespace kr;
using namespace kr::dc_drop;

// Independent sheet resistance at 20 C, in ohms per square.
constexpr double sheet = 1.0 / (58e6 * 35e-6);
constexpr double tolerance_v = 1e-10;

Network rail() {
    Network net;
    net.stackup = ThermalDcStackup::make_uniform(2, 35, 1565);
    net.materials.ambient_c = 20;
    net.nodes = {{"source", {0, 0}}, {"fork", {10000, 0}},
                 {"A", {20000, 0}}, {"B", {10000, 10000}}};
    net.branches = {{"feed", 0, 1, Kind::Trace, 1000}, {"neck", 1, 2, Kind::Trace, 100},
                    {"tap", 1, 3, Kind::Trace, 200}};
    return net;
}

Case both() { return {"run", 3.3, {{"B", 1}, {"A", 1, true}}}; }

TEST_CASE("DC series loss ranks the loads and identifies the neck for each path", "[dc_drop]") {
    const auto out = solve(rail(), "source", both());
    REQUIRE(out.status == Status::Solved);
    REQUIRE(out.loads.size() == 2);
    CHECK(out.loads[0].load.terminal == "A");
    CHECK(out.loads[0].load.assumed);
    CHECK_FALSE(out.loads[1].load.assumed);
    CHECK(out.loads[0].bottleneck == "neck");
    CHECK(out.loads[1].bottleneck == "tap");
    CHECK(std::abs(out.loads[0].drop_mv - 120000 * sheet) < 1e-7);
    CHECK(std::abs(out.loads[1].voltage_v - (3.3 - 70 * sheet)) < tolerance_v);
    REQUIRE(out.branches.size() == 3);
    CHECK(std::abs(out.branches[0].current_a - 2) < 1e-10);
    CHECK(std::abs(out.branches[1].drop_mv - 100000 * sheet) < 1e-7);
    CHECK(out.branches[1].rise_c > out.branches[0].rise_c);
    CHECK(out.branches[0].rise_c > 0);
    CHECK(out.disclaimer == kThermalDcDisclaimer);

    const auto reverse = solve(rail(), "A", {"idle", 5, {{"source", 0.5}, {"B", 0}}});
    REQUIRE(reverse.status == Status::Solved);
    CHECK(reverse.case_name == "idle");
    CHECK(reverse.supply == "A");
    CHECK(reverse.branches[0].current_a < 0);
    CHECK(reverse.branches[0].drop_mv < 0);
    CHECK(reverse.branches[2].rise_c == 0);
    CHECK(std::abs(reverse.loads[0].voltage_v - (5 - 55 * sheet)) < tolerance_v);
}

TEST_CASE("DC parallel edges split by conductance and preserve each direction", "[dc_drop]") {
    auto net = rail();
    net.branches.push_back({"second", 1, 0, Kind::Trace, 500});
    Editor editor(net, "source", both());
    const auto& out = editor.result();
    REQUIRE(out.status == Status::Solved);
    REQUIRE(out.branches.size() == 4);
    CHECK(std::abs(out.branches[0].current_a - 4.0 / 3) < 1e-10);
    CHECK(std::abs(out.branches[3].current_a + 2.0 / 3) < 1e-10);
    CHECK(std::abs(out.loads[0].voltage_v - (3.3 - (100 + 40.0 / 3) * sheet)) < tolerance_v);
    const auto* trial = editor.preview("second", 1000);
    REQUIRE(trial);
    CHECK(std::abs(trial->after.branches[0].current_a - 1) < 1e-10);
    CHECK(std::abs(trial->after.branches[3].current_a + 1) < 1e-10);
    REQUIRE(trial->changes.size() == 2);
    for (const auto& change : trial->changes)
        CHECK(std::abs(change.delta_mv - (10.0 / 3) * sheet * 1000) < 1e-7);

    const auto fork = solve(net, "source", {"fork only", 5, {{"fork", 3}}});
    REQUIRE(fork.status == Status::Solved);
    CHECK_FALSE(fork.loads.front().bottleneck);
}

TEST_CASE("DC mesh uses the filled sheet and its cross link", "[dc_drop]") {
    auto net = rail();
    net.nodes = {{"S", {0, 0}}, {"X", {1000, 0}}, {"Y", {0, 1000}}, {"L", {1000, 1000}}};
    net.branches = {{"SX", 0, 1, Kind::Trace, 100}, {"XL", 1, 3, Kind::Pour, 100},
                    {"SY", 0, 2, Kind::Pour, 100}, {"YL", 2, 3, Kind::Trace, 50},
                    {"XY", 1, 2, Kind::Pour, std::sqrt(2.0) * 100}};
    const Case load{"mesh", 1.8, {{"L", 11}}};
    CHECK(solve(net, "S", load).status == Status::StaleFill);
    net.fills.emplace();
    CHECK(solve(net, "S", load).status == Status::StaleFill);
    ThermalDcBoard board;
    board.stackup = net.stackup;
    board.pours.push_back({"VCC", 0, {{0, 0}, {1000, 0}, {1000, 1000}, {0, 1000}}, {}, "plane"});
    net.fills = check_zone_fills(board);
    REQUIRE(net.fills->fills_checked == 1);
    // In units of ten squares the four arms are 1,1,1,2. A unit
    // diagonal gives drops at X,Y,L of 6,5,13 for an 11 A sink.
    Editor editor(net, "S", load);
    const auto& out = editor.result();
    REQUIRE(out.status == Status::Solved);
    CHECK(std::abs(out.branches[0].current_a - 6) < 1e-10);
    CHECK(std::abs(out.branches[2].current_a - 5) < 1e-10);
    CHECK(std::abs(out.branches[4].current_a + 1) < 1e-10);
    CHECK(std::abs(out.loads[0].voltage_v - (1.8 - 130 * sheet)) < tolerance_v);
    CHECK_FALSE(out.loads[0].bottleneck);
    CHECK_FALSE(editor.preview("SX", 200));  // edit requires a fresh fill check
    net.approve_edit = [](const Branch& b) { return b.width_um == 200; };
    Editor checked(net, "S", load);
    CHECK_FALSE(checked.preview("XL", 200));
    REQUIRE(checked.preview("SX", 200));
    checked.invalidate_fills();
    CHECK_FALSE(checked.accept());
    CHECK(checked.result().status == Status::StaleFill);
    CHECK(checked.result().branches.empty());
    net.fills->missing_fills.emplace_back();
    CHECK(solve(net, "S", load).status == Status::StaleFill);
    board.tracks.push_back({"GND", 0, {-100, 500}, {1100, 500}, 100, "foreign"});
    net.fills = check_zone_fills(board);
    REQUIRE(net.fills->has_stale_fills());
    Editor stale(net, "S", load);
    CHECK(stale.result().status == Status::StaleFill);
    CHECK_FALSE(stale.preview("SX", 200));
}

TEST_CASE("DC shared barrel carries the sum of both load currents", "[dc_drop]") {
    auto net = rail();
    net.nodes[0].position_um = net.nodes[1].position_um;
    net.nodes[0].layer = 1;
    net.branches[0] = {"V1", 0, 1, Kind::Via, 200, 15};
    // Short, wide tracks make the via the largest loss for both loads.
    net.nodes[2].position_um = {10100, 0};
    net.nodes[3].position_um = {10000, 100};
    net.branches[1].width_um = net.branches[2].width_um = 500;
    Editor editor(net, "source", both());
    const auto& out = editor.result();
    REQUIRE(out.status == Status::Solved);
    const double barrel = 0.0016 / (58e6 * std::numbers::pi * 185e-6 * 15e-6);
    CHECK(std::abs(out.branches[0].current_a - 2) < 1e-10);
    CHECK(std::abs(out.branches[0].drop_mv - 2000 * barrel) < 1e-7);
    CHECK(out.branches[0].rise_c > 0);
    CHECK(out.loads[0].load.terminal == "A");
    for (const auto& row : out.loads) {
        CHECK(row.bottleneck == "V1");
        CHECK(std::abs(row.voltage_v - (3.3 - 2 * barrel - 0.2 * sheet)) < tolerance_v);
    }
    CHECK_FALSE(editor.preview("V1", 400));
    net.branches[0].plating_um = 0;
    CHECK(solve(net, "source", both()).status == Status::InvalidInput);
}

TEST_CASE("DC width preview matches terminals across a rank change and undo is exact", "[dc_drop]") {
    Editor editor(rail(), "source", both());
    const auto original = editor.result();
    REQUIRE(original.status == Status::Solved);
    const auto* trial = editor.preview("neck", 400);
    REQUIRE(trial);
    REQUIRE(trial->changes.size() == 2);
    CHECK(trial->changes[0].terminal == "B");
    CHECK(trial->changes[1].terminal == "A");
    for (const auto& row : trial->changes) {
        const bool a = row.terminal == "A";
        CHECK(std::abs(row.before_v - (3.3 - (a ? 120 : 70) * sheet)) < tolerance_v);
        CHECK(std::abs(row.after_v - (3.3 - (a ? 45 : 70) * sheet)) < tolerance_v);
        CHECK(std::abs(row.delta_mv - (a ? 75000 : 0) * sheet) < 1e-7);
    }
    CHECK(editor.network().branches[1].width_um == 100);
    CHECK(editor.result().loads[0].voltage_v == original.loads[0].voltage_v);
    const auto after = trial->after;
    REQUIRE(editor.accept());
    CHECK_FALSE(editor.accept());
    CHECK(editor.network().branches[1].width_um == 400);
    CHECK(editor.result().loads[1].voltage_v == after.loads[1].voltage_v);
    REQUIRE(editor.undo());
    CHECK_FALSE(editor.undo());
    for (std::size_t i = 0; i < original.branches.size(); ++i) {
        CHECK(editor.network().branches[i].width_um == original.branches[i].copper.width_um);
        CHECK(editor.result().branches[i].current_a == original.branches[i].current_a);
    }
    for (std::size_t i = 0; i < original.loads.size(); ++i)
        CHECK(editor.result().loads[i].voltage_v == original.loads[i].voltage_v);
}

TEST_CASE("DC width edits reject clearance violations and obsolete previews", "[dc_drop]") {
    auto net = rail();
    net.obstacles = {{1, Shape::circle({15000, 0}, 500), 100},
                     {0, Shape::circle({15000, 400}, 100), 50}};
    net.branches[1].clearance_um = 100;
    bool allowed = true;
    net.approve_edit = [&](const Branch&) { return allowed; };
    Editor editor(net, "source", both());
    CHECK_FALSE(editor.preview("neck", 100));
    CHECK_FALSE(editor.preview("missing", 200));
    CHECK_FALSE(editor.preview("neck", std::numeric_limits<double>::infinity()));
    REQUIRE(editor.preview("neck", 380));  // 110 um including the safety margin
    CHECK_FALSE(editor.preview("neck", 381));
    CHECK_FALSE(editor.accept());
    REQUIRE(editor.preview("neck", 200));
    allowed = false;
    CHECK_FALSE(editor.accept());
    CHECK_FALSE(editor.undo());
    CHECK(editor.network().branches[1].width_um == 100);
}

TEST_CASE("DC unknown demand and malformed or floating rails have no voltages", "[dc_drop]") {
    auto load = both();
    load.loads[0].current_a.reset();
    Editor unknown(rail(), "source", load);
    CHECK(unknown.result().status == Status::UnknownCurrent);
    REQUIRE(unknown.result().unknown_loads.size() == 1);
    CHECK(unknown.result().unknown_loads[0] == "B");
    CHECK(unknown.result().loads.empty());
    CHECK_FALSE(unknown.preview("neck", 200));

    auto net = rail();
    CHECK(solve(net, "missing", both()).status == Status::InvalidInput);
    CHECK(solve(net, "A", both()).status == Status::InvalidInput);
    load.loads[0].current_a = -1;
    CHECK(solve(net, "source", load).status == Status::InvalidInput);
    net.branches.pop_back();
    CHECK(solve(net, "source", both()).status == Status::Disconnected);
    net = rail();
    net.nodes[2].layer = 1;
    CHECK(solve(net, "source", both()).status == Status::InvalidInput);
    net.branches[1].kind = Kind::Via;
    CHECK(solve(net, "source", both()).status == Status::InvalidInput);
    net = rail();
    net.nodes[2].id = "B";
    CHECK(solve(net, "source", both()).status == Status::InvalidInput);
    net = rail();
    net.branches[1].to = net.nodes.size();
    CHECK(solve(net, "source", both()).status == Status::InvalidInput);
    net.stackup.dielectric_um.clear();
    CHECK(solve(net, "source", both()).status == Status::InvalidInput);
}

TEST_CASE("DC width changes cannot join a separate section of the same rail", "[dc_drop]") {
    auto net = rail();
    net.nodes[3].position_um = {10000, 300};
    net.nodes.push_back({"end", {20000, 300}});
    net.branches.push_back({"return", 3, 4, Kind::Trace, 100});
    Editor editor(net, "source", both());
    REQUIRE(editor.preview("neck", 400));
    CHECK_FALSE(editor.preview("neck", 520));
    CHECK_FALSE(editor.accept());
    CHECK(editor.network().branches[1].width_um == 100);
}

TEST_CASE("DC numerical failure cannot publish partial currents", "[dc_drop]") {
    auto load = both();
    load.loads[0].current_a = std::numeric_limits<double>::max();
    const auto out = solve(rail(), "source", load);
    CHECK(out.status == Status::NumericalFailure);
    CHECK(out.loads.empty());
    CHECK(out.branches.empty());
}

}  // namespace
