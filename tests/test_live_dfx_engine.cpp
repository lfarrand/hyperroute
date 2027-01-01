// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/input_sha256.hpp"
#include "kr/live_dfx_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::dfx;
using Report = std::vector<Finding>;

std::string digest(const Report& hits) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::hexfloat;
    for (const auto& f : hits) {
        const auto b = f.jump_mm();
        out << f.citation() << ' ' << std::quoted(f.first) << ' ' << std::quoted(f.second) << ' '
            << std::quoted(f.layer) << ' ' << f.x_um << ' ' << f.y_um << ' ' << f.measured << ' '
            << f.required << ' ' << b.x0 << ' ' << b.x1 << ' ' << b.y0 << ' ' << b.y1 << '\n';
    }
    return input_sha256(out.str());
}

struct Replay {
    Rules rules;
    LiveEngine one, four;
    std::map<std::string, Feature> scene;
    std::string serial, parallel;

    explicit Replay(Rules r = {}) : rules(r), one(r), four(r) {}

    Report apply(const Transaction& tx) {
        for (const auto& id : tx.erase) scene.erase(id);
        for (const auto& f : tx.put) scene.insert_or_assign(f.id, f);
        std::vector<Feature> all;
        for (auto i = scene.rbegin(); i != scene.rend(); ++i) all.push_back(i->second);
        const auto& a = one.refresh(tx);
        const auto& b = four.refresh(tx, 4);
        REQUIRE(a == full_dfx(all, rules, 4));
        REQUIRE(b == full_dfx(all, rules));
        REQUIRE(a == b);
        serial += digest(a);
        parallel += digest(b);
        return a;
    }
};

Feature pour() {
    Feature z{"plane", "F.Cu", "G", Kind::Zone, Shape::rect(1000, 1000, 12000, 11000)};
    z.relief.gap_um = 300;
    z.relief.clearance_um = 250;
    z.solid.holes = {Shape::rect(4200, 4000, 5800, 4400), Shape::rect(4200, 5600, 5800, 6000),
                     Shape::rect(4000, 4500, 4400, 5500)};
    return z;
}

TEST_CASE("Canvas transactions agree with all pairs through moves, deletion and undo", "[live_dfx]") {
    Rules r;
    r.probe_margin_um = 1100;
    Replay replay(r);
    const Feature pad{"land", "F.Cu", "G", Kind::Pad, Shape::rect(4500, 4500, 5500, 5500)};
    const Feature probe{"ICT", "F.Cu", "", Kind::Probe, Shape::circle({20000, 0}, 300)};
    const Feature silk{"ink", "F.Cu", "", Kind::Silk, Shape::capsule({15000, 0}, {16000, 0}, 50)};
    const Feature track{"stem", "B.Cu", "n", Kind::Trace, Shape::capsule({0, 0}, {1000, 0}, 100)};
    const Feature opening{"m1", "F.Cu", "", Kind::MaskOpening, Shape::circle({-1250, 0}, 200)};
    REQUIRE(replay.apply({{pad, probe, silk, track, opening}}).empty());

    Transaction add{{pour(),
                     {"branch", "B.Cu", "n", Kind::Trace, Shape::capsule({500, 0}, {1000, 200}, 100)},
                     {"via", "B.Cu", "n", Kind::Via, Shape::circle({0, -250}, 100)},
                     {"m2", "F.Cu", "", Kind::MaskOpening, Shape::circle({-800, 0}, 200)},
                     {"drill", "F.Cu", "", Kind::Hole, Shape::circle({15500, 0}, 100)},
                     {"part", "F.Cu", "", Kind::Body, Shape::rect(21300, -100, 21800, 100), 5000}}};
    const auto baseline = replay.apply(add);
    REQUIRE(baseline.size() == 6);
    const std::map<Defect, Vec2> expected{{Defect::AcidTrap, {0.5, 0}}, {Defect::CopperSliver, {0, -0.125}},
                                         {Defect::MaskDam, {-1.025, 0}}, {Defect::SilkOverlap, {15.5, 0}},
                                         {Defect::StarvedThermal, {5, 5}}, {Defect::ProbeClearance, {20.8, 0}}};
    std::set<Defect> found;
    for (const auto& f : baseline) {
        CAPTURE(f.first, f.second);
        CHECK(f.citation().starts_with("DFx."));
        REQUIRE(found.insert(f.defect).second);
        auto p = expected.at(f.defect);
        CHECK(f.x_mm() == p.x);
        CHECK(f.y_mm() == p.y);
        CHECK(f.layer == (p.x >= 0 && p.x < 1 ? "B.Cu" : "F.Cu"));
        const auto b = f.jump_mm();
        CHECK(b.x0 == p.x - 0.5);
        CHECK(b.y0 == p.y - 0.5);
        CHECK(b.x1 == p.x + 0.5);
        CHECK(b.y1 == p.y + 0.5);
        if (f.defect == Defect::StarvedThermal) CHECK(f.measured == 1);
    }

    auto move = add;
    for (auto& f : move.put) f.layer = "In1.Cu";
    REQUIRE(replay.apply(move).empty());
    REQUIRE(replay.apply(add) == baseline);
    auto edit = add;
    edit.put[0].solid.holes.clear();
    edit.put[1].solid.b = {500, 400};
    edit.put[2].solid = Shape::circle({0, -400}, 100);
    edit.put[3].solid = Shape::circle({-600, 0}, 200);
    edit.put[4].solid = Shape::circle({15500, 500}, 100);
    edit.put[5].height_um = 4000;
    REQUIRE(replay.apply(edit).empty());
    REQUIRE(replay.apply(add) == baseline);
    Transaction remove;
    for (const auto& f : add.put) remove.erase.push_back(f.id);
    REQUIRE(replay.apply(remove).empty());
    REQUIRE(replay.apply(add) == baseline);
    REQUIRE(replay.apply({}) == baseline);
    REQUIRE(replay.apply({{}, {"land", "ink", "stem", "m1", "ICT"}}).empty());
    REQUIRE(replay.apply({{pad, probe, silk, track, opening}}) == baseline);
    CHECK(input_sha256(replay.serial) == input_sha256(replay.parallel));
    std::cout << "DFx replay SHA-256 1t=" << input_sha256(replay.serial)
              << " 4t=" << input_sha256(replay.parallel) << '\n';
}

TEST_CASE("Suppressions follow unchanged geometry, including thermal dependencies", "[live_dfx]") {
    Rules r;
    r.thermal_clearance_um = 1000;
    Replay replay(r);
    auto& live = replay.four;
    Feature relief{"relief", "F", "p", Kind::Thermal, Shape::circle({0, 0}, 150), 0,
                   {Shape::capsule({0, 0}, {700, 0}, 100), Shape::capsule({0, 0}, {-700, 0}, 100)}};
    Feature blocker{"blocker", "F", "n", Kind::Via, Shape::circle({700, 1150}, 100)};
    Feature ink{"ink", "B", "", Kind::Silk, Shape::capsule({0, 0}, {500, 0}, 40)};
    Feature pad{"pad", "B", "n", Kind::Pad, Shape::circle({250, 0}, 100)};
    const auto hits = replay.apply({{relief, blocker, ink, pad}});
    REQUIRE(hits.size() == 3);
    const auto silk = hits.front();
    CHECK(silk.defect == Defect::SilkOverlap);
    for (const auto& hit : hits) REQUIRE(live.suppress(hit));
    REQUIRE_FALSE(live.suppress(silk));
    CHECK(replay.apply({{pad, blocker}}) == hits);
    // The rectangular halo includes this via. Neither bridge reaches it.
    Feature corner{"corner", "F", "x", Kind::Via, Shape::circle({1700, 1150}, 100)};
    CHECK(replay.apply({{corner}}) == hits);
    CHECK(live.inspected() == 2);
    for (const auto& hit : hits) CHECK(live.suppressed(hit));
    CHECK(replay.apply({{}, {"corner"}}) == hits);
    for (const auto& hit : hits) CHECK(live.suppressed(hit));
    auto bad = pad;
    bad.solid.r = -1;
    REQUIRE_THROWS(live.refresh({{ink, bad}, {"relief"}}));
    CHECK(live.findings() == hits);
    CHECK(live.suppressed(silk));
    pad.solid.r += 1;
    CHECK(replay.apply({{pad}}) == hits);
    CHECK_FALSE(live.suppressed(silk));
    REQUIRE(live.suppress(silk));
    REQUIRE(live.restore(silk));
    REQUIRE(live.suppress(silk));
    CHECK(live.suppressed(hits.back()));
    blocker.solid = Shape::circle({700, 1140}, 100);
    replay.apply({{blocker}});
    for (const auto& f : live.findings())
        if (f.defect == Defect::StarvedThermal) CHECK_FALSE(live.suppressed(f));
    CHECK(live.suppressed(silk));
    CHECK(replay.apply({{}, {"blocker"}}) == Report{silk});
    REQUIRE(replay.apply({{}, {"ink"}}).empty());
    CHECK_FALSE(live.suppress(silk));
    replay.apply({{ink}});
    CHECK_FALSE(live.suppressed(silk));
}

TEST_CASE("Native zone contacts refresh on pad, blocker and higher priority edits", "[live_dfx]") {
    auto zone = pour();
    Feature pad{"pad", "F.Cu", "G", Kind::Pad, Shape::rect(4500, 4500, 5500, 5500)};
    Feature obstruction{"signal", "F.Cu", "S", Kind::Trace, Shape::capsule({5900, 3000}, {5900, 7000}, 100)};
    Replay replay;
    auto baseline = replay.apply({{zone, pad}});
    REQUIRE(baseline.size() == 1);
    CHECK(baseline[0].measured == 1);
    auto blocked = replay.apply({{obstruction}});
    REQUIRE(blocked.size() == 1);
    CHECK(blocked[0].measured == 0);
    REQUIRE(replay.four.suppress(blocked.front()));
    Feature anchor{"anchor", "F.Cu", "G", Kind::Trace, Shape::capsule({5000, 5000}, {6000, 5000}, 100)};
    REQUIRE(replay.apply({{anchor}}) == blocked);
    CHECK(replay.four.suppressed(blocked.front()));
    REQUIRE(replay.apply({{}, {"anchor"}}) == blocked);
    CHECK(replay.four.suppressed(blocked.front()));
    obstruction.solid.a.y += 10;
    CHECK(replay.apply({{obstruction}}) == blocked);
    CHECK_FALSE(replay.four.suppressed(blocked.front()));
    obstruction.layer = "B.Cu";
    CHECK(replay.apply({{obstruction}}) == baseline);
    Feature adjacent{"adjacent", "F.Cu", "S", Kind::Zone, Shape::rect(5700, 4400, 7000, 5600)};
    adjacent.relief.priority = 3;
    CHECK(replay.apply({{adjacent}}) == blocked);
    CHECK(replay.apply({{}, {"adjacent"}}) == baseline);
    pad.relief.solid_pad = true;
    CHECK(replay.apply({{pad}}).empty());
    pad.relief.solid_pad = false;
    pad.solid = Shape::circle({5000, 5000}, 500);
    REQUIRE_FALSE(replay.apply({{pad}}).empty());
    pad.solid = Shape::capsule({4850, 5000}, {5150, 5000}, 350);
    zone.solid.holes.clear();
    CHECK(replay.apply({{zone, pad}}).empty());
    zone.relief.width_um = 100;
    REQUIRE_FALSE(replay.apply({{zone}}).empty());
    pad.solid = Shape::rect(16000, 1000, 17000, 2000);
    CHECK(replay.apply({{pad}}).empty());
    zone.relief.width_um = 0;
    REQUIRE_THROWS(replay.one.refresh({{zone}}, 4));
    CHECK(replay.apply({}).empty());
}

TEST_CASE("A cut narrows a resolved bridge below the process width", "[live_dfx]") {
    auto z = pour();
    z.relief.min_thickness_um = 100;
    z.solid.holes.clear();
    Feature pad{"pad", "F.Cu", "G", Kind::Pad, Shape::rect(4500, 4500, 5500, 5500)};
    Rules rules;
    rules.min_thermal_spokes = 4;
    Replay replay(rules);
    REQUIRE(replay.apply({{z, pad}}).empty());
    z.solid.holes = {Shape::rect(5520, 5050, 5780, 5500)};
    auto hits = replay.apply({{z}});
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].measured == 3);
    CHECK(hits[0].required == 4);
    rules.min_thermal_width_um = 100;
    CHECK(full_dfx({z, pad}, rules).empty());
}

TEST_CASE("Zone cutouts expose acute notches and thin copper at the outer edge", "[live_dfx]") {
    Replay replay;
    auto z = pour();
    z.solid.holes = {Shape::polygon({{1050, 5000}, {4000, 4500}, {4000, 5500}})};
    const auto before = replay.apply({{z}});
    REQUIRE(std::ranges::any_of(before, [](const Finding& f) {
        return f.defect == Defect::AcidTrap && f.x_um == 1050 && f.y_um == 5000;
    }));
    REQUIRE(std::ranges::any_of(before, [](const Finding& f) {
        return f.defect == Defect::CopperSliver && f.measured == 50 && f.x_um == 1025 && f.y_um == 5000;
    }));
    z.solid.holes.clear();
    REQUIRE(replay.apply({{z}}).empty());
    Feature trace{"thin", "F.Cu", "N", Kind::Trace, Shape::capsule({100, 100}, {1000, 500}, 30)};
    Feature foil{"foil", "F.Cu", "N", Kind::Copper, Shape::rect(3000, 2000, 3050, 3000)};
    const auto hits = replay.apply({{trace, foil}});
    REQUIRE(hits.size() >= 2);
    CHECK(std::ranges::all_of(hits, [](const Finding& f) { return f.defect == Defect::CopperSliver; }));
}

TEST_CASE("Overlapping mask openings, probe target and large tile spans", "[live_dfx]") {
    Replay replay;
    Feature a{"a", "F", "", Kind::MaskOpening, Shape::rect(-500, 0, 0, 500)};
    Feature b{"b", "F", "", Kind::MaskOpening, Shape::rect(-50, 10, 100, 100)};
    Feature flying{"flying", "F", "", Kind::Probe, Shape::circle({0, 0}, 500)};
    flying.probe_target = "target";
    Feature target{"target", "F", "", Kind::Pad, Shape::circle({0, 0}, 200)};
    Feature silk{"long", "F", "", Kind::Silk, Shape::capsule({-80000, -80000}, {80000, 80000}, 50)};
    REQUIRE(replay.apply({{a, b, target, flying, silk}}).size() == 2);
    target.solid = Shape::circle({99000, 99000}, 200);
    REQUIRE(replay.apply({{target}}).size() == 1);
    silk.solid.b = {100000, 100000};
    REQUIRE(replay.apply({{silk}}).size() == 2);
    REQUIRE(replay.apply({{}, {"long", "a"}}).empty());
    REQUIRE_THROWS(full_dfx({a, a}));
    REQUIRE_THROWS(replay.one.refresh({{a}, {"a"}}));
    REQUIRE_THROWS(replay.one.refresh({{}, {"b", "b"}}));
    Rules invalid;
    invalid.probe_margin_um = -1;
    REQUIRE_THROWS(LiveEngine{invalid});
    invalid.probe_margin_um = 0;
    invalid.min_angle_deg = 181;
    REQUIRE_THROWS(full_dfx({}, invalid));
    auto z = pour();
    z.relief.gap_um = -1;
    REQUIRE_THROWS(full_dfx({z}));
    z = pour();
    z.solid.holes.front() = a.solid = Shape::circle({0, 0}, 20);
    REQUIRE_THROWS(full_dfx({z}));
    a.kind = Kind::Zone;
    REQUIRE_THROWS(full_dfx({a}));
    z.kind = Kind::Pad;
    REQUIRE_THROWS(full_dfx({z}));
    z = pour();
    z.spokes = {a.solid};
    REQUIRE_THROWS(full_dfx({z}));
}

TEST_CASE("Local route edits agree with a complete 144-land thermal refill", "[live_dfx]") {
    Rules r;
    r.min_thermal_spokes = 4;
    LiveEngine live(r);
    std::vector<Feature> fixed{{"plane", "F", "G", Kind::Zone, Shape::rect(0, 0, 37000, 37000)}};
    for (int i = 0; i < 144; ++i) {
        double x = 2000 + 3000 * (i % 12), y = 2000 + 3000 * (i / 12);
        fixed.push_back({"p" + std::to_string(i), "F", "G", Kind::Pad, Shape::rect(x - 500, y - 500, x + 500, y + 500)});
    }
    REQUIRE(live.refresh({fixed}, 4).empty());
    std::vector<double> latency;
    for (int i = 0; i < 24; ++i) {
        const double x = 2700 + 3000 * (i % 12);
        const double y = i < 12 ? 2000 : 35000;
        Feature edit{"route", "F", "signal", Kind::Trace, Shape::capsule({x, y - 1000}, {x, y + 1000}, 100)};
        if (i % 3 == 1) {
            edit.kind = Kind::Via;
            edit.solid = Shape::circle({x, y}, 150);
        }
        Transaction tx{{edit}};
        const auto start = std::chrono::steady_clock::now();
        const auto& fresh = live.refresh(tx);
        const auto end = std::chrono::steady_clock::now();
        latency.push_back(std::chrono::duration<double, std::milli>(end - start).count());
        REQUIRE(live.inspected() < 12);
        REQUIRE_FALSE(fresh.empty());
        auto all = fixed;
        all.push_back(edit);
        REQUIRE(fresh == full_dfx(all, r, 4));
    }
    REQUIRE(live.refresh({{}, {"route"}}).empty());
    std::ranges::sort(latency);
    std::cout << "DFx 144 thermal contacts, 24 edits, ms median=" << latency[12] << " p95=" << latency[22]
              << " max=" << latency.back() << '\n';
}

TEST_CASE("Dense canvas refresh stays local during a drag", "[live_dfx]") {
    Transaction dense;
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 200; ++x)
            dense.put.push_back({"p" + std::to_string(y * 200 + x), "F", "G", Kind::Pad,
                                 Shape::circle({x * 400., y * 400.}, 120)});
    LiveEngine live;
    REQUIRE(live.refresh(dense, 4).empty());
    std::vector<double> latency;
    for (int i = 0; i < 200; ++i) {
        Transaction drag{{{"ink", "F", "", Kind::Silk, Shape::capsule({20000., 20000. + i},
                                                                       {21200., 20000. + i}, 50)}}};
        const auto start = std::chrono::steady_clock::now();
        live.refresh(drag);
        const auto end = std::chrono::steady_clock::now();
        latency.push_back(std::chrono::duration<double, std::milli>(end - start).count());
        REQUIRE(live.inspected() == 1);
        CHECK(live.findings().size() == (i <= 170 ? 4 : 0));
    }
    std::ranges::sort(latency);
    std::cout << "DFx 20000 pads, 200 edits, ms median=" << latency[100] << " p95=" << latency[189]
              << " max=" << latency.back() << '\n';
}
} // namespace
