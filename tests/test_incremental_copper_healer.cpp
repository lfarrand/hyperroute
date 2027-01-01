// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/incremental_copper_healer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <chrono>
#include <iostream>

namespace {
using namespace kr::zone;
using Kind = InstanceRule::Kind;
constexpr Nm mm = 1000000;
Ring rectangle(Nm left, Nm right) {
    return {{left, 0}, {right, 0}, {right, 24 * mm}, {left, 24 * mm}};
}

Board planes() {
    Board b;
    b.edge = rectangle(-4 * mm, 44 * mm);
    for (const auto* name : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}) {
        for (int side : {0, 1}) {
            Zone z;
            z.layer = name;
            z.net = side ? "VCC" : "GND";
            z.id = z.layer + z.net;
            z.outline = side ? rectangle(21 * mm, 44 * mm) : rectangle(-4 * mm, 20 * mm);
            b.zones.push_back(z);
            Pad p;
            p.net = z.net;
            p.id = z.id;
            p.layer = name;
            p.width_nm = p.height_nm = mm;
            p.at = {(side ? 40 : 0) * mm, 4 * mm};
            b.pads.push_back(p);
        }
        for (Nm x = 2 * mm; x < 43 * mm; x += 2 * mm) {
            for (Nm y : {2 * mm, 7 * mm, 17 * mm, 22 * mm})
                b.strokes.push_back({"D", name, {x, y}, {x, y}, 500000, 220000});
        }
    }
    return b;
}

Board sample(const Board& base, int step) {
    Board b = base;
    const Nm x = (step * 791951) % (43 * mm) - mm;
    b.strokes.push_back({"SIG", "F.Cu", {x, 9 * mm}, {x + 3 * mm, 13500001}, 310001, 240000});
    b.strokes.push_back({"V", "*", {x, 11 * mm}, {x, 11 * mm}, 700000, 260000});
    b.strokes.push_back({"V", "*", {x, 11 * mm}, {x, 11 * mm}, 300000, 300000, true});
    for (int pin : {0, 1}) {
        Pad p;
        p.id = "U1." + std::to_string(pin);
        p.net = "IO";
        p.layer = "B.Cu";
        p.width_nm = mm;
        p.height_nm = 1500000;
        p.at = {x + pin * 2 * mm, 14 * mm};
        b.pads.push_back(p);
    }
    return b;
}

TEST_CASE("Track, via and part edits give the exact full fill on four split layers", "[heal878]") {
    const auto base = planes();
    IncrementalCopperHealer one(1), four(4);
    for (int repeat = 0; repeat < 3; ++repeat) {
        for (int step = 0; step < 54; ++step) {
            CAPTURE(repeat, step);
            const auto b = sample(base, step);
            const auto expected = refill_zones(b);
            REQUIRE(one.update(b) == expected);
            REQUIRE(four.update(b) == expected);
            CHECK(four.counts().rebuilt > 0);
            if (step) CHECK(four.counts().reused > 0);
        }
        REQUIRE(four.update(base) == refill_zones(base));
        REQUIRE(one.update(base) == four.fills());
        REQUIRE(four.update(base) == one.fills());
        CHECK(four.counts().rebuilt == 0);
    }
}

TEST_CASE("A slot removes a remote island and the next edit reconnects it", "[heal878]") {
    auto b = planes();
    b.zones.resize(1);
    b.pads.resize(1);
    b.strokes.clear();
    IncrementalCopperHealer h(4);
    const auto before = h.update(b);
    REQUIRE(before.at(0).islands.size() == 1);
    b.strokes.push_back({"cut", "F.Cu", {8 * mm, 0}, {8 * mm, 24 * mm}, 500000});
    REQUIRE(h.update(b) == refill_zones(b));
    CHECK(h.counts().reused > 0);
    REQUIRE(h.fills()[0].islands.size() == 1);
    for (const auto& t : h.fills()[0].islands[0].tiles) CHECK(t[1].x < 8 * mm);
    b.strokes.clear();
    CHECK(h.update(b) == before);
    b.zones[0].min_thickness_nm = 1;
    CHECK(h.update(b) == refill_zones(b));
    b.pads.clear();
    CHECK(h.update(b)[0].islands.empty());
}

TEST_CASE("Instance rules keep floors and change only the selected lands", "[heal878]") {
    auto b = planes();
    b.zones.resize(1);
    b.pads.resize(1);
    b.pads[0].clearance_nm = 180000;
    b.strokes = {{"GND", "F.Cu", {8 * mm, 12 * mm}, {8 * mm, 12 * mm}, mm, 210000},
                 {"GND", "F.Cu", {8 * mm, 12 * mm}, {8 * mm, 12 * mm}, 300000, 300000, true},
                 {"GND", "F.Cu", {5 * mm, 5 * mm}, {7 * mm, 5 * mm}, 200000}};
    IncrementalCopperHealer h(4);
    std::vector<InstanceRule> rules{{Kind::Zone, 0, 250000}, {Kind::Pad, 0, 300000, Connection::Solid},
        {Kind::Stroke, 0, 350000, Connection::Thermal, 2, 400000, 90, 350000},
        {Kind::Stroke, 2, 330000, Connection::Isolated}};
    const auto result = h.update(b, rules);
    CHECK(result == refill_zones(resolve_instances(b, rules)));
    CHECK(h.board().strokes.size() == 2);
    CHECK(h.board().strokes.front().drill);
    CHECK(h.board().strokes.back().net.empty());
    CHECK(h.board().zones[0].clearance_nm == 250000);
    CHECK(h.board().pads[0].clearance_nm == 300000);
    const auto& contacts = result.at(0).contacts;
    REQUIRE(contacts.size() == 2);
    CHECK(contacts[0].connected);
    CHECK(contacts[0].lanes.empty());
    REQUIRE(contacts[1].resolved_spokes == 2);
    const auto& lane = contacts[1].lanes.at(0);
    CHECK(lane[0].x == lane[1].x);
    CHECK(std::abs(lane[2].x - lane[1].x) == 400000);
    for (const auto& r : std::vector<InstanceRule>{{Kind::Zone, 0, 199999}, {Kind::Pad, 0, 0},
             {Kind::Stroke, 0, 200000}, {Kind::Stroke, 1, {}, Connection::Solid},
             {Kind::Pad, 0, {}, Connection::Thermal, 3}, {Kind::Pad, 0, {}, Connection::Thermal, 2, 400000, 12}}) {
        CHECK_THROWS_AS(h.update(b, {r}), std::invalid_argument);
        CHECK(h.fills() == result);
    }
    CHECK_THROWS(h.update(b, {rules[0], rules[0]}));
    CHECK_THROWS(h.update(b, {{Kind::Pad, 8}}));
    rules[1].connection = Connection::Isolated;
    rules[2].angle_deg = 45;
    REQUIRE(h.update(b, rules) == refill_zones(resolve_instances(b, rules)));
    CHECK_FALSE(h.fills()[0].contacts[0].connected);
    CHECK(h.board().pads[1].diagonal);
    b.strokes[0].diameter_nm = 1000001;
    rules[2].connection = Connection::Solid;
    REQUIRE(h.update(b, rules) == refill_zones(resolve_instances(b, rules)));
    CHECK(h.board().pads.back().width_nm == 1000002);
    CHECK(h.fills()[0].contacts[1].connected);
    CHECK(h.fills()[0].contacts[1].lanes.empty());
    rules[2].connection = Connection::Isolated;
    CHECK(h.update(b, rules)[0].islands.empty());
}

TEST_CASE("Zone and pad patterns have separate limits", "[heal878]") {
    auto b = planes();
    b.zones.resize(1);
    b.pads.resize(1);
    b.pads[0].connection = Connection::Inherit;
    b.strokes.clear();
    IncrementalCopperHealer h(4);
    std::vector<InstanceRule> rules{{Kind::Zone, 0, {}, Connection::Thermal, 2, 500000, -90, 320000}};
    REQUIRE(h.update(b, rules) == refill_zones(resolve_instances(b, rules)));
    const auto& c = h.fills()[0].contacts[0];
    REQUIRE(c.resolved_spokes == 2);
    CHECK(c.lanes[0][0].x == c.lanes[0][1].x);
    CHECK(std::abs(c.lanes[0][2].x - c.lanes[0][1].x) == 500000);
    rules.push_back({Kind::Pad, 0, {}, Connection::Thermal, 4, 300000, 0});
    REQUIRE(h.update(b, rules) == refill_zones(resolve_instances(b, rules)));
    REQUIRE(h.fills()[0].contacts[0].resolved_spokes == 4);
    CHECK(h.fills()[0].contacts[0].lanes[0][0].y == h.fills()[0].contacts[0].lanes[0][1].y);
    rules[1].spoke_width_nm = 0;
    CHECK_THROWS_AS(h.update(b, rules), std::invalid_argument);
    b.strokes.push_back({"GND", "F.Cu", {0, 0}, {mm, mm}, 200000});
    CHECK_THROWS_AS(h.update(b, {{Kind::Stroke, 0, {}, Connection::Thermal}}), std::invalid_argument);
}

TEST_CASE("Cuts on either side of a tile edge preserve angled copper and priority", "[heal878]") {
    auto b = planes();
    b.zones.resize(2);
    b.pads.resize(2);
    b.zones[0].outline = {{-3 * mm, 0}, {25 * mm, mm}, {30 * mm, 20 * mm}, {-4 * mm, 22 * mm}};
    b.zones[0].cutouts = {{{4 * mm, mm}, {6 * mm, 3 * mm}, {4 * mm, 3 * mm}}};
    b.zones[1].priority = 2;
    b.strokes.clear();
    IncrementalCopperHealer h(4);
    for (Nm dx : {-1, 0, 1}) {
        for (Nm k = 0; k < 7; ++k) {
            const Nm x = 4 * mm * k + dx;
            b.strokes = {{"D", "F.Cu", {x, 3000001}, {x + 7 * mm, 18000001}, 293001},
                         {"D", "F.Cu", {x - 2 * mm, 6000000}, {x + 9 * mm, 2000001}, 910013}};
            REQUIRE(h.update(b) == refill_zones(b));
        }
    }
    std::swap(b.zones.front(), b.zones.back());
    CHECK(h.update(b) == refill_zones(b));
    b.zones.clear();
    CHECK(h.update(b).empty());
}

TEST_CASE("Measure each copper edit on the four split layers", "[.][heal878_latency]") {
    const auto base = planes();
    IncrementalCopperHealer h(4);
    std::vector<double> times;
    for (int pass = 0; pass < 4; ++pass) {
        h.update(base);
        for (int step = 0; step < 54; ++step) {
            auto b = sample(base, step);
            const auto start = std::chrono::steady_clock::now();
            h.update(std::move(b));
            const auto stop = std::chrono::steady_clock::now();
            if (pass) times.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
        }
    }
    std::cout << "round,step,ms\n";
    for (std::size_t i = 0; i < times.size(); ++i)
        std::cout << 1 + i / 54 << ',' << i % 54 << ',' << times[i] << '\n';
    std::sort(times.begin(), times.end());
    const double median = (times[(times.size() - 1) / 2] + times[times.size() / 2]) / 2;
    std::cout << "Copper edits (ms) min " << times.front() << " median " << median
              << " max " << times.back() << " over 16 ms " << std::count_if(times.begin(), times.end(),
                     [](double t) { return t >= 16; }) << '\n';
    CHECK(times.back() < 16);
}
}  // namespace
