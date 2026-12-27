// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

#include "kr/gui_quick_view.hpp"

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
    (pad "2" thru_hole oval (at 0 2.54) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 2 "SIG"))
  )
  (footprint "Resistor_SMD:R_0603" (layer "B.Cu") (at 48 35 90)
    (property "Reference" "R1" (at 0 0 0) (layer "B.SilkS"))
    (property "Value" "10k" (at 0 0 0) (layer "B.Fab"))
    (fp_line (start -1 -0.5) (end 1 0.5) (layer "B.Fab"))
    (pad "1" smd roundrect (at -0.8 0 90) (size 0.8 0.9) (layers "B.Cu") (net 1 "GND"))
    (pad "2" smd roundrect (at 0.8 0 90) (size 0.8 0.9) (layers "B.Cu") (net 2 "SIG"))
  )
  (footprint "Capacitor_SMD:C_0603" (layer "F.Cu") (at 44 26)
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

fs::path make_temp_dir(const std::string& suffix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path dir = fs::temp_directory_path() / ("kr_gui_quick_" + suffix + "_" + std::to_string(stamp));
    fs::create_directories(dir);
    return dir;
}

}  // namespace

TEST_CASE("Quick View loads .kicad_pcb geometry, stackup, counts, and rejects invalid inputs", "[gui_quick_view]") {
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

    // File loading round-trip and missing/corrupt file error handling.
    const fs::path tmp = make_temp_dir("io");
    const std::string valid_path = (tmp / "board.kicad_pcb").string();
    {
        std::ofstream out(valid_path, std::ios::binary);
        out << kSyntheticBoardPcb;
    }
    kr::GuiQuickBoardScene from_file;
    REQUIRE(kr::gui_load_quick_board_file(valid_path, from_file, err));
    CHECK(from_file.file_path == valid_path);
    CHECK(from_file.file_name == "board.kicad_pcb");
    CHECK(from_file.component_count == 5);

    kr::GuiQuickBoardScene bad;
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

TEST_CASE("Quick View 2D camera fit, pan, zoom, and layer filtering are exact", "[gui_quick_view]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(kSyntheticBoardPcb, "demo.kicad_pcb", scene, err));

    kr::GuiLayerFilter filter;
    filter.reset_for_scene(scene);
    REQUIRE(filter.copper_visible.size() == 4);
    CHECK(filter.is_copper_visible(0));
    CHECK(filter.is_copper_visible(3));
    CHECK(filter.is_copper_visible(99));  // out-of-range defaults visible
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

    // World <-> screen round-trip.
    const kr::GuiVec2 scr = cam.world_to_screen(22.5f, 31.0f, 100.0f, 50.0f, 600.0f, 400.0f);
    const kr::GuiVec2 back = cam.screen_to_world(scr.x, scr.y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(back.x == Catch::Approx(22.5f).margin(1e-3f));
    CHECK(back.y == Catch::Approx(31.0f).margin(1e-3f));

    // Zoom at a screen cursor keeps the world coordinate under that cursor fixed.
    const float cursor_x = 260.0f;
    const float cursor_y = 180.0f;
    const kr::GuiVec2 world_before = cam.screen_to_world(cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    cam.zoom_at_screen(1.5f, cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    const kr::GuiVec2 world_after = cam.screen_to_world(cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(world_after.x == Catch::Approx(world_before.x).margin(1e-3f));
    CHECK(world_after.y == Catch::Approx(world_before.y).margin(1e-3f));

    // Invalid zoom factors are safely ignored.
    const float scale_before = cam.px_per_mm;
    cam.zoom_at_screen(0.0f, cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    cam.zoom_at_screen(-2.0f, cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    cam.zoom_at_screen(std::numeric_limits<float>::quiet_NaN(), cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(cam.px_per_mm == Catch::Approx(scale_before));

    // Pan shifts center in opposite direction of drag delta.
    const float cx0 = cam.center_x_mm;
    const float cy0 = cam.center_y_mm;
    cam.pan_pixels(40.0f, -20.0f);
    CHECK(cam.center_x_mm < cx0);
    CHECK(cam.center_y_mm > cy0);
}

TEST_CASE("Quick View 3D camera orbit, pan, zoom, presets, and depth-sorted scene generation", "[gui_quick_view]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(kSyntheticBoardPcb, "demo.kicad_pcb", scene, err));

    kr::GuiLayerFilter filter;
    filter.reset_for_scene(scene);

    kr::GuiCamera3D cam;
    cam.fit(scene, kr::GuiCamera3DPreset::Iso);
    CHECK(cam.pitch_deg == Catch::Approx(42.0f));
    CHECK(cam.distance_mm > 10.0f);

    // Center of the board projects to the center of the viewport.
    const auto mid = cam.project(static_cast<float>(scene.center_x_mm()),
                                 static_cast<float>(scene.center_y_mm()),
                                 0.0f, 10.0f, 20.0f, 600.0f, 400.0f);
    REQUIRE(mid.visible);
    CHECK(mid.sx == Catch::Approx(310.0f).margin(1.0f));
    CHECK(mid.sy == Catch::Approx(220.0f).margin(1.0f));

    // Orbit, pan, zoom controls stay bounded and deterministic.
    cam.orbit_pixels(120.0f, 500.0f);
    CHECK(cam.pitch_deg == Catch::Approx(89.0f));
    cam.orbit_pixels(-900.0f, -1000.0f);
    CHECK(cam.pitch_deg == Catch::Approx(-89.0f));
    CHECK(cam.yaw_deg >= -180.0f);
    CHECK(cam.yaw_deg <= 180.0f);

    const float dist0 = cam.distance_mm;
    cam.zoom_factor(2.0f);
    CHECK(cam.distance_mm < dist0);
    cam.zoom_factor(0.0f);  // ignored safely
    cam.pan_pixels(25.0f, -15.0f, 400.0f);

    // All three camera presets produce valid painter-ordered primitives.
    for (auto preset : {kr::GuiCamera3DPreset::Iso, kr::GuiCamera3DPreset::Top, kr::GuiCamera3DPreset::Bottom}) {
        cam.fit(scene, preset);
        const auto items = kr::gui_build_3d_scene_items(scene, filter, cam, 0.0f, 0.0f, 640.0f, 480.0f);
        REQUIRE(!items.empty());
        bool has_poly = false, has_line = false, has_circle = false;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].kind == kr::GuiQuick3DDrawItem::Kind::Poly) has_poly = true;
            if (items[i].kind == kr::GuiQuick3DDrawItem::Kind::Line) has_line = true;
            if (items[i].kind == kr::GuiQuick3DDrawItem::Kind::Circle) has_circle = true;
            if (i > 0) {
                CHECK(items[i - 1].bucket <= items[i].bucket);
                if (items[i - 1].bucket == items[i].bucket) {
                    CHECK(items[i - 1].depth >= items[i].depth - 1e-4f);
                }
            }
        }
        CHECK(has_poly);
        CHECK(has_line);
        CHECK(has_circle);
    }

    // Hiding copper layers, pads, vias, and parts reduces primitive count cleanly.
    cam.fit(scene, kr::GuiCamera3DPreset::Iso);
    const std::size_t full_count =
        kr::gui_build_3d_scene_items(scene, filter, cam, 0.0f, 0.0f, 640.0f, 480.0f).size();
    filter.show_parts = false;
    filter.show_pads = false;
    filter.show_vias = false;
    for (std::size_t i = 0; i < filter.copper_visible.size(); ++i) filter.copper_visible[i] = false;
    const std::size_t bare_count =
        kr::gui_build_3d_scene_items(scene, filter, cam, 0.0f, 0.0f, 640.0f, 480.0f).size();
    CHECK(bare_count < full_count);
    CHECK(bare_count > 0);  // substrate faces & side edges still render
}
