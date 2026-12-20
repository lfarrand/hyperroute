// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/commutation_loop.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/region_infer.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMu0 = 4.0 * kPi * 1e-1;  // nH/mm

struct TestPadSpec {
    std::string num;
    double x_mm;
    double y_mm;
    double sx_mm;
    double sy_mm;
    int net_id;
    std::string net_name;
    std::string pin_fn;
    std::string type = "smd";
    double drill_mm = 0.0;
};

struct TestFpSpec {
    std::string lib_id;
    std::string ref;
    std::string val;
    double x_mm;
    double y_mm;
    std::vector<TestPadSpec> pads;
};

struct TestSegSpec {
    double x0, y0, x1, y1, w_mm;
    std::string layer;
    int net_id;
};

struct TestViaSpec {
    double x, y, size_mm, drill_mm;
    std::string l0, l1;
    int net_id;
};

struct TestZoneSpec {
    int net_id;
    std::string net_name;
    std::string layer;
    std::vector<std::pair<double, double>> outline;
    std::vector<std::vector<std::pair<double, double>>> filled_polys;
};

std::string build_pcb_text(
    bool four_layer,
    double h_top_mm,
    double h_core_mm,
    const std::vector<std::pair<int, std::string>>& nets,
    const std::vector<TestFpSpec>& fps,
    const std::vector<TestSegSpec>& segs,
    const std::vector<TestViaSpec>& vias,
    const std::vector<TestZoneSpec>& zones) {
    std::ostringstream o;
    o << "(kicad_pcb (version 20240108) (generator \"test\")\n";
    o << "  (general (thickness " << (four_layer ? (2.0 * h_top_mm + h_core_mm + 0.14) : (h_top_mm + 0.07)) << "))\n";
    o << "  (layers\n"
      << "    (0 \"F.Cu\" signal)\n";
    if (four_layer) {
        o << "    (4 \"In1.Cu\" power)\n"
          << "    (6 \"In2.Cu\" signal)\n";
    }
    o << "    (31 \"B.Cu\" signal)\n"
      << "    (44 \"Edge.Cuts\" user)\n"
      << "  )\n";
    o << "  (setup\n"
      << "    (stackup\n"
      << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n";
    if (four_layer) {
        o << "      (layer \"dielectric 1\" (type \"prepreg\") (thickness " << h_top_mm << ") (material \"FR4\") (epsilon_r 4.2))\n"
          << "      (layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
          << "      (layer \"dielectric 2\" (type \"core\") (thickness " << h_core_mm << ") (material \"FR4\") (epsilon_r 4.4))\n"
          << "      (layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
          << "      (layer \"dielectric 3\" (type \"prepreg\") (thickness " << h_top_mm << ") (material \"FR4\") (epsilon_r 4.2))\n";
    } else {
        o << "      (layer \"dielectric 1\" (type \"core\") (thickness " << h_top_mm << ") (material \"FR4\") (epsilon_r 4.4))\n";
    }
    o << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "    )\n"
      << "  )\n";
    o << "  (net 0 \"\")\n";
    for (const auto& [nid, nname] : nets) {
        o << "  (net " << nid << " \"" << nname << "\")\n";
    }
    o << "  (gr_rect (start 0 0) (end 50 40) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
    for (const auto& fp : fps) {
        o << "  (footprint \"" << fp.lib_id << "\" (layer \"F.Cu\") (at " << fp.x_mm << " " << fp.y_mm << ")\n"
          << "    (property \"Reference\" \"" << fp.ref << "\")\n"
          << "    (property \"Value\" \"" << fp.val << "\")\n";
        for (const auto& p : fp.pads) {
            const std::string layers = (p.type == "thru_hole") ? "\"*.Cu\"" : "\"F.Cu\"";
            o << "    (pad \"" << p.num << "\" " << p.type << " rect (at "
              << (p.x_mm - fp.x_mm) << " " << (p.y_mm - fp.y_mm) << ") (size " << p.sx_mm << " " << p.sy_mm << ")";
            if (p.drill_mm > 0.0) o << " (drill " << p.drill_mm << ")";
            o << " (layers " << layers << ") (net " << p.net_id << " \"" << p.net_name << "\")";
            if (!p.pin_fn.empty()) o << " (pinfunction \"" << p.pin_fn << "\")";
            o << ")\n";
        }
        o << "  )\n";
    }
    for (const auto& s : segs) {
        o << "  (segment (start " << s.x0 << " " << s.y0 << ") (end " << s.x1 << " " << s.y1
          << ") (width " << s.w_mm << ") (layer \"" << s.layer << "\") (net " << s.net_id << "))\n";
    }
    for (const auto& v : vias) {
        o << "  (via (at " << v.x << " " << v.y << ") (size " << v.size_mm << ") (drill " << v.drill_mm
          << ") (layers \"" << v.l0 << "\" \"" << v.l1 << "\") (net " << v.net_id << "))\n";
    }
    for (const auto& z : zones) {
        o << "  (zone (net " << z.net_id << ") (net_name \"" << z.net_name << "\") (layer \"" << z.layer
          << "\") (min_thickness 0.2)\n"
          << "    (connect_pads yes (clearance 0.2))\n"
          << "    (polygon (pts";
        for (const auto& [px, py] : z.outline) o << " (xy " << px << " " << py << ")";
        o << "))\n";
        for (const auto& poly : z.filled_polys) {
            o << "    (filled_polygon (layer \"" << z.layer << "\") (pts";
            for (const auto& [px, py] : poly) o << " (xy " << px << " " << py << ")";
            o << "))\n";
        }
        o << "  )\n";
    }
    o << ")\n";
    return o.str();
}

std::vector<std::pair<double, double>> rect_pts(double x0, double y0, double x1, double y1) {
    return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}

}  // namespace

TEST_CASE("Commutation loop analytical benchmark 1: coplanar rectangular strip loop", "[commutation_loop]") {
    // Grover / Paul exact closed-form rectangular flat-strip loop:
    // L = (mu0/pi) * [ a*ln(2ab/(Rg*(a+d))) + b*ln(2ab/(Rg*(b+d))) + 2*(d - a - b) ]
    auto ref_grover = [](double a, double b, double w, double t) {
        const double rg = 0.2235 * (w + t);
        const double d = std::hypot(a, b);
        return (kMu0 / kPi) * (a * std::log((2.0 * a * b) / (rg * (a + d))) +
                               b * std::log((2.0 * a * b) / (rg * (b + d))) +
                               2.0 * (d - a - b));
    };

    struct Case {
        double a, b, w, t;
    };
    const std::vector<Case> cases = {
        {10.0, 10.0, 0.5, 0.035},
        {20.0, 10.0, 1.0, 0.035},
        {15.0, 5.0, 0.4, 0.070},
        {6.0, 4.0, 0.8, 0.035},
    };

    for (const auto& c : cases) {
        const double expected = ref_grover(c.a, c.b, c.w, c.t);
        const auto rect = kr::estimate_rectangular_loop_inductance_nh(c.a, c.b, c.w, c.t);
        REQUIRE(rect.ok);
        CHECK(rect.within_bounds);
        CHECK(rect.equation_id == "grover_rectangular_strip_loop_v1");
        CHECK(rect.inductance_nh == Approx(expected).margin(1e-6));

        // Verify piecewise-linear 3D Neumann filament loop matches Grover closed form within 0.1%.
        std::vector<kr::LoopFilamentSegment> segs = {
            {{0.0, 0.0}, {c.a, 0.0}, 0.0, 0.0, c.w, c.t, "F.Cu", "VIN", "trace"},
            {{c.a, 0.0}, {c.a, c.b}, 0.0, 0.0, c.w, c.t, "F.Cu", "SW", "trace"},
            {{c.a, c.b}, {0.0, c.b}, 0.0, 0.0, c.w, c.t, "F.Cu", "GND", "trace"},
            {{0.0, c.b}, {0.0, 0.0}, 0.0, 0.0, c.w, c.t, "F.Cu", "C1", "trace"},
        };
        const auto poly = kr::estimate_polygonal_loop_inductance_nh(segs);
        REQUIRE(poly.ok);
        CHECK(poly.inductance_nh == Approx(expected).epsilon(1e-3));

        // Subdivide top and bottom sides into collinear segments: Neumann inductance stays identical!
        std::vector<kr::LoopFilamentSegment> subdiv = {
            {{0.0, 0.0}, {0.4 * c.a, 0.0}, 0.0, 0.0, c.w, c.t, "F.Cu", "VIN", "trace"},
            {{0.4 * c.a, 0.0}, {c.a, 0.0}, 0.0, 0.0, c.w, c.t, "F.Cu", "VIN", "trace"},
            {{c.a, 0.0}, {c.a, c.b}, 0.0, 0.0, c.w, c.t, "F.Cu", "SW", "trace"},
            {{c.a, c.b}, {0.5 * c.a, c.b}, 0.0, 0.0, c.w, c.t, "F.Cu", "GND", "trace"},
            {{0.5 * c.a, c.b}, {0.0, c.b}, 0.0, 0.0, c.w, c.t, "F.Cu", "GND", "trace"},
            {{0.0, c.b}, {0.0, 0.0}, 0.0, 0.0, c.w, c.t, "F.Cu", "C1", "trace"},
        };
        const auto poly_sub = kr::estimate_polygonal_loop_inductance_nh(subdiv);
        REQUIRE(poly_sub.ok);
        CHECK(poly_sub.inductance_nh == Approx(poly.inductance_nh).epsilon(1e-4));
    }

    // Invalid and out-of-bounds parameter checks.
    CHECK_FALSE(kr::estimate_rectangular_loop_inductance_nh(-1.0, 10.0, 0.5).ok);
    CHECK_FALSE(kr::estimate_rectangular_loop_inductance_nh(1.0, 1.0, 10.0).ok);
    CHECK_FALSE(kr::estimate_polygonal_loop_inductance_nh({}).ok);
}

TEST_CASE("Commutation loop analytical benchmark 2: wide microstrip over h=0.21mm vs h=1.065mm",
          "[commutation_loop]") {
    // Standalone analytical comparison: wide microstrip strip (w = 15 mm, l = 12 mm)
    // over h = 0.21 mm (4-layer In1.Cu) vs h = 1.065 mm (2-layer B.Cu) (~5x height ratio).
    const auto est_4l = kr::estimate_microstrip_image_inductance_nh(12.0, 15.0, 0.21, 0.035);
    const auto est_2l = kr::estimate_microstrip_image_inductance_nh(12.0, 15.0, 1.065, 0.035);
    REQUIRE(est_4l.ok);
    REQUIRE(est_2l.ok);
    CHECK(est_4l.within_bounds);
    CHECK(est_2l.within_bounds);
    CHECK(est_4l.equation_id == "microstrip_image_return_v1");

    const double ratio = est_2l.inductance_nh / est_4l.inductance_nh;
    CHECK(ratio > 4.0);
    CHECK(ratio < 5.15);

    // Narrow microstrip branch (w/h < 1), out-of-bounds warnings, and via formulas.
    const auto est_narrow = kr::estimate_microstrip_image_inductance_nh(10.0, 0.25, 1.0, 0.035);
    REQUIRE(est_narrow.ok);
    CHECK(est_narrow.within_bounds);
    CHECK(est_narrow.inductance_nh > 3.0);

    const auto est_oob = kr::estimate_microstrip_image_inductance_nh(10.0, 0.01, 1.0, 0.6);
    REQUIRE(est_oob.ok);
    CHECK_FALSE(est_oob.within_bounds);
    CHECK(est_oob.out_of_bounds_reasons.size() >= 2);
    CHECK_FALSE(kr::estimate_microstrip_image_inductance_nh(0.0, 1.0, 0.2).ok);

    const auto via_pair = kr::estimate_via_pair_inductance_nh(1.6, 3.0, 0.15);
    REQUIRE(via_pair.ok);
    CHECK(via_pair.inductance_nh == Approx((kMu0 * 1.6 / kPi) * std::log(3.0 / 0.15)).epsilon(1e-6));
    CHECK_FALSE(kr::estimate_via_pair_inductance_nh(1.6, 0.2, 0.15).ok);
    CHECK_FALSE(kr::estimate_via_pair_inductance_nh(-1.0, 3.0, 0.15).ok);
    CHECK(kr::estimate_single_via_inductance_nh(1.6, 0.15).ok);
    CHECK_FALSE(kr::estimate_single_via_inductance_nh(0.0, 0.15).ok);

    // Full PCB Stage 1 + Stage 2 test: same wide microstrip forward path over In1.Cu (h=0.21mm)
    // vs 2-layer B.Cu (h=1.065mm).
    auto make_ms_board = [](bool four_layer, double h_mm) {
        const std::vector<std::pair<int, std::string>> nets = {{1, "VIN"}, {2, "SW"}, {3, "GND"}};
        const std::vector<TestFpSpec> fps = {
            {"Capacitor_SMD:C_1206", "C1", "10uF", 5.0, 10.0, {
                {"1", 5.0, 9.0, 1.5, 1.5, 1, "VIN", ""},
                {"2", 5.0, 11.0, 1.5, 1.5, 3, "GND", ""},
            }},
            {"Package_SO:SOIC-8", "U1", "LM2596", 20.0, 10.0, {
                {"1", 20.0, 9.0, 1.5, 1.5, 1, "VIN", "VIN"},
                {"2", 20.0, 10.0, 1.5, 1.5, 2, "SW", "SW"},
                {"3", 20.0, 11.0, 1.5, 1.5, 3, "GND", "GND"},
            }},
        };
        const std::vector<TestSegSpec> segs = {
            {5.0, 9.0, 20.0, 9.0, 6.0, "F.Cu", 1},
        };
        const std::string plane_layer = four_layer ? "In1.Cu" : "B.Cu";
        const std::vector<TestViaSpec> vias = {
            {5.0, 11.0, 0.6, 0.3, "F.Cu", "B.Cu", 3},
            {20.0, 11.0, 0.6, 0.3, "F.Cu", "B.Cu", 3},
        };
        const std::vector<TestZoneSpec> zones = {
            {3, "GND", plane_layer, rect_pts(1.0, 1.0, 45.0, 35.0), {rect_pts(1.0, 1.0, 45.0, 35.0)}},
        };
        return kr::read_kicad_pcb(build_pcb_text(four_layer, h_mm, 1.065, nets, fps, segs, vias, zones));
    };

    kr::CommutationLoopSpec spec;
    spec.name = "ms_bench";
    spec.topology = "buck_monolithic";
    spec.input_cap_ref = "C1";
    spec.high_switch_ref = "U1";
    spec.low_switch_ref = "U1";
    spec.supply_net = "VIN";
    spec.switch_net = "SW";
    spec.return_net = "GND";

    kr::CommutationLoopAuditOptions opt;
    opt.auto_infer_loops = false;
    opt.declared_loops = {spec};

    const auto rep_4l = kr::audit_commutation_loops(make_ms_board(true, 0.21), nullptr, opt);
    const auto rep_2l = kr::audit_commutation_loops(make_ms_board(false, 1.065), nullptr, opt);
    REQUIRE(rep_4l.loops.size() == 1);
    REQUIRE(rep_2l.loops.size() == 1);

    const auto& l4 = rep_4l.loops[0];
    const auto& l2 = rep_2l.loops[0];
    REQUIRE(l4.geometry_ok);
    REQUIRE(l2.geometry_ok);
    REQUIRE(l4.inductance_ok);
    REQUIRE(l2.inductance_ok);
    CHECK(l4.return_plane_layer == "In1.Cu");
    CHECK(l2.return_plane_layer == "B.Cu");
    CHECK(l4.return_plane_height_mm.value() == Approx(0.21).margin(1e-4));
    CHECK(l2.return_plane_height_mm.value() == Approx(1.065).margin(1e-4));

    // Exact ~5.07x vertical flux area ratio (length * h) and strong L_pcb_nh scaling!
    const double flux_ratio = l2.vertical_loop_flux_area_mm2 / l4.vertical_loop_flux_area_mm2;
    CHECK(flux_ratio == Approx(1.065 / 0.21).epsilon(1e-3));
    CHECK(l2.l_pcb_planar_or_microstrip_nh / l4.l_pcb_planar_or_microstrip_nh > 3.5);
    CHECK(l2.l_pcb_nh.value() > 3.8 * l4.l_pcb_nh.value());
}

TEST_CASE("Controlled buck layout ranking: tight In1.Cu-shielded (<2 nH) < wide unshielded < slot-crossing / via-broken",
          "[commutation_loop]") {
    const std::vector<std::pair<int, std::string>> nets = {
        {1, "/VIN"}, {2, "/SW"}, {3, "GND"}, {4, "/VOUT"}, {5, "/SIG"},
    };

    // Layout A: Tight same-layer F.Cu + solid continuous In1.Cu GND return plane at h = 0.21 mm.
    // Zero vias on /VIN and /SW; 2 short GND vias right beside C1 and Q2.
    const std::vector<TestFpSpec> fps_a = {
        {"Capacitor_SMD:C_0805", "C1", "10uF", 10.0, 10.0, {
            {"1", 10.0, 9.0, 1.2, 1.2, 1, "/VIN", ""},
            {"2", 10.0, 11.5, 1.2, 1.2, 3, "GND", ""},
        }},
        {"Package_TO_SOT_SMD:TDSON-8", "Q1", "NMOS", 13.5, 9.5, {
            {"1", 13.0, 9.0, 1.2, 1.2, 1, "/VIN", "D"},
            {"2", 14.0, 10.0, 1.2, 1.2, 2, "/SW", "S"},
        }},
        {"Package_TO_SOT_SMD:TDSON-8", "Q2", "NMOS", 13.5, 12.0, {
            {"1", 14.0, 11.2, 1.2, 1.2, 2, "/SW", "D"},
            {"2", 13.0, 12.0, 1.2, 1.2, 3, "GND", "S"},
        }},
        {"Inductor_SMD:L_6.3x6.3", "L1", "4.7uH", 19.0, 10.5, {
            {"1", 17.5, 10.5, 1.5, 1.5, 2, "/SW", ""},
            {"2", 21.5, 10.5, 1.5, 1.5, 4, "/VOUT", ""},
        }},
    };
    const std::vector<TestSegSpec> segs_a = {
        {10.0, 9.0, 13.0, 9.0, 2.0, "F.Cu", 1},    // /VIN wide copper bridge
        {14.0, 10.0, 14.0, 11.2, 2.0, "F.Cu", 2},  // /SW compact bridge
    };
    const std::vector<TestViaSpec> vias_a = {
        {10.0, 11.5, 0.6, 0.3, "F.Cu", "In1.Cu", 3},
        {13.0, 12.0, 0.6, 0.3, "F.Cu", "In1.Cu", 3},
    };
    const std::vector<TestZoneSpec> zones_a = {
        {3, "GND", "In1.Cu", rect_pts(2.0, 2.0, 45.0, 35.0), {rect_pts(2.0, 2.0, 45.0, 35.0)}},
    };
    const kr::KiCadPcb pcb_a =
        kr::read_kicad_pcb(build_pcb_text(true, 0.21, 1.065, nets, fps_a, segs_a, vias_a, zones_a));

    // Layout B: Wide unshielded 2-layer coplanar loop (14 mm x 8 mm on F.Cu, no continuous return plane).
    const std::vector<TestFpSpec> fps_b = {
        {"Capacitor_SMD:C_0805", "C1", "10uF", 6.0, 12.0, {
            {"1", 6.0, 8.0, 1.2, 1.2, 1, "/VIN", ""},
            {"2", 6.0, 16.0, 1.2, 1.2, 3, "GND", ""},
        }},
        {"Package_TO_SOT_SMD:TDSON-8", "Q1", "NMOS", 20.0, 9.0, {
            {"1", 20.0, 8.0, 1.2, 1.2, 1, "/VIN", "D"},
            {"2", 20.0, 11.0, 1.2, 1.2, 2, "/SW", "S"},
        }},
        {"Package_TO_SOT_SMD:TDSON-8", "Q2", "NMOS", 20.0, 15.0, {
            {"1", 20.0, 13.0, 1.2, 1.2, 2, "/SW", "D"},
            {"2", 20.0, 16.0, 1.2, 1.2, 3, "GND", "S"},
        }},
        {"Inductor_SMD:L_6.3x6.3", "L1", "4.7uH", 26.0, 12.0, {
            {"1", 25.0, 12.0, 1.5, 1.5, 2, "/SW", ""},
            {"2", 29.0, 12.0, 1.5, 1.5, 4, "/VOUT", ""},
        }},
    };
    const std::vector<TestSegSpec> segs_b = {
        {6.0, 8.0, 20.0, 8.0, 0.8, "F.Cu", 1},
        {20.0, 11.0, 20.0, 13.0, 0.8, "F.Cu", 2},
        {20.0, 16.0, 6.0, 16.0, 0.8, "F.Cu", 3},
    };
    const kr::KiCadPcb pcb_b =
        kr::read_kicad_pcb(build_pcb_text(false, 1.065, 1.065, nets, fps_b, segs_b, {}, {}));

    // Layout C: Return-plane-slot-crossing + via-broken pulsed path on a 4-layer board!
    // /VIN crosses an Item 191 merged antipad slot on F.Cu (row of tightly pitched foreign /SIG
    // vias merging their In1.Cu antipads into a 7.2 mm slot), AND /SW drops through full-board
    // vias to B.Cu and back!
    const std::vector<TestSegSpec> segs_c = {
        {6.0, 8.0, 20.0, 8.0, 0.6, "F.Cu", 1},     // /VIN crosses Item 191 In1.Cu antipad slot at x=13
        {20.0, 11.0, 22.0, 11.0, 0.6, "F.Cu", 2},
        {22.0, 11.0, 22.0, 13.0, 0.6, "B.Cu", 2},  // via-broken pulsed /SW path on B.Cu!
        {22.0, 13.0, 20.0, 13.0, 0.6, "F.Cu", 2},
        {20.0, 16.0, 6.0, 16.0, 0.6, "F.Cu", 3},
    };
    std::vector<TestViaSpec> vias_c = {
        {22.0, 11.0, 0.6, 0.3, "F.Cu", "B.Cu", 2},  // pulsed forward via down
        {22.0, 13.0, 0.6, 0.3, "F.Cu", "B.Cu", 2},  // pulsed forward via up
        {6.0, 16.0, 0.6, 0.3, "F.Cu", "B.Cu", 3},
        {20.0, 16.0, 0.6, 0.3, "F.Cu", "B.Cu", 3},
    };
    // Row of 10 tightly pitched /SIG vias at x = 13.0 mm, y = 4.0 .. 11.2 mm (0.8 mm pitch)
    // creating a 7.2 mm merged antipad slot in In1.Cu directly under the /VIN segment!
    for (int k = 0; k < 10; ++k) {
        vias_c.push_back({13.0, 4.0 + 0.8 * static_cast<double>(k), 0.7, 0.4, "F.Cu", "B.Cu", 5});
    }
    // In1.Cu GND split into two refilled regions separated by a 1.0 mm slot at x = 12.5..13.5 mm.
    const std::vector<TestZoneSpec> zones_c = {
        {3, "GND", "In1.Cu", rect_pts(2.0, 2.0, 45.0, 35.0),
         {rect_pts(2.0, 2.0, 12.5, 35.0), rect_pts(13.5, 2.0, 45.0, 35.0)}},
    };
    const kr::KiCadPcb pcb_c =
        kr::read_kicad_pcb(build_pcb_text(true, 0.21, 1.065, nets, fps_b, segs_c, vias_c, zones_c));

    // Run full BoardAudit on all 3 layouts (auto-inferring the discrete buck commutation loop!).
    const auto ba_a = kr::audit_board(pcb_a);
    const auto ba_b = kr::audit_board(pcb_b);
    const auto ba_c = kr::audit_board(pcb_c);

    REQUIRE(ba_a.commutation_loops.loops.size() == 1);
    REQUIRE(ba_b.commutation_loops.loops.size() == 1);
    REQUIRE(ba_c.commutation_loops.loops.size() == 1);

    const auto& la = ba_a.commutation_loops.loops[0];
    const auto& lb = ba_b.commutation_loops.loops[0];
    const auto& lc = ba_c.commutation_loops.loops[0];

    // Check Stage 1 exact geometry findings.
    REQUIRE(la.geometry_ok);
    REQUIRE(lb.geometry_ok);
    REQUIRE(lc.geometry_ok);
    CHECK(la.source == "topology_discovered");
    CHECK(la.topology == "buck_discrete");
    CHECK(la.return_plane_continuous);
    CHECK(la.pulsed_forward_via_count == 0);
    CHECK(la.slot_crossings.empty());

    CHECK_FALSE(lb.return_plane_continuous);
    CHECK(lb.planar_loop_area_mm2 > 50.0);

    CHECK(lc.pulsed_forward_via_count == 2);
    CHECK_FALSE(lc.slot_crossings.empty());
    bool has_item191_link = false;
    for (const auto& sc : lc.slot_crossings) {
        if (sc.source == "item191_merged_plane_antipad_slot") has_item191_link = true;
    }
    CHECK(has_item191_link);
    CHECK(ba_c.commutation_loops.loops_with_slot_crossings == 1);
    CHECK(ba_c.commutation_loops.loops_with_pulsed_vias == 1);

    // Verify strict monotonic ranking: tight In1.Cu shielded (< 2 nH) < wide unshielded < slot-crossing / via-broken!
    REQUIRE(la.l_pcb_nh.has_value());
    REQUIRE(lb.l_pcb_nh.has_value());
    REQUIRE(lc.l_pcb_nh.has_value());
    CHECK(*la.l_pcb_nh < 2.0);
    CHECK(*la.l_pcb_nh < *lb.l_pcb_nh);
    CHECK(*lb.l_pcb_nh < *lc.l_pcb_nh);
}

TEST_CASE("Commutation loop covers boost/half-bridge inference, concave pours, plane voids, TH pads, and fallbacks",
          "[commutation_loop]") {
    // 1. Boost discrete (FET + catch diode on /SW -> /VOUT) + U-shaped concave pour + TH cap + plane void.
    const std::vector<std::pair<int, std::string>> nets = {
        {1, "/VOUT"}, {2, "/SW"}, {3, "GND"}, {4, "/VIN"},
    };
    const std::vector<TestFpSpec> fps = {
        {"Capacitor_THT:CP_Radial", "C1", "47uF", 8.0, 12.0, {
            {"1", 8.0, 8.0, 1.8, 1.8, 1, "/VOUT", "", "thru_hole", 0.8},
            {"2", 8.0, 16.0, 1.8, 1.8, 3, "GND", "", "thru_hole", 0.8},
        }},
        {"Diode_SMD:D_SMB", "D1", "SS34", 20.0, 9.0, {
            {"1", 20.0, 8.0, 1.2, 1.2, 1, "/VOUT", "K"},
            {"2", 20.0, 11.0, 1.2, 1.2, 2, "/SW", "A"},
        }},
        {"Package_TO_SOT_SMD:TDSON-8", "Q1", "NMOS", 20.0, 15.0, {
            {"1", 20.0, 13.0, 1.2, 1.2, 2, "/SW", "D"},
            {"2", 20.0, 16.0, 1.2, 1.2, 3, "GND", "S"},
        }},
        {"Inductor_SMD:L_6.3x6.3", "L1", "10uH", 26.0, 12.0, {
            {"1", 25.0, 12.0, 1.5, 1.5, 2, "/SW", ""},
            {"2", 29.0, 12.0, 1.5, 1.5, 4, "/VIN", ""},
        }},
    };
    // Concave U-shaped refilled pour on F.Cu for /VOUT forcing visibility waypoint detour around notch!
    const std::vector<std::pair<double, double>> u_pour = {
        {6.5, 4.0}, {21.5, 4.0}, {21.5, 9.5}, {18.5, 9.5},
        {18.5, 6.0}, {10.0, 6.0}, {10.0, 9.5}, {6.5, 9.5},
    };
    const std::vector<TestSegSpec> segs = {
        {20.0, 11.0, 20.0, 13.0, 0.8, "F.Cu", 2},
        {20.0, 16.0, 8.0, 16.0, 0.8, "F.Cu", 3},
    };
    // Pure refilled plane void (no antipad holes) on In1.Cu at x=13..15 mm under the /VOUT path,
    // plus an unrefilled zone on B.Cu to verify unrefilled_zone_ignored handling.
    const std::vector<TestZoneSpec> zones = {
        {1, "/VOUT", "F.Cu", u_pour, {u_pour}},
        {3, "GND", "In1.Cu", rect_pts(2.0, 2.0, 45.0, 35.0),
         {rect_pts(2.0, 2.0, 13.0, 35.0), rect_pts(15.0, 2.0, 45.0, 35.0)}},
        {3, "GND", "B.Cu", rect_pts(2.0, 2.0, 45.0, 35.0), {}},
    };
    const kr::KiCadPcb pcb_boost =
        kr::read_kicad_pcb(build_pcb_text(true, 0.21, 1.065, nets, fps, segs, {}, zones));

    const auto rep_boost = kr::audit_commutation_loops(pcb_boost);
    REQUIRE(rep_boost.loops.size() == 1);
    const auto& lb = rep_boost.loops[0];
    CHECK(lb.topology == "boost_discrete");
    CHECK(lb.geometry_ok);
    CHECK(lb.inductance_ok);
    CHECK_FALSE(lb.slot_crossings.empty());
    bool saw_void = false;
    for (const auto& sc : lb.slot_crossings) {
        if (sc.source == "refilled_plane_void") saw_void = true;
    }
    CHECK(saw_void);

    // 2. Disconnected copper branch refuses geometry cleanly.
    const kr::KiCadPcb pcb_open =
        kr::read_kicad_pcb(build_pcb_text(true, 0.21, 1.065, nets, fps, {}, {}, {}));
    const auto rep_open = kr::audit_commutation_loops(pcb_open);
    REQUIRE(rep_open.loops.size() == 1);
    CHECK_FALSE(rep_open.loops[0].geometry_ok);
    CHECK_FALSE(rep_open.loops[0].inductance_ok);

    // 3. Board without dielectric plies uses board_thickness_fallback cleanly.
    const std::string no_stackup_pcb = R"((kicad_pcb (version 20240108) (generator "test")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "VIN") (net 2 "SW") (net 3 "GND")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
  (footprint "Capacitor_SMD:C_0805" (layer "F.Cu") (at 10 10)
    (property "Reference" "C1") (property "Value" "10uF")
    (pad "1" smd rect (at 0 -1) (size 1.2 1.2) (layers "F.Cu") (net 1 "VIN"))
    (pad "2" smd rect (at 0 1) (size 1.2 1.2) (layers "F.Cu") (net 3 "GND")))
  (footprint "Package_SO:SOIC-8" (layer "F.Cu") (at 18 10)
    (property "Reference" "U1") (property "Value" "LM2596")
    (pad "1" smd rect (at 0 -1) (size 1.2 1.2) (layers "F.Cu") (net 1 "VIN") (pinfunction "VIN"))
    (pad "2" smd rect (at 0 0) (size 1.2 1.2) (layers "F.Cu") (net 2 "SW") (pinfunction "SW"))
    (pad "3" smd rect (at 0 1) (size 1.2 1.2) (layers "F.Cu") (net 3 "GND") (pinfunction "GND")))
  (segment (start 10 9) (end 18 9) (width 2.0) (layer "F.Cu") (net 1))
  (via (at 10 11) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 3))
  (via (at 18 11) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 3))
  (zone (net 3) (net_name "GND") (layer "B.Cu") (min_thickness 0.2)
    (connect_pads yes (clearance 0.2))
    (polygon (pts (xy 2 2) (xy 38 2) (xy 38 28) (xy 2 28)))
    (filled_polygon (layer "B.Cu") (pts (xy 2 2) (xy 38 2) (xy 38 28) (xy 2 28))))
))";
    const auto rep_fb = kr::audit_commutation_loops(kr::read_kicad_pcb(no_stackup_pcb));
    REQUIRE(rep_fb.loops.size() == 1);
    CHECK(rep_fb.loops[0].geometry_ok);
    CHECK(rep_fb.loops[0].inductance_ok);
    CHECK(rep_fb.loops[0].stackup_height_source == "board_thickness_fallback");
    CHECK(rep_fb.loops[0].return_plane_height_mm.value() == Approx(1.53).margin(0.05));
}

TEST_CASE("Commutation loop covers hybrid slot+via JSON/HTML, escaping, T-junctions, arcs, and parser errors",
          "[commutation_loop]") {
    // 1. Connected In1.Cu plane (return_path uses In1.Cu!) WITH a local Item 191 antipad slot
    //    AND a pulsed forward segment dropping through vias to B.Cu -> exercises hybrid regime,
    //    slot_crossings JSON, via_transitions JSON, T-junction segment split, and special escaping!
    const std::vector<std::pair<int, std::string>> nets = {
        {1, "/VIN"}, {2, "/SW"}, {3, "GND"}, {4, "/SIG"},
    };
    const std::vector<TestFpSpec> fps = {
        {"Capacitor_SMD:C_0805", "C1", "10uF", 6.0, 12.0, {
            {"1", 6.0, 8.0, 1.2, 1.2, 1, "/VIN", ""},
            {"2", 6.0, 16.0, 1.2, 1.2, 3, "GND", ""},
        }},
        {"Package_TO_SOT_SMD:TDSON-8", "Q1", "NMOS", 20.0, 9.0, {
            {"1", 20.0, 8.0, 1.2, 1.2, 1, "/VIN", "D"},
            {"2", 20.0, 11.0, 1.2, 1.2, 2, "/SW", "S"},
        }},
        {"Package_TO_SOT_SMD:TDSON-8", "Q2", "NMOS", 20.0, 15.0, {
            {"1", 20.0, 13.0, 1.2, 1.2, 2, "/SW", "D"},
            {"2", 20.0, 16.0, 1.2, 1.2, 3, "GND", "S"},
        }},
    };
    const std::vector<TestSegSpec> segs = {
        {6.0, 8.0, 14.0, 8.0, 0.6, "F.Cu", 1},     // /VIN crosses Item 191 antipad slot at x=12
        {12.0, 7.0, 12.0, 9.0, 0.4, "F.Cu", 1},    // T-junction intersecting segment on /VIN
        {14.0, 8.0, 20.0, 8.0, 0.6, "F.Cu", 1},
        {20.0, 11.0, 22.0, 11.0, 0.6, "F.Cu", 2},
        {22.0, 11.0, 22.0, 13.0, 0.6, "B.Cu", 2},  // via-broken /SW on B.Cu
        {22.0, 13.0, 20.0, 13.0, 0.6, "F.Cu", 2},
    };
    std::vector<TestViaSpec> vias = {
        {22.0, 11.0, 0.6, 0.3, "F.Cu", "B.Cu", 2},
        {22.0, 13.0, 0.6, 0.3, "F.Cu", "B.Cu", 2},
        {6.0, 16.0, 0.6, 0.3, "F.Cu", "In1.Cu", 3},
        {20.0, 16.0, 0.6, 0.3, "F.Cu", "In1.Cu", 3},
    };
    for (int k = 0; k < 5; ++k) {
        vias.push_back({12.0, 6.4 + 0.8 * static_cast<double>(k), 0.7, 0.4, "F.Cu", "B.Cu", 4});
    }
    // Continuous In1.Cu polygon along y = 11..35 (so return_path uses In1.Cu!) with a cutout
    // slot around the 5 tightly pitched /SIG vias at x = 12.0 directly under /VIN (y = 8.0).
    const std::vector<std::pair<double, double>> notched_in1 = {
        {2.0, 2.0}, {11.4, 2.0}, {11.4, 10.6}, {12.6, 10.6},
        {12.6, 2.0}, {45.0, 2.0}, {45.0, 35.0}, {2.0, 35.0},
    };
    const std::vector<TestZoneSpec> zones = {
        {3, "GND", "In1.Cu", rect_pts(2.0, 2.0, 45.0, 35.0), {notched_in1}},
    };
    const kr::KiCadPcb pcb_hybrid =
        kr::read_kicad_pcb(build_pcb_text(true, 0.21, 1.065, nets, fps, segs, vias, zones));

    kr::CommutationLoopSpec spec;
    spec.name = "loop<A>&'\"\\\t\n\r\b\f\x01";
    spec.topology = "half_bridge";
    spec.input_cap_ref = "C1";
    spec.high_switch_ref = "Q1";
    spec.low_switch_ref = "Q2";
    spec.supply_net = "/VIN";
    spec.switch_net = "/SW";
    spec.return_net = "GND";

    kr::CommutationLoopAuditOptions opt;
    opt.auto_infer_loops = false;
    opt.declared_loops = {spec};
    const auto rep = kr::audit_commutation_loops(pcb_hybrid, nullptr, opt);
    REQUIRE(rep.loops.size() == 1);
    const auto& r = rep.loops[0];
    REQUIRE(r.geometry_ok);
    REQUIRE(r.inductance_ok);
    CHECK(r.equation_family == "hybrid_microstrip_slot_detour_via_v1");
    CHECK(r.pulsed_forward_via_count == 2);
    CHECK(r.return_path_via_count == 2);
    CHECK_FALSE(r.slot_crossings.empty());

    const std::string json = kr::format_commutation_loop_audit_json(rep, 0);
    CHECK_THAT(json, ContainsSubstring("\"item191_merged_plane_antipad_slot\""));
    CHECK_THAT(json, ContainsSubstring("\"pulsed_forward\""));
    CHECK_THAT(json, ContainsSubstring("\\u0001"));
    const std::string html = kr::render_commutation_loop_audit_html(rep);
    CHECK_THAT(html, ContainsSubstring("&lt;A&gt;&amp;&#39;&quot;"));

    // 2. Disconnected return path (supply and switch connected, return open) -> refuses cleanly.
    const kr::KiCadPcb pcb_ret_open =
        kr::read_kicad_pcb(build_pcb_text(true, 0.21, 1.065, nets, fps, segs,
                                          {{22.0, 11.0, 0.6, 0.3, "F.Cu", "B.Cu", 2},
                                           {22.0, 13.0, 0.6, 0.3, "F.Cu", "B.Cu", 2}},
                                          {}));
    const auto rep_open = kr::audit_commutation_loops(pcb_ret_open, nullptr, opt);
    REQUIRE(rep_open.loops.size() == 1);
    CHECK_FALSE(rep_open.loops[0].geometry_ok);
    CHECK_THAT(rep_open.loops[0].geometry_refusal_reason, ContainsSubstring("GND"));

    // 3. Extra analytical bounds, status string, and parser error branches.
    const auto wide_oob = kr::estimate_microstrip_image_inductance_nh(10.0, 50.0, 0.2, 0.035);
    REQUIRE(wide_oob.ok);
    CHECK_FALSE(wide_oob.within_bounds);
    CHECK(std::string(kr::commutation_overshoot_status_name(
              kr::CommutationOvershootStatus::UnassessedMissingPcbInductance)) ==
          "unassessed_missing_pcb_inductance");
    CHECK_THROWS_AS(kr::parse_commutation_loops_json("[123]"), std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_commutation_loops_json(R"([{"input_cap_ref":""}])"), std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_commutation_loops_json(
                        R"([{"input_cap_ref":"C1","high_switch_ref":"U1","supply_net":"VIN","return_net":"GND","name":42}])"),
                    std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_commutation_loops_json(
                        R"([{"input_cap_ref":"C1","high_switch_ref":"U1","supply_net":"VIN","return_net":"GND","l_pkg_nh":"bad"}])"),
                    std::invalid_argument);

    // 4. Empty commutation report HTML and JSON.
    kr::CommutationLoopAuditReport empty_rep;
    empty_rep.decision_39_disclaimer = kr::commutation_decision_39_disclaimer();
    CHECK_THAT(kr::render_commutation_loop_audit_html(empty_rep),
               ContainsSubstring("No declared or topology-inferred switching commutation loops found."));
}

TEST_CASE("Strict Decision 39 package separation and overshoot refusal", "[commutation_loop]") {
    const std::vector<std::pair<int, std::string>> nets = {{1, "VIN"}, {2, "SW"}, {3, "GND"}, {4, "VOUT"}};
    const std::vector<TestFpSpec> fps = {
        {"Capacitor_SMD:C_0805", "C1", "10uF", 10.0, 10.0, {
            {"1", 10.0, 9.0, 1.2, 1.2, 1, "VIN", ""},
            {"2", 10.0, 11.0, 1.2, 1.2, 3, "GND", ""},
        }},
        {"Package_SO:SOIC-8", "U1", "TPS54331", 15.0, 10.0, {
            {"1", 15.0, 9.0, 1.2, 1.2, 1, "VIN", "VIN"},
            {"2", 15.0, 10.0, 1.2, 1.2, 2, "SW", "SW"},
            {"3", 15.0, 11.0, 1.2, 1.2, 3, "GND", "GND"},
        }},
        {"Inductor_SMD:L_6.3x6.3", "L1", "4.7uH", 21.0, 10.0, {
            {"1", 20.0, 10.0, 1.5, 1.5, 2, "SW", ""},
            {"2", 24.0, 10.0, 1.5, 1.5, 4, "VOUT", ""},
        }},
    };
    const std::vector<TestSegSpec> segs = {
        {10.0, 9.0, 15.0, 9.0, 1.5, "F.Cu", 1},
        {15.0, 11.0, 10.0, 11.0, 1.5, "F.Cu", 3},
    };
    const std::vector<TestZoneSpec> zones = {
        {3, "GND", "In1.Cu", rect_pts(2.0, 2.0, 40.0, 30.0), {rect_pts(2.0, 2.0, 40.0, 30.0)}},
    };
    const kr::KiCadPcb pcb =
        kr::read_kicad_pcb(build_pcb_text(true, 0.21, 1.065, nets, fps, segs, {}, zones));

    // Case 1: Neither di_dt_a_per_ns nor l_pkg_nh supplied -> MUST REFUSE.
    {
        kr::CommutationLoopAuditOptions opt;
        opt.auto_infer_loops = true;
        const auto rep = kr::audit_commutation_loops(pcb, nullptr, opt);
        REQUIRE(rep.loops.size() == 1);
        const auto& r = rep.loops[0];
        CHECK(r.topology == "buck_monolithic");
        CHECK(r.switch_bridge_internal);
        CHECK(r.inductance_ok);
        CHECK(r.l_pcb_nh.has_value());
        CHECK_FALSE(r.l_pkg_nh.has_value());
        CHECK_FALSE(r.l_total_nh.has_value());
        CHECK_FALSE(r.v_overshoot_estimate_v.has_value());
        CHECK(r.overshoot_status == kr::CommutationOvershootStatus::UnassessedMissingEdgeRateOrPkgInductance);
        CHECK(std::string(kr::commutation_overshoot_status_name(r.overshoot_status)) ==
              "unassessed_missing_edge_rate_or_pkg_inductance");
        CHECK(r.ringing_signoff_verdict == "refused");
        CHECK(r.validation_status == "unvalidated_closed_form_estimate");
        CHECK_THAT(r.decision_39_disclaimer, ContainsSubstring("decision 39"));
        CHECK(rep.overshoot_refusals == 1);

        const std::string json = kr::format_commutation_loop_audit_json(rep, 0);
        CHECK_THAT(json, ContainsSubstring("\"unassessed_missing_edge_rate_or_pkg_inductance\""));
        CHECK_THAT(json, ContainsSubstring("\"v_overshoot_estimate_v\": null"));
        CHECK_THAT(json, ContainsSubstring("\"l_pkg_nh\": null"));
        CHECK_THAT(json, ContainsSubstring("\"l_total_nh\": null"));
        CHECK_THAT(json, ContainsSubstring("\"ringing_signoff_verdict\": \"refused\""));
        CHECK_THAT(json, ContainsSubstring("\"unvalidated_closed_form_estimate\""));
    }

    // Case 2: Only di_dt_a_per_ns supplied (l_pkg_nh missing) -> MUST REFUSE.
    {
        kr::CommutationLoopSpec spec;
        spec.name = "missing_pkg";
        spec.topology = "buck_monolithic";
        spec.input_cap_ref = "C1";
        spec.high_switch_ref = "U1";
        spec.low_switch_ref = "U1";
        spec.supply_net = "VIN";
        spec.return_net = "GND";
        spec.di_dt_a_per_ns = 1.5;

        kr::CommutationLoopAuditOptions opt;
        opt.auto_infer_loops = false;
        opt.declared_loops = {spec};
        const auto rep = kr::audit_commutation_loops(pcb, nullptr, opt);
        REQUIRE(rep.loops.size() == 1);
        CHECK(rep.loops[0].overshoot_status ==
              kr::CommutationOvershootStatus::UnassessedMissingEdgeRateOrPkgInductance);
        CHECK_FALSE(rep.loops[0].v_overshoot_estimate_v.has_value());
        CHECK(rep.loops[0].ringing_signoff_verdict == "refused");
    }

    // Case 3: Only l_pkg_nh supplied (di_dt_a_per_ns missing) -> MUST REFUSE.
    {
        kr::CommutationLoopSpec spec;
        spec.name = "missing_didt";
        spec.topology = "buck_monolithic";
        spec.input_cap_ref = "C1";
        spec.high_switch_ref = "U1";
        spec.low_switch_ref = "U1";
        spec.supply_net = "VIN";
        spec.return_net = "GND";
        spec.l_pkg_nh = 2.5;

        kr::CommutationLoopAuditOptions opt;
        opt.auto_infer_loops = false;
        opt.declared_loops = {spec};
        const auto rep = kr::audit_commutation_loops(pcb, nullptr, opt);
        REQUIRE(rep.loops.size() == 1);
        CHECK(rep.loops[0].overshoot_status ==
              kr::CommutationOvershootStatus::UnassessedMissingEdgeRateOrPkgInductance);
        CHECK_FALSE(rep.loops[0].v_overshoot_estimate_v.has_value());
        CHECK(rep.loops[0].ringing_signoff_verdict == "refused");
    }

    // Case 4: Both di_dt_a_per_ns and l_pkg_nh supplied -> keeps L_pcb strictly separate from L_pkg,
    // emits analytical V_overshoot = (L_pcb + L_pkg) * di/dt, and NEVER claims hardware pass/fail!
    {
        kr::CommutationLoopSpec spec;
        spec.name = "with_inputs";
        spec.topology = "buck_monolithic";
        spec.input_cap_ref = "C1";
        spec.high_switch_ref = "U1";
        spec.low_switch_ref = "U1";
        spec.supply_net = "VIN";
        spec.return_net = "GND";
        spec.di_dt_a_per_ns = 2.0;
        spec.l_pkg_nh = 3.0;

        kr::CommutationLoopAuditOptions opt;
        opt.auto_infer_loops = false;
        opt.declared_loops = {spec};
        const auto rep = kr::audit_commutation_loops(pcb, nullptr, opt);
        REQUIRE(rep.loops.size() == 1);
        const auto& r = rep.loops[0];
        REQUIRE(r.l_pcb_nh.has_value());
        REQUIRE(r.l_pkg_nh.has_value());
        REQUIRE(r.l_total_nh.has_value());
        REQUIRE(r.v_overshoot_estimate_v.has_value());
        CHECK(*r.l_pkg_nh == Approx(3.0));
        CHECK(*r.l_total_nh == Approx(*r.l_pcb_nh + 3.0));
        CHECK(*r.v_overshoot_estimate_v == Approx((*r.l_pcb_nh + 3.0) * 2.0));
        CHECK(r.overshoot_status == kr::CommutationOvershootStatus::EstimatedOnlyNotValidated);
        CHECK(r.ringing_signoff_verdict == "unvalidated_estimate_only");
        CHECK(r.ringing_signoff_verdict != "pass");
        CHECK(r.ringing_signoff_verdict != "fail");

        const std::string html = kr::render_commutation_loop_audit_html(rep);
        CHECK_THAT(html, ContainsSubstring("Decision 39 notice"));
        CHECK_THAT(html, ContainsSubstring("estimated_only_not_validated"));
    }
}

TEST_CASE("Topology inference covers FET+diode buck, boost, closest C_in selection, pours, and refusals",
          "[commutation_loop]") {
    // Discrete FET + diode nonsynchronous buck with two bypass capacitors (C1 close, C2 far)
    // and refilled F.Cu pours connecting /VIN and /SW.
    const std::vector<std::pair<int, std::string>> nets = {
        {1, "/VIN"}, {2, "/SW"}, {3, "GND"}, {4, "/VOUT"},
    };
    const std::vector<TestFpSpec> fps = {
        {"Capacitor_SMD:C_0805", "C1", "10uF", 10.0, 10.0, {
            {"1", 10.0, 9.0, 1.2, 1.2, 1, "/VIN", ""},
            {"2", 10.0, 11.5, 1.2, 1.2, 3, "GND", ""},
        }},
        {"Capacitor_SMD:C_1206", "C2", "100uF", 40.0, 30.0, {
            {"1", 40.0, 29.0, 1.5, 1.5, 1, "/VIN", ""},
            {"2", 40.0, 31.0, 1.5, 1.5, 3, "GND", ""},
        }},
        {"Package_TO_SOT_SMD:TDSON-8", "Q1", "NMOS", 14.0, 9.5, {
            {"1", 13.5, 9.0, 1.2, 1.2, 1, "/VIN", "D"},
            {"2", 14.5, 10.0, 1.2, 1.2, 2, "/SW", "S"},
        }},
        {"Diode_SMD:D_SMB", "D1", "SS34", 14.0, 12.0, {
            {"1", 14.5, 11.2, 1.2, 1.2, 2, "/SW", "K"},
            {"2", 13.5, 12.0, 1.2, 1.2, 3, "GND", "A"},
        }},
        {"Inductor_SMD:L_6.3x6.3", "L1", "10uH", 19.0, 10.5, {
            {"1", 17.5, 10.5, 1.5, 1.5, 2, "/SW", ""},
            {"2", 21.5, 10.5, 1.5, 1.5, 4, "/VOUT", ""},
        }},
    };
    const std::vector<TestZoneSpec> zones = {
        {1, "/VIN", "F.Cu", rect_pts(9.0, 8.0, 15.0, 10.0), {rect_pts(9.0, 8.0, 15.0, 10.0)}},
        {2, "/SW", "F.Cu", rect_pts(13.5, 9.5, 18.5, 11.8), {rect_pts(13.5, 9.5, 18.5, 11.8)}},
        {3, "GND", "F.Cu", rect_pts(9.0, 11.0, 15.0, 13.0), {rect_pts(9.0, 11.0, 15.0, 13.0)}},
        {3, "GND", "In1.Cu", rect_pts(2.0, 2.0, 45.0, 35.0), {rect_pts(2.0, 2.0, 45.0, 35.0)}},
    };
    const kr::KiCadPcb pcb =
        kr::read_kicad_pcb(build_pcb_text(true, 0.21, 1.065, nets, fps, {}, {}, zones));

    const kr::InferBoard ib = kr::build_infer_board_from_kicad_pcb(pcb);
    const kr::RegionInferReport reg = kr::discover_functional_regions(ib);
    REQUIRE(reg.commutation_loops.size() == 1);
    CHECK(reg.commutation_loops[0].topology == "buck_discrete");
    CHECK(reg.commutation_loops[0].high_switch_ref == "Q1");
    CHECK(reg.commutation_loops[0].low_switch_ref == "D1");
    CHECK_THAT(reg.to_json(), ContainsSubstring("\"commutation_loops\""));

    // Commutation loop audit picks C1 (closest) and traces through refilled pours!
    const auto rep = kr::audit_commutation_loops(pcb);
    REQUIRE(rep.loops.size() == 1);
    CHECK(rep.loops[0].input_cap_ref == "C1");
    CHECK(rep.loops[0].geometry_ok);
    CHECK(rep.loops[0].inductance_ok);
    CHECK(rep.loops[0].l_pcb_nh.value() < 2.0);

    // Missing footprint and disconnected copper failure paths.
    kr::CommutationLoopSpec bad_fp;
    bad_fp.name = "missing_part";
    bad_fp.input_cap_ref = "C99";
    bad_fp.high_switch_ref = "Q1";
    bad_fp.low_switch_ref = "D1";
    bad_fp.supply_net = "/VIN";
    bad_fp.switch_net = "/SW";
    bad_fp.return_net = "GND";
    bad_fp.di_dt_a_per_ns = 1.0;
    bad_fp.l_pkg_nh = 2.0;

    kr::CommutationLoopAuditOptions opt;
    opt.auto_infer_loops = false;
    opt.declared_loops = {bad_fp};
    const auto bad_rep = kr::audit_commutation_loops(pcb, nullptr, opt);
    REQUIRE(bad_rep.loops.size() == 1);
    CHECK_FALSE(bad_rep.loops[0].geometry_ok);
    CHECK_FALSE(bad_rep.loops[0].inductance_ok);
    CHECK(bad_rep.loops[0].overshoot_status == kr::CommutationOvershootStatus::UnassessedMissingPcbInductance);
    CHECK(bad_rep.loops[0].ringing_signoff_verdict == "refused");
}

TEST_CASE("Strict JSON parser, CLI --commutation-loops, unified JSON/HTML, and 1t == 4t determinism",
          "[commutation_loop]") {
    // Valid JSON array and {"loops": [...]} wrapper.
    const std::string j_arr = R"([{
        "name": "buck_main",
        "topology": "buck_monolithic",
        "input_cap_ref": "C1",
        "high_switch_ref": "U1",
        "supply_net": "VIN",
        "return_net": "GND"
    }])";
    const auto specs1 = kr::parse_commutation_loops_json(j_arr);
    REQUIRE(specs1.size() == 1);
    CHECK(specs1[0].low_switch_ref == "U1");
    CHECK_FALSE(specs1[0].di_dt_a_per_ns.has_value());

    const std::string j_obj = R"({"loops": [{
        "input_cap_ref": "C1",
        "high_switch_ref": "Q1",
        "low_switch_ref": "Q2",
        "supply_net": "VIN",
        "switch_net": "SW",
        "return_net": "GND",
        "di_dt_a_per_ns": 1.25,
        "l_pkg_nh": 1.5
    }]})";
    const auto specs2 = kr::parse_commutation_loops_json(j_obj);
    REQUIRE(specs2.size() == 1);
    CHECK(specs2[0].di_dt_a_per_ns.value() == Approx(1.25));
    CHECK(specs2[0].l_pkg_nh.value() == Approx(1.5));

    // Invalid JSON cases must throw std::invalid_argument.
    CHECK_THROWS_AS(kr::parse_commutation_loops_json("not json"), std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_commutation_loops_json("123"), std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_commutation_loops_json(R"({"wrong": []})"), std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_commutation_loops_json(R"([{"unknown_key": 1}])"), std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_commutation_loops_json(R"([{"input_cap_ref":"C1","high_switch_ref":"Q1","low_switch_ref":"Q2","supply_net":"VIN","return_net":"GND"}])"),
                    std::invalid_argument);
    CHECK_THROWS_AS(kr::parse_commutation_loops_json(R"([{"input_cap_ref":"C1","high_switch_ref":"U1","supply_net":"VIN","return_net":"GND","di_dt_a_per_ns":0}])"),
                    std::invalid_argument);

    // CLI end-to-end test + 1t == 4t byte-identical unified audit JSON and HTML!
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "kr_test_commutation_loop";
    fs::create_directories(tmp_dir);
    const fs::path pcb_path = tmp_dir / "buck.kicad_pcb";
    const fs::path loops_path = tmp_dir / "loops.json";
    const fs::path json_1t = tmp_dir / "audit_1t.json";
    const fs::path html_1t = tmp_dir / "audit_1t.html";
    const fs::path json_4t = tmp_dir / "audit_4t.json";
    const fs::path html_4t = tmp_dir / "audit_4t.html";

    const std::vector<std::pair<int, std::string>> nets = {{1, "VIN"}, {2, "SW"}, {3, "GND"}};
    const std::vector<TestFpSpec> fps = {
        {"Capacitor_SMD:C_0805", "C1", "10uF", 10.0, 10.0, {
            {"1", 10.0, 8.0, 1.0, 1.0, 1, "VIN", ""},
            {"2", 10.0, 12.0, 1.0, 1.0, 3, "GND", ""},
        }},
        {"Package_SO:SOIC-8", "U1", "TPS54331", 16.0, 10.0, {
            {"1", 16.0, 8.0, 1.0, 1.0, 1, "VIN", "VIN"},
            {"2", 16.0, 10.0, 1.0, 1.0, 2, "SW", "SW"},
            {"3", 16.0, 12.0, 1.0, 1.0, 3, "GND", "GND"},
        }},
    };
    const std::vector<TestSegSpec> segs = {
        {10.0, 8.0, 16.0, 8.0, 1.0, "F.Cu", 1},
        {16.0, 12.0, 10.0, 12.0, 1.0, "F.Cu", 3},
    };
    const std::vector<TestZoneSpec> zones = {
        {3, "GND", "In1.Cu", rect_pts(2.0, 2.0, 40.0, 30.0), {rect_pts(2.0, 2.0, 40.0, 30.0)}},
    };
    {
        std::ofstream pf(pcb_path);
        pf << build_pcb_text(true, 0.21, 1.065, nets, fps, segs, {}, zones);
        std::ofstream lf(loops_path);
        lf << j_arr;
    }

    auto read_all = [](const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    };

    std::ostringstream out1, err1, out4, err4;
    const int rc1 = kr::run_cli({"--pcb-in", pcb_path.string(),
                                 "--commutation-loops", loops_path.string(),
                                 "--threads", "1",
                                 "--audit-json", json_1t.string(),
                                 "--report-html", html_1t.string()},
                                out1, err1);
    const int rc4 = kr::run_cli({"--pcb-in", pcb_path.string(),
                                 "--commutation-loops", loops_path.string(),
                                 "--threads", "4",
                                 "--audit-json", json_4t.string(),
                                 "--report-html", html_4t.string()},
                                out4, err4);
    CHECK(rc1 == 0);
    CHECK(rc4 == 0);
    const std::string s_json_1 = read_all(json_1t);
    const std::string s_json_4 = read_all(json_4t);
    const std::string s_html_1 = read_all(html_1t);
    const std::string s_html_4 = read_all(html_4t);
    CHECK(s_json_1 == s_json_4);
    CHECK(s_html_1 == s_html_4);
    CHECK_THAT(s_json_1, ContainsSubstring("\"commutation_loop_audit\""));
    CHECK_THAT(s_json_1, ContainsSubstring("\"buck_main\""));
    CHECK_THAT(s_json_1, ContainsSubstring("\"unassessed_missing_edge_rate_or_pkg_inductance\""));
    CHECK_THAT(s_html_1, ContainsSubstring("Switching Commutation-Loop Audit"));
    CHECK_THAT(out1.str(), ContainsSubstring("commutation_loops=1"));

    // CLI error handling for bad --commutation-loops invocations.
    std::ostringstream oerr, eerr;
    CHECK(kr::run_cli({"--commutation-loops"}, oerr, eerr) != 0);
    CHECK(kr::run_cli({"--commutation-loops", loops_path.string()}, oerr, eerr) != 0);
    CHECK(kr::run_cli({"--pcb-in", pcb_path.string(),
                       "--commutation-loops", loops_path.string(),
                       "--audit-json", loops_path.string()}, oerr, eerr) != 0);
    CHECK(kr::run_cli({"--pcb-in", pcb_path.string(),
                       "--commutation-loops", (tmp_dir / "missing.json").string()}, oerr, eerr) != 0);
    const fs::path bad_json_path = tmp_dir / "bad_loops.json";
    {
        std::ofstream bf(bad_json_path);
        bf << "{invalid json}";
    }
    CHECK(kr::run_cli({"--pcb-in", pcb_path.string(),
                       "--commutation-loops", bad_json_path.string()}, oerr, eerr) != 0);

    // Concurrent multi-thread invocation determinism check (4 threads reading same PCB).
    const kr::KiCadPcb pcb_doc = kr::read_kicad_pcb_file(pcb_path.string());
    std::vector<std::string> thread_jsons(4);
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&, t]() {
            const auto ba = kr::audit_board(pcb_doc);
            thread_jsons[static_cast<std::size_t>(t)] = kr::format_board_audit_json(ba);
        });
    }
    for (auto& w : workers) w.join();
    for (int t = 1; t < 4; ++t) {
        CHECK(thread_jsons[static_cast<std::size_t>(t)] == thread_jsons[0]);
    }

    fs::remove_all(tmp_dir);
}
