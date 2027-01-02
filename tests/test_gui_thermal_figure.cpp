// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cli.hpp"
#include "kr/gui_thermal_figure.hpp"
#include "kr/input_sha256.hpp"
#include "kr/thermal_dc.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
using namespace kr;
using Catch::Approx;

std::string read_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.good());
    return std::string(std::istreambuf_iterator<char>(in), {});
}

// Build a realistic multi-MOSFET high-current BMS power-stage test board inspired by
// Libre Solar BMS C1: 6 parallel/back-to-back power MOSFETs (Q1..Q6, Q8), current shunt
// Rshunt, NTC thermistor RT1, heavy copper pours, thermal via arrays, and 2-layer stackup.
ThermalDcBoard make_bms_thermal_board(bool add_void_cutout = false) {
    ThermalDcBoard b;
    b.domain_um = {0.0, 0.0, 60000.0, 40000.0};
    b.stackup = ThermalDcStackup::make_uniform(2, 70.0, 1600.0);  // 2 oz copper, 1.6 mm FR-4
    b.materials.ambient_c = 25.0;
    b.materials.film_coeff_w_m2k = 10.0;

    if (add_void_cutout) {
        b.thermal_outline_um = {{0.0, 0.0}, {60000.0, 0.0}, {60000.0, 40000.0}, {0.0, 40000.0}};
        b.thermal_cutouts_um.push_back(
            {{46000.0, 4000.0}, {56000.0, 4000.0}, {56000.0, 14000.0}, {46000.0, 14000.0}});
    }

    // Power copper pours on F.Cu (layer 0) and B.Cu (layer 1)
    b.pours.push_back({"BAT+", 0,
                       {{4000.0, 6000.0}, {28000.0, 6000.0}, {28000.0, 34000.0}, {4000.0, 34000.0}},
                       {}, "pour_bat_pos"});
    b.pours.push_back({"PACK+", 0,
                       {{30000.0, 6000.0}, {54000.0, 6000.0}, {54000.0, 34000.0}, {30000.0, 34000.0}},
                       {}, "pour_pack_pos"});
    b.pours.push_back({"GND", 1,
                       {{2000.0, 2000.0}, {58000.0, 2000.0}, {58000.0, 38000.0}, {2000.0, 38000.0}},
                       {}, "pour_gnd_bot"});

    // Heavy bus tracks connecting MOSFET bank to shunt
    b.tracks.push_back({"BAT+", 0, {6000.0, 20000.0}, {26000.0, 20000.0}, 3000.0, "tr_bus_in"});
    b.tracks.push_back({"PACK+", 0, {32000.0, 20000.0}, {52000.0, 20000.0}, 3000.0, "tr_bus_out"});

    struct PartSpec {
        const char* ref;
        double cx;
        double cy;
        double w;
        double h;
        double watts;
    };
    const std::vector<PartSpec> parts = {
        {"Q8",     28500.0, 17500.0, 5000.0, 5000.0, 2.60},
        {"Q2",     28500.0, 24500.0, 5000.0, 5000.0, 2.15},
        {"Q4",     21500.0, 17500.0, 5000.0, 5000.0, 1.85},
        {"Q6",     21500.0, 24500.0, 5000.0, 5000.0, 1.70},
        {"Rshunt", 36500.0, 21000.0, 6000.0, 3600.0, 1.25},
        {"RT1",    33500.0, 15000.0, 2000.0, 1600.0, 0.00},
    };

    for (const auto& ps : parts) {
        const Box fp{ps.cx - 0.5 * ps.w, ps.cy - 0.5 * ps.h,
                     ps.cx + 0.5 * ps.w, ps.cy + 0.5 * ps.h};
        CopperPad drain;
        drain.net = (ps.cx < 29000.0) ? "BAT+" : "PACK+";
        drain.ref = ps.ref;
        drain.pin = "1";
        drain.layer = 0;
        drain.center_um = {ps.cx - 0.22 * ps.w, ps.cy};
        drain.shape_um = Shape::rect(fp.x0, fp.y0 + 300.0, ps.cx - 150.0, fp.y1 - 300.0);
        drain.id = std::string(ps.ref) + "_1";
        b.pads.push_back(drain);

        CopperPad src = drain;
        src.pin = "2";
        src.center_um = {ps.cx + 0.22 * ps.w, ps.cy};
        src.shape_um = Shape::rect(ps.cx + 150.0, fp.y0 + 300.0, fp.x1, fp.y1 - 300.0);
        src.id = std::string(ps.ref) + "_2";
        b.pads.push_back(src);

        if (ps.watts > 0.0) {
            b.heat_sources.push_back({ps.ref, 0, fp, ps.watts});
        }
    }

    // Thermal via array stitched around MOSFET bank
    int vid = 0;
    for (int gx = 0; gx < 5; ++gx) {
        for (int gy = 0; gy < 4; ++gy) {
            CopperVia v;
            v.net = "BAT+";
            v.pos_um = {19500.0 + gx * 3500.0, 14500.0 + gy * 4000.0};
            v.diameter_um = 700.0;
            v.drill_um = 350.0;
            v.top_layer = 0;
            v.bot_layer = 1;
            v.id = "tvia_" + std::to_string(vid++);
            b.vias.push_back(v);
        }
    }

    return b;
}

ThermalDcOptions fast_bracket_options() {
    ThermalDcOptions opt;
    opt.cell_size_um = 1500.0;
    opt.compute_bottlenecks = false;
    opt.max_dielectric_sublayers = 0;
    return opt;
}

// Build a minimal valid KiCad 10 .kicad_pcb file with explicit part power properties
// for headless CLI `--thermal-figure-out` testing.
std::string make_test_kicad_pcb_text(bool include_power = true) {
    std::ostringstream o;
    o << "(kicad_pcb (version 20241229) (generator \"hyperroute_test\") (generator_version \"1.0\")\n"
      << "  (general (thickness 1.6))\n"
      << "  (paper \"A4\")\n"
      << "  (layers\n"
      << "    (0 \"F.Cu\" signal)\n"
      << "    (2 \"B.Cu\" signal)\n"
      << "    (5 \"F.SilkS\" user \"F.Silkscreen\")\n"
      << "    (7 \"B.SilkS\" user \"B.Silkscreen\")\n"
      << "    (25 \"Edge.Cuts\" user)\n"
      << "  )\n"
      << "  (setup\n"
      << "    (stackup\n"
      << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.07))\n"
      << "      (layer \"dielectric 1\" (type \"core\") (thickness 1.5) (material \"FR4\") (epsilon_r 4.5))\n"
      << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.07))\n"
      << "    )\n"
      << "  )\n"
      << "  (net 0 \"\")\n"
      << "  (net 1 \"BAT+\")\n"
      << "  (net 2 \"PACK+\")\n"
      << "  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.15) (type solid)) (layer \"Edge.Cuts\"))\n"
      << "  (segment (start 10 15) (end 30 15) (width 2.0) (layer \"F.Cu\") (net 1))\n"
      << "  (via (at 20 15) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\") (net 1))\n";

    auto emit_fp = [&](const char* ref, const char* val, double x, double y, const char* power_prop) {
        o << "  (footprint \"Test:MOSFET\" (layer \"F.Cu\") (at " << x << " " << y << ")\n"
          << "    (property \"Reference\" \"" << ref << "\" (at 0 -3 0) (layer \"F.SilkS\"))\n"
          << "    (property \"Value\" \"" << val << "\" (at 0 3 0) (layer \"F.Fab\"))\n";
        if (include_power && power_prop && power_prop[0] != '\0') {
            o << "    (property \"PowerDissipation\" \"" << power_prop << "\" (at 0 0 0) (layer \"F.Fab\") (hide yes))\n";
        }
        o << "    (fp_rect (start -2.2 -2.2) (end 2.2 2.2) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n"
          << "    (pad \"1\" smd rect (at -1.0 0) (size 1.6 3.0) (layers \"F.Cu\") (net 1 \"BAT+\"))\n"
          << "    (pad \"2\" smd rect (at 1.0 0) (size 1.6 3.0) (layers \"F.Cu\") (net 2 \"PACK+\"))\n"
          << "  )\n";
    };

    emit_fp("Q8", "MOSFET_80V", 18.0, 14.0, "2.5W");
    emit_fp("Q2", "MOSFET_80V", 24.0, 14.0, "2.0W");
    emit_fp("RT1", "NTC_10K", 21.0, 19.5, "");
    o << ")\n";
    return o.str();
}

}  // namespace

TEST_CASE("Paired boundary bracket enforces cool-to-hot monotonicity and byte determinism",
          "[thermal_figure][item1125]") {
    const auto board = make_bms_thermal_board();
    const auto opt = fast_bracket_options();

    const auto b1 = solve_thermal_boundary_bracket(board, opt, 30.0, "Libre Solar BMS C1");
    const auto b2 = solve_thermal_boundary_bracket(board, opt, 30.0, "Libre Solar BMS C1");

    INFO(b1.error);
    REQUIRE(b1.ok);
    REQUIRE(b2.ok);
    CHECK(b1.disclaimer == kThermalDcDisclaimer);
    CHECK(b1.assumptions.disclaimer == kThermalDcDisclaimer);
    CHECK(b1.assumptions.ambient_c == Approx(25.0));
    CHECK(b1.assumptions.load_current_a == Approx(30.0));
    CHECK(b1.assumptions.film_coeff_top_w_m2k == Approx(10.0));
    CHECK(b1.assumptions.cool_film_coeff_bot_w_m2k == Approx(10.0));
    CHECK(b1.assumptions.hot_film_coeff_bot_w_m2k == Approx(0.0));
    CHECK_FALSE(b1.assumptions.heatsink_attached);
    CHECK(b1.assumptions.heatsink_note == "no heatsink");

    // Hot end (insulated underside, h_bot = 0) must be strictly warmer than cool end (h_bot = h_top).
    CHECK(b1.hot_end.max_temp_c > b1.cool_end.max_temp_c + 5.0);
    REQUIRE(b1.parts.size() == 5);
    CHECK(b1.parts.front().ref == "Q8");
    for (const auto& p : b1.parts) {
        CHECK(p.hot_max_temp_c > p.cool_max_temp_c);
        CHECK(p.hot_avg_temp_c > p.cool_avg_temp_c);
        CHECK(p.delta_max_temp_c() > 0.0);
    }

    // Exact byte-identical determinism across repeated runs.
    CHECK(b1.to_json() == b2.to_json());
    CHECK(b1.cool_end.thermal_result.cell_temp_c == b2.cool_end.thermal_result.cell_temp_c);
    CHECK(b1.hot_end.thermal_result.cell_temp_c == b2.hot_end.thermal_result.cell_temp_c);

    // Invalid h_top = 0 without fixed temperature boundaries fails closed.
    auto bad = board;
    bad.materials.film_coeff_w_m2k = 0.0;
    bad.materials.film_coeff_top_w_m2k = 0.0;
    const auto bad_rep = solve_thermal_boundary_bracket(bad, opt);
    CHECK_FALSE(bad_rep.ok);
    CHECK_FALSE(bad_rep.error.empty());
}

TEST_CASE("ROI zoom-box clamping and synchronized Pane (a) to Pane (b) coordinate mapping",
          "[thermal_figure][item1125]") {
    const auto board = make_bms_thermal_board();
    auto bracket = solve_thermal_boundary_bracket(board, fast_bracket_options(), 30.0, "BMS C1");
    REQUIRE(bracket.ok);

    ThermalFigureComposer comp;
    REQUIRE(comp.load(ThermalFigureBoardGeometry::from_thermal_board(board), std::move(bracket)));

    const Box bounds = comp.board_bounds_um();
    // Out-of-bounds and inverted ROI gets normalized and clamped strictly inside board bounds.
    comp.set_roi_um({90000.0, 70000.0, -5000.0, -5000.0});
    Box r = comp.roi_um();
    CHECK(r.x0 >= bounds.x0 - 1e-6);
    CHECK(r.y0 >= bounds.y0 - 1e-6);
    CHECK(r.x1 <= bounds.x1 + 1e-6);
    CHECK(r.y1 <= bounds.y1 + 1e-6);

    // Collapsed zero-size ROI enforces positive minimum span.
    comp.set_roi_um({28000.0, 18000.0, 28000.0, 18000.0});
    r = comp.roi_um();
    CHECK(r.x1 - r.x0 >= 500.0);
    CHECK(r.y1 - r.y0 >= 500.0);

    // Set a known ROI and verify exact round-trip & Pane (a) <-> Pane (b) synchronization.
    comp.set_roi_um({18000.0, 12000.0, 40000.0, 30000.0});
    for (bool bottom : {false, true}) {
        comp.set_bottom_view(bottom);
        const auto map_a = comp.pane_a_map(700.0, 440.0);
        const auto map_b = comp.pane_b_map(760.0, 720.0);
        const Box eff = comp.effective_roi_um(760.0, 720.0);
        const Box roi_a_px = comp.roi_box_in_pane_a_px(700.0, 440.0, 760.0, 720.0);

        // Round-trip world -> px -> world
        const Vec2 probe_w{28500.0, 17500.0};
        const Vec2 pa = map_a.world_to_px(probe_w);
        const Vec2 wa = map_a.px_to_world(pa);
        CHECK(wa.x == Approx(probe_w.x).margin(1e-6));
        CHECK(wa.y == Approx(probe_w.y).margin(1e-6));

        const Vec2 pb = map_b.world_to_px(probe_w);
        const Vec2 wb = map_b.px_to_world(pb);
        CHECK(wb.x == Approx(probe_w.x).margin(1e-6));
        CHECK(wb.y == Approx(probe_w.y).margin(1e-6));

        // Pane (a)'s zoom box corners must map back to the exact world extent of Pane (b).
        const Vec2 a_tl_w = map_a.px_to_world({roi_a_px.x0, roi_a_px.y0});
        const Vec2 a_br_w = map_a.px_to_world({roi_a_px.x1, roi_a_px.y1});
        CHECK(std::min(a_tl_w.x, a_br_w.x) == Approx(eff.x0).margin(1e-4));
        CHECK(std::max(a_tl_w.x, a_br_w.x) == Approx(eff.x1).margin(1e-4));
        CHECK(std::min(a_tl_w.y, a_br_w.y) == Approx(eff.y0).margin(1e-4));
        CHECK(std::max(a_tl_w.y, a_br_w.y) == Approx(eff.y1).margin(1e-4));

        // Probe inside effective ROI must land strictly inside Pane (b).
        CHECK(pb.x >= 0.0);
        CHECK(pb.x <= 760.0);
        CHECK(pb.y >= 0.0);
        CHECK(pb.y <= 720.0);
    }

    // Drag ROI clamped at board edge preserves dimensions.
    comp.set_bottom_view(false);
    const Box before_drag = comp.roi_um();
    comp.drag_roi_um({50000.0, 50000.0});
    const Box after_drag = comp.roi_um();
    CHECK(after_drag.x1 == Approx(bounds.x1).margin(1e-4));
    CHECK(after_drag.y1 == Approx(bounds.y1).margin(1e-4));
    CHECK(after_drag.x1 - after_drag.x0 == Approx(before_drag.x1 - before_drag.x0).margin(1e-4));
}

TEST_CASE("Dense clustered MOSFET callouts place deterministically with zero overlaps",
          "[thermal_figure][item1125]") {
    auto board = make_bms_thermal_board();
    // Add extra tightly clustered hotspots near Q8/Q2 to stress collision avoidance.
    board.heat_sources.push_back({"Q1", 0, {25000.0, 19500.0, 27500.0, 22000.0}, 1.95});
    board.heat_sources.push_back({"Q3", 0, {29500.0, 19500.0, 32000.0, 22000.0}, 1.90});

    auto bracket = solve_thermal_boundary_bracket(board, fast_bracket_options(), 30.0, "Dense Bank");
    REQUIRE(bracket.ok);

    ThermalFigureComposer comp;
    REQUIRE(comp.load(ThermalFigureBoardGeometry::from_thermal_board(board), std::move(bracket)));
    comp.auto_seed_probes(8);
    REQUIRE(comp.probes().size() >= 6);

    const double pw = 760.0;
    const double ph = 720.0;
    const auto b1 = comp.layout_callouts(pw, ph);
    const auto b2 = comp.layout_callouts(pw, ph);
    REQUIRE(b1.size() >= 6);
    REQUIRE(b1.size() == b2.size());

    int peak_count = 0;
    for (std::size_t i = 0; i < b1.size(); ++i) {
        // Exact determinism
        CHECK(b1[i].probe_id == b2[i].probe_id);
        CHECK(b1[i].badge_rect_px.x0 == b2[i].badge_rect_px.x0);
        CHECK(b1[i].badge_rect_px.y0 == b2[i].badge_rect_px.y0);
        CHECK(b1[i].badge_rect_px.x1 == b2[i].badge_rect_px.x1);
        CHECK(b1[i].badge_rect_px.y1 == b2[i].badge_rect_px.y1);

        // Anchor and badge stay cleanly inside Pane (b)
        CHECK(b1[i].anchor_px.x >= 0.0);
        CHECK(b1[i].anchor_px.x <= pw);
        CHECK(b1[i].anchor_px.y >= 0.0);
        CHECK(b1[i].anchor_px.y <= ph);
        CHECK(b1[i].badge_rect_px.x0 >= 0.0);
        CHECK(b1[i].badge_rect_px.y0 >= 0.0);
        CHECK(b1[i].badge_rect_px.x1 <= pw);
        CHECK(b1[i].badge_rect_px.y1 <= ph);
        CHECK(b1[i].leader_pts_px.size() >= 2);
        if (b1[i].is_peak_hotspot) ++peak_count;

        // Zero badge-to-badge overlap across all pairs
        for (std::size_t j = i + 1; j < b1.size(); ++j) {
            const Box& a = b1[i].badge_rect_px;
            const Box& c = b1[j].badge_rect_px;
            const bool overlap = (a.x0 < c.x1) && (a.x1 > c.x0) &&
                                 (a.y0 < c.y1) && (a.y1 > c.y0);
            INFO("Badge " << b1[i].probe_id << " vs " << b1[j].probe_id);
            CHECK_FALSE(overlap);
        }
    }
    CHECK(peak_count == 1);

    // Interactive probe add, badge move, reset, and remove.
    const std::string added = comp.add_probe({33000.0, 22000.0}, "U1", "Driver IC");
    REQUIRE(added == "U1");
    REQUIRE(comp.move_probe_badge("U1", {120.0, 120.0}, pw, ph));
    const auto moved = comp.layout_callouts(pw, ph);
    const auto it = std::find_if(moved.begin(), moved.end(),
                                 [](const PlacedCalloutBadge& b) { return b.probe_id == "U1"; });
    REQUIRE(it != moved.end());
    CHECK(0.5 * (it->badge_rect_px.x0 + it->badge_rect_px.x1) == Approx(120.0).margin(2.0));
    comp.reset_badge_positions();
    REQUIRE(comp.remove_probe("U1"));
    CHECK_FALSE(comp.remove_probe("U1"));
}

TEST_CASE("Colormaps, opacity blending, silkscreen legibility, and transparent board voids",
          "[thermal_figure][item1125]") {
    // Check all four colormaps at key stops.
    const auto tc_low = sample_thermal_colormap(ThermalColormap::ThermalClassic, 0.0);
    const auto tc_high = sample_thermal_colormap(ThermalColormap::ThermalClassic, 1.0);
    CHECK(((tc_low >> 8) & 0xFFu) > ((tc_low >> 16) & 0xFFu));   // Green at low end
    CHECK(((tc_high >> 16) & 0xFFu) > ((tc_high >> 8) & 0xFFu)); // Red at high end

    CHECK(sample_thermal_colormap(ThermalColormap::Inferno, 0.0) == ThermalIrOverlayEngine::inferno(0));
    CHECK(sample_thermal_colormap(ThermalColormap::Inferno, 1.0) == ThermalIrOverlayEngine::inferno(255));

    const auto vir_low = sample_thermal_colormap(ThermalColormap::Viridis, 0.0);
    const auto vir_high = sample_thermal_colormap(ThermalColormap::Viridis, 1.0);
    CHECK((vir_low & 0xFFu) > ((vir_low >> 8) & 0xFFu));
    CHECK(((vir_high >> 16) & 0xFFu) > 220u);
    CHECK(((vir_high >> 8) & 0xFFu) > 210u);

    const auto turbo_mid = sample_thermal_colormap(ThermalColormap::Turbo, 0.5);
    CHECK(((turbo_mid >> 8) & 0xFFu) > 180u);

    // Board with an explicit cutout void: verify void returns nullopt and stays neutral backdrop.
    const auto board = make_bms_thermal_board(/*add_void_cutout=*/true);
    auto bracket = solve_thermal_boundary_bracket(board, fast_bracket_options(), 30.0, "Cutout BMS");
    REQUIRE(bracket.ok);

    ThermalFigureComposer comp;
    REQUIRE(comp.load(ThermalFigureBoardGeometry::from_thermal_board(board), std::move(bracket)));
    CHECK_FALSE(comp.sample_hot_c({51000.0, 9000.0}).has_value());
    CHECK(comp.sample_hot_c({28500.0, 17500.0}).has_value());

    // Opacity 0% vs 100% must differ on heated copper while white silkscreen remains legible.
    comp.set_heatmap_opacity(0.0);
    const auto rgba_0 = comp.render_rgba(960, 640);
    comp.set_heatmap_opacity(1.0);
    const auto rgba_100 = comp.render_rgba(960, 640);
    REQUIRE(rgba_0.size() == 960u * 640u * 4u);
    CHECK(rgba_0 != rgba_100);

    // Count bright white pixels inside Pane (b) (silkscreen + callout outlines) at 100% heatmap opacity.
    int bright_white_in_pane_b = 0;
    for (int y = 100; y < 560; ++y) {
        for (int x = 500; x < 920; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * 960u + static_cast<std::size_t>(x)) * 4u;
            if (rgba_100[idx] >= 240u && rgba_100[idx + 1] >= 240u && rgba_100[idx + 2] >= 240u) {
                ++bright_white_in_pane_b;
            }
        }
    }
    CHECK(bright_white_in_pane_b > 200);
}

TEST_CASE("Table formatting preserves kThermalDcDisclaimer when unvalidated and shows optional user Measured column",
          "[thermal_figure][item1125]") {
    const auto board = make_bms_thermal_board();
    auto bracket = solve_thermal_boundary_bracket(board, fast_bracket_options(), 30.0, "BMS C1");
    REQUIRE(bracket.ok);

    ThermalFigureComposer comp;
    REQUIRE(comp.load(ThermalFigureBoardGeometry::from_thermal_board(board), std::move(bracket)));
    comp.set_locked_scale(OverlayScale{50.0, 100.0});
    CHECK(comp.colorbar_stops().front().label == "50 °C");
    CHECK(comp.colorbar_stops().back().label == "100 °C");

    // Default unvalidated state: no Measured values fabricated, disclaimer always present.
    CHECK_FALSE(comp.has_measured_values());
    CHECK(comp.disclaimer_text() == kThermalDcDisclaimer);
    const auto rows_unmeas = comp.table_rows();
    REQUIRE_FALSE(rows_unmeas.empty());
    for (const auto& r : rows_unmeas) {
        CHECK(r.simulated_range_text.find(" to ") != std::string::npos);
        CHECK(r.simulated_range_text.find("°C") != std::string::npos);
        CHECK_FALSE(r.measured_temp_c.has_value());
        CHECK(r.measured_text.empty());
    }
    const std::string svg_unmeas = comp.export_svg();
    CHECK(svg_unmeas.find(kThermalDcDisclaimer) != std::string::npos);
    CHECK(svg_unmeas.find(">Measured<") == std::string::npos);

    // User supplies a real bench reading for Q8: Measured column appears without fabricating other rows.
    REQUIRE(comp.set_probe_measured("Q8", 95.0));
    CHECK(comp.has_measured_values());
    CHECK(comp.disclaimer_text().find(kThermalDcDisclaimer) != std::string::npos);
    const auto rows_meas = comp.table_rows();
    const auto q8_it = std::find_if(rows_meas.begin(), rows_meas.end(),
                                    [](const ThermalBracketTableRow& r) { return r.probe_id == "Q8"; });
    REQUIRE(q8_it != rows_meas.end());
    CHECK(q8_it->measured_text == "95 °C");
    for (const auto& r : rows_meas) {
        if (r.probe_id != "Q8") CHECK(r.measured_text.empty());
    }
    const std::string svg_meas = comp.export_svg();
    CHECK(svg_meas.find(">Measured<") != std::string::npos);
    CHECK(svg_meas.find("95 °C") != std::string::npos);
}

TEST_CASE("Deterministic SVG, PNG, and PDF exports produce valid headers and identical SHA-256",
          "[thermal_figure][item1125]") {
    const auto board = make_bms_thermal_board();
    auto bracket = solve_thermal_boundary_bracket(board, fast_bracket_options(), 30.0, "Libre Solar BMS C1");
    REQUIRE(bracket.ok);

    ThermalFigureComposer comp;
    REQUIRE(comp.load(ThermalFigureBoardGeometry::from_thermal_board(board), std::move(bracket)));
    comp.set_colormap(ThermalColormap::ThermalClassic);
    comp.set_mode(ThermalFigureMode::HotEnd);

    const fs::path tmp = fs::temp_directory_path() / "hr_item1125_exports";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    const fs::path svg1 = tmp / "fig1.svg", svg2 = tmp / "fig2.svg";
    const fs::path png1 = tmp / "fig1.png", png2 = tmp / "fig2.png";
    const fs::path pdf1 = tmp / "fig1.pdf", pdf2 = tmp / "fig2.pdf";
    std::string err;

    REQUIRE(comp.export_by_extension(svg1.string(), err, 1280, 840));
    REQUIRE(comp.export_by_extension(svg2.string(), err, 1280, 840));
    REQUIRE(comp.export_by_extension(png1.string(), err, 1280, 840));
    REQUIRE(comp.export_by_extension(png2.string(), err, 1280, 840));
    REQUIRE(comp.export_by_extension(pdf1.string(), err, 1280, 840));
    REQUIRE(comp.export_by_extension(pdf2.string(), err, 1280, 840));

    const std::string b_svg1 = read_bytes(svg1);
    const std::string b_svg2 = read_bytes(svg2);
    CHECK(b_svg1.starts_with("<svg "));
    CHECK(b_svg1.find("(a) Top view") != std::string::npos);
    CHECK(b_svg1.find("(b) PCB view") != std::string::npos);
    CHECK(b_svg1.find("id=\"roi-box\"") != std::string::npos);
    CHECK(b_svg1.find("id=\"callouts\"") != std::string::npos);
    CHECK(b_svg1.find("id=\"bracket-table\"") != std::string::npos);
    CHECK(input_sha256(b_svg1) == input_sha256(b_svg2));

    const std::string b_png1 = read_bytes(png1);
    const std::string b_png2 = read_bytes(png2);
    REQUIRE(b_png1.size() > 10000u);
    CHECK(static_cast<unsigned char>(b_png1[0]) == 0x89u);
    CHECK(b_png1.substr(1, 3) == "PNG");
    CHECK(input_sha256(b_png1) == input_sha256(b_png2));

    const std::string b_pdf1 = read_bytes(pdf1);
    const std::string b_pdf2 = read_bytes(pdf2);
    REQUIRE(b_pdf1.size() > 5000u);
    CHECK(b_pdf1.starts_with("%PDF-1.4\n"));
    CHECK(b_pdf1.rfind("%%EOF") != std::string::npos);
    CHECK(b_pdf1.find("\\(a\\) Top view") != std::string::npos);
    CHECK(b_pdf1.find("\\(b\\) PCB view") != std::string::npos);
    CHECK(input_sha256(b_pdf1) == input_sha256(b_pdf2));

    // Reject unknown extension cleanly.
    CHECK_FALSE(comp.export_by_extension((tmp / "bad.bmp").string(), err));
    CHECK(err.find("unsupported") != std::string::npos);

    fs::remove_all(tmp, ec);
}

TEST_CASE("Headless CLI --thermal-figure-out exports deterministic SVG, PNG, and PDF",
          "[thermal_figure][item1125][cli]") {
    const fs::path tmp = fs::temp_directory_path() / "hr_item1125_cli";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    const fs::path pcb_path = tmp / "bms_stage.kicad_pcb";
    {
        std::ofstream f(pcb_path, std::ios::binary);
        f << make_test_kicad_pcb_text(true);
    }

    const fs::path svg_a = tmp / "cli_a.svg";
    const fs::path svg_b = tmp / "cli_b.svg";
    const fs::path png_a = tmp / "cli_a.png";
    const fs::path pdf_a = tmp / "cli_a.pdf";
    const fs::path rep_json = tmp / "bracket.json";

    auto run = [](const std::vector<std::string>& args, std::string& out_s, std::string& err_s) {
        std::ostringstream out, err;
        const int rc = run_cli(args, out, err);
        out_s = out.str();
        err_s = err.str();
        return rc;
    };

    std::string out_s, err_s;
    REQUIRE(run({"--pcb-in", pcb_path.string(), "--thermal-figure-out", svg_a.string(),
                 "--report", rep_json.string()}, out_s, err_s) == 0);
    INFO(err_s);
    REQUIRE(run({"--pcb-in", pcb_path.string(), "--thermal-figure-out", svg_b.string()},
                out_s, err_s) == 0);
    REQUIRE(run({"--pcb-in", pcb_path.string(), "--thermal-figure-out", png_a.string()},
                out_s, err_s) == 0);
    REQUIRE(run({"--pcb-in", pcb_path.string(), "--thermal-figure-out", pdf_a.string()},
                out_s, err_s) == 0);

    CHECK(input_sha256(read_bytes(svg_a)) == input_sha256(read_bytes(svg_b)));
    const std::string png_bytes = read_bytes(png_a);
    REQUIRE(png_bytes.size() > 10000u);
    CHECK(png_bytes.substr(1, 3) == "PNG");
    const std::string pdf_bytes = read_bytes(pdf_a);
    CHECK(pdf_bytes.starts_with("%PDF-1.4\n"));
    CHECK(pdf_bytes.rfind("%%EOF") != std::string::npos);

    const std::string rep_text = read_bytes(rep_json);
    CHECK(rep_text.find(kThermalDcDisclaimer) != std::string::npos);
    CHECK(rep_text.find("\"Q8\"") != std::string::npos);

    // Reject unsupported extension with usage error (64).
    CHECK(run({"--pcb-in", pcb_path.string(), "--thermal-figure-out", (tmp / "x.jpg").string()},
              out_s, err_s) == 64);

    // Reject board without heat sources cleanly.
    const fs::path unpowered = tmp / "unpowered.kicad_pcb";
    {
        std::ofstream f(unpowered, std::ios::binary);
        f << make_test_kicad_pcb_text(false);
    }
    CHECK(run({"--pcb-in", unpowered.string(), "--thermal-figure-out", (tmp / "fail.svg").string()},
              out_s, err_s) != 0);
    CHECK_FALSE(fs::exists(tmp / "fail.svg"));

    fs::remove_all(tmp, ec);
}
