// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_fast_placement_panel.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/silk_refdes_placer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <locale>
#include <sstream>
#include <stdexcept>

#ifdef KR_HAS_IMGUI
#include "imgui.h"
#endif

namespace {
using namespace kr;
using Catch::Approx;

PlacerBoard small_board() {
    PlacerBoard b;
    b.outline_um = {{0, 0}, {30000, 0}, {30000, 20000}, {0, 20000}};
    b.nets = {{"VCC", 2}};
    PlacerPart p;
    p.ref = "J1";
    p.pos_um = {4000.125, 6000.25};
    p.locked = true;
    p.side = PlacerSide::Back;
    p.angle_deg = -37.5;
    p.pins.push_back({"1", "VCC"});
    b.parts.push_back(p);
    p.ref = "C1";
    p.locked = false;
    p.pos_um = {26000, 15000};
    b.parts.push_back(p);
    p.ref = "R1";
    p.pos_um = {29900, 18000};
    p.side = PlacerSide::Front;
    b.parts.push_back(p);
    return b;
}

void check_locked(const PlacerBoard& before, const PlacerBoard& after) {
    REQUIRE(before.parts.size() == after.parts.size());
    for (std::size_t i = 0; i < before.parts.size(); ++i) {
        const auto& a = before.parts[i];
        if (!a.locked) continue;
        const auto& b = after.parts[i];
        CAPTURE(a.ref);
        CHECK(a.ref == b.ref);
        CHECK(a.pos_um.x == b.pos_um.x);
        CHECK(a.pos_um.y == b.pos_um.y);
        CHECK(a.angle_deg == b.angle_deg);
        CHECK(a.side == b.side);
    }
}

TEST_CASE("Fast placement protects board locks and resolves ambiguous references", "[fast_place]") {
    GuiFastPlacementController c;
    auto b = small_board();
    b.parts[1].uuid = "first";
    b.parts[2].uuid = "second";
    b.parts[2].ref = "C1";
    c.load(b);
    CHECK(c.identities().parts.size() == b.parts.size());
    CHECK(same_fast_placement(c.original(), b));
    CHECK_FALSE(c.unpin("J1"));
    CHECK_FALSE(c.pin("C1"));
    CHECK_FALSE(c.pin("missing"));
    CHECK(c.pin_selected({"first", "first", "second", "J1"}) == 2);
    CHECK(c.metrics().locked_key_parts == 3);
    CHECK(c.unpin("first"));
    CHECK_FALSE(c.unpin("first"));
    CHECK(c.pin("first"));
    c.unpin_all();
    CHECK(c.metrics().locked_key_parts == 1);
    CHECK(c.applied().parts[0].locked);
    CHECK_FALSE(c.apply());
    CHECK_FALSE(c.undo());
    CHECK_FALSE(c.has_kicad_pcb());
    CHECK_THROWS_AS(c.apply_to_kicad_pcb(), std::logic_error);
}

TEST_CASE("Fast placement distinguishes suggestions from user decisions", "[fast_place]") {
    GuiFastPlacementController c;
    auto b = small_board();
    b.parts[1].pos_um = {29000, 10000};
    b.parts[1].angle_deg = 0;
    b.parts[2].pos_um = {18000, 10000};
    b.parts[2].footprint = "DIP socket";
    c.load(b);
    REQUIRE(c.suggested_pins() == std::vector<std::string>{"C1", "R1"});
    CHECK(c.metrics().locked_key_parts == 1);
    REQUIRE(c.preview());
    CHECK(c.pin("C1"));
    CHECK_FALSE(c.has_preview());
    CHECK_FALSE(c.apply());
    CHECK(c.metrics().solver_ms == 0);
    c.revert_to_original();
    CHECK_FALSE(c.applied().parts[1].locked);
}

TEST_CASE("Each preset reproduces pin poses and reports actual weighted wirelength", "[fast_place]") {
    const auto b = small_board();
    for (auto preset : {FastPlacePreset::InteractiveFast, FastPlacePreset::Balanced,
                        FastPlacePreset::HighQuality}) {
        GuiFastPlacementController c;
        c.load(b);
        REQUIRE(c.pin("C1"));
        const auto before = c.applied();
        REQUIRE(c.preview(preset));
        const auto after = c.board();
        const auto m = c.metrics();
        CHECK(m.total_parts == 3);
        CHECK(m.locked_key_parts == 2);
        CHECK(m.placed_unlocked_parts == 1);
        CHECK_FALSE(m.silkscreen_measured);
        CHECK(m.hpwl_before_mm == Approx(2 * ((29900 - 4000.125) + (18000 - 6000.25)) / 1000));
        CHECK(m.hpwl_after_mm == Approx(compute_weighted_hpwl(after) / 1000));
        CHECK(m.hpwl_delta_pct == Approx(100 * (m.hpwl_after_mm / m.hpwl_before_mm - 1)));
        CHECK(m.to_json().find("\"locked_key_parts\":2") != std::string::npos);
        CHECK(m.to_json().find("\"silkscreen_measured\":false") != std::string::npos);
        CHECK(m.to_json().find("\"solver_ms\":") != std::string::npos);
        CHECK_FALSE(same_fast_placement(before, after));
        CHECK(same_fast_placement(before, c.applied()));
        check_locked(before, after);
        CHECK(verify_placement_legality(after, {}, {}, &before).ok);
        REQUIRE(c.preview(preset));
        CHECK(same_fast_placement(after, c.board()));
        REQUIRE(c.undo());
        CHECK(same_fast_placement(before, c.board()));
        REQUIRE(c.preview(preset));
        REQUIRE(c.apply());
        CHECK(same_fast_placement(after, c.applied()));
        REQUIRE(c.undo());
        CHECK(same_fast_placement(before, c.applied()));
        CHECK_FALSE(c.undo());
    }
}

TEST_CASE("Fast placement counts exact pad targets and handles a zero HPWL baseline", "[fast_place]") {
    GuiFastPlacementController c;
    auto b = small_board();
    b.parts.resize(2);
    b.parts[1].locked = true;
    b.parts[1].pos_um = b.parts[0].pos_um + Vec2{3000, 4000};
    DecouplingPlan plan;
    plan.enabled = true;
    DecouplingRule r;
    r.cap_ref = "C1";
    r.ic_ref = "J1";
    r.pin = "1";
    r.supply_net = "VCC";
    r.limit_um = 5000;
    plan.rules.push_back(r);
    c.load(b, plan);
    REQUIRE(c.preview());
    CHECK(c.metrics().distance_targets_met == 1);
    CHECK(c.metrics().distance_targets_missed == 0);
    plan.rules[0].limit_um = 4999;
    c.load(b, plan);
    REQUIRE(c.preview());
    CHECK(c.metrics().distance_targets_missed == 1);
    b.parts.resize(1);
    c.load(b);
    REQUIRE(c.preview());
    CHECK(c.metrics().hpwl_before_mm == 0);
    CHECK(c.metrics().hpwl_delta_pct == 0);
}

TEST_CASE("Failed previews leave no unsafe placement to apply", "[fast_place]") {
    GuiFastPlacementController c;
    auto b = small_board();
    b.parts[1].pos_um = b.parts[0].pos_um;
    c.load(b);
    REQUIRE(c.pin("C1"));
    CHECK(c.metrics().courtyard_overlaps == 1);
    CHECK_FALSE(c.preview());
    CHECK_FALSE(c.error().empty());
    CHECK_FALSE(c.apply());
    CHECK(same_fast_placement(c.applied(), b));
    REQUIRE(c.unpin("C1"));
    REQUIRE(c.preview());
    CHECK(c.metrics().courtyard_overlaps_before == 1);
    CHECK(c.metrics().courtyard_overlaps == 0);
    b.parts[1].local_courtyard_um = {-50000, -50000, 50000, 50000};
    c.load(b);
    CHECK_FALSE(c.preview());
    CHECK_FALSE(c.can_undo());
    b.outline_um.clear();
    c.load(b);
    CHECK_FALSE(c.preview());
    CHECK_FALSE(c.error().empty());
}

// Four identical channels with keyed headers, sockets, drivers, bypass
// capacitors and resistors. Passives arrive in a pile from schematic import.
KiCadPcb channel_board() {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << R"((kicad_pcb (version 20260206) (generator "test")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user)
                (9 "F.Mask" user) (25 "Edge.Cuts" user) (31 "F.CrtYd" user) (35 "F.Fab" user))
        (gr_rect (start 0 0) (end 100 70) (stroke (width 0.05) (type default))
                 (fill no) (layer "Edge.Cuts"))
        (net "GND") (net "VCC") (net "CH1") (net "CH2") (net "CH3") (net "CH4")
    )";
    auto part = [&](const std::string& ref, const std::string& type, int x, int y,
                    double half, int pins, int channel) {
        os << "(footprint \"" << type << "\" (layer \"F.Cu\") (at " << x << ' ' << y << ')'
           << " (property \"Reference\" \"" << ref << "\" (at 0 0) (layer \"F.SilkS\")"
              " (effects (font (size 1 1) (thickness 0.15))))"
           << " (fp_rect (start " << -half << ' ' << -half << ") (end " << half << ' ' << half
           << ") (stroke (width 0.05) (type default)) (fill no) (layer \"F.CrtYd\"))";
        if (pins == 0) {
            os << R"((pad "" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask")))";
        }
        for (int i = 0; i < pins; ++i) {
            const auto net = i == 1 ? "GND" : i == 0 && ref[0] != 'R' ? "VCC" : "CH" + std::to_string(channel);
            const auto px = (i % 2 ? -1 : 1) * (half - 0.55);
            const int row = i / 2;
            const int rows = pins / 2;
            const auto py = (row - (rows - 1) * 0.5) * 0.9;
            os << " (pad \"" << i + 1 << "\" smd rect (at " << px << ' ' << py
               << ") (size 0.65 0.55) (layers \"F.Cu\" \"F.Mask\") (net \"" << net << "\"))";
        }
        os << ")\n";
    };
    for (int i = 0; i < 4; ++i) {
        auto n = std::to_string(i + 1);
        const int x = 14 + 24 * i;
        part("H" + n, "MountingHole", (i % 2) ? 96 : 4, i < 2 ? 4 : 66, 2.5, 0, i + 1);
        part("J" + n, "Connector", x, 4, 3.5, 6, i + 1);
        part("X" + n, "Socket", x, 18, 5, 8, i + 1);
        part("U" + n, "Driver", x, 33, 4.5, 16, i + 1);
        part("IC" + n, "Amplifier", x, 50, 4, 8, i + 1);
    }
    for (int i = 0; i < 23; ++i) {
        const bool cap = i < 8;
        part((cap ? "C" : "R") + std::to_string(i + 1), cap ? "C_0805" : "R_0805",
             50, 62, 1.25, 2, 1 + i % 4);
    }
    return read_kicad_pcb(os.str() + ")");
}

void benchmark(KiCadPcb pcb, const std::vector<std::string>& keys, std::size_t expected) {
    GuiFastPlacementController c;
    c.load(pcb);
    REQUIRE(c.board().parts.size() == expected);
    REQUIRE(c.pin_selected(keys) == keys.size());
    const auto before = c.applied();
    const auto initial = c.metrics();
    REQUIRE(initial.silkscreen_measured);
    REQUIRE(initial.silkscreen_overlaps_before > 0);
    PlacerBoard reference;
    std::string output;
    for (int i = 0; i < 3; ++i) {
        const bool ok = c.preview(FastPlacePreset::InteractiveFast, true);
        INFO(c.error());
        REQUIRE(ok);
        const auto m = c.metrics();
        std::cout << "Fast placement " << m.to_json() << '\n';
        CHECK(m.total_parts == expected);
        CHECK(m.locked_key_parts == keys.size());
        CHECK(m.placed_unlocked_parts == expected - keys.size());
        CHECK(m.courtyard_overlaps == 0);
        CHECK(m.distance_targets_missed_before == initial.distance_targets_missed);
        CHECK(m.distance_targets_met == initial.distance_targets_missed);
        CHECK(m.distance_targets_missed == 0);
        CHECK(m.hpwl_before_mm == Approx(compute_weighted_hpwl(before) / 1000));
        CHECK(m.hpwl_after_mm == Approx(compute_weighted_hpwl(c.board()) / 1000));
        CHECK(m.hpwl_after_mm <= 1.1 * m.hpwl_before_mm);
        CHECK(m.silkscreen_overlaps_before == initial.silkscreen_overlaps_before);
        CHECK(m.silkscreen_overlaps_after < m.silkscreen_overlaps_before);
        CHECK(m.solver_ms >= 0);
        check_locked(before, c.board());
        CHECK(verify_placement_legality(c.board(), {}, {}, &before).ok);
        CHECK(c.apply_to_kicad_pcb().raw_text == pcb.raw_text);
        REQUIRE(c.apply());
        const auto& native = c.apply_to_kicad_pcb();
        auto audit = native;
        SilkRefdesOptions fixed;
        for (const auto& fp : audit.footprints) fixed.manual_overrides.insert(fp.reference);
        for (const auto& label : SilkRefdesPlacer::apply(audit, fixed)) {
            CHECK(std::none_of(label.manual_violations.begin(), label.manual_violations.end(),
                               [](const auto& v) {
                                   return v == "reference overlap" || v == "silk text" || v == "silk graphic";
                               }));
        }
        CHECK(m.silkscreen_overlaps_after == 0);
        CHECK(check_placement_legality(extract_placement_board(native)).legal);
        if (i == 0) {
            reference = c.board();
            output = native.raw_text;
            CHECK_FALSE(same_fast_placement(before, reference));
            CHECK(output != pcb.raw_text);
        } else {
            CHECK(same_fast_placement(reference, c.board()));
            CHECK(output == native.raw_text);
        }
        REQUIRE(c.undo());
        CHECK(same_fast_placement(before, c.board()));
        CHECK(c.apply_to_kicad_pcb().raw_text == pcb.raw_text);
    }
    REQUIRE(c.preview());
    REQUIRE(c.apply());
    c.revert_to_original();
    CHECK(c.apply_to_kicad_pcb().raw_text == pcb.raw_text);
    CHECK_FALSE(c.can_undo());
}

TEST_CASE("Fast placement on four channels with 43 parts and 20 suggested pins", "[fast_place]") {
    auto pcb = channel_board();
    GuiFastPlacementController c;
    c.load(pcb);
    REQUIRE(c.suggested_pins().size() == 20);
    CHECK(c.metrics().courtyard_overlaps == 253);
    CHECK(c.metrics().silkscreen_overlaps_before == 253);
    benchmark(std::move(pcb), c.suggested_pins(), 43);
}

TEST_CASE("Fast placement on the native pic_programmer fixture", "[fast_place]") {
    const auto root = std::filesystem::path(__FILE__).parent_path().parent_path();
    auto pcb = read_kicad_pcb_file((root / "rules" / "pic_programmer-rules.kicad_pcb").string());
    GuiFastPlacementController c;
    c.load(pcb);
    CHECK(c.metrics().courtyard_overlaps == 1);
    CHECK(c.metrics().distance_targets_missed == 3);
    const std::vector<std::string> keys{"J1", "P1", "P2", "P3", "U1", "U2", "U3", "U4", "U5", "U6"};
    REQUIRE(c.suggested_pins() == keys);
    // The six overhanging holes are not suggested. Explicitly pinning them
    // makes outline containment impossible, so refuse without editing.
    c.pin_selected(c.suggested_pins());
    REQUIRE(c.pin_selected({"P101", "P102", "P103", "P104", "P105", "P106"}) == 6);
    CHECK_FALSE(c.preview());
    CHECK_FALSE(c.apply());
    CHECK(c.apply_to_kicad_pcb().raw_text == pcb.raw_text);
    benchmark(std::move(pcb), c.suggested_pins(), 63);
}

#ifdef KR_HAS_IMGUI
TEST_CASE("The placement panel renders the active document without applying its preview", "[fast_place]") {
    GuiFastPlacementController c;
    c.load(channel_board());
    c.pin_selected(c.suggested_pins());
    REQUIRE(c.preview());
    auto* previous = ImGui::GetCurrentContext();
    auto* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800, 800);
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("Placement");
    FastPlacementPanelState state;
    CHECK_FALSE(draw_fast_placement_panel(c, state, {"U1"}));
    ImGui::End();
    ImGui::Render();
    CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
    CHECK(c.has_preview());
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}
#endif

}  // namespace
