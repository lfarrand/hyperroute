// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "kr/gui_layer_grid.hpp"
#include "kr/gui_quick_view.hpp"

namespace fs = std::filesystem;

namespace {

std::string build_8layer_reference_pcb() {
    return R"PCB((kicad_pcb
  (version 20240108)
  (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" power)
    (6 "In2.Cu" signal)
    (8 "In3.Cu" power)
    (10 "In4.Cu" power)
    (12 "In5.Cu" signal)
    (14 "In6.Cu" signal)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "+1V1")
  (net 3 "+3V3")
  (net 4 "SIG_A")
  (net 5 "SIG_B")
  (gr_rect (start 0 0) (end 60 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
  (footprint "Package_QFP:TQFP-32"
    (layer "F.Cu")
    (at 20 20 0)
    (property "Reference" "U1")
    (property "Value" "MCU")
    (pad "1" smd rect (at -2 0 45) (size 1.2 0.6) (layers "F.Cu") (net 4 "SIG_A"))
    (pad "2" smd roundrect (at 2 0 90) (size 1.4 0.7) (roundrect_rratio 0.25) (layers "F.Cu") (net 3 "+3V3"))
    (pad "3" smd circle (at 0 2 0) (size 0.9 0.9) (layers "F.Cu") (net 1 "GND"))
    (pad "4" smd oval (at 0 -2 30) (size 1.8 0.8) (layers "F.Cu") (net 5 "SIG_B"))
  )
  (footprint "Connector_PinHeader:PinHeader_1x02"
    (layer "F.Cu")
    (at 50 10 0)
    (property "Reference" "J1")
    (property "Value" "HDR")
    (pad "1" thru_hole rect (at 0 0 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu") (net 1 "GND"))
    (pad "2" thru_hole oval (at 0 2.54 0) (size 2.0 1.4) (drill oval 1.2 0.8) (layers "*.Cu") (net 3 "+3V3"))
  )
  (footprint "MountingHole:MH_3.2mm"
    (layer "F.Cu")
    (at 5 5 0)
    (property "Reference" "H1")
    (property "Value" "MH")
    (pad "" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu"))
  )
  (footprint "Resistor_SMD:R_0603"
    (layer "B.Cu")
    (at 30 30 0)
    (property "Reference" "R1")
    (property "Value" "10k")
    (pad "1" smd rect (at -0.8 0 0) (size 0.8 0.8) (layers "B.Cu") (net 4 "SIG_A"))
    (pad "2" smd trapezoid (at 0.8 0 0) (size 0.8 0.8) (layers "B.Cu") (net 3 "+3V3"))
  )
  (segment (start 10 10) (end 20 20) (width 0.25) (layer "F.Cu") (net 4))
  (segment (start 10 12) (end 20 12) (width 0.40) (layer "F.Cu") (net 3))
  (arc (start 12 18) (mid 15 16) (end 18 18) (width 0.25) (layer "In2.Cu") (net 4))
  (segment (start 10 22) (end 30 22) (width 0.35) (layer "In2.Cu") (net 3))
  (segment (start 10 25) (end 30 25) (width 0.20) (layer "In5.Cu") (net 4))
  (segment (start 10 28) (end 30 28) (width 0.20) (layer "In5.Cu") (net 5))
  (segment (start 10 32) (end 30 32) (width 0.25) (layer "B.Cu") (net 4))
  (segment (start 10 34) (end 30 34) (width 0.40) (layer "B.Cu") (net 1))
  (via (at 25 20) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 28 20) (size 0.5) (drill 0.25) (layers "F.Cu" "In2.Cu") (net 4))
  (zone (net 1) (net_name "GND") (layer "In1.Cu")
    (polygon (pts (xy 1 1) (xy 59 1) (xy 59 39) (xy 1 39)))
    (filled_polygon (layer "In1.Cu")
      (pts (xy 1 1) (xy 59 1) (xy 59 39) (xy 1 39)))
  )
  (zone (net 2) (net_name "+1V1") (layer "In3.Cu")
    (polygon (pts (xy 1 1) (xy 28 1) (xy 28 39) (xy 1 39)))
    (filled_polygon (layer "In3.Cu")
      (pts (xy 1 1) (xy 28 1) (xy 28 39) (xy 1 39)))
  )
  (zone (net 3) (net_name "+3V3") (layer "In3.Cu")
    (polygon (pts (xy 30 1) (xy 59 1) (xy 59 39) (xy 30 39)))
    (filled_polygon (layer "In3.Cu")
      (pts (xy 30 1) (xy 59 1) (xy 59 39) (xy 30 39)))
  )
  (zone (net 1) (net_name "GND") (layer "In4.Cu")
    (polygon (pts (xy 1 1) (xy 59 1) (xy 59 39) (xy 1 39)))
    (filled_polygon (layer "In4.Cu")
      (pts (xy 1 1) (xy 59 1) (xy 59 39) (xy 1 39)))
  )
)
)PCB";
}

std::string build_nlayer_minimal_pcb(const std::vector<std::pair<int, std::string>>& layers) {
    std::string s = "(kicad_pcb (version 20240108) (generator \"pcbnew\") (layers\n";
    for (const auto& [id, name] : layers) {
        s += "  (" + std::to_string(id) + " \"" + name + "\" signal)\n";
    }
    s += "  (25 \"Edge.Cuts\" user)\n)\n";
    s += "(net 0 \"\") (net 1 \"SIG\")\n";
    s += "(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n";
    s += "(segment (start 5 5) (end 25 5) (width 0.25) (layer \"F.Cu\") (net 1))\n";
    s += ")\n";
    return s;
}

}  // namespace

TEST_CASE("Multi-layer copper stackup order for 2, 4, 6, and 8 layers", "[gui_layer_grid]") {
    std::string err;

    // 2-layer
    {
        kr::GuiLayerGridScene sc;
        const std::string pcb = build_nlayer_minimal_pcb({{0, "F.Cu"}, {2, "B.Cu"}});
        REQUIRE(kr::gui_load_layer_grid_text(pcb, "two.kicad_pcb", sc, err));
        REQUIRE(sc.layers.size() == 2);
        CHECK(sc.layers[0].name == "F.Cu");
        CHECK(sc.layers[1].name == "B.Cu");
    }

    // 4-layer
    {
        kr::GuiLayerGridScene sc;
        const std::string pcb = build_nlayer_minimal_pcb({{0, "F.Cu"}, {4, "In1.Cu"}, {6, "In2.Cu"}, {2, "B.Cu"}});
        REQUIRE(kr::gui_load_layer_grid_text(pcb, "four.kicad_pcb", sc, err));
        REQUIRE(sc.layers.size() == 4);
        CHECK(sc.layers[0].name == "F.Cu");
        CHECK(sc.layers[1].name == "In1.Cu");
        CHECK(sc.layers[2].name == "In2.Cu");
        CHECK(sc.layers[3].name == "B.Cu");
    }

    // 6-layer
    {
        kr::GuiLayerGridScene sc;
        const std::string pcb = build_nlayer_minimal_pcb(
            {{0, "F.Cu"}, {4, "In1.Cu"}, {6, "In2.Cu"}, {8, "In3.Cu"}, {10, "In4.Cu"}, {2, "B.Cu"}});
        REQUIRE(kr::gui_load_layer_grid_text(pcb, "six.kicad_pcb", sc, err));
        REQUIRE(sc.layers.size() == 6);
        CHECK(sc.layers[0].name == "F.Cu");
        CHECK(sc.layers[1].name == "In1.Cu");
        CHECK(sc.layers[2].name == "In2.Cu");
        CHECK(sc.layers[3].name == "In3.Cu");
        CHECK(sc.layers[4].name == "In4.Cu");
        CHECK(sc.layers[5].name == "B.Cu");
    }

    // 8-layer with planes, signals, split power plane, and empty layer
    {
        kr::GuiLayerGridScene sc;
        REQUIRE(kr::gui_load_layer_grid_text(build_8layer_reference_pcb(), "eight.kicad_pcb", sc, err));
        REQUIRE(sc.loaded);
        REQUIRE(sc.layers.size() == 8);
        kr::GuiQuickBoardScene quick;
        REQUIRE(kr::gui_load_quick_board_text(build_8layer_reference_pcb(), "eight.kicad_pcb", quick, err));
        REQUIRE_FALSE(quick.pours.empty());
        kr::GuiLayerFilter filter;
        kr::GuiCamera3D camera;
        camera.fit(quick, kr::GuiCamera3DPreset::Iso, 800, 600);
        const auto count = [&] {
            return kr::gui_build_3d_scene_items(quick, filter, camera, 0, 0, 800, 600).size();
        };
        const auto visible = count();
        filter.show_pours = false;
        CHECK(count() < visible);
        const std::vector<std::string> expected_names = {
            "F.Cu", "In1.Cu", "In2.Cu", "In3.Cu", "In4.Cu", "In5.Cu", "In6.Cu", "B.Cu"
        };
        for (std::size_t i = 0; i < expected_names.size(); ++i) {
            CHECK(sc.layers[i].name == expected_names[i]);
            CHECK(sc.layers[i].copper_order == static_cast<int>(i));
        }

        // Exact role subtitles derived strictly from board copper & net data
        CHECK(sc.layers[0].role_subtitle == "Front \xC2\xB7 Signals and power");
        CHECK(sc.layers[1].role_subtitle == "Ground plane");
        CHECK(sc.layers[1].is_plane_layer);
        CHECK(sc.layers[2].role_subtitle == "Signals and power");
        CHECK(sc.layers[3].role_subtitle == "Power plane \xC2\xB7 1.1 V and 3.3 V");
        CHECK(sc.layers[3].is_plane_layer);
        CHECK(sc.layers[3].filled_zones.size() == 2);
        CHECK(sc.layers[4].role_subtitle == "Ground plane");
        CHECK(sc.layers[5].role_subtitle == "Signals");
        CHECK(sc.layers[6].role_subtitle == "Empty copper layer");
        CHECK(sc.layers[7].role_subtitle == "Back \xC2\xB7 Signals and power");
    }
}

TEST_CASE("High-contrast per-layer copper palette and deterministic 16-layer cycling", "[gui_layer_grid]") {
    auto eq_rgb = [](kr::GuiLayerColor c, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        return c.r == r && c.g == g && c.b == b && c.a == 255;
    };
    CHECK(eq_rgb(kr::gui_layer_grid_color("F.Cu", 0), 0xD9, 0x3B, 0x35));
    CHECK(eq_rgb(kr::gui_layer_grid_color("In1.Cu", 1), 0x7B, 0xD8, 0x8F));
    CHECK(eq_rgb(kr::gui_layer_grid_color("In2.Cu", 2), 0xD9, 0x94, 0x4A));
    CHECK(eq_rgb(kr::gui_layer_grid_color("In3.Cu", 3), 0x5A, 0xD0, 0xD8));
    CHECK(eq_rgb(kr::gui_layer_grid_color("In4.Cu", 4), 0xE0, 0x6C, 0x9F));
    CHECK(eq_rgb(kr::gui_layer_grid_color("In5.Cu", 5), 0xB8, 0xC4, 0xDC));
    CHECK(eq_rgb(kr::gui_layer_grid_color("In6.Cu", 6), 0x3F, 0xD2, 0xE8));
    CHECK(eq_rgb(kr::gui_layer_grid_color("B.Cu", 7), 0x6E, 0x85, 0xB7));

    // Deterministic cycling for 10/12/16+ layers: In9.Cu cycles back to In1.Cu
    const auto c_in1 = kr::gui_layer_grid_color("In1.Cu", 1);
    const auto c_in9 = kr::gui_layer_grid_color("In9.Cu", 9);
    CHECK(c_in1.r == c_in9.r);
    CHECK(c_in1.g == c_in9.g);
    CHECK(c_in1.b == c_in9.b);
    const auto c_custom = kr::gui_layer_grid_color("InX.Cu", 2);
    CHECK(c_custom.a == 255);
}

TEST_CASE("Net classification and voltage label extraction for layer role subtitles", "[gui_layer_grid]") {
    CHECK(kr::gui_is_ground_net_name("GND"));
    CHECK(kr::gui_is_ground_net_name("AGND"));
    CHECK(kr::gui_is_ground_net_name("PGND1"));
    CHECK(kr::gui_is_ground_net_name("/Power/DGND"));
    CHECK(kr::gui_is_ground_net_name("USB_GND"));
    CHECK(kr::gui_is_ground_net_name("VSS"));
    CHECK(kr::gui_is_ground_net_name("0V"));
    CHECK_FALSE(kr::gui_is_ground_net_name(""));
    CHECK_FALSE(kr::gui_is_ground_net_name("SIG_A"));
    CHECK_FALSE(kr::gui_is_ground_net_name("+3V3"));

    double volts = 0.0;
    CHECK(kr::gui_extract_power_voltage_label("+3V3", &volts) == "3.3 V");
    CHECK(volts == Catch::Approx(3.3));
    CHECK(kr::gui_extract_power_voltage_label("1V1_CORE") == "1.1 V");
    CHECK(kr::gui_extract_power_voltage_label("+5.0V") == "5 V");
    CHECK(kr::gui_extract_power_voltage_label("M2_3V3") == "3.3 V");
    CHECK(kr::gui_extract_power_voltage_label("P3V3") == "3.3 V");
    CHECK(kr::gui_extract_power_voltage_label("V3P3") == "3.3 V");
    CHECK(kr::gui_extract_power_voltage_label("1P8V") == "1.8 V");
    CHECK(kr::gui_extract_power_voltage_label("VDD3V3") == "3.3 V");
    CHECK(kr::gui_extract_power_voltage_label("-12V") == "-12 V");
    CHECK(kr::gui_extract_power_voltage_label("/Power/+24V") == "24 V");

    // Fractional, negative-rail, trailing-zero, rounding, and boundary voltage formatting
    // (must stay locale-independent even without LC_NUMERIC="C")
    double neg_frac = 0.0;
    CHECK(kr::gui_extract_power_voltage_label("-3.30V", &neg_frac) == "-3.3 V");
    CHECK(neg_frac == Catch::Approx(-3.3));
    CHECK(kr::gui_extract_power_voltage_label("-1.85V") == "-1.85 V");
    CHECK(kr::gui_extract_power_voltage_label("-0.95V") == "-0.95 V");
    CHECK(kr::gui_extract_power_voltage_label("+1.20V") == "1.2 V");
    CHECK(kr::gui_extract_power_voltage_label("+5.00V") == "5 V");
    CHECK(kr::gui_extract_power_voltage_label("+12.50V") == "12.5 V");
    CHECK(kr::gui_extract_power_voltage_label("0V05") == "0.05 V");
    CHECK(kr::gui_extract_power_voltage_label("3V33") == "3.33 V");
    CHECK(kr::gui_extract_power_voltage_label("1V855") == "1.86 V");
    CHECK(kr::gui_extract_power_voltage_label("1000V") == "1000 V");
    CHECK(kr::gui_extract_power_voltage_label("0V04").empty());
    CHECK(kr::gui_extract_power_voltage_label("1000V1").empty());

    // False-positive rejection on signal/auto-generated nets
    CHECK(kr::gui_extract_power_voltage_label("").empty());
    CHECK(kr::gui_extract_power_voltage_label("GND").empty());
    CHECK(kr::gui_extract_power_voltage_label("0V").empty());
    CHECK(kr::gui_extract_power_voltage_label("Net-(U2-VSET2)").empty());
    CHECK(kr::gui_extract_power_voltage_label("SPI_MOSI").empty());
    CHECK(kr::gui_extract_power_voltage_label("REV3").empty());
    CHECK(kr::gui_extract_power_voltage_label("3P3").empty());
    CHECK(kr::gui_extract_power_voltage_label("3P3X").empty());
    CHECK(kr::gui_extract_power_voltage_label("3.3X").empty());
    CHECK(kr::gui_extract_power_voltage_label(std::string(400, '9') + "V").empty());

    CHECK(kr::gui_is_power_net_name("VDD"));
    CHECK(kr::gui_is_power_net_name("+BATT"));
    CHECK(kr::gui_is_power_net_name("/Debugger/nRF52_VDD"));
    CHECK(kr::gui_is_power_net_name("VSYS"));
    CHECK(kr::gui_is_power_net_name("VCC1"));
    CHECK_FALSE(kr::gui_is_power_net_name("GND"));
    CHECK_FALSE(kr::gui_is_power_net_name("Net-(U2-VDD)"));
    CHECK_FALSE(kr::gui_is_power_net_name("UART_TX"));

    // Additional role subtitle branches: 3-rail power plane, 4-rail power plane,
    // non-voltage power plane, power tracks, ground-only tracks, and empty back layer
    const std::string role_pcb = R"PCB((kicad_pcb
      (version 20240108) (generator "pcbnew")
      (layers
        (0 "F.Cu" signal)
        (4 "In1.Cu" power)
        (6 "In2.Cu" power)
        (8 "In3.Cu" power)
        (10 "In4.Cu" signal)
        (12 "In5.Cu" signal)
        (2 "B.Cu" signal)
        (25 "Edge.Cuts" user)
      )
      (net 0 "") (net 1 "GND") (net 2 "VDD") (net 3 "+1V1") (net 4 "+1V8") (net 5 "+3V3") (net 6 "+5V")
      (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (zone (net 2) (net_name "VDD") (layer "In1.Cu")
        (polygon (pts (xy 1 1) (xy 39 1) (xy 39 39) (xy 1 39)))
        (filled_polygon (layer "In1.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 39) (xy 1 39))))
      (zone (net 3) (net_name "+1V1") (layer "In2.Cu")
        (polygon (pts (xy 1 1) (xy 12 1) (xy 12 39) (xy 1 39)))
        (filled_polygon (layer "In2.Cu") (pts (xy 1 1) (xy 12 1) (xy 12 39) (xy 1 39))))
      (zone (net 4) (net_name "+1V8") (layer "In2.Cu")
        (polygon (pts (xy 14 1) (xy 26 1) (xy 26 39) (xy 14 39)))
        (filled_polygon (layer "In2.Cu") (pts (xy 14 1) (xy 26 1) (xy 26 39) (xy 14 39))))
      (zone (net 5) (net_name "+3V3") (layer "In2.Cu")
        (polygon (pts (xy 28 1) (xy 39 1) (xy 39 39) (xy 28 39)))
        (filled_polygon (layer "In2.Cu") (pts (xy 28 1) (xy 39 1) (xy 39 39) (xy 28 39))))
      (zone (net 3) (net_name "+1V1") (layer "In3.Cu")
        (polygon (pts (xy 1 1) (xy 18 1) (xy 18 18) (xy 1 18)))
        (filled_polygon (layer "In3.Cu") (pts (xy 1 1) (xy 18 1) (xy 18 18) (xy 1 18))))
      (zone (net 4) (net_name "+1V8") (layer "In3.Cu")
        (polygon (pts (xy 20 1) (xy 39 1) (xy 39 18) (xy 20 18)))
        (filled_polygon (layer "In3.Cu") (pts (xy 20 1) (xy 39 1) (xy 39 18) (xy 20 18))))
      (zone (net 5) (net_name "+3V3") (layer "In3.Cu")
        (polygon (pts (xy 1 20) (xy 18 20) (xy 18 39) (xy 1 39)))
        (filled_polygon (layer "In3.Cu") (pts (xy 1 20) (xy 18 20) (xy 18 39) (xy 1 39))))
      (zone (net 6) (net_name "+5V") (layer "In3.Cu")
        (polygon (pts (xy 20 20) (xy 39 20) (xy 39 39) (xy 20 39)))
        (filled_polygon (layer "In3.Cu") (pts (xy 20 20) (xy 39 20) (xy 39 39) (xy 20 39))))
      (segment (start 5 5) (end 15 5) (width 0.4) (layer "In4.Cu") (net 5))
      (segment (start 5 10) (end 15 10) (width 0.4) (layer "In5.Cu") (net 1))
      (segment (start 5 15) (end 15 15) (width 0.4) (layer "F.Cu") (net 2))
    )
    )PCB";

    kr::GuiLayerGridScene sc;
    std::string err;
    REQUIRE(kr::gui_load_layer_grid_text(role_pcb, "roles.kicad_pcb", sc, err));
    REQUIRE(sc.layers.size() == 7);
    CHECK(sc.layers[0].role_subtitle == "Front \xC2\xB7 Power");
    CHECK(sc.layers[1].role_subtitle == "Power plane");
    CHECK(sc.layers[2].role_subtitle == "Power plane \xC2\xB7 1.1 V, 1.8 V, and 3.3 V");
    CHECK(sc.layers[3].role_subtitle == "Power plane \xC2\xB7 1.1 V, 1.8 V, 3.3 V, ...");
    CHECK(sc.layers[4].role_subtitle == "Power \xC2\xB7 3.3 V");
    CHECK(sc.layers[5].role_subtitle == "Ground");
    CHECK(sc.layers[6].role_subtitle == "Back \xC2\xB7 Empty copper layer");
}

TEST_CASE("Concave filled_polygon ear-clipping triangulator exact area and edge cases", "[gui_layer_grid]") {
    // 1. L-shaped concave polygon (area = 10*10 - 6*6 = 64)
    {
        const std::vector<kr::GuiVec2> l_shape = {
            {0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 4.0f},
            {4.0f, 4.0f}, {4.0f, 10.0f}, {0.0f, 10.0f},
        };
        const auto mesh = kr::gui_triangulate_polygon(l_shape);
        REQUIRE(mesh.tris.size() == 4);
        CHECK(mesh.area_mm2 == Catch::Approx(64.0).margin(1e-4));
        CHECK(kr::gui_triangulated_area_mm2(mesh) == Catch::Approx(64.0).margin(1e-4));
    }

    // 2. U-shaped concave polygon (reversed/CW winding; area = 12*10 - 6*7 = 78)
    {
        const std::vector<kr::GuiVec2> u_shape = {
            {0.0f, 10.0f}, {0.0f, 0.0f}, {3.0f, 0.0f}, {3.0f, 7.0f},
            {9.0f, 7.0f}, {9.0f, 0.0f}, {12.0f, 0.0f}, {12.0f, 10.0f},
        };
        const auto mesh = kr::gui_triangulate_polygon(u_shape);
        REQUIRE(mesh.tris.size() == 6);
        CHECK(mesh.area_mm2 == Catch::Approx(78.0).margin(1e-4));
        CHECK(kr::gui_triangulated_area_mm2(mesh) == Catch::Approx(78.0).margin(1e-4));
    }

    // 3. KiCad-style fractured keyhole-bridge polygon (20x20 outer minus 6x6 center hole = 364)
    {
        const std::vector<kr::GuiVec2> keyhole = {
            {0.0f, 0.0f}, {20.0f, 0.0f}, {20.0f, 10.0f},
            // Bridge into interior hole along y = 10
            {13.0f, 10.0f}, {13.0f, 7.0f}, {7.0f, 7.0f}, {7.0f, 13.0f}, {13.0f, 13.0f}, {13.0f, 10.0f},
            // Bridge back out to outer boundary along y = 10
            {20.0f, 10.0f}, {20.0f, 20.0f}, {0.0f, 20.0f},
        };
        const auto mesh = kr::gui_triangulate_polygon(keyhole);
        REQUIRE_FALSE(mesh.tris.empty());
        CHECK(mesh.area_mm2 == Catch::Approx(364.0).margin(1e-3));
        CHECK(kr::gui_triangulated_area_mm2(mesh) == Catch::Approx(364.0).margin(1e-3));
    }

    // 3b. Multi-hole fractured plane (40x20 outer minus two 4x4 holes = 800 - 32 = 768)
    {
        const std::vector<kr::GuiVec2> two_holes = {
            {0.0f, 0.0f}, {40.0f, 0.0f}, {40.0f, 10.0f},
            // Hole 1 centered at (30, 10)
            {32.0f, 10.0f}, {32.0f, 8.0f}, {28.0f, 8.0f}, {28.0f, 12.0f}, {32.0f, 12.0f}, {32.0f, 10.0f},
            {40.0f, 10.0f}, {40.0f, 20.0f}, {0.0f, 20.0f}, {0.0f, 10.0f},
            // Hole 2 centered at (10, 10)
            {8.0f, 10.0f}, {8.0f, 12.0f}, {12.0f, 12.0f}, {12.0f, 8.0f}, {8.0f, 8.0f}, {8.0f, 10.0f},
            {0.0f, 10.0f},
        };
        const auto mesh = kr::gui_triangulate_polygon(two_holes);
        REQUIRE_FALSE(mesh.tris.empty());
        CHECK(mesh.area_mm2 == Catch::Approx(768.0).margin(1e-2));
        CHECK(kr::gui_triangulated_area_mm2(mesh) == Catch::Approx(768.0).margin(1e-2));
    }

    // 3c. Simple triangle fast path, CW reversal, and self-crossing recovery paths
    {
        const auto tri = kr::gui_triangulate_polygon({{0.0f, 0.0f}, {6.0f, 0.0f}, {0.0f, 4.0f}});
        REQUIRE(tri.tris.size() == 1);
        CHECK(kr::gui_triangulated_area_mm2(tri) == Catch::Approx(12.0).margin(1e-4));

        // Negative signed-area (CW in screen-Y-down coords) normalizes via reversal
        const std::vector<kr::GuiVec2> cw_rect = {
            {0.0f, 0.0f}, {0.0f, 10.0f}, {10.0f, 10.0f}, {10.0f, 0.0f},
        };
        CHECK(kr::gui_polygon_signed_area_mm2(cw_rect) < 0.0);
        const auto cw_mesh = kr::gui_triangulate_polygon(cw_rect);
        REQUIRE(cw_mesh.tris.size() == 2);
        CHECK(kr::gui_triangulated_area_mm2(cw_mesh) == Catch::Approx(100.0).margin(1e-4));

        // Out-of-bounds triangle index is skipped safely by area helper
        kr::GuiTriangulatedPoly oob = cw_mesh;
        oob.tris.push_back({999u, 0u, 1u});
        CHECK(kr::gui_triangulated_area_mm2(oob) == Catch::Approx(100.0).margin(1e-4));

        // Self-crossing polygons with zero pass-0 ears exercise pass-1 cure_local_intersections,
        // collinear on_segment intersection, and pass-2 split_ring_diagonal safely without hanging.
        const std::vector<kr::GuiVec2> pass1_cross = {
            {2.0f, 4.0f}, {4.0f, 2.0f}, {1.0f, 3.0f}, {3.0f, 4.0f}, {0.0f, 5.0f}, {1.0f, 1.0f},
        };
        const auto m1 = kr::gui_triangulate_polygon(pass1_cross);
        CHECK_FALSE(m1.tris.empty());
        CHECK(kr::gui_triangulated_area_mm2(m1) > 0.0);

        const std::vector<kr::GuiVec2> pass1_collinear = {
            {6.0f, 6.0f}, {3.0f, 4.0f}, {2.0f, 6.0f}, {2.0f, 2.0f}, {5.0f, 4.0f}, {2.0f, 4.0f},
        };
        const auto m1c = kr::gui_triangulate_polygon(pass1_collinear);
        CHECK_FALSE(m1c.tris.empty());
        CHECK(kr::gui_triangulated_area_mm2(m1c) > 0.0);

        const std::vector<kr::GuiVec2> pass2_split = {
            {5.0f, 6.0f}, {7.0f, 7.0f}, {8.0f, 2.0f}, {6.0f, 5.0f}, {9.0f, 6.0f}, {0.0f, 8.0f}, {9.0f, 3.0f},
        };
        const auto m2 = kr::gui_triangulate_polygon(pass2_split);
        CHECK_FALSE(m2.tris.empty());
        CHECK(kr::gui_triangulated_area_mm2(m2) > 0.0);
    }

    // 4. Large >100-vertex concave star polygon exercising Z-order Morton spatial indexing
    {
        constexpr int kSpikes = 64;  // 128 vertices
        constexpr double kPi = 3.14159265358979323846;
        std::vector<kr::GuiVec2> star;
        star.reserve(kSpikes * 2);
        for (int i = 0; i < kSpikes * 2; ++i) {
            const double ang = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kSpikes * 2);
            const double r = (i % 2 == 0) ? 25.0 : 12.0;
            star.push_back({static_cast<float>(30.0 + r * std::cos(ang)),
                            static_cast<float>(30.0 + r * std::sin(ang))});
        }
        const double exact_area = std::fabs(kr::gui_polygon_signed_area_mm2(star));
        const auto mesh = kr::gui_triangulate_polygon(star);
        REQUIRE(mesh.tris.size() == star.size() - 2);
        CHECK(kr::gui_triangulated_area_mm2(mesh) == Catch::Approx(exact_area).margin(1e-2));
    }

    // 5. Degenerate / zero-area / collinear / duplicate / NaN polygon guards
    {
        CHECK(kr::gui_triangulate_polygon({}).tris.empty());
        CHECK(kr::gui_triangulate_polygon({{0.0f, 0.0f}, {1.0f, 0.0f}}).tris.empty());
        CHECK(kr::gui_triangulate_polygon({{0.0f, 0.0f}, {5.0f, 0.0f}, {10.0f, 0.0f}}).tris.empty());
        CHECK(kr::gui_triangulate_polygon({{1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 1.0f}}).tris.empty());
        const float nan_v = std::numeric_limits<float>::quiet_NaN();
        CHECK(kr::gui_triangulate_polygon({{nan_v, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}}).tris.empty());

        // Polygon with redundant collinear vertices and closing duplicate still yields exact area
        const std::vector<kr::GuiVec2> collinear_rect = {
            {0.0f, 0.0f}, {5.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 5.0f},
            {10.0f, 10.0f}, {0.0f, 10.0f}, {0.0f, 0.0f},
        };
        const auto mesh = kr::gui_triangulate_polygon(collinear_rect);
        REQUIRE_FALSE(mesh.tris.empty());
        CHECK(kr::gui_triangulated_area_mm2(mesh) == Catch::Approx(100.0).margin(1e-4));
    }
}

TEST_CASE("Pad shapes, rotations, drill holes, and blind vs through vias per layer", "[gui_layer_grid]") {
    kr::GuiLayerGridScene sc;
    std::string err;
    REQUIRE(kr::gui_load_layer_grid_text(build_8layer_reference_pcb(), "eight.kicad_pcb", sc, err));

    // F.Cu has 4 SMD pads + 2 thru_hole pads = 6 copper pads; NPTH mounting hole has no copper pad
    CHECK(sc.layers[0].smd_pad_count == 4);
    CHECK(sc.layers[0].pads.size() == 6);
    // All 3 drill holes (2 thru_hole + 1 NPTH) appear on every copper layer
    for (const auto& lyr : sc.layers) {
        CHECK(lyr.drill_holes.size() == 3);
    }

    // Verify pad shape & rotation fidelity on F.Cu
    bool saw_rect45 = false, saw_roundrect90 = false, saw_circle = false, saw_oval30 = false;
    for (const auto& lp : sc.layers[0].pads) {
        if (lp.pad.shape == kr::GuiPadShape::Rect && lp.pad.rot_deg == Catch::Approx(45.0f)) saw_rect45 = true;
        if (lp.pad.shape == kr::GuiPadShape::RoundRect && lp.pad.rot_deg == Catch::Approx(90.0f)) saw_roundrect90 = true;
        if (lp.pad.shape == kr::GuiPadShape::Circle) saw_circle = true;
        if (lp.pad.shape == kr::GuiPadShape::Oval && lp.pad.rot_deg == Catch::Approx(30.0f)) saw_oval30 = true;
    }
    CHECK(saw_rect45);
    CHECK(saw_roundrect90);
    CHECK(saw_circle);
    CHECK(saw_oval30);

    // Oval drill extraction on J1 pad 2
    bool saw_oval_drill = false;
    for (const auto& dh : sc.layers[0].drill_holes) {
        if (dh.drill_is_oval) {
            saw_oval_drill = true;
            CHECK(dh.drill_sx_mm == Catch::Approx(1.2f));
            CHECK(dh.drill_sy_mm == Catch::Approx(0.8f));
        }
    }
    CHECK(saw_oval_drill);

    // B.Cu has 2 SMD pads (rect + trapezoid) + 2 thru_hole pads = 4 copper pads
    CHECK(sc.layers[7].smd_pad_count == 2);
    CHECK(sc.layers[7].pads.size() == 4);

    // Via spans: through via (F.Cu..B.Cu) is on all 8 layers; blind via (F.Cu..In2.Cu) is on layers 0..2 only
    CHECK(sc.layers[0].vias.size() == 2);
    CHECK(sc.layers[1].vias.size() == 2);
    CHECK(sc.layers[2].vias.size() == 2);
    CHECK(sc.layers[3].vias.size() == 1);
    CHECK(sc.layers[7].vias.size() == 1);

    // Chorded arc on In2.Cu expands into multiple straight segments
    CHECK(sc.layers[2].tracks.size() > 2);
}

TEST_CASE("Synchronized grid camera fit, pan, zoom, layout helpers, and sync error guards", "[gui_layer_grid]") {
    kr::GuiLayerGridScene sc;
    std::string err;
    REQUIRE(kr::gui_load_layer_grid_text(build_8layer_reference_pcb(), "eight.kicad_pcb", sc, err));

    kr::GuiLayerGridCamera cam;
    cam.fit(sc, 600.0f, 400.0f, 0.05f);
    CHECK(cam.center_x_mm == Catch::Approx(30.0f));
    CHECK(cam.center_y_mm == Catch::Approx(20.0f));
    CHECK(cam.px_per_mm > 5.0f);

    // World <-> Screen round-trip
    const auto sp = cam.world_to_screen(15.0f, 12.0f, 100.0f, 50.0f, 600.0f, 400.0f);
    const auto wp = cam.screen_to_world(sp.x, sp.y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(wp.x == Catch::Approx(15.0f).margin(1e-3f));
    CHECK(wp.y == Catch::Approx(12.0f).margin(1e-3f));

    // Zoom around cursor preserves the world coordinate directly beneath the cursor
    const float cursor_x = 280.0f;
    const float cursor_y = 190.0f;
    const auto before = cam.screen_to_world(cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    cam.zoom_at_screen(2.0f, cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    const auto after = cam.screen_to_world(cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(after.x == Catch::Approx(before.x).margin(1e-3f));
    CHECK(after.y == Catch::Approx(before.y).margin(1e-3f));

    // Pan shifts camera center opposite to pixel drag direction
    const float old_cx = cam.center_x_mm;
    const float old_cy = cam.center_y_mm;
    cam.pan_pixels(40.0f, -20.0f);
    CHECK(cam.center_x_mm < old_cx);
    CHECK(cam.center_y_mm > old_cy);

    // Invalid zoom factor is ignored safely
    const float scale_before = cam.px_per_mm;
    cam.zoom_at_screen(-1.0f, cursor_x, cursor_y, 100.0f, 50.0f, 600.0f, 400.0f);
    CHECK(cam.px_per_mm == Catch::Approx(scale_before));

    // Responsive column count and tile height helpers
    CHECK(kr::gui_effective_grid_columns(kr::GuiLayerGridColumns::Two, 8, 1200.0f, 220.0f) == 2);
    CHECK(kr::gui_effective_grid_columns(kr::GuiLayerGridColumns::Four, 8, 1200.0f, 220.0f) == 4);
    CHECK(kr::gui_effective_grid_columns(kr::GuiLayerGridColumns::Four, 8, 500.0f, 220.0f) == 2);
    CHECK(kr::gui_effective_grid_columns(kr::GuiLayerGridColumns::Two, 8, 300.0f, 220.0f) == 1);
    CHECK(kr::gui_effective_grid_columns(kr::GuiLayerGridColumns::Four, 2, 1200.0f, 220.0f) == 2);

    const float th = kr::gui_compute_tile_height(sc, 600.0f, 150.0f, 500.0f);
    CHECK(th == Catch::Approx(400.0f));  // 60x40 board -> 2:3 aspect

    kr::GuiLayerGridState st;
    st.solo_layer_idx = 3;
    st.needs_fit = false;
    st.reset_view();
    CHECK(st.solo_layer_idx == -1);
    CHECK(st.needs_fit);

    // Graceful failure on malformed / missing files (never throws uncaught exceptions)
    kr::GuiLayerGridScene bad;
    CHECK_FALSE(kr::gui_load_layer_grid_text("((not valid kicad pcb", "bad.kicad_pcb", bad, err));
    CHECK_FALSE(bad.loaded);
    CHECK_FALSE(err.empty());

    CHECK_FALSE(kr::gui_load_layer_grid_file("", bad, err));
    CHECK_FALSE(kr::gui_load_layer_grid_file("nonexistent_layer_grid_board_12345.kicad_pcb", bad, err));

    // Additional loader & role-inference edge cases:
    // - empty board without layers/Edge.Cuts falls back to F.Cu/B.Cu and 100x80 outline
    // - SMD pads without explicit (layers ...) fall back to footprint layer
    // - signal-net plane -> "Copper plane", mixed >=30% pour -> is_plane_layer,
    //   small <22% power zone -> "Power · 3.3 V", unnamed pad only -> "Signals"
    {
        kr::GuiLayerGridScene empty_sc;
        REQUIRE(kr::gui_load_layer_grid_text("(kicad_pcb (version 20240108) (generator \"pcbnew\"))",
                                             "empty.kicad_pcb", empty_sc, err));
        REQUIRE(empty_sc.layers.size() == 2);
        CHECK(empty_sc.layers[0].name == "F.Cu");
        CHECK(empty_sc.layers[1].name == "B.Cu");
        CHECK(empty_sc.width_mm() == Catch::Approx(100.0));
        CHECK(empty_sc.height_mm() == Catch::Approx(80.0));
        CHECK(empty_sc.outline_edges_mm.size() == 4);

        const std::string edge_pcb = R"PCB((kicad_pcb
          (version 20240108) (generator "pcbnew")
          (layers
            (0 "F.Cu" signal)
            (4 "In1.Cu" power)
            (6 "In2.Cu" signal)
            (2 "B.Cu" signal)
            (25 "Edge.Cuts" user)
          )
          (net 0 "") (net 1 "SIG_NET") (net 2 "+3V3")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Test:PadNoLayersF" (layer "F.Cu") (at 10 10 0)
            (pad "1" smd rect (at 0 0 0) (size 1 1) (net 1 "SIG_NET")))
          (footprint "Test:PadNoLayersB" (layer "B.Cu") (at 12 12 0)
            (pad "1" smd rect (at 0 0 0) (size 1 1) (net 0 "")))
          (segment (start 5 5) (end 25 5) (width 0.25) (layer "F.Cu") (net 1))
          (zone (net 2) (net_name "+3V3") (layer "F.Cu")
            (polygon (pts (xy 1 1) (xy 39 1) (xy 39 25) (xy 1 25)))
            (filled_polygon (layer "F.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 25) (xy 1 25))))
          (zone (net 1) (net_name "SIG_NET") (layer "In1.Cu")
            (polygon (pts (xy 1 1) (xy 39 1) (xy 39 39) (xy 1 39)))
            (filled_polygon (layer "In1.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 39) (xy 1 39))))
          (zone (net 2) (net_name "+3V3") (layer "In2.Cu")
            (polygon (pts (xy 1 1) (xy 10 1) (xy 10 10) (xy 1 10)))
            (filled_polygon (layer "In2.Cu") (pts (xy 1 1) (xy 10 1) (xy 10 10) (xy 1 10))))
        )
        )PCB";
        kr::GuiLayerGridScene edge_sc;
        REQUIRE(kr::gui_load_layer_grid_text(edge_pcb, "edge.kicad_pcb", edge_sc, err));
        REQUIRE(edge_sc.layers.size() == 4);
        CHECK(edge_sc.layers[0].smd_pad_count == 1);
        CHECK(edge_sc.layers[0].is_plane_layer);
        CHECK(edge_sc.layers[0].role_subtitle == "Front \xC2\xB7 Signals and power");
        CHECK(edge_sc.layers[1].role_subtitle == "Copper plane");
        CHECK(edge_sc.layers[2].role_subtitle == "Power \xC2\xB7 3.3 V");
        CHECK(edge_sc.layers[3].smd_pad_count == 1);
        CHECK(edge_sc.layers[3].role_subtitle == "Back \xC2\xB7 Signals");
    }

    // Synchronization with Quick Start board scene across load, switch, and clear
    const fs::path tmp_dir = fs::temp_directory_path() / "hr_test_gui_layer_grid";
    fs::create_directories(tmp_dir);
    const fs::path p1 = tmp_dir / "board_a.kicad_pcb";
    const fs::path p2 = tmp_dir / "board_b.kicad_pcb";
    const fs::path p_bad = tmp_dir / "malformed.kicad_pcb";
    {
        std::ofstream f1(p1, std::ios::binary);
        f1 << build_8layer_reference_pcb();
        std::ofstream f2(p2, std::ios::binary);
        f2 << build_nlayer_minimal_pcb({{0, "F.Cu"}, {2, "B.Cu"}});
        std::ofstream fb(p_bad, std::ios::binary);
        fb << "((corrupted kicad pcb";
    }
    CHECK_FALSE(kr::gui_load_layer_grid_file(p_bad.string(), bad, err));
    CHECK_FALSE(bad.loaded);

    kr::GuiQuickBoardScene qscene;
    kr::GuiLayerGridScene gscene;
    REQUIRE(kr::gui_load_quick_board_file(p1.string(), qscene, err));
    REQUIRE(kr::gui_layer_grid_sync_from_quick_scene(qscene, gscene, err));
    CHECK(gscene.loaded);
    CHECK(gscene.layers.size() == 8);
    CHECK(gscene.file_path == p1.string());

    // Idempotent second sync when path unchanged
    REQUIRE(kr::gui_layer_grid_sync_from_quick_scene(qscene, gscene, err));
    CHECK(gscene.layers.size() == 8);

    // Switch to 2-layer board
    REQUIRE(kr::gui_load_quick_board_file(p2.string(), qscene, err));
    REQUIRE(kr::gui_layer_grid_sync_from_quick_scene(qscene, gscene, err));
    CHECK(gscene.loaded);
    CHECK(gscene.layers.size() == 2);
    CHECK(gscene.file_path == p2.string());

    // Clear quick scene -> clears grid scene
    qscene = kr::GuiQuickBoardScene{};
    REQUIRE(kr::gui_layer_grid_sync_from_quick_scene(qscene, gscene, err));
    CHECK_FALSE(gscene.loaded);
    CHECK(gscene.layers.empty());

    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
}

TEST_CASE("Real corpus multi-layer board loads cleanly into GuiLayerGridScene", "[gui_layer_grid]") {
    const fs::path board = fs::path(KR_SOURCE_DIR) / "bench" / "corpus" / "krt" / "haasoscope_pro_max_test.kicad_pcb";
    if (!fs::is_regular_file(board)) return;
    kr::GuiLayerGridScene sc;
    std::string err;
    REQUIRE(kr::gui_load_layer_grid_file(board.string(), sc, err));
    CHECK(sc.loaded);
    CHECK(sc.layers.size() == 10);
    CHECK(sc.layers.front().name == "F.Cu");
    CHECK(sc.layers.back().name == "B.Cu");
}
