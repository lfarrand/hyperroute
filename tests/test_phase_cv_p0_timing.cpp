// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/aidt_bus_tuner.hpp"
#include "kr/cset_xnet_templates.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <numbers>
#include <sstream>
#include <thread>

namespace {
using namespace kr;
using Catch::Approx;
using F = CSetField;
using K = CSetKind;

TEST_CASE("Template edits track source, equal overrides and inherited fabrication floors") {
    REQUIRE_THROWS(CSetLibrary(0, 50));
    REQUIRE_THROWS(CSetLibrary(100, 50, {{F::ViaList, 1}}));
    CSetLibrary library(100, 75, {{F::PadUm, 120}});
    REQUIRE_FALSE(library.undo());
    REQUIRE_FALSE(library.redo());
    CSetTemplate physical{K::PCSet,
                          "",
                          {{F::MinWidthUm, 100.},
                           {F::PreferredWidthUm, 150.},
                           {F::MaxWidthUm, 300.},
                           {F::ViaList, std::vector<std::string>{"blind", "through"}},
                           {F::DiffWidthUm, 200.},
                           {F::DiffGapUm, 200.},
                           {F::NeckWidthUm, 110.},
                           {F::NeckGapUm, 80.},
                           {F::MaxNeckUm, 900.}}};
    library.define("fab", physical);
    library.define("lane", {K::PCSet, "fab", {{F::PreferredWidthUm, 175.}}});
    library.define("fast", {K::PCSet, "lane", {}});
    library.define("clock", {K::ECSet,
                             "",
                             {{F::MinDelayPs, 20.},
                              {F::MaxDelayPs, 22.},
                              {F::RelativeDelayPs, 1.},
                              {F::StaticPhasePs, 0.5},
                              {F::DynamicPhasePs, 0.7},
                              {F::WindowUm, 200.},
                              {F::Topology, "point-to-point"}}});
    library.define("space",
                   {K::SCSet, "", {{F::LineUm, 80.}, {F::PadUm, 120.}, {F::ViaUm, 90.}, {F::ShapeUm, 80.}}});
    library.attach({CSetScope::NetClass, "data", K::SCSet}, "space");
    library.attach({CSetScope::Bus, "DQ", K::ECSet}, "clock");
    library.attach({CSetScope::XNet, "RX", K::PCSet}, "fast");
    CSetTarget pair{CSetScope::DiffPair, "D", K::PCSet};
    library.attach(pair, "fast");
    CHECK(library.resolve(pair).at(F::MinWidthUm).source == "fab");
    CHECK(library.resolve(pair).at(F::PreferredWidthUm).source == "lane");
    library.override_fields(pair, {{F::PreferredWidthUm, 190.}, {F::DiffGapUm, 200.}});
    CHECK(library.diff(pair).size() == 1);
    CHECK(library.resolve(pair).at(F::DiffGapUm).overridden);
    CHECK(std::get<double>(*library.diff(pair).at(F::PreferredWidthUm).baseline) == 175.);
    library.reset(pair, F::DiffGapUm);
    CHECK_FALSE(library.resolve(pair).at(F::DiffGapUm).overridden);
    library.reset(pair);
    CHECK(library.diff(pair).empty());
    REQUIRE(library.undo());
    CHECK(library.diff(pair).size() == 1);
    REQUIRE(library.redo());
    CHECK(library.diff(pair).empty());
    REQUIRE(library.undo());
    physical.fields[F::MaxWidthUm] = 180.;
    REQUIRE_THROWS(library.define("fab", physical));
    CHECK(std::get<double>(library.resolve(pair).at(F::MaxWidthUm).effective) == 300.);
    physical.fields[F::MaxWidthUm] = 220.;
    library.define("fab", physical);
    CHECK_FALSE(library.redo());
    CHECK(std::get<double>(library.resolve(pair).at(F::MaxWidthUm).effective) == 220.);
    REQUIRE_THROWS(library.define("fab", {K::PCSet, "fast", {}}));
    REQUIRE_THROWS(library.define("", physical));
    REQUIRE_THROWS(library.attach(pair, ""));
    REQUIRE_THROWS(library.attach(pair, "clock"));
    REQUIRE_THROWS(library.override_fields(pair, {{F::NeckWidthUm, 99.}}));
    REQUIRE_THROWS(library.override_fields(pair, {{F::NeckGapUm, 74.}}));
    REQUIRE_THROWS(library.override_fields(pair, {{F::NeckGapUm, std::numeric_limits<double>::quiet_NaN()}}));
    REQUIRE_THROWS(library.override_fields(pair, {{F::PadUm, 200.}}));
    REQUIRE_THROWS(library.override_fields(pair, {{F::ViaList, "invalid"}}));
    REQUIRE_THROWS(library.define("space", {K::SCSet, "", {{F::PadUm, 119.}}}));
    REQUIRE_THROWS(library.define("clock", {K::ECSet, "", {{F::Topology, ""}}}));
    REQUIRE_THROWS(library.define("clock", {K::ECSet, "", {{F::WindowUm, 0.}}}));
}

TEST_CASE("Only approved complete passive channels form ordered, unambiguous paths") {
    KiCadPcb board;
    std::vector<PassiveApproval> tables;
    auto part = [&](std::string ref, PassiveKind kind, std::vector<std::string> nets) {
        KiCadFootprint fp;
        fp.reference = ref;
        fp.value = "value";
        fp.library_id = "part";
        PassiveApproval t{ref, "part", "value", kind, {}};
        for (const auto& net : nets) {
            KiCadPad pad;
            pad.pad_number = std::to_string(fp.pads.size() + 1);
            pad.net_name = net;
            fp.pads.push_back(pad);
            if (fp.pads.size() % 2 == 0)
                t.channels.push_back({std::to_string(fp.pads.size() - 1), pad.pad_number, 0.25});
        }
        tables.push_back(t);
        board.footprints.push_back(fp);
    };
    part("RN", PassiveKind::ResistorPack, {"B", "A", "X", "Y"});
    part("C", PassiveKind::AcCapacitor, {"B", "C", "Y", "Z"});
    part("L", PassiveKind::CommonModeChoke, {"C", "D", "Z", "ZZ"});
    part("FB", PassiveKind::Ferrite, {"D", "E"});
    part("R", PassiveKind::SeriesResistor, {"E", "F"});
    part("U", PassiveKind::Active, {"F", "X"});
    part("?", PassiveKind::Unknown, {"F", "X"});
    part("Q", PassiveKind::SeriesResistor, {"F", "X"});
    board.footprints.back().pads[0].pin_type = "output";
    part("BAD", PassiveKind::ResistorPack, {"F", "X", "G", "H"});
    tables.back().channels[1].a = "1";
    part("NC", PassiveKind::AcCapacitor, {"F", "X"});
    tables.pop_back();
    auto found = discover_passive_xnets(board, tables);
    REQUIRE(found.paths.size() == 2);
    REQUIRE(found.paths.front().nets == std::vector<std::string>{"A", "B", "C", "D", "E", "F"});
    REQUIRE(found.paths.back().nets == std::vector<std::string>{"X", "Y", "Z", "ZZ"});
    CHECK(found.paths.front().hops.front().ref == "RN");
    CHECK(found.paths.front().hops.front().in_pin == "2");
    CHECK(found.paths.front().hops.front().propagation_delay_ps == 0.25);
    CHECK(found.refused.size() == 5);
    std::ranges::reverse(board.footprints);
    std::ranges::reverse(tables);
    for (auto& t : tables)
        std::ranges::reverse(t.channels);
    CHECK(discover_passive_xnets(board, tables) == found);
    part("short", PassiveKind::SeriesResistor, {"A", "F"});
    part("branch", PassiveKind::Ferrite, {"Y", "T"});
    CHECK(discover_passive_xnets(board, tables).paths.empty());
    tables.push_back(tables.back());
    tables.push_back({"absent", "part", "value", PassiveKind::Ferrite, {}});
    board.footprints.push_back(board.footprints.front());
    CHECK(discover_passive_xnets(board, tables).refused.contains("absent"));
}

PairDelayCalibration calibration() {
    PairDelayCalibration cal;
    cal.layers = {{"F.Cu", 5, 0, "fixture"}, {"B.Cu", 7, 0, "fixture"}};
    cal.vias = {{"F.Cu", "B.Cu", 9, 0, "fixture"}};
    return cal;
}

TEST_CASE("Window sweep sees opposing bumps, layer changes, arcs, barrel and point delays") {
    StackupDelayModel stack;
    stack.copper_layers = {"F.Cu", "B.Cu"};
    stack.calibration = calibration();
    auto line = [&](int x, int y) { return phase_trace(stack, "F.Cu", 150, {0, 0}, {x, y}); };
    auto straight = line(300000, 0), bend = line(300000, 400000);
    std::vector<PhaseStep> steps{{bend, straight}, {straight, straight}, {straight, bend}};
    auto r = rolling_phase(steps, 200);
    CHECK(r.skew.um == 0);
    CHECK(r.skew.ps == 0);
    CHECK(r.length.signed_value == Approx(100));
    CHECK(r.delay.signed_value == Approx(0.5));
    auto hud = timing_hud(steps, {5.5, 1, 1, {0, 0}, {90, 0.4}, 200}, 6.35);
    CHECK(hud.static_phase.color == TimingColor::Green);
    auto distance_only = timing_hud(steps, {5.5, 1, 1, {1, 0}, {50, 1}, 200}, 5.5);
    CHECK(distance_only.dynamic_phase.unit == TimingUnit::Micrometres);
    CHECK(distance_only.static_phase.unit == TimingUnit::Micrometres);
    auto major = phase_trace(stack, "F.Cu", 100, {0, 0}, {100000, 100000}, exact::Point{200000, 0});
    CHECK(major.um == Approx(150 * std::numbers::pi));
    CHECK(hud.dynamic_phase.color == TimingColor::Red);
    CHECK(hud.relative.color == TimingColor::Yellow);
    CHECK_FALSE(hud.passes());
    auto arc = phase_trace(stack, "B.Cu", 100, {0, 0}, {200000, 0}, exact::Point{100000, 100000});
    CHECK(arc.um == Approx(std::numbers::pi * 100));
    CHECK(arc.ps == Approx(arc.um * 0.007));
    auto via = phase_via(stack, "B.Cu", "F.Cu");
    CHECK(via.ps == 9);
    CHECK(via.um > 0);
    steps = {{phase_lump(3, 1), {}}, {arc, straight}, {via, {}}, {phase_lump(0, 2), phase_lump(1, 0)}};
    auto all = rolling_phase(steps, 1e6);
    CHECK(all.delay.signed_value == Approx(4 + arc.ps - 1.5 + 9 + 1));
    CHECK(all.length.signed_value == Approx(arc.um - 300 + via.um));
    REQUIRE_THROWS(line(0, 0));
    REQUIRE_THROWS(phase_trace(stack, "F.Cu", 100, {0, 0}, {2, 2}, exact::Point{1, 1}));
    REQUIRE_THROWS(phase_via(stack, "F.Cu", "F.Cu"));
    REQUIRE_THROWS(phase_via(stack, "X", "F.Cu"));
    REQUIRE_THROWS(phase_lump(-1, 0));
    REQUIRE_THROWS(rolling_phase(steps, 0));
    REQUIRE_THROWS(rolling_phase(std::array{PhaseStep{bend, straight, 0}}, 1));
}

TEST_CASE("Continuous window extrema include shifted knots and both limits of simultaneous jumps") {
    std::vector<PhaseStep> route{{{20, 0}, {20, 1}}, {{7, 7}, {7, 0}}, {{20, 0}, {20, 20}}};
    auto r = rolling_phase(route, 10);
    CHECK(r.delay.signed_value == Approx(-10));
    route.back().n.ps = 10;
    r = rolling_phase(route, 10);
    CHECK(r.delay.signed_value == Approx(6.85));
    CHECK(r.delay.start_um == Approx(17));
    PhaseStep flat{{10, 1}, {10, 1}};
    route = {flat, {{0, 3}, {}}, flat, {{0, 4}, {}}, flat};
    CHECK(rolling_phase(route, 10).delay.signed_value == 4);
    CHECK(rolling_phase(route, 10.001).delay.signed_value == 7);
    CHECK(rolling_phase(route, 9.999).delay.signed_value == 4);
    CHECK(rolling_phase(std::array{PhaseStep{{0, 5}, {0, 1}}}, 1).delay.signed_value == 4);
}

TEST_CASE("Independent cursor streams give identical HUD hashes at one and four threads") {
    std::vector<PhaseStep> route(96, {{101, 0.5}, {100, 0.51}});
    TimingLimits limits{49, 1, 1, {200, 2}, {30, 0.2}, 1300};
    auto run = [&](int workers) {
        std::array<std::uint64_t, 128> result{};
        std::vector<std::thread> pool;
        for (int w = 0; w < workers; ++w)
            pool.emplace_back([&, w, steps = route]() mutable {
                for (int i = w; i < 128; i += workers) {
                    steps.back().p = {double(i), i * 0.01};
                    result[i] = timing_hud(steps, limits, 49).hash();
                }
            });
        for (auto& thread : pool)
            thread.join();
        return result;
    };
    auto serial = run(1);
    CHECK(serial == run(4));
    CHECK(serial.front() != serial.back());
    if (std::getenv("KR_TIMING_BENCH")) {
        using Clock = std::chrono::steady_clock;
        std::uint64_t hash = 0;
        auto worst = Clock::duration::zero();
        auto start = Clock::now();
        for (int i = 0; i < 500; ++i) {
            auto before = Clock::now();
            for (int lane = 0; lane < 8; ++lane) {
                route.back().p = {double(i + lane), 0.01 * (i + lane)};
                hash ^= timing_hud(route, limits, 49).hash() + lane;
            }
            worst = std::max(worst, Clock::now() - before);
        }
        std::cout << "8 x 96 steps, mean us "
                  << std::chrono::duration<double, std::micro>(Clock::now() - start).count() / 500
                  << ", max us " << std::chrono::duration<double, std::micro>(worst).count() << ", hash "
                  << hash << '\n';
        CHECK(worst < std::chrono::milliseconds(2));
    }
}

// Eight connected nets. The first two terminate at the narrow pin pitch
// at both ends. Use the native board writer for the exact preview under test.
KiCadPcb fixture() {
    std::ostringstream out;
    out << "(kicad_pcb (version " << kMaxSupportedKiCadPcbVersion << ") (generator \"pcbnew\")\n"
        << R"((general (thickness 1.6))
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "F.SilkS" user "F.Silkscreen")
(5 "F.Paste" user) (1 "F.Mask" user) (35 "F.Fab" user) (15 "Edge.Cuts" user))
(setup (pad_to_mask_clearance 0))
(gr_rect (start 1 1) (end 50 80) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)";
    std::array<double, 8> rows{10, 10.55, 20, 30, 40, 50, 60, 70};
    for (int x : {10, 40}) {
        out << "(footprint \"\" (layer \"F.Cu\") (at " << x << " 0)\n"
            << "(property \"Reference\" \"J" << x << "\" (at 0 4) (layer \"F.SilkS\") (hide yes))\n"
            << "(attr smd board_only exclude_from_pos_files exclude_from_bom)\n";
        for (int i = 0; i < 8; ++i)
            out << "(pad \"" << i + 1 << "\" smd circle (at 0 " << rows[i] << ") (size 0.25 0.25)"
                << " (layers \"F.Cu\" \"F.Mask\") (net \"D" << i << "\"))\n";
        out << ")\n";
    }
    for (int i = 0; i < 8; ++i)
        out << "(segment (start 10 " << rows[i] << ") (end 40 " << rows[i] << ")"
            << " (width 0.25) (layer \"F.Cu\") (net \"D" << i << "\"))\n";
    out << ")\n";
    return read_kicad_pcb(out.str());
}
BusTuneRequest bus() {
    using Style = TuningStyle;
    TimingLimits limits{160, 0.001, 0.001, {40, 0.001}, {40, 0.2}, 3500};
    auto lane = [](std::size_t i, Style style, int side) {
        return TuningLane{i,    3'000'000, 27'000'000, style == Style::PhaseBump ? 3'000'000 : 1'300'000,
                          side, style};
    };
    TuningGroup pair{lane(0, Style::Serpentine, -1), lane(1, Style::Serpentine, 1), limits,
                     PairEscape{200000, 350000, 550000, 1000000, 1.18}};
    pair.prefix.push_back({phase_lump(0.1, 0.05), {}});
    BusTuneRequest request{{pair}, 160, 250000, 200000};
    for (std::size_t i = 2; i < 8; ++i)
        request.groups.push_back({lane(i, i % 2 ? Style::Sawtooth : Style::PhaseBump, 1), {}, limits});
    return request;
}

TEST_CASE("Eight-net delay and phase preview, coordinated dual escapes and atomic board history") {
    auto original = fixture();
    AiDTStudio studio(original, calibration());
    REQUIRE_FALSE(studio.undo());
    REQUIRE_FALSE(studio.redo());
    auto request = bus();
    auto preview = studio.preview(request);
    INFO(preview.error());
    REQUIRE(preview.ok());
    REQUIRE(preview.reports().size() == 7);
    for (const auto& hud : preview.reports()) {
        CHECK(hud.passes());
        CHECK(hud.phase.p.ps == Approx(160).margin(0.001));
        CHECK(hud.phase.n.ps == Approx(160).margin(0.001));
    }
    CHECK(studio.board().serialize() == original.serialize());
    std::array<std::string, 4> boards;
    std::vector<std::thread> workers;
    for (auto& board : boards)
        workers.emplace_back([&studio, &request, &board] {
            auto copy = studio;
            if (copy.commit(copy.preview(request))) board = copy.board().serialize();
        });
    for (auto& worker : workers)
        worker.join();
    REQUIRE(studio.commit(preview));
    CHECK_FALSE(studio.commit(preview));
    auto tuned = studio.board().serialize();
    for (const auto& parallel : boards)
        CHECK(parallel == tuned);
    REQUIRE(studio.board().segments.size() > 40);
    for (int i = 0; i < 8; ++i) {
        auto wires = studio.board().segments_on_net(std::string("D") + std::to_string(i));
        REQUIRE(wires.size() >= 4);
        CHECK(wires.front()->start_um.x == 10000);
        CHECK(wires.back()->end_um.x == 40000);
        double length = 0;
        for (std::size_t k = 0; k < wires.size(); ++k) {
            if (k) CHECK(norm(wires[k]->start_um - wires[k - 1]->end_um) == 0);
            length += wires[k]->length_um();
        }
        CHECK(length * 0.005 + (i == 0 ? 0.15 : 0) == Approx(160).margin(0.001));
    }
    auto p = studio.board().segments_on_net("D0"), n = studio.board().segments_on_net("D1");
    for (auto* leg : {&p, &n}) {
        CHECK((*leg)[0]->width_um == 200);
        CHECK((*leg)[1]->width_um == 200);
        CHECK((*leg)[2]->width_um == 250);
        CHECK((*leg)[0]->length_um() + (*leg)[1]->length_um() <= 1180);
        CHECK(leg->back()->width_um == 200);
    }
    CHECK(n[0]->start_um.y - p[0]->start_um.y - 200 == 350);
    CHECK(n[2]->start_um.y - p[2]->start_um.y - 250 == 550);
    REQUIRE(studio.undo());
    CHECK(studio.board().serialize() == original.serialize());
    REQUIRE(studio.redo());
    CHECK(studio.board().serialize() == tuned);
    if (const char* path = std::getenv("KR_TIMING_FIXTURE")) {
        std::ofstream output(path, std::ios::binary);
        output << tuned;
        REQUIRE(output.good());
    }
}

TEST_CASE("Refuse partial bus edits, cap overruns, clearance breaches and dynamically unsafe matches") {
    auto original = fixture();
    AiDTStudio studio(original, calibration());
    auto request = bus();
    SECTION("narrow diagonal counts") {
        request.groups.front().escape->max_neck_mm = 1.17;
    }
    SECTION("bad pin pitch") {
        ++request.groups.front().escape->neck_gap_nm;
    }
    SECTION("width floor") {
        ++request.min_width_nm;
    }
    SECTION("last corridor exhausted") {
        request.groups.back().p.max_offset_nm = 1;
    }
    SECTION("wrong bus reference") {
        request.reference_ps = 100;
    }
    SECTION("one net selected twice") {
        request.groups.push_back(request.groups.back());
    }
    SECTION("opposing bump span too tight") {
        request.groups.front().limits.dynamic_limit.ps = 0.01;
    }
    SECTION("one nanometre clearance failure") {
        KiCadSegment blocker;
        blocker.layer = "F.Cu";
        blocker.net_name = "blocker";
        blocker.start_um = {10000, 9550.001};
        blocker.end_um = {10700, 9550.001};
        blocker.width_um = 200;
        blocker.top_level_index = 999;
        original.segments.push_back(blocker);
        studio = AiDTStudio(original, calibration());
    }
    auto rejected = studio.preview(request);
    CHECK_FALSE(rejected.ok());
    CHECK_FALSE(rejected.error().empty());
    CHECK(rejected.edits().empty());
    CHECK(rejected.reports().empty());
    CHECK_FALSE(studio.commit(rejected));
    CHECK(studio.board().serialize() == original.serialize());
}

TEST_CASE("Copper clearance includes tangent tracks, vias, arcs, zones and preserved taps") {
    auto board = fixture();
    auto request = bus();
    request.groups.resize(1);
    bool legal = false;
    SECTION("tangent at the exact narrow width limit") {
        KiCadSegment track;
        track.net_name = "foreign";
        track.layer = "F.Cu";
        track.start_um = {10000, 9550};
        track.end_um = {10700, 9550};
        track.width_um = 200;
        track.top_level_index = 1000;
        board.segments.push_back(track);
        legal = true;
    }
    SECTION("keepout") {
        KiCadZone zone;
        zone.is_keepout = true;
        zone.layers = {"F.Cu"};
        zone.outline_um = {{9900, 9900}, {10100, 9900}, {10100, 10100}, {9900, 10100}};
        board.zones.push_back(zone);
    }
    SECTION("via") {
        KiCadVia via;
        via.net_name = "other";
        via.position_um = {10400, 10000};
        via.size_um = 400;
        board.vias.push_back(via);
    }
    SECTION("arc") {
        KiCadArc arc;
        arc.net_name = "other";
        arc.layer = "F.Cu";
        arc.width_um = 200;
        arc.start_um = {10200, 9500};
        arc.mid_um = {10400, 10000};
        arc.end_um = {10600, 9500};
        board.arcs.push_back(arc);
    }
    SECTION("midpoint tap") {
        KiCadSegment tap = board.segments.front();
        tap.start_um = {20000, 10000};
        tap.end_um = {20000, 12000};
        board.segments.push_back(tap);
    }
    CHECK(AiDTStudio(board, calibration()).preview(request).ok() == legal);
}

TEST_CASE("A matched lane needs no added copper") {
    auto request = bus();
    request.groups = {request.groups.back()};
    request.groups.front().limits.target_ps = request.reference_ps = 150;
    AiDTStudio studio(fixture(), calibration());
    auto result = studio.preview(request);
    REQUIRE(result.ok());
    CHECK(result.edits().add_segments.size() == 1);
}
} // namespace
