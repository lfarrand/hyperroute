// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/signal_boundary_audit.hpp"
#include "strict_json.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

kr::detail::JsonValue parse_json(std::string_view text) {
    kr::detail::JsonValue out;
    std::string err;
    kr::detail::StrictJsonParser p(text);
    INFO(err);
    REQUIRE(p.parse(out, err));
    return out;
}

// 4-layer board with H = 0.200 mm (200 um) between F.Cu and In1.Cu (3H = 0.600 mm = 600 um).
std::string make_4l_board(const std::string& extra_body, bool with_stackup = true,
                          const std::string& edge_cuts =
                              "(gr_rect (start 0 0) (end 100 60) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n") {
    std::ostringstream o;
    o << "(kicad_pcb (version 20260206) (generator \"test\")\n"
      << "  (layers\n"
      << "    (0 \"F.Cu\" signal)\n"
      << "    (4 \"In1.Cu\" power)\n"
      << "    (6 \"In2.Cu\" power)\n"
      << "    (2 \"B.Cu\" signal)\n"
      << "    (25 \"Edge.Cuts\" user)\n"
      << "  )\n";
    if (with_stackup) {
        o << "  (setup\n"
          << "    (stackup\n"
          << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
          << "      (layer \"dielectric 1\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.4))\n"
          << "      (layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
          << "      (layer \"dielectric 2\" (type \"core\") (thickness 1.0) (material \"FR4\") (epsilon_r 4.4))\n"
          << "      (layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
          << "      (layer \"dielectric 3\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.4))\n"
          << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
          << "    )\n"
          << "  )\n";
    }
    o << "  (net 0 \"\")\n"
      << "  (net 1 \"GND\")\n"
      << "  (net 2 \"SPI_CLK\")\n"
      << "  (net 3 \"USB_CLK\")\n"
      << "  (net 4 \"DIG_DATA\")\n"
      << "  (net 5 \"MIC_IN\")\n"
      << "  (net 6 \"ADC_REF\")\n"
      << "  (net 7 \"+3V3\")\n"
      << "  " << edge_cuts
      << extra_body
      << ")\n";
    return o.str();
}

std::string rect_zone(const std::string& net, const std::string& layer,
                      double x0, double y0, double x1, double y1) {
    std::ostringstream o;
    o << "  (zone (net 1) (net_name \"" << net << "\") (layer \"" << layer << "\") (uuid \"zone-" << layer << "\")\n"
      << "    (polygon (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0 << ") "
      << "(xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n"
      << "    (filled_polygon (layer \"" << layer << "\") (pts "
      << "(xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0 << ") "
      << "(xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n"
      << "  )\n";
    return o.str();
}

// Reference polygon [10, 90] x [10, 50] with an interior slot [40, 60] x [25, 35]
// connected to the outer boundary via a KiCad keyhole bridge along x = 40, y in [10, 25].
std::string slotted_plane_zone(const std::string& net, const std::string& layer) {
    std::ostringstream o;
    o << "  (zone (net 1) (net_name \"" << net << "\") (layer \"" << layer << "\") (uuid \"zone-slot\")\n"
      << "    (polygon (pts (xy 10 10) (xy 90 10) (xy 90 50) (xy 10 50)))\n"
      << "    (filled_polygon (layer \"" << layer << "\") (pts\n"
      << "      (xy 10 10) (xy 40 10) (xy 40 25) (xy 40 35) (xy 60 35) (xy 60 25) (xy 40 25) (xy 40 10)\n"
      << "      (xy 90 10) (xy 90 50) (xy 10 50)\n"
      << "    ))\n"
      << "  )\n";
    return o.str();
}

std::string seg(double x0, double y0, double x1, double y1, double w,
                const std::string& layer, const std::string& net, int net_id) {
    std::ostringstream o;
    o << "  (segment (start " << x0 << " " << y0 << ") (end " << x1 << " " << y1 << ") "
      << "(width " << w << ") (layer \"" << layer << "\") (net " << net_id << "))\n";
    (void)net;
    return o.str();
}

std::string pad_smd(const std::string& num, double x, double y, const std::string& net, int net_id) {
    std::ostringstream o;
    o << "    (pad \"" << num << "\" smd rect (at " << x << " " << y << ") (size 0.8 0.8) "
      << "(layers \"F.Cu\" \"F.Mask\") (net " << net_id << " \"" << net << "\"))\n";
    return o.str();
}

std::string fp_part(const std::string& ref, const std::string& val, const std::string& lib,
                    double x, double y, const std::string& pads,
                    const std::string& sheet_path = {}, const std::string& sheet_name = {}) {
    std::ostringstream o;
    o << "  (footprint \"" << lib << "\" (layer \"F.Cu\") (at " << x << " " << y << ") (uuid \"fp-" << ref << "\")\n"
      << "    (property \"Reference\" \"" << ref << "\")\n"
      << "    (property \"Value\" \"" << val << "\")\n";
    if (!sheet_path.empty()) {
        o << "    (property \"Sheetfile\" \"" << sheet_name << ".kicad_sch\")\n"
          << "    (property \"Sheetname\" \"" << sheet_name << "\")\n"
          << "    (path \"" << sheet_path << "\")\n";
    }
    o << pads << "  )\n";
    return o.str();
}

}  // namespace

TEST_CASE("Fast track at each side of the plane-edge and board-edge 3H limits", "[signal-boundaries]") {
    // H = 0.200 mm -> 3H limit = 0.600 mm. Track width = 0.200 mm (half_w = 0.100 mm).
    // Plane on In1.Cu covers [10, 90] x [10, 50]. Board Edge.Cuts covers [0, 100] x [0, 60].
    //
    // Track 1 (SPI_CLK): centerline at y = 10.40 mm, x in [20, 40] (length 20 mm).
    //   Edge-to-plane-edge distance = 0.40 - 0.10 = 0.30 mm = 1.5 H (< 3.0 H) -> FAIL plane edge.
    //   Distance to board edge (y = 0) = 10.40 - 0.10 = 10.30 mm = 51.5 H -> PASS board edge.
    // Track 2 (USB_CLK): centerline at y = 10.80 mm, x in [20, 40] (length 20 mm).
    //   Edge-to-plane-edge distance = 0.80 - 0.10 = 0.70 mm = 3.5 H (> 3.0 H) -> PASS plane edge.
    //   Distance to board edge = 10.70 mm -> PASS board edge.
    const std::string body =
        rect_zone("GND", "In1.Cu", 10, 10, 90, 50) +
        seg(20, 10.4, 40, 10.4, 0.2, "F.Cu", "SPI_CLK", 2) +
        seg(20, 10.8, 40, 10.8, 0.2, "F.Cu", "USB_CLK", 3);

    const auto pcb = kr::read_kicad_pcb(make_4l_board(body));
    const auto rep = kr::audit_signal_boundaries(pcb);

    CHECK(rep.plane_edge_status == "complete");
    CHECK(rep.board_edge_status == "complete");
    CHECK(rep.fast_nets_checked == 2);
    REQUIRE(rep.edge_findings.size() == 1);

    const auto& f = rep.edge_findings[0];
    CHECK(f.kind == kr::SignalEdgeKind::PlaneEdge);
    CHECK(std::string(kr::signal_edge_code_name(f.kind)) == "si.plane-edge-proximity");
    CHECK(f.net_name == "SPI_CLK");
    CHECK(f.signal_layer == "F.Cu");
    CHECK(f.reference_layer == "In1.Cu");
    CHECK(f.reference_net == "GND");
    CHECK(f.reference_height_um == Catch::Approx(200.0));
    CHECK(f.limit_h == Catch::Approx(3.0));
    CHECK(f.limit_um == Catch::Approx(600.0));
    CHECK(f.min_distance_um == Catch::Approx(300.0).margin(1.0));
    CHECK(f.min_distance_h == Catch::Approx(1.5).margin(0.01));
    CHECK(f.min_distance_w == Catch::Approx(1.5).margin(0.01));
    CHECK(f.sierra_3w_limit_um == Catch::Approx(600.0));
    CHECK(f.length_below_limit_um == Catch::Approx(20000.0).margin(5.0));
    CHECK(f.length_below_limit_h == Catch::Approx(100.0).margin(0.1));
    CHECK(f.limit_source.find("Sierra Circuits") != std::string::npos);
    CHECK(f.limit_source.find("3 track widths") != std::string::npos);

    // Now test board-edge proximity: both sides of 3H = 0.600 mm from y = 0.
    // SPI_CLK at y = 0.45 mm -> edge distance = 0.45 - 0.10 = 0.35 mm = 1.75 H (< 3H) -> FAIL board edge.
    // USB_CLK at y = 0.85 mm -> edge distance = 0.85 - 0.10 = 0.75 mm = 3.75 H (> 3H) -> PASS board edge.
    const std::string body_edge =
        rect_zone("GND", "In1.Cu", 0, 0, 100, 60) +
        seg(20, 0.45, 35, 0.45, 0.2, "F.Cu", "SPI_CLK", 2) +
        seg(20, 0.85, 35, 0.85, 0.2, "F.Cu", "USB_CLK", 3);
    const auto rep_edge = kr::audit_signal_boundaries(kr::read_kicad_pcb(make_4l_board(body_edge)));
    bool saw_board_edge = false;
    for (const auto& ef : rep_edge.edge_findings) {
        if (ef.kind == kr::SignalEdgeKind::BoardEdge) {
            saw_board_edge = true;
            CHECK(ef.net_name == "SPI_CLK");
            CHECK(ef.min_distance_um == Catch::Approx(350.0).margin(1.0));
            CHECK(ef.min_distance_h == Catch::Approx(1.75).margin(0.01));
            CHECK(ef.length_below_limit_um == Catch::Approx(15000.0).margin(5.0));
        }
        CHECK(ef.net_name != "USB_CLK");
    }
    CHECK(saw_board_edge);
}

TEST_CASE("Fast track beside a slot in the reference plane is reported while keyhole bridge is ignored",
          "[signal-boundaries]") {
    // Reference plane [10, 90] x [10, 50] with slot [40, 60] x [25, 35] and keyhole bridge x = 40, y in [10, 25].
    // SPI_CLK runs parallel beside the slot at y = 24.6 mm (x in [42, 58], length 16 mm, width 0.2 mm).
    //   Distance from track edge to slot edge (y = 25.0) = 0.40 - 0.10 = 0.30 mm = 1.5 H (< 3H) -> REPORTED!
    // USB_CLK crosses the internal keyhole bridge at y = 18.0 mm (x in [30, 50], width 0.2 mm).
    //   Both sides of the keyhole bridge are GND copper, and nearest real edge is >= 7 mm away -> CLEAN!
    const std::string body =
        slotted_plane_zone("GND", "In1.Cu") +
        seg(42, 24.6, 58, 24.6, 0.2, "F.Cu", "SPI_CLK", 2) +
        seg(30, 18.0, 50, 18.0, 0.2, "F.Cu", "USB_CLK", 3);

    const auto rep = kr::audit_signal_boundaries(kr::read_kicad_pcb(make_4l_board(body)));
    CHECK(rep.plane_edge_status == "complete");
    REQUIRE(rep.edge_findings.size() == 1);
    const auto& f = rep.edge_findings[0];
    CHECK(f.kind == kr::SignalEdgeKind::PlaneEdge);
    CHECK(f.net_name == "SPI_CLK");
    CHECK(f.min_distance_um == Catch::Approx(300.0).margin(1.0));
    CHECK(f.length_below_limit_um == Catch::Approx(16000.0).margin(5.0));
}

TEST_CASE("Digital net crossing an analog region is reported while a net with a pin in the analog region is excluded",
          "[signal-boundaries]") {
    // Two explicit schematic sheets: Digital (x = 10..30) and Analog (x = 60..85, y = 15..35).
    // DIG_DATA connects U1 (digital) to U2 (digital) via a detour through the analog region [60, 85] x [15, 35].
    //   It has NO pin in the analog region -> REPORTED as si.foreign-region-crossing!
    // SPI_CLK connects U1 (digital) to U3 (analog, an ADC) -> it HAS a pin in the analog region -> EXCLUDED!
    // MIC_IN connects U3 and R3 inside the analog region -> same kind and has pins -> EXCLUDED!
    const std::string body =
        rect_zone("GND", "In1.Cu", 0, 0, 100, 60) +
        fp_part("U1", "STM32F4", "Package_QFP:LQFP-48", 15, 25,
                pad_smd("1", 0, 0, "DIG_DATA", 4) + pad_smd("2", 2, 0, "SPI_CLK", 2) +
                    pad_smd("3", 4, 0, "GND", 1) + pad_smd("4", 6, 0, "+3V3", 7),
                "/dig/u1", "Digital") +
        fp_part("U2", "SN74HC00", "Package_SO:SOIC-14", 25, 45,
                pad_smd("1", 0, 0, "DIG_DATA", 4) + pad_smd("2", 2, 0, "GND", 1) +
                    pad_smd("3", 4, 0, "+3V3", 7),
                "/dig/u2", "Digital") +
        fp_part("U3", "OPA2134", "Package_SO:SOIC-8", 65, 20,
                pad_smd("1", 0, 0, "MIC_IN", 5) + pad_smd("2", 2, 0, "ADC_REF", 6) +
                    pad_smd("3", 4, 0, "SPI_CLK", 2) + pad_smd("4", 6, 0, "GND", 1),
                "/ana/u3", "Analog") +
        fp_part("R3", "10k", "Resistor_SMD:R_0603", 82, 32,
                pad_smd("1", 0, 0, "MIC_IN", 5) + pad_smd("2", 2, 0, "ADC_REF", 6),
                "/ana/r3", "Analog") +
        fp_part("R4", "10k", "Resistor_SMD:R_0603", 65, 34,
                pad_smd("1", 0, 0, "ADC_REF", 6) + pad_smd("2", 2, 0, "GND", 1),
                "/ana/r4", "Analog") +
        // DIG_DATA crosses straight across the analog region at y = 27 from x = 50 to x = 90 (approx 19 mm inside).
        seg(15, 25, 50, 27, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(50, 27, 90, 27, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(90, 27, 25, 45, 0.2, "F.Cu", "DIG_DATA", 4) +
        // SPI_CLK connects U1 to U3 (has a pin in Analog region) -> must NOT be counted!
        seg(17, 25, 69, 20, 0.2, "F.Cu", "SPI_CLK", 2) +
        // MIC_IN stays in Analog region -> must NOT be counted!
        seg(65, 20, 82, 32, 0.2, "F.Cu", "MIC_IN", 5);

    const auto pcb = kr::read_kicad_pcb(make_4l_board(body));
    const auto rep = kr::audit_signal_boundaries(pcb);

    CHECK(rep.foreign_region_status == "complete");
    CHECK(rep.regions_with_geometry >= 2);
    REQUIRE(rep.foreign_region_findings.size() == 1);

    const auto& f = rep.foreign_region_findings[0];
    CHECK(f.net_name == "DIG_DATA");
    CHECK(f.net_kind == "digital");
    CHECK(f.region_kind == "analog_rf");
    CHECK(f.length_inside_um > 10000.0);
    CHECK(f.layers == std::vector<std::string>{"F.Cu"});
    CHECK(f.limit_source.find("Analog Devices") != std::string::npos);
    CHECK(f.reason.find("review point and not an error") != std::string::npos);
}

TEST_CASE("Board without regions or without stackup reports cleanly without guessing", "[signal-boundaries]") {
    // Empty board with only a single track and no parts (no regions) and no stackup.
    const std::string body =
        rect_zone("GND", "In1.Cu", 10, 10, 90, 50) +
        seg(20, 10.3, 40, 10.3, 0.2, "F.Cu", "SPI_CLK", 2);
    const auto pcb = kr::read_kicad_pcb(make_4l_board(body, /*with_stackup=*/false));
    const auto rep = kr::audit_signal_boundaries(pcb);

    CHECK(rep.plane_edge_status == "not_run");
    CHECK(rep.board_edge_status == "not_run");
    CHECK(rep.foreign_region_status == "not_run");
    CHECK(rep.regions_with_geometry == 0);
    CHECK(rep.edge_findings.empty());
    CHECK(rep.foreign_region_findings.empty());
    CHECK_FALSE(rep.unavailable_reasons.empty());
}

TEST_CASE("Signal boundary findings appear in unified JSON, HTML, witnesses, finding order, and obey CLI options",
          "[signal-boundaries]") {
    const std::string body =
        rect_zone("GND", "In1.Cu", 10, 10, 90, 50) +
        fp_part("U1", "STM32F4", "Package_QFP:LQFP-48", 15, 25,
                pad_smd("1", 0, 0, "DIG_DATA", 4) + pad_smd("2", 2, 0, "SPI_CLK", 2) +
                    pad_smd("3", 4, 0, "GND", 1),
                "/dig/u1", "Digital") +
        fp_part("U2", "SN74HC00", "Package_SO:SOIC-14", 25, 45,
                pad_smd("1", 0, 0, "DIG_DATA", 4) + pad_smd("2", 2, 0, "SPI_CLK", 2) +
                    pad_smd("3", 4, 0, "GND", 1),
                "/dig/u2", "Digital") +
        fp_part("U3", "OPA2134", "Package_SO:SOIC-8", 65, 20,
                pad_smd("1", 0, 0, "MIC_IN", 5) + pad_smd("2", 2, 0, "ADC_REF", 6) +
                    pad_smd("3", 4, 0, "GND", 1),
                "/ana/u3", "Analog") +
        fp_part("R3", "10k", "Resistor_SMD:R_0603", 82, 32,
                pad_smd("1", 0, 0, "MIC_IN", 5) + pad_smd("2", 2, 0, "ADC_REF", 6),
                "/ana/r3", "Analog") +
        fp_part("R4", "10k", "Resistor_SMD:R_0603", 65, 36,
                pad_smd("1", 0, 0, "MIC_IN", 5) + pad_smd("2", 2, 0, "GND", 1),
                "/ana/r4", "Analog") +
        // Non-crossing routes on F.Cu so board DRC is completely clean (verdict exit_code == 0):
        // SPI_CLK runs near the top plane edge (y = 10.4, 0.30 mm = 1.5 H) from U1 pad 2 (17,25) to U2 pad 2 (27,45).
        seg(17, 25, 17, 10.4, 0.2, "F.Cu", "SPI_CLK", 2) +
        seg(17, 10.4, 27, 10.4, 0.2, "F.Cu", "SPI_CLK", 2) +
        seg(27, 10.4, 27, 45, 0.2, "F.Cu", "SPI_CLK", 2) +
        // DIG_DATA routes on F.Cu into the analog region [65..84, 20..36] along y = 28 (x = 65..78).
        seg(15, 25, 15, 48, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(15, 48, 25, 48, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(25, 48, 25, 45, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(25, 48, 52, 48, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(52, 48, 52, 28, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(52, 28, 78, 28, 0.2, "F.Cu", "DIG_DATA", 4) +
        // Connect analog nets cleanly around DIG_DATA (x = 82..86, y = 16..18 and y = 36).
        seg(65, 20, 65, 16, 0.2, "F.Cu", "MIC_IN", 5) +
        seg(65, 16, 86, 16, 0.2, "F.Cu", "MIC_IN", 5) +
        seg(86, 16, 86, 39, 0.2, "F.Cu", "MIC_IN", 5) +
        seg(86, 39, 82, 39, 0.2, "F.Cu", "MIC_IN", 5) +
        seg(82, 39, 82, 32, 0.2, "F.Cu", "MIC_IN", 5) +
        seg(82, 39, 65, 39, 0.2, "F.Cu", "MIC_IN", 5) +
        seg(65, 39, 65, 36, 0.2, "F.Cu", "MIC_IN", 5) +
        seg(67, 20, 67, 18, 0.2, "F.Cu", "ADC_REF", 6) +
        seg(67, 18, 84, 18, 0.2, "F.Cu", "ADC_REF", 6) +
        seg(84, 18, 84, 32, 0.2, "F.Cu", "ADC_REF", 6) +
        // GND connects via In1.Cu filled plane with through vias offset from SMD pads (same net as plane).
        seg(19, 25, 21, 25, 0.2, "F.Cu", "GND", 1) +
        "  (via (at 21 25) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        + seg(29, 45, 31, 45, 0.2, "F.Cu", "GND", 1) +
        "  (via (at 31 45) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        + seg(69, 20, 71, 20, 0.2, "F.Cu", "GND", 1) +
        "  (via (at 71 20) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        + seg(67, 36, 69, 36, 0.2, "F.Cu", "GND", 1) +
        "  (via (at 69 36) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n";

    const std::string pcb_text = make_4l_board(body);
    const auto pcb = kr::read_kicad_pcb(pcb_text);
    const auto ures = kr::run_unified_board_audit(pcb);

    // Advisory findings must not fail the board verdict.
    CHECK(ures.verdict.exit_code == 0);
    REQUIRE_FALSE(ures.board_audit.signal_boundaries.edge_findings.empty());
    REQUIRE_FALSE(ures.board_audit.signal_boundaries.foreign_region_findings.empty());

    const std::string json = kr::format_unified_audit_json(ures);
    const auto doc = parse_json(json);
    const auto& sb = doc.obj_val.at("signal_boundaries").obj_val;
    CHECK(sb.at("plane_edge_status").str_val == "complete");
    CHECK(sb.at("foreign_region_status").str_val == "complete");
    CHECK_FALSE(sb.at("edge_findings").arr_val.empty());
    CHECK_FALSE(sb.at("foreign_region_findings").arr_val.empty());

    const std::string html = kr::render_unified_audit_html(ures);
    CHECK(html.find("si.plane-edge-proximity") != std::string::npos);
    CHECK(html.find("si.foreign-region-crossing") != std::string::npos);
    CHECK(html.find("review point and not an error") != std::string::npos);

    // Verify finding_order and finding_witnesses contain both codes.
    bool order_edge = false, order_region = false;
    for (const auto& row : ures.finding_order.rows) {
        if (row.findings.empty()) continue;
        if (row.findings.front().code == "si.plane-edge-proximity") order_edge = true;
        if (row.findings.front().code == "si.foreign-region-crossing") order_region = true;
    }
    CHECK(order_edge);
    CHECK(order_region);

    bool wit_edge = false, wit_region = false;
    for (const auto& w : ures.finding_witnesses.witnesses) {
        if (w.rule_id == "si.plane-edge-proximity") wit_edge = true;
        if (w.rule_id == "si.foreign-region-crossing") wit_region = true;
    }
    CHECK(wit_edge);
    CHECK(wit_region);

    // CLI test: --plane-edge-h 0 disables plane-edge check; --plane-edge-h 1 passes the 1.5 H track.
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "hr_test_signal_boundaries";
    fs::create_directories(dir);
    const fs::path pcb_path = dir / "board.kicad_pcb";
    const fs::path json_off = dir / "audit_off.json";
    const fs::path json_low = dir / "audit_low.json";
    {
        std::ofstream out(pcb_path, std::ios::binary);
        out << pcb_text;
    }
    std::ostringstream out_s, err_s;
    const int rc_off = kr::run_cli({"--pcb-in", pcb_path.string(), "--plane-edge-h", "0",
                                    "--board-edge-h", "0", "--audit-json", json_off.string()},
                                   out_s, err_s);
    INFO(err_s.str());
    CHECK(rc_off == 0);
    {
        std::ifstream in(json_off, std::ios::binary);
        const std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto d = parse_json(txt);
        const auto& sbo = d.obj_val.at("signal_boundaries").obj_val;
        CHECK(sbo.at("plane_edge_status").str_val == "disabled");
        CHECK(sbo.at("board_edge_status").str_val == "disabled");
        CHECK(sbo.at("edge_findings").arr_val.empty());
    }

    const int rc_low = kr::run_cli({"--pcb-in", pcb_path.string(), "--plane-edge-h", "1.0",
                                    "--audit-json", json_low.string()},
                                   out_s, err_s);
    CHECK(rc_low == 0);
    {
        std::ifstream in(json_low, std::ios::binary);
        const std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto d = parse_json(txt);
        const auto& sbl = d.obj_val.at("signal_boundaries").obj_val;
        CHECK(sbl.at("plane_edge_status").str_val == "complete");
        CHECK(sbl.at("edge_findings").arr_val.empty());
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("Own-net signal via antipad is ignored while foreign plane edge is still detected",
          "[signal-boundaries]") {
    // Reference plane [10, 90] x [10, 50] with a small antipad square [49.45, 50.55] x [29.45, 30.55]
    // around SPI_CLK's own through via at (50, 30) (size 0.6, drill 0.3, antipad radius ~0.55 mm).
    // SPI_CLK runs from (30, 30) to (50, 30) far from all outer plane edges -> must NOT trigger a finding.
    const std::string plane_with_antipad =
        "  (zone (net 1) (net_name \"GND\") (layer \"In1.Cu\") (uuid \"zone-ap\")\n"
        "    (polygon (pts (xy 10 10) (xy 90 10) (xy 90 50) (xy 10 50)))\n"
        "    (filled_polygon (layer \"In1.Cu\") (pts\n"
        "      (xy 10 10) (xy 49.45 10) (xy 49.45 29.45) (xy 49.45 30.55) (xy 50.55 30.55)\n"
        "      (xy 50.55 29.45) (xy 49.45 29.45) (xy 49.45 10) (xy 90 10) (xy 90 50) (xy 10 50)\n"
        "    ))\n"
        "  )\n";
    const std::string body =
        plane_with_antipad +
        "  (via (at 50 30) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2))\n" +
        seg(30, 30, 50, 30, 0.2, "F.Cu", "SPI_CLK", 2);
    const auto rep = kr::audit_signal_boundaries(kr::read_kicad_pcb(make_4l_board(body)));
    CHECK(rep.plane_edge_status == "complete");
    CHECK(rep.edge_findings.empty());
}

TEST_CASE("Netlist-clustered regions stay excluded by default until item 301 and opt in cleanly",
          "[signal-boundaries]") {
    // Board with no schematic sheets or KiCad groups: region_infer falls back to Tier-4 netlist_cluster.
    // Analog cluster (U3 + R3 + R4) at x in [65, 84], y in [20, 34]; Digital cluster (U1 + U2) at x in [15, 25].
    const std::string body =
        rect_zone("GND", "In1.Cu", 0, 0, 100, 60) +
        fp_part("U1", "STM32F4", "Package_QFP:LQFP-48", 15, 25,
                pad_smd("1", 0, 0, "DIG_DATA", 4) + pad_smd("2", 2, 0, "SPI_CLK", 2) +
                    pad_smd("3", 4, 0, "GND", 1)) +
        fp_part("U2", "SN74HC00", "Package_SO:SOIC-14", 25, 45,
                pad_smd("1", 0, 0, "DIG_DATA", 4) + pad_smd("2", 2, 0, "SPI_CLK", 2) +
                    pad_smd("3", 4, 0, "GND", 1)) +
        fp_part("U3", "OPA2134", "Package_SO:SOIC-8", 65, 20,
                pad_smd("1", 0, 0, "MIC_IN", 5) + pad_smd("2", 2, 0, "ADC_REF", 6) +
                    pad_smd("3", 4, 0, "GND", 1)) +
        fp_part("R3", "10k", "Resistor_SMD:R_0603", 82, 32,
                pad_smd("1", 0, 0, "MIC_IN", 5) + pad_smd("2", 2, 0, "ADC_REF", 6)) +
        fp_part("R4", "10k", "Resistor_SMD:R_0603", 65, 34,
                pad_smd("1", 0, 0, "MIC_IN", 5) + pad_smd("2", 2, 0, "GND", 1)) +
        seg(15, 25, 50, 27, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(50, 27, 90, 27, 0.2, "F.Cu", "DIG_DATA", 4) +
        seg(90, 27, 25, 45, 0.2, "F.Cu", "DIG_DATA", 4);

    const auto pcb = kr::read_kicad_pcb(make_4l_board(body));

    // Default (include_inferred_regions = false): Tier-4 netlist clusters are skipped per item 341 kill criterion.
    const auto rep_default = kr::audit_signal_boundaries(pcb);
    CHECK(rep_default.foreign_region_status == "not_run");
    CHECK(rep_default.regions_with_geometry == 0);
    CHECK(rep_default.foreign_region_findings.empty());

    // Opt-in (include_inferred_regions = true): Tier-4 netlist cluster crossing is detected.
    kr::SignalBoundaryAuditOptions opt;
    opt.include_inferred_regions = true;
    const auto rep_inferred = kr::audit_signal_boundaries(pcb, nullptr, opt);
    CHECK(rep_inferred.foreign_region_status == "complete");
    CHECK(rep_inferred.regions_with_geometry >= 2);
    REQUIRE_FALSE(rep_inferred.foreign_region_findings.empty());
    CHECK(rep_inferred.foreign_region_findings[0].net_name == "DIG_DATA");
    CHECK(rep_inferred.foreign_region_findings[0].region_source == "netlist_cluster");
}
