// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "kr/gui_quick_view.hpp"
#include "kr/gui_layer_grid.hpp"
#include "kr/gui_xray_view.hpp"

namespace fs = std::filesystem;

namespace {

constexpr const char* kSyntheticBoardPcb = R"pcb((kicad_pcb
  (version 20240108)
  (generator "pcbnew")
  (layers
    (0 "F.Cu" signal)
    (1 "In1.Cu" signal)
    (2 "In2.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 1" (type "prepreg") (thickness 0.2))
      (layer "In1.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 2" (type "core") (thickness 1.0))
      (layer "In2.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 3" (type "prepreg") (thickness 0.2))
      (layer "B.Cu" (type "copper") (thickness 0.035))
    )
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "SIG")
  (gr_rect (start 10 20) (end 60 50) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
  (footprint "Package_QFP:TQFP-32" (layer "F.Cu") (at 35 35)
    (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
    (property "Value" "MCU" (at 0 0 0) (layer "F.Fab"))
    (fp_rect (start -4 -4) (end 4 4) (layer "F.CrtYd"))
    (pad "1" smd rect (at -3 -2) (size 1.2 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "GND"))
    (pad "2" smd rect (at 3 2) (size 1.2 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "SIG"))
  )
  (footprint "Connector_PinHeader_2.54mm:PinHeader_1x02" (layer "F.Cu") (at 18 35)
    (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))
    (property "Value" "HDR2" (at 0 0 0) (layer "F.Fab"))
    (pad "1" thru_hole circle (at 0 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 1 "GND"))
    (pad "2" thru_hole oval (at 0 2.54) (size 3.0 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 2 "SIG"))
  )
  (footprint "Resistor_SMD:R_0603" (layer "B.Cu") (at 48 35 90)
    (property "Reference" "R1" (at 0 0 0) (layer "B.SilkS"))
    (property "Value" "10k" (at 0 0 0) (layer "B.Fab"))
    (fp_line (start -1 -0.5) (end 1 0.5) (layer "B.Fab"))
    (pad "1" smd roundrect (at -0.8 0 90) (size 0.8 0.9) (roundrect_rratio 0.25) (layers "B.Cu") (net 1 "GND"))
    (pad "2" smd roundrect (at 0.8 0 90) (size 0.8 0.9) (roundrect_rratio 0.25) (layers "B.Cu") (net 2 "SIG"))
  )
  (footprint "Capacitor_SMD:C_0603" (layer "F.Cu") (at 44 26 45)
    (property "Reference" "C1" (at 0 0 0) (layer "F.SilkS"))
    (property "Value" "100n" (at 0 0 0) (layer "F.Fab"))
    (fp_circle (center 0 0) (end 1.0 0) (layer "F.CrtYd"))
    (pad "1" smd rect (at -0.7 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "GND"))
  )
  (footprint "MountingHole:MountingHole_3.2mm" (layer "F.Cu") (at 14 24)
    (property "Reference" "H1" (at 0 0 0) (layer "F.SilkS"))
    (property "Value" "MH" (at 0 0 0) (layer "F.Fab"))
    (pad "1" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask"))
  )
  (segment (start 18 35) (end 32 33) (width 0.25) (layer "F.Cu") (net 1))
  (segment (start 18 37.54) (end 38 37) (width 0.25) (layer "In1.Cu") (net 2))
  (segment (start 38 37) (end 48 35.8) (width 0.25) (layer "B.Cu") (net 2))
  (arc (start 32 33) (mid 35 30) (end 38 33) (width 0.25) (layer "F.Cu") (net 1))
  (via (at 38 37) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))
)
)pcb";

constexpr const char* kMalformedCourtyardPcb = R"pcb((kicad_pcb
  (version 20240108)
  (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (gr_rect (start 10 20) (end 60 50) (layer "Edge.Cuts"))
  (footprint "Package_QFP:TQFP-32" (layer "F.Cu") (at 35 35)
    (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
    (fp_rect (start invalid -4) (end 4 4) (layer "F.CrtYd"))
    (pad "1" smd rect (at -3 -2) (size 1.2 0.6) (layers "F.Cu"))
  )
)
)pcb";

constexpr const char* kRotatedPartPcb = R"pcb((kicad_pcb
  (version 20240108)
  (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (gr_rect (start 10 20) (end 60 50) (layer "Edge.Cuts"))
  (footprint "Package_QFP:TQFP-32" (layer "F.Cu") (at 35 35 45)
    (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
    (fp_rect (start -4 -4) (end 4 4) (layer "F.CrtYd"))
    (pad "1" smd rect (at -3 -2) (size 1.2 0.6) (layers "F.Cu"))
  )
  (footprint "Capacitor_SMD:C_0603" (layer "F.Cu") (at 20 30 45)
    (property "Reference" "C2" (at 0 0 0) (layer "F.SilkS"))
    (fp_circle (center 2 0) (end 3 0) (layer "F.CrtYd"))
  )
  (footprint "Connector_PinHeader_2.54mm:PinHeader_1x02" (layer "F.Cu") (at 18 35)
    (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" thru_hole circle (at 0 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask"))
    (pad "2" thru_hole oval (at 0 2.54) (size 3.0 1.7) (drill 1.0) (layers "*.Cu" "*.Mask"))
  )
)
)pcb";

fs::path make_temp_dir(const std::string& suffix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path dir = fs::temp_directory_path() / ("kr_gui_quick_" + suffix + "_" + std::to_string(stamp));
    fs::create_directories(dir);
    return dir;
}

void write_text(const fs::path& path, const char* content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out << content;
}

}  // namespace

TEST_CASE("Quick View loads .kicad_pcb geometry, stackup, counts, and rejects malformed inputs cleanly", "[gui_quick_view]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(kSyntheticBoardPcb, "demo.kicad_pcb", scene, err));
    CHECK(err.empty());
    CHECK(scene.loaded);
    CHECK(scene.file_name == "demo.kicad_pcb");
    CHECK(scene.width_mm() == Catch::Approx(50.0).margin(0.5));
    CHECK(scene.height_mm() == Catch::Approx(30.0).margin(0.5));
    CHECK(scene.center_x_mm() == Catch::Approx(35.0).margin(0.5));
    CHECK(scene.center_y_mm() == Catch::Approx(35.0).margin(0.5));
    CHECK(scene.board_thickness_mm == Catch::Approx(1.54).margin(0.1));
    CHECK(scene.layer_count == 4);
    CHECK(scene.copper_layers.size() == 4);
    CHECK(scene.copper_layers.front() == "F.Cu");
    CHECK(scene.copper_layers.back() == "B.Cu");
    CHECK(scene.component_count == 5);
    CHECK(scene.pad_count == 8);
    CHECK(scene.track_count == 4);   // 3 segments + 1 arc
    CHECK(scene.tracks.size() > 4);  // arc expands to chords
    CHECK(scene.via_count == 1);
    CHECK(scene.net_count == 2);
    CHECK(!scene.outline_polygons_mm.empty());
    CHECK(!scene.outline_edges_mm.empty());

    // Malformed courtyard coordinate must be caught cleanly (never crash), leave scene unloaded,
    // and allow opening a valid board immediately afterward.
    const fs::path tmp = make_temp_dir("io");
    const fs::path malformed_path = tmp / "malformed.kicad_pcb";
    const fs::path valid_path = tmp / "board.kicad_pcb";
    write_text(malformed_path, kMalformedCourtyardPcb);
    write_text(valid_path, kSyntheticBoardPcb);

    kr::GuiQuickBoardScene bad = scene;  // pre-populated to ensure error clears incomplete state
    CHECK(!kr::gui_load_quick_board_text(kMalformedCourtyardPcb, "malformed.kicad_pcb", bad, err));
    CHECK(!bad.loaded);
    CHECK(!err.empty());

    bad = scene;
    CHECK(!kr::gui_load_quick_board_file(malformed_path.string(), bad, err));
    CHECK(!bad.loaded);
    CHECK(!err.empty());

    // Next valid board opens cleanly.
    kr::GuiQuickBoardScene from_file;
    REQUIRE(kr::gui_load_quick_board_file(valid_path.string(), from_file, err));
    CHECK(from_file.loaded);
    CHECK(from_file.file_path == valid_path.string());
    CHECK(from_file.file_name == "board.kicad_pcb");
    CHECK(from_file.component_count == 5);

    CHECK(!kr::gui_load_quick_board_file("", bad, err));
    CHECK(!err.empty());
    CHECK(!kr::gui_load_quick_board_file((tmp / "does_not_exist.kicad_pcb").string(), bad, err));
    CHECK(!err.empty());
    CHECK(!kr::gui_load_quick_board_text("(not_a_pcb", "broken.kicad_pcb", bad, err));
    CHECK(!err.empty());
    CHECK(!bad.loaded);

    // Minimal board without Edge.Cuts or stackup still synthesizes safe defaults and bounds.
    kr::GuiQuickBoardScene minimal;
    REQUIRE(kr::gui_load_quick_board_text(
        "(kicad_pcb (version 20240108) (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal)))",
        "empty.kicad_pcb", minimal, err));
    CHECK(minimal.loaded);
    CHECK(minimal.board_thickness_mm == Catch::Approx(1.6));
    CHECK(!minimal.outline_polygons_mm.empty());
    CHECK(!minimal.outline_edges_mm.empty());

    std::error_code ec;
    fs::remove_all(tmp, ec);
}

TEST_CASE("Quick View rotated fp_rect, fp_circle, and distinct pad shapes preserve exact geometry", "[gui_quick_view]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(kRotatedPartPcb, "rotated.kicad_pcb", scene, err));
    REQUIRE(scene.parts.size() == 3);

    // U1: 8 mm square rotated 45 deg => 8 * sqrt(2) = 11.3137 mm bounding width & height.
    const auto* u1 = &scene.parts[0];
    REQUIRE(u1->ref == "U1");
    CHECK((u1->max_x - u1->min_x) == Catch::Approx(8.0 * std::sqrt(2.0)).margin(0.02));
    CHECK((u1->max_y - u1->min_y) == Catch::Approx(8.0 * std::sqrt(2.0)).margin(0.02));

    // C2: 1 mm radius circle centered at local (2, 0) rotated 45 deg => 2.0 mm x 2.0 mm box.
    const auto* c2 = &scene.parts[1];
    REQUIRE(c2->ref == "C2");
    CHECK((c2->max_x - c2->min_x) == Catch::Approx(2.0f).margin(0.02f));
    CHECK((c2->max_y - c2->min_y) == Catch::Approx(2.0f).margin(0.02f));

    // J1 pad 2 is a 3.0 x 1.7 mm oval (stadium), NOT a 3.0 mm circle.
    REQUIRE(scene.pads.size() == 3);
    const auto& oval_pad = scene.pads[2];
    CHECK(oval_pad.shape == kr::GuiPadShape::Oval);
    const auto oval_pts = kr::gui_pad_outline_world_mm(oval_pad);
    REQUIRE(oval_pts.size() >= 12);
    float min_x = oval_pts[0].x, max_x = oval_pts[0].x;
    float min_y = oval_pts[0].y, max_y = oval_pts[0].y;
    for (const auto& pt : oval_pts) {
        min_x = std::min(min_x, pt.x);
        max_x = std::max(max_x, pt.x);
        min_y = std::min(min_y, pt.y);
        max_y = std::max(max_y, pt.y);
    }
    CHECK((max_x - min_x) == Catch::Approx(3.0f).margin(0.02f));
    CHECK((max_y - min_y) == Catch::Approx(1.7f).margin(0.02f));

    // Check vertical oval, rotated oval (90 deg), roundrect, rect, circle, and trapezoid outlines.
    auto bbox_dims = [](const std::vector<kr::GuiVec2>& pts) -> std::pair<float, float> {
        float x0 = pts[0].x, x1 = pts[0].x, y0 = pts[0].y, y1 = pts[0].y;
        for (const auto& p : pts) {
            x0 = std::min(x0, p.x); x1 = std::max(x1, p.x);
            y0 = std::min(y0, p.y); y1 = std::max(y1, p.y);
        }
        return {x1 - x0, y1 - y0};
    };

    kr::GuiQuickPad p_voval{10.0f, 10.0f, 1.4f, 3.2f, 0.0f, 0.0f, 0.25f, 0, false, kr::GuiPadShape::Oval, "J"};
    auto [vw, vh] = bbox_dims(kr::gui_pad_outline_world_mm(p_voval));
    CHECK(vw == Catch::Approx(1.4f).margin(0.02f));
    CHECK(vh == Catch::Approx(3.2f).margin(0.02f));

    kr::GuiQuickPad p_oval90{10.0f, 10.0f, 3.0f, 1.7f, 90.0f, 0.0f, 0.25f, 0, false, kr::GuiPadShape::Oval, "J"};
    auto [ow90, oh90] = bbox_dims(kr::gui_pad_outline_world_mm(p_oval90));
    CHECK(ow90 == Catch::Approx(1.7f).margin(0.02f));
    CHECK(oh90 == Catch::Approx(3.0f).margin(0.02f));

    kr::GuiQuickPad p_rr{5.0f, 5.0f, 2.0f, 1.0f, 90.0f, 0.0f, 0.25f, 0, false, kr::GuiPadShape::RoundRect, "R"};
    const auto rr_pts = kr::gui_pad_outline_world_mm(p_rr);
    CHECK(rr_pts.size() == 16);
    auto [rrw, rrh] = bbox_dims(rr_pts);
    CHECK(rrw == Catch::Approx(1.0f).margin(0.02f));
    CHECK(rrh == Catch::Approx(2.0f).margin(0.02f));

    kr::GuiQuickPad p_circ{0.0f, 0.0f, 2.0f, 2.0f, 0.0f, 0.0f, 0.25f, 0, false, kr::GuiPadShape::Circle, "P"};
    CHECK(kr::gui_pad_outline_world_mm(p_circ).size() == 16);

    kr::GuiQuickPad p_trap{0.0f, 0.0f, 2.0f, 1.0f, 0.0f, 0.0f, 0.25f, 0, false, kr::GuiPadShape::Trapezoid, "T"};
    CHECK(kr::gui_pad_outline_world_mm(p_trap).size() == 4);

    // 3D draw list includes both the rotated U1 component box and oval pad polygon.
    kr::GuiLayerFilter filter;
    filter.reset_for_scene(scene);
    kr::GuiCamera3D cam;
    cam.fit(scene, kr::GuiCamera3DPreset::Top, 600.0f, 600.0f);
    const auto items = kr::gui_build_3d_scene_items(scene, filter, cam, 0.0f, 0.0f, 600.0f, 600.0f);
    int part_polys = 0;
    int pad_polys = 0;
    for (const auto& item : items) {
        if (item.kind == kr::GuiQuick3DDrawItem::Kind::Poly && item.bucket == 70) ++part_polys;
        if (item.kind == kr::GuiQuick3DDrawItem::Kind::Poly && item.bucket == 60) ++pad_polys;
    }
    CHECK(part_polys >= 2);  // U1 and C2 top faces rendered
    CHECK(pad_polys == 3);   // all 3 pads rendered as true polygons
}

TEST_CASE("Quick View board sync keeps --pcb-in, --pcb-out, route args, and viewer synchronized", "[gui_quick_view]") {
    const fs::path tmp = make_temp_dir("sync");
    const fs::path board_a = tmp / "dir_a" / "A.kicad_pcb";
    const fs::path board_b = tmp / "dir_b" / "B.kicad_pcb";
    const fs::path bad_board = tmp / "dir_c" / "malformed.kicad_pcb";
    write_text(board_a, kSyntheticBoardPcb);
    write_text(board_b, kRotatedPartPcb);
    write_text(bad_board, kMalformedCourtyardPcb);

    kr::GuiOptionState opt;
    kr::GuiQuickBoardScene scene;
    kr::GuiLayerFilter filter;
    kr::GuiQuickBoardSync sync;

    // 1. Open A in dir_a -> default output is dir_a/A.routed.kicad_pcb.
    REQUIRE(kr::gui_quick_open_board(board_a.string(), opt, scene, filter, sync));
    CHECK(scene.file_path == board_a.string());
    CHECK(opt.value("pcb_in").str_val == board_a.string());
    CHECK(opt.value("pcb_out").str_val == kr::gui_default_routed_pcb_path(board_a.string()));

    std::vector<std::string> args;
    std::string err;
    REQUIRE(kr::gui_quick_build_route_args(opt, scene, sync, args, err));
    CHECK(args == std::vector<std::string>{
        "--pcb-in", board_a.string(), "--pcb-out", kr::gui_default_routed_pcb_path(board_a.string()),
        "--autoroute", "--progress"});
    REQUIRE(kr::gui_quick_build_webgl_args(opt, scene, sync, args, err));
    CHECK(args == std::vector<std::string>{"--live-board", board_a.string()});

    REQUIRE(kr::gui_quick_build_route_args(opt, scene, sync, args, err));
    const auto existing = fs::path(args.at(3));
    REQUIRE((std::ofstream(existing) << "previous").good());
    opt.mutable_value("only_nets").list_val = {"VCC", "GND"};
    REQUIRE(kr::gui_quick_build_route_args(opt, scene, sync, args, err));
    CHECK(args[3] != existing.string());
    CHECK_FALSE(fs::exists(args[3]));
    CHECK(std::vector<std::string>(args.begin() + 6, args.end()) ==
          std::vector<std::string>{"--only-nets", "VCC", "--only-nets", "GND"});
    opt.reset_option("only_nets");
    fs::remove(existing);

    // 2. Open Another -> B in dir_b must NOT reuse A.routed.kicad_pcb!
    REQUIRE(kr::gui_quick_open_board(board_b.string(), opt, scene, filter, sync));
    CHECK(scene.file_path == board_b.string());
    CHECK(opt.value("pcb_in").str_val == board_b.string());
    CHECK(opt.value("pcb_out").str_val == kr::gui_default_routed_pcb_path(board_b.string()));
    REQUIRE(kr::gui_quick_build_route_args(opt, scene, sync, args, err));
    CHECK(args[1] == board_b.string());
    CHECK(args[3] == kr::gui_default_routed_pcb_path(board_b.string()));

    // 3. Explicit custom output for B is preserved when routing B, then cleared when switching back to A.
    const std::string custom_b_out = (tmp / "custom" / "B_final.kicad_pcb").string();
    opt.set_string("pcb_out", custom_b_out);
    REQUIRE(kr::gui_quick_build_route_args(opt, scene, sync, args, err));
    CHECK(args[3] == custom_b_out);

    REQUIRE(kr::gui_quick_open_board(board_a.string(), opt, scene, filter, sync));
    CHECK(opt.value("pcb_out").str_val == kr::gui_default_routed_pcb_path(board_a.string()));

    // 4. All Options edit of --pcb-in to B -> sync updates scene, --pcb-out, route args, and WebGL viewer.
    opt.set_string("pcb_in", board_b.string());
    bool changed = false;
    REQUIRE(kr::gui_quick_sync_from_options(opt, scene, filter, sync, &changed));
    CHECK(changed);
    CHECK(scene.file_path == board_b.string());
    CHECK(opt.value("pcb_out").str_val == kr::gui_default_routed_pcb_path(board_b.string()));
    REQUIRE(kr::gui_quick_build_route_args(opt, scene, sync, args, err));
    CHECK(args[1] == board_b.string());
    CHECK(args[3] == kr::gui_default_routed_pcb_path(board_b.string()));
    REQUIRE(kr::gui_quick_build_webgl_args(opt, scene, sync, args, err));
    CHECK(args == std::vector<std::string>{"--live-board", board_b.string()});

    // 5. All Options edit setting BOTH --pcb-in and a custom --pcb-out preserves the custom output.
    const std::string custom_a_out = (tmp / "custom" / "A_custom.kicad_pcb").string();
    opt.set_string("pcb_in", board_a.string());
    opt.set_string("pcb_out", custom_a_out);
    REQUIRE(kr::gui_quick_sync_from_options(opt, scene, filter, sync, &changed));
    CHECK(changed);
    CHECK(scene.file_path == board_a.string());
    CHECK(opt.value("pcb_out").str_val == custom_a_out);
    REQUIRE(kr::gui_quick_build_route_args(opt, scene, sync, args, err));
    CHECK(args[1] == board_a.string());
    CHECK(args[3] == custom_a_out);

    // 6. Malformed board set via All Options blocks both routing and WebGL viewer.
    opt.set_string("pcb_in", bad_board.string());
    CHECK(!kr::gui_quick_sync_from_options(opt, scene, filter, sync, &changed));
    CHECK(changed);
    CHECK(!scene.loaded);
    CHECK(sync.load_failed);
    CHECK(!kr::gui_quick_build_route_args(opt, scene, sync, args, err));
    CHECK(!err.empty());
    CHECK(!kr::gui_quick_build_webgl_args(opt, scene, sync, args, err));
    CHECK(!err.empty());

    // 7. Preset change and Reset clear stale preview and refuse routing cleanly.
    REQUIRE(kr::gui_quick_open_board(board_a.string(), opt, scene, filter, sync));
    CHECK(scene.loaded);
    REQUIRE(opt.apply_preset("default_route"));
    REQUIRE(kr::gui_quick_sync_from_options(opt, scene, filter, sync, &changed));
    CHECK(changed);
    CHECK(!scene.loaded);
    CHECK(!kr::gui_quick_build_route_args(opt, scene, sync, args, err));

    REQUIRE(kr::gui_quick_open_board(board_a.string(), opt, scene, filter, sync));
    opt.reset_all();
    REQUIRE(kr::gui_quick_sync_from_options(opt, scene, filter, sync, &changed));
    CHECK(changed);
    CHECK(!scene.loaded);
    CHECK(!kr::gui_quick_build_webgl_args(opt, scene, sync, args, err));

    // 8. Refuses routing when --pcb-out equals --pcb-in.
    REQUIRE(kr::gui_quick_open_board(board_a.string(), opt, scene, filter, sync));
    opt.set_string("pcb_out", board_a.string());
    CHECK(!kr::gui_quick_build_route_args(opt, scene, sync, args, err));

    std::error_code ec;
    fs::remove_all(tmp, ec);
}

TEST_CASE("Quick View 2D camera fit, pan, zoom, and layer filtering are exact", "[gui_quick_view]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(kSyntheticBoardPcb, "demo.kicad_pcb", scene, err));

    kr::GuiLayerFilter filter;
    filter.reset_for_scene(scene);
    REQUIRE(filter.copper_visible.size() == 4);
    CHECK(filter.is_copper_visible(0));
    CHECK(filter.is_copper_visible(3));
    CHECK(filter.is_copper_visible(99));
    filter.copper_visible[1] = false;
    CHECK(!filter.is_copper_visible(1));

    const auto c_front = kr::gui_copper_layer_color("F.Cu", 0);
    const auto c_back = kr::gui_copper_layer_color("B.Cu", 3);
    const auto c_inner = kr::gui_copper_layer_color("In1.Cu", 1);
    CHECK(c_front.r > c_front.b);
    CHECK(c_back.b > c_back.r);
    CHECK(c_inner.a > 0);

    kr::GuiCamera2D cam;
    cam.fit(scene, 600.0f, 400.0f);
    CHECK(cam.center_x_mm == Catch::Approx(scene.center_x_mm()));
    CHECK(cam.center_y_mm == Catch::Approx(scene.center_y_mm()));
    CHECK(cam.px_per_mm > 1.0f);

    const kr::GuiVec2 scr = cam.world_to_screen(22.5f, 31.0f, 100.0f, 50.0f, 600.0f, 400.0f);
    const kr::GuiVec2 back = cam.screen_to_world(scr.x, scr.y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(back.x == Catch::Approx(22.5f).margin(1e-3f));
    CHECK(back.y == Catch::Approx(31.0f).margin(1e-3f));

    const float cursor_x = 260.0f;
    const float cursor_y = 180.0f;
    const kr::GuiVec2 world_before = cam.screen_to_world(cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    cam.zoom_at_screen(1.5f, cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    const kr::GuiVec2 world_after = cam.screen_to_world(cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(world_after.x == Catch::Approx(world_before.x).margin(1e-3f));
    CHECK(world_after.y == Catch::Approx(world_before.y).margin(1e-3f));

    const float scale_before = cam.px_per_mm;
    cam.zoom_at_screen(0.0f, cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    cam.zoom_at_screen(-2.0f, cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    cam.zoom_at_screen(std::numeric_limits<float>::quiet_NaN(), cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(cam.px_per_mm == Catch::Approx(scale_before));

    const float cx0 = cam.center_x_mm;
    const float cy0 = cam.center_y_mm;
    cam.pan_pixels(40.0f, -20.0f);
    CHECK(cam.center_x_mm < cx0);
    CHECK(cam.center_y_mm > cy0);
}

TEST_CASE("Quick View 3D fit constrains both viewport axes and near-plane clips tilted close-ups", "[gui_quick_view]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(kSyntheticBoardPcb, "demo.kicad_pcb", scene, err));

    kr::GuiLayerFilter filter;
    filter.reset_for_scene(scene);

    // Test narrow (300x600) and wide (800x300) viewports across all 3 camera presets.
    const std::pair<float, float> viewports[] = {{300.0f, 600.0f}, {800.0f, 300.0f}, {640.0f, 480.0f}};
    for (const auto& [vw, vh] : viewports) {
        for (auto preset : {kr::GuiCamera3DPreset::Iso, kr::GuiCamera3DPreset::Top, kr::GuiCamera3DPreset::Bottom}) {
            kr::GuiCamera3D cam;
            cam.fit(scene, preset, vw, vh);
            for (double bx : {scene.min_x_mm, scene.max_x_mm}) {
                for (double by : {scene.min_y_mm, scene.max_y_mm}) {
                    const auto p = cam.project(static_cast<float>(bx), static_cast<float>(by), 0.0f, 0.0f, 0.0f, vw, vh);
                    REQUIRE(p.visible);
                    CHECK(p.sx >= 0.0f);
                    CHECK(p.sx <= vw);
                    CHECK(p.sy >= 0.0f);
                    CHECK(p.sy <= vh);
                }
            }
            const auto items = kr::gui_build_3d_scene_items(scene, filter, cam, 0.0f, 0.0f, vw, vh);
            REQUIRE(!items.empty());
            for (std::size_t i = 1; i < items.size(); ++i) {
                CHECK(items[i - 1].bucket <= items[i].bucket);
                if (items[i - 1].bucket == items[i].bucket) {
                    CHECK(items[i - 1].depth >= items[i].depth - 1e-4f);
                }
            }
        }
    }

    // Close-up tilted zoom where near corners of the substrate cross behind the near plane:
    // near-plane clipping must preserve the visible substrate polygon and tracks.
    kr::GuiCamera3D closeup;
    closeup.fit(scene, kr::GuiCamera3DPreset::Iso, 600.0f, 400.0f);
    closeup.pitch_deg = 20.0f;
    closeup.distance_mm = 12.0f;  // closer than half the 50 mm board width!
    // Verify at least one substrate corner is actually behind the near plane.
    bool any_behind = false;
    for (const auto& pt : scene.outline_polygons_mm.front()) {
        if (!closeup.project(pt.x, pt.y, 0.8f, 0.0f, 0.0f, 600.0f, 400.0f).visible) {
            any_behind = true;
        }
    }
    REQUIRE(any_behind);

    const auto close_items = kr::gui_build_3d_scene_items(scene, filter, closeup, 0.0f, 0.0f, 600.0f, 400.0f);
    int substrate_polys = 0;
    for (const auto& item : close_items) {
        if (item.kind == kr::GuiQuick3DDrawItem::Kind::Poly && (item.bucket == 40 || item.bucket == 30)) {
            ++substrate_polys;
        }
    }
    CHECK(substrate_polys >= 1);

    // Orbit, pan, zoom controls and layer visibility toggles.
    kr::GuiCamera3D cam;
    cam.fit(scene, kr::GuiCamera3DPreset::Iso, 640.0f, 480.0f);
    cam.orbit_pixels(120.0f, 500.0f);
    CHECK(cam.pitch_deg == Catch::Approx(89.0f));
    cam.orbit_pixels(-900.0f, -1000.0f);
    CHECK(cam.pitch_deg == Catch::Approx(-89.0f));
    CHECK(cam.yaw_deg >= -180.0f);
    CHECK(cam.yaw_deg <= 180.0f);

    const float dist0 = cam.distance_mm;
    cam.zoom_factor(2.0f);
    CHECK(cam.distance_mm < dist0);
    cam.zoom_factor(0.0f);
    cam.pan_pixels(25.0f, -15.0f, 480.0f);

    cam.fit(scene, kr::GuiCamera3DPreset::Iso, 640.0f, 480.0f);
    const std::size_t full_count =
        kr::gui_build_3d_scene_items(scene, filter, cam, 0.0f, 0.0f, 640.0f, 480.0f).size();
    filter.show_parts = false;
    filter.show_pads = false;
    filter.show_vias = false;
    for (std::size_t i = 0; i < filter.copper_visible.size(); ++i) filter.copper_visible[i] = false;
    const std::size_t bare_count =
        kr::gui_build_3d_scene_items(scene, filter, cam, 0.0f, 0.0f, 640.0f, 480.0f).size();
    CHECK(bare_count < full_count);
    CHECK(bare_count > 0);
}

TEST_CASE("Quick Start identifies native archives and uppercase DSN paths", "[gui_quick]") {
    CHECK(kr::gui_default_routed_pcb_path("input.DSN") == "input.ses");
    CHECK(kr::gui_default_routed_pcb_path("input.HR") == "input.routed.hr");
    for (const auto* text : {"", "broken board"}) {
        kr::GuiQuickBoardScene scene;
        std::string error;
        CHECK_FALSE(kr::gui_load_quick_board_text(text, "invalid.hr", scene, error));
        CHECK(error.find(".hr") != std::string::npos);
    }
}

TEST_CASE("All preview modes load the same DSN and route to a session", "[gui_quick]") {
    const auto path = (fs::path(KR_SOURCE_DIR) / "tests/fixtures/cross_format/dsn/hr_crossfmt_4l.dsn").string();
    kr::GuiQuickBoardScene scene;
    kr::GuiLayerFilter filter;
    kr::GuiQuickBoardSync sync;
    kr::GuiOptionState state;
    std::string error;
    REQUIRE(kr::gui_quick_open_board(path, state, scene, filter, sync));
    CHECK(scene.layer_count == 4);
    CHECK(scene.pad_count == 9);
    CHECK(std::any_of(scene.pads.begin(), scene.pads.end(), [](const auto& pad) {
        return pad.drill_mm > 0;
    }));
    CHECK(scene.track_count == 3);
    CHECK(scene.via_count == 2);
    CHECK(scene.width_mm() == Catch::Approx(24));
    REQUIRE(kr::gui_quick_sync_from_options(state, scene, filter, sync));
    kr::GuiLayerGridScene grid;
    REQUIRE(kr::gui_layer_grid_sync_from_quick_scene(scene, grid, error));
    CHECK(grid.layers.size() == 4);
    kr::XrayView xray;
    REQUIRE(xray.before.load_file(path, error));
    CHECK(xray.spotlight("SIG_LOCKED"));
    CHECK_FALSE(xray.spotlight("absent"));
    for (int i : {1, 2}) {
        const auto color = kr::gui_copper_layer_color(scene.copper_layers[i], i);
        const auto layer = kr::gui_layer_grid_color(scene.copper_layers[i], i);
        CHECK(color.r == layer.r);
        CHECK(color.g == layer.g);
        CHECK(color.b == layer.b);
    }
    std::vector<std::string> args;
    REQUIRE(kr::gui_quick_build_route_args(state, scene, sync, args, error));
    CHECK(args == std::vector<std::string>{"--input", path, "--output", state.value("output").str_val, "--progress"});
    CHECK(state.value("output").str_val.ends_with(".ses"));
    state.set_bool("ai_guide", true);
    state.set_double("ai_guide_alpha", 0.4);
    REQUIRE(kr::gui_quick_build_route_args(state, scene, sync, args, error));
    REQUIRE(args.size() >= 3);
    CHECK(std::vector<std::string>(args.end() - 3, args.end()) ==
          std::vector<std::string>{"--ai-guide", "--ai-guide-alpha", "0.4"});
    state.set_double("ai_guide_alpha", 1.1);
    CHECK_FALSE(kr::gui_quick_build_route_args(state, scene, sync, args, error));
    CHECK(error.find("--ai-guide-alpha") != std::string::npos);
    CHECK_FALSE(kr::gui_quick_build_webgl_args(state, scene, sync, args, error));
    CHECK_FALSE(kr::gui_load_quick_board_text("(pcb broken", "broken.dsn", scene, error));
    CHECK(error.find("DSN") != std::string::npos);
}

TEST_CASE("Quick View uses the rotated DSN pad contour for picking and projection", "[gui_quick][item1045]") {
    constexpr auto dsn = R"dsn((pcb polygon.dsn (resolution um 1) (unit um)
      (structure (layer F.Cu (type signal)) (layer B.Cu (type signal))
        (boundary (path pcb 0 0 0 20000 0 20000 20000 0 20000 0 0)))
      (placement (component P (place U1 10000 10000 front 90)))
      (library (image P (pin L 1 0 0))
        (padstack L (shape (polygon F.Cu 0 0 0 4000 0 4000 1000 1000 1000 1000 3000 0 3000 0 0))))
      (network (net SIG (pins U1-1)))))dsn";
    kr::GuiQuickBoardScene scene;
    std::string error;
    const bool ok = kr::gui_load_quick_board_text(dsn, "polygon.dsn", scene, error);
    INFO(error);
    REQUIRE(ok);
    REQUIRE(scene.pads.size() == 1);
    const auto& pad = scene.pads.front();
    REQUIRE(pad.shape == kr::GuiPadShape::Polygon);
    const auto outline = kr::gui_pad_outline_world_mm(pad);
    REQUIRE(outline.size() == 6);
    for (const auto v : std::vector<kr::GuiVec2>{{10,-10}, {10,-14}, {9,-14}, {9,-11}, {7,-11}, {7,-10}}) {
        CHECK(std::any_of(outline.begin(), outline.end(), [v](auto p) { return v.x == p.x && v.y == p.y; }));
        CHECK(kr::gui_pad_hit_world_mm(pad, v));
    }
    CHECK(kr::gui_pad_hit_world_mm(pad, {9.5f, -13}));
    CHECK(kr::gui_pad_hit_world_mm(pad, {8, -10.5f}));
    CHECK_FALSE(kr::gui_pad_hit_world_mm(pad, {8, -13}));
    kr::GuiCamera3D cam;
    cam.fit(scene, kr::GuiCamera3DPreset::Top, 640, 480);
    kr::GuiLayerFilter filter;
    filter.reset_for_scene(scene);
    const auto items = kr::gui_build_3d_scene_items(scene, filter, cam, 0, 0, 640, 480);
    const auto poly = std::find_if(items.begin(), items.end(), [](const auto& item) {
        return item.poly.size() == 6;
    });
    REQUIRE(poly != items.end());
    const float z = static_cast<float>(scene.copper_layer_z_mm.front()) + 0.04f;
    for (const auto v : outline) {
        const auto projected = cam.project(v.x, v.y, z, 0, 0, 640, 480);
        CHECK(std::any_of(poly->poly.begin(), poly->poly.end(), [&](auto p) {
            return p.x == Catch::Approx(projected.sx) && p.y == Catch::Approx(projected.sy);
        }));
    }
}
