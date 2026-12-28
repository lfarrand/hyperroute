// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "kr/receiver_noise_inspect.hpp"

namespace {

kr::KiCadPcb pair_board() {
    return kr::read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
      (general (thickness 0.27))
      (layers (0 "F.Cu" signal) (31 "B.Cu" power))
      (setup (stackup
       (layer "F.Cu" (type "copper") (thickness 0.035))
       (layer "dielectric 1" (type "core") (thickness 0.2) (epsilon_r 4.5))
       (layer "B.Cu" (type "copper") (thickness 0.035))))
      (net 1 "A") (net 2 "B") (net 3 "GND")
      (footprint "T:R" (layer "F.Cu") (at 10 10) (property "Reference" "U1")
        (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 1 "A")))
      (footprint "T:R" (layer "F.Cu") (at 20 10) (property "Reference" "U2")
        (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 1 "A")))
      (footprint "T:R" (layer "F.Cu") (at 11 10.35) (property "Reference" "U3")
        (pad "2" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 2 "B")))
      (footprint "T:R" (layer "F.Cu") (at 19 10.35) (property "Reference" "U4")
        (pad "2" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 2 "B")))
      (segment (start 10 10) (end 20 10) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 19 10.35) (end 11 10.35) (width 0.28) (layer "F.Cu") (net 2))
      (zone (net 3) (net_name "GND") (layer "B.Cu")
        (polygon (pts (xy 5 5) (xy 25 5) (xy 25 15) (xy 5 15)))
        (filled_polygon (layer "B.Cu") (pts (xy 5 5) (xy 25 5) (xy 25 15) (xy 5 15))))))");
}

kr::ReceiverNoiseRequest request() {
    return {{"A", "U1.1", "U2.1", 30, 1.5}, {"B", "U3.2", "U4.2", 60, 4}, "GND", 1.8, 150};
}

}  // namespace

using Status = kr::ReceiverNoiseReport::Status;

TEST_CASE("Receiver noise agrees with independent ngspice 42 transients", "[receiver_noise]") {
    // Xlines ain aout bin bout hyperroute_pex
    // V1 step 0 PWL(0 0 150p 1.8 2n 1.8)
    // R1 step ain 30     R2 0 bin 60   (exchange step and 0 for B)
    // C1 aout 0 1.5p     C2 bout 0 4p
    // .options reltol=1e-7 abstol=1e-14
    // .tran 0.05p 2n 0 0.05p
    // .meas tran hi MAX v(bout)   and MIN, then both on aout for B
    const auto board = pair_board();
    auto r = request();
    std::string subckt;
    for (bool reverse : {false, true}) {
        if (reverse) r.swap_roles();
        const auto result = kr::inspect_receiver_noise(board, r);
        REQUIRE(result.status == Status::Complete);
        REQUIRE(result.issues.empty());
        REQUIRE(result.request == r);
        REQUIRE_FALSE(result.assumptions.empty());
        REQUIRE(result.reference_layers == std::vector<std::string>{"B.Cu"});
        REQUIRE(result.peak);
        const double reference = reverse ? -0.1140864 : 0.07569582;
        const double time_ps = reverse ? 215.525 : 418.525;
        CHECK(std::abs(result.peak->voltage_v - reference) <= std::max(0.001, 0.01 * std::abs(reference)));
        CHECK(std::abs(result.peak->time_s * 1e12 - time_ps) < 1);
        REQUIRE(result.waveform.size() == 20001);
        CHECK(result.waveform.front() == kr::NoiseSample{0, 0});
        CHECK(std::abs(result.waveform.back().time_s - 2e-9) < 1e-20);
        const auto peak = std::max_element(result.waveform.begin(), result.waveform.end(), [](auto x, auto y) {
            return std::abs(x.voltage_v) < std::abs(y.voltage_v);
        });
        CHECK(*peak == *result.peak);
        CHECK(result.model.subckt.find("K1 ") != std::string::npos);
        CHECK(result.model.subckt.find("CC1 ") != std::string::npos);
        if (!reverse) subckt = result.model.subckt;
        CHECK(result.model.subckt == subckt);
        CHECK(result.model.port_map_json.find("\"port_name\": \"U4.2\"") != std::string::npos);
        const auto reload = kr::reload_receiver_noise(board, result.model);
        CHECK(reload.request == r);
        CHECK(reload.model == result.model);
        CHECK(reload.waveform == result.waveform);
    }
    r.swap_roles();
    CHECK(r == request());
}

TEST_CASE("Receiver model rejects a stale subcircuit, board or port map", "[receiver_noise]") {
    auto board = pair_board();
    auto r = request();
    r.sample_ps = 1;
    r.step_v = -1;
    const auto result = kr::inspect_receiver_noise(board, r);
    REQUIRE(result.peak);
    CHECK(result.peak->voltage_v < 0);
    auto model = result.model;
    model.subckt += "* stale\n";
    CHECK_THROWS_AS(kr::reload_receiver_noise(board, model), std::invalid_argument);
    model = result.model;
    const auto pos = model.port_map_json.find("\"port_name\": \"U4.2\"");
    REQUIRE(pos != std::string::npos);
    model.port_map_json.replace(pos, 19, "\"port_name\": \"U5.2\"");
    CHECK_THROWS_AS(kr::reload_receiver_noise(board, model), std::invalid_argument);
    CHECK_THROWS_AS(kr::reload_receiver_noise(board, {"", "{"}), std::invalid_argument);
    CHECK_THROWS_AS(kr::reload_receiver_noise(board, {"", "{}"}), std::invalid_argument);
    board.zones.clear();
    CHECK_THROWS_AS(kr::reload_receiver_noise(board, result.model), std::invalid_argument);
}

TEST_CASE("A split preserves the coupled length and both excluded tails", "[receiver_noise]") {
    auto board = pair_board();
    auto r = request();
    r.sample_ps = 1;
    const auto original = kr::inspect_receiver_noise(board, r);
    auto part = board.segments.back();
    part.end_um.x = 11020;
    board.segments.back().start_um.x = 11020;
    board.segments.push_back(part);
    const auto report = kr::inspect_receiver_noise(board, r);
    REQUIRE(report.status == Status::Complete);
    CHECK(report.model == original.model);
    CHECK(report.coupled_um == original.coupled_um);
    CHECK(report.coupled_um == 8000);
    REQUIRE(report.spans.size() == 4);
    double total = 0;
    for (const auto& span : report.spans) {
        CHECK(kr::norm(span.end_um - span.start_um) == span.length_um);
        total += span.length_um;
        if (span.pair) {
            CHECK(span.pair == 1);
            CHECK(span.length_um == 8000);
            CHECK(span.exclusion.empty());
        } else {
            CHECK(span.net == "A");
            CHECK(span.length_um == 1000);
            CHECK_FALSE(span.exclusion.empty());
        }
    }
    CHECK(total == 18000);
}

TEST_CASE("Receiver inspection distinguishes separate common spans and a detour", "[receiver_noise]") {
    auto board = pair_board();
    auto r = request();
    r.sample_ps = 1;
    auto part = board.segments.back();
    board.segments.pop_back();
    for (const kr::Vec2 p : std::vector<kr::Vec2>{{17000, 10350}, {17000, 13000}, {13000, 13000},
                                                  {13000, 10350}, {11000, 10350}}) {
        part.end_um = p;
        board.segments.push_back(part);
        part.start_um = p;
    }
    const auto result = kr::inspect_receiver_noise(board, r);
    REQUIRE(result.status == Status::Complete);
    CHECK(result.coupled_um == 4000);
    double excluded = 0;
    for (const auto& span : result.spans)
        if (!span.pair) excluded += span.length_um;
    CHECK(excluded == 15300);
    CHECK(result.model.subckt.find("K2 ") != std::string::npos);

    // The PEX names of the internal nodes now differ only in case.
    r.victim.net = "a";
    for (auto& s : board.segments)
        if (s.net_name == "B") s.net_name = "a";
    for (auto& fp : board.footprints)
        if (fp.pads.front().net_name == "B") fp.pads.front().net_name = "a";
    const auto collision = kr::inspect_receiver_noise(board, r);
    REQUIRE(collision.status == Status::Incomplete);
    REQUIRE_FALSE(collision.issues.empty());
    CHECK(collision.issues.front().starts_with("Ambiguous internal PEX node"));
}

TEST_CASE("The reference must cover both traces including the tails", "[receiver_noise]") {
    auto board = pair_board();
    auto& fill = board.zones.front().filled_polygons.front();
    SECTION("no plane") { board.zones.clear(); }
    SECTION("outline only") { board.zones.front().filled_polygons.clear(); }
    SECTION("island") { fill.is_island = true; }
    SECTION("wrong net") { board.zones.front().net_name = "VCC"; }
    SECTION("cutout with stale fill") {
        board.zones.front().cutouts_um.push_back({{15000, 9800}, {15100, 9800}, {15000, 10200}});
    }
    SECTION("one micrometre slot on an uncoupled tail") {
        fill.pts_um = {{5000, 5000}, {10421, 5000}, {10421, 10100}, {10422, 10100},
                       {10422, 5000}, {25000, 5000}, {25000, 15000}, {5000, 15000}};
    }
    SECTION("edge cuts the victim width but misses the centreline") {
        fill.pts_um[2].y = fill.pts_um[3].y = 10450;
    }
    const auto result = kr::inspect_receiver_noise(board, request());
    CHECK(result.status == Status::Incomplete);
    CHECK_FALSE(result.issues.empty());
    CHECK_FALSE(result.peak);
    CHECK(result.waveform.empty());
    CHECK(result.model.subckt.empty());
    CHECK(result.spans.size() == 4);
}

TEST_CASE("Receiver inspection accounts for unsupported copper and rejects invalid inputs", "[receiver_noise]") {
    auto board = pair_board();
    auto r = request();
    SECTION("wrong pin") { r.victim.receiver = r.aggressor.receiver; }
    SECTION("same net") { r.victim = r.aggressor; }
    SECTION("no step") { r.step_v = 0; }
    SECTION("invalid edge") { r.edge_ps = -1; }
    SECTION("invalid termination") { r.victim.input_pf = 0; }
    SECTION("zero resistance") { r.aggressor.source_ohm = 0; }
    SECTION("too many samples for the solver") { r.sample_ps = 0.0001; }
    SECTION("no copper") { board.segments.clear(); }
    SECTION("invalid width") { board.segments.front().width_um = 0; }
    SECTION("other layer") { board.segments.front().layer = "B.Cu"; }
    SECTION("shorted traces") {
        board.segments.back().start_um.y = board.segments.back().end_um.y = 10100;
    }
    SECTION("outside the coupling gap") {
        board.segments.back().start_um.y = board.segments.back().end_um.y = 14000;
    }
    SECTION("unconnected copper") {
        auto extra = board.segments.front();
        extra.start_um.y = extra.end_um.y = 14000;
        board.segments.push_back(extra);
        const auto result = kr::inspect_receiver_noise(board, r);
        REQUIRE(result.spans.size() == 5);
        CHECK(result.spans[3].length_um == 10000);
        CHECK_FALSE(result.spans[3].exclusion.empty());
    }
    SECTION("arc") {
        kr::KiCadArc arc;
        arc.net_name = "A";
        arc.layer = "F.Cu";
        arc.start_um = {10000, 10000};
        arc.mid_um = {9000, 9000};
        arc.end_um = {8000, 10000};
        board.arcs.push_back(arc);
        const auto result = kr::inspect_receiver_noise(board, r);
        REQUIRE(result.spans.size() == 5);
        CHECK(result.spans.front().length_um == arc.length_um());
        CHECK(result.spans.front().exclusion == "Arc");
    }
    SECTION("via") {
        kr::KiCadVia via;
        via.net_name = "B";
        via.start_layer = "F.Cu";
        via.end_layer = "B.Cu";
        board.vias.push_back(via);
        const auto result = kr::inspect_receiver_noise(board, r);
        REQUIRE(result.excluded_vias.size() == 1);
        CHECK(result.excluded_vias.front().length_um == 235);
    }
    SECTION("signal pour") { board.zones.front().net_name = "A"; }
    const auto result = kr::inspect_receiver_noise(board, r);
    CHECK(result.status == Status::Incomplete);
    CHECK_FALSE(result.issues.empty());
    CHECK_FALSE(result.peak);
    CHECK(result.waveform.empty());
}
