// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/copperhead_parity.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/gerber_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/routing_plan.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

kr::GerberReadResult build_sliver_gerber(double bridge_width_mm,
                                         bool redundant_bcu_track = false,
                                         bool add_large_pour_neck = false) {
    kr::GerberPackage pkg;
    pkg.job_path = "manifest.json";
    pkg.job_text = R"({
      "manifest_version": 1,
      "unit": "mm",
      "copper_layers": ["F.Cu", "B.Cu"],
      "files": [
        {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
        {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
        {"path": "prof.gm1", "role": "profile"},
        {"path": "board-PTH.drl", "role": "drill", "plating": "plated", "span": [0, 1]}
      ]
    })";
    pkg.files["prof.gm1"] =
        "%FSLAX46Y46*%\n"
        "%MOMM*%\n"
        "%TF.SameCoordinates,SLIV190*%\n"
        "%TF.FileFunction,Profile,NP*%\n"
        "%ADD10C,0.100000*%\n"
        "D10*\nG01*\n"
        "X0Y0D02*\nX20000000Y0D01*\nX20000000Y20000000D01*\nX0Y20000000D01*\nX0Y0D01*\n"
        "M02*\n";

    std::ostringstream f;
    f << "%FSLAX46Y46*%\n"
      << "%MOMM*%\n"
      << "%TF.SameCoordinates,SLIV190*%\n"
      << "%TF.FileFunction,Copper,L1,Top*%\n"
      << "%TA.AperFunction,ComponentPad*%\n"
      << "%ADD10C,1.600000*%\n"
      << "%TA.AperFunction,Conductor*%\n"
      << "%ADD11C," << std::fixed << bridge_width_mm << "*%\n"
      << "%LPD*%\n"
      << "%TO.N,SIG_A*%\n"
      << "D10*\n"
      << "X5000000Y5000000D03*\n"
      << "X15000000Y5000000D03*\n"
      << "D11*\n"
      << "G01*\n"
      << "X5000000Y5000000D02*\n"
      << "X15000000Y5000000D01*\n";
    if (add_large_pour_neck) {
        // Add a multi-edge pour with clear cutouts leaving a 0.04 mm neck at (10, 14 mm).
        f << "%TO.N,POUR_N*%\n"
          << "G36*\nG01*\n"
          << "X2000000Y11000000D02*\n"
          << "X18000000Y11000000D01*\n"
          << "X18000000Y17000000D01*\n"
          << "X2000000Y17000000D01*\n"
          << "X2000000Y11000000D01*\n"
          << "G37*\n"
          << "%LPC*%\n"
          << "G36*\nG01*\n"
          << "X9500000Y10500000D02*\n"
          << "X10500000Y10500000D01*\n"
          << "X10500000Y13980000D01*\n"
          << "X9500000Y13980000D01*\n"
          << "X9500000Y10500000D01*\n"
          << "G37*\n"
          << "G36*\nG01*\n"
          << "X9500000Y14020000D02*\n"
          << "X10500000Y14020000D01*\n"
          << "X10500000Y17500000D01*\n"
          << "X9500000Y17500000D01*\n"
          << "X9500000Y14020000D01*\n"
          << "G37*\n"
          << "%LPD*%\n";
    }
    f << "M02*\n";
    pkg.files["f.gtl"] = f.str();

    std::ostringstream b;
    b << "%FSLAX46Y46*%\n"
      << "%MOMM*%\n"
      << "%TF.SameCoordinates,SLIV190*%\n"
      << "%TF.FileFunction,Copper,L2,Bot*%\n"
      << "%ADD10C,1.600000*%\n"
      << "%ADD11C,0.200000*%\n"
      << "%LPD*%\n"
      << "%TO.N,SIG_A*%\n"
      << "D10*\n"
      << "X5000000Y5000000D03*\n"
      << "X15000000Y5000000D03*\n";
    if (redundant_bcu_track) {
        b << "D11*\nG01*\nX5000000Y5000000D02*\nX15000000Y5000000D01*\n";
    }
    b << "M02*\n";
    pkg.files["b.gbl"] = b.str();

    pkg.files["board-PTH.drl"] =
        "M48\n"
        ";#@! TF.SameCoordinates,SLIV190\n"
        ";#@! TF.FileFunction,Plated,1,2,PTH\n"
        "FMAT,2\nMETRIC\nT1C0.800\n%\nG90\nG05\nT1\n"
        "X5.000Y5.000\n"
        "X15.000Y5.000\n"
        "M30\n";

    return kr::read_gerber_package(pkg);
}

std::string make_4layer_kicad_pcb(const std::string& extra_body) {
    return
        "(kicad_pcb (version 20241229) (generator \"test\")\n"
        "  (layers\n"
        "    (0 \"F.Cu\" signal)\n"
        "    (1 \"In1.Cu\" power)\n"
        "    (2 \"In2.Cu\" signal)\n"
        "    (31 \"B.Cu\" signal)\n"
        "    (36 \"B.Paste\" user)\n"
        "    (37 \"F.Paste\" user)\n"
        "    (44 \"Edge.Cuts\" user)\n"
        "  )\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"SIG_A\")\n"
        "  (net 2 \"SIG_B\")\n"
        "  (net 3 \"GND\")\n"
        "  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
        + extra_body +
        ")\n";
}

}  // namespace

TEST_CASE("fab_profile_audit: profile catalog and disclaimer metadata", "[fab_profile_audit]") {
    const auto ml = kr::lookup_fab_capability_profile("2026-standard-multilayer");
    REQUIRE(ml.has_value());
    CHECK(ml->id == "2026-standard-multilayer");
    CHECK(ml->effective_date == "2026-12-23");
    CHECK(ml->min_track_width_um == Approx(90.0));
    CHECK(ml->pth_to_copper_outer_um == Approx(280.0));
    CHECK(ml->pth_to_copper_inner_um == Approx(300.0));
    CHECK(ml->npth_to_copper_um == Approx(200.0));
    CHECK(ml->pth_to_hole_um == Approx(450.0));
    CHECK(ml->via_to_via_um == Approx(200.0));
    CHECK(ml->via_to_copper_um == Approx(200.0));

    const auto two_l = kr::lookup_fab_capability_profile("2026-standard-2layer");
    REQUIRE(two_l.has_value());
    CHECK(two_l->min_track_width_um == Approx(100.0));
    CHECK(!kr::lookup_fab_capability_profile("nonexistent-profile").has_value());

    CHECK(std::string(kr::fab_hole_class_name(kr::FabHoleClass::Pth)) == "pth");
    CHECK(std::string(kr::fab_hole_class_name(kr::FabHoleClass::Via)) == "via");
    CHECK(std::string(kr::fab_hole_class_name(kr::FabHoleClass::Npth)) == "npth");
}

TEST_CASE("fab_profile_audit: 0.04 mm sliver bridge fails width-eroded connectivity while 0.15 mm track passes",
          "[fab_profile_audit]") {
    SECTION("0.04 mm (40 um) sliver bridge fails with exact bottleneck coordinates") {
        const auto res = build_sliver_gerber(0.040);
        const auto er = kr::evaluate_gerber_eroded_connectivity(res, 90.0);
        CHECK_FALSE(er.passed());
        REQUIRE(er.sliver_findings.size() == 1);
        const auto& sf = er.sliver_findings[0];
        CHECK(sf.code == "fragile_sliver_connection");
        CHECK(sf.layer == "F.Cu");
        CHECK(sf.layer_index == 0);
        CHECK(sf.min_track_width_um == Approx(90.0));
        CHECK(sf.measured_width_um == Approx(40.0).margin(4.0));
        CHECK(sf.x_um >= 5800.0);
        CHECK(sf.x_um <= 14200.0);
        CHECK(sf.y_um == Approx(5000.0).margin(15.0));
        CHECK(sf.eroded_group_a != sf.eroded_group_b);
    }

    SECTION("0.15 mm (150 um) track passes width-eroded connectivity") {
        const auto res = build_sliver_gerber(0.150);
        const auto er = kr::evaluate_gerber_eroded_connectivity(res, 90.0);
        CHECK(er.passed());
        CHECK(er.sliver_findings.empty());
        CHECK(er.eroded_groups.size() == 1);
    }

    SECTION("redundant B.Cu track keeps eroded connectivity intact across layers") {
        const auto res = build_sliver_gerber(0.040, true);
        const auto er = kr::evaluate_gerber_eroded_connectivity(res, 90.0);
        CHECK(er.passed());
        CHECK(er.sliver_findings.empty());
        CHECK(er.eroded_groups.size() == 1);
    }

    SECTION("ultra-thin 4 um sliver and pinched pour neck both report exact bottlenecks") {
        const auto res_thin = build_sliver_gerber(0.004);
        const auto er_thin = kr::evaluate_gerber_eroded_connectivity(res_thin, 90.0);
        CHECK_FALSE(er_thin.passed());
        REQUIRE(er_thin.sliver_findings.size() == 1);
        CHECK(er_thin.sliver_findings[0].code == "fragile_sliver_connection");
        CHECK(er_thin.sliver_findings[0].measured_width_um < 20.0);

        const auto res_neck = build_sliver_gerber(0.150, false, true);
        const auto er_neck = kr::evaluate_gerber_eroded_connectivity(res_neck, 90.0);
        CHECK_FALSE(er_neck.passed());
        REQUIRE(er_neck.sliver_findings.size() == 1);
        CHECK(er_neck.sliver_findings[0].x_um == Approx(10000.0).margin(150.0));
        CHECK(er_neck.sliver_findings[0].y_um == Approx(14000.0).margin(25.0));
        CHECK(er_neck.sliver_findings[0].measured_width_um == Approx(40.0).margin(6.0));
    }

    SECTION("zero erosion radius mirrors nominal islands cleanly") {
        const auto res = build_sliver_gerber(0.040);
        const auto er = kr::evaluate_gerber_eroded_connectivity(res, 0.0);
        CHECK(er.passed());
        CHECK(er.eroded_islands.size() == res.islands.size());
    }
}

TEST_CASE("fab_profile_audit: the edge index finds the nearest edge in the end rows", "[fab_profile_audit]") {
    // Two vertical bars with short edges, one link at mid height. Each end row has empty cells
    // between the bars, and the nearest edge is in an adjacent column.
    kr::GerberCopperIsland island;
    auto line = [&](kr::Vec2 a, kr::Vec2 b, int n) {
        for (int i = 0; i < n; ++i) island.outer_um.push_back(a + (b - a) * (static_cast<double>(i) / n));
    };
    line({0, 0}, {400, 0}, 1);
    line({400, 0}, {400, 9800}, 49);
    line({400, 9800}, {5600, 9800}, 1);
    line({5600, 9800}, {5600, 0}, 49);
    line({5600, 0}, {6000, 0}, 1);
    line({6000, 0}, {6000, 20000}, 100);
    line({6000, 20000}, {5600, 20000}, 1);
    line({5600, 20000}, {5600, 10200}, 49);
    line({5600, 10200}, {400, 10200}, 1);
    line({400, 10200}, {400, 20000}, 49);
    line({400, 20000}, {0, 20000}, 1);
    line({0, 20000}, {0, 0}, 100);
    for (const auto& p : island.outer_um) island.bbox_um.add(p);

    std::vector<kr::Vec2> points;
    for (int iy = -4; iy <= 204; ++iy) {
        for (int ix = -4; ix <= 64; ++ix) points.push_back({ix * 100.0 + 7.0, iy * 100.0 + 13.0});
    }
    const auto found = kr::detail::island_edge_distances(island, points);
    REQUIRE(found.size() == points.size());
    double worst_first_row = 0.0, worst_last_row = 0.0, worst_other = 0.0;
    for (std::size_t i = 0; i < points.size(); ++i) {
        double exact = 1e300;
        for (std::size_t k = 0; k < island.outer_um.size(); ++k) {
            exact = std::min(exact, kr::dist_point_segment(points[i], island.outer_um[k],
                                                           island.outer_um[(k + 1) % island.outer_um.size()]));
        }
        double& worst = points[i].y < 900.0 ? worst_first_row : points[i].y > 19100.0 ? worst_last_row : worst_other;
        worst = std::max(worst, std::abs(found[i] - exact));
    }
    CHECK(worst_first_row <= 1e-9);
    CHECK(worst_last_row <= 1e-9);
    CHECK(worst_other <= 1e-9);
}

TEST_CASE("fab_profile_audit: erosion does not cut a wide track in the end rows of the edge index", "[fab_profile_audit]") {
    // A vertical track of 432 um with a pad on one end, as on net /PC-A10 of the KiCad demo interf_u.
    // The track is much wider than the limit of 90 um, so the island must stay one island.
    const bool pad_at_top = GENERATE(false, true);
    kr::GerberReadResult res;
    kr::GerberCopperIsland island;
    island.id = 0;
    island.layer_index = 0;
    island.layer_name = "F.Cu";
    auto add = [&](double x, double y) { island.outer_um.push_back({x, pad_at_top ? 47700.0 - y : y}); };
    add(307.2, 0);
    for (int i = 0; i <= 75; ++i) add(739.2, i * 600.0);
    add(1200, 45000);
    add(1200, 47700);
    add(0, 47700);
    add(0, 45000);
    for (int i = 75; i >= 1; --i) add(307.2, i * 600.0);
    if (pad_at_top) std::reverse(island.outer_um.begin(), island.outer_um.end());
    for (const auto& p : island.outer_um) island.bbox_um.add(p);
    res.islands.push_back(island);

    const auto er = kr::evaluate_gerber_eroded_connectivity(res, 90.0);
    CHECK(er.eroded_islands.size() == 1);
    CHECK(er.sliver_findings.empty());
}

TEST_CASE("fab_profile_audit: native KiCad hole-class clearances (PTH outer/inner, NPTH inner pour, PTH-to-hole, via-to-via)",
          "[fab_profile_audit]") {
    // 4-layer board containing targeted violations for every hole-class clearance rule:
    //  1) U1-1 PTH at (5, 5), drill 0.80 mm (r=0.40), pad 1.20 mm (annular 0.20 mm >= 0.15):
    //     - Foreign F.Cu track SIG_B at y=5.72 mm (width 0.20 -> edge at 5.62, wall at 5.40 -> gap = 0.22 mm < 0.28 mm)
    //     - Foreign In1.Cu filled zone GND leaving edge at x=5.65 mm (wall at 5.40 -> gap = 0.25 mm < 0.30 mm)
    //  2) H1 NPTH at (20, 20), drill 2.00 mm (r=1.00):
    //     - In1.Cu GND filled zone edge at x=21.15 mm (wall at 21.00 -> gap = 0.15 mm < 0.20 mm)
    //  3) U2-1 PTH at (5, 6.15), drill 0.80 mm (r=0.40):
    //     - Wall-to-wall to U1-1 (5, 5): 1.15 - 0.80 = 0.35 mm < 0.45 mm (pth_to_hole)
    //  4) Two vias at (30, 10) and (30.45, 10), drill 0.30 mm, pad 0.60 mm:
    //     - Wall-to-wall: 0.45 - 0.30 = 0.15 mm < 0.20 mm (via_to_via)
    //     - Foreign F.Cu track SIG_B at y=10.35 (width 0.10 -> edge 10.30, via wall 10.15 -> gap 0.15 < 0.20 via_to_copper)
    const std::string body = R"(
  (footprint "Test:PTH" (layer "F.Cu") (at 5 5)
    (property "Reference" "U1")
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.8) (layers "*.Cu" "*.Mask") (net 1 "SIG_A"))
  )
  (footprint "Test:PTH" (layer "F.Cu") (at 5 6.15)
    (property "Reference" "U2")
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.8) (layers "*.Cu" "*.Mask") (net 2 "SIG_B"))
  )
  (footprint "Test:NPTH" (layer "F.Cu") (at 20 20)
    (property "Reference" "H1")
    (pad "1" np_thru_hole circle (at 0 0) (size 2.0 2.0) (drill 2.0) (layers "*.Cu" "*.Mask"))
  )
  (segment (start 3 5.72) (end 7 5.72) (width 0.20) (layer "F.Cu") (net 2))
  (zone (net 3) (net_name "GND") (layer "In1.Cu")
    (polygon (pts (xy 5.65 3) (xy 9 3) (xy 9 7) (xy 5.65 7)))
    (filled_polygon (layer "In1.Cu") (pts (xy 5.65 3) (xy 9 3) (xy 9 7) (xy 5.65 7)))
  )
  (zone (net 3) (net_name "GND") (layer "In1.Cu")
    (polygon (pts (xy 21.15 18) (xy 25 18) (xy 25 22) (xy 21.15 22)))
    (filled_polygon (layer "In1.Cu") (pts (xy 21.15 18) (xy 25 18) (xy 25 22) (xy 21.15 22)))
  )
  (via (at 30 10) (size 0.60) (drill 0.30) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 30.45 10) (size 0.60) (drill 0.30) (layers "F.Cu" "B.Cu") (net 1))
  (segment (start 29 10.35) (end 31 10.35) (width 0.10) (layer "F.Cu") (net 2))
)";
    const auto pcb = kr::read_kicad_pcb(make_4layer_kicad_pcb(body));
    const auto rep = kr::audit_board_fab_profile(pcb);

    CHECK(rep.pth_holes_checked == 2);
    CHECK(rep.npth_holes_checked == 1);
    CHECK(rep.via_holes_checked == 2);
    CHECK_FALSE(rep.hard_limits_passed());
    CHECK_FALSE(rep.has_surcharges());

    auto has_code = [&](const std::string& code, const std::string& layer_filter = "") {
        for (const auto& f : rep.hard_limit_findings) {
            if (f.code == code && (layer_filter.empty() || f.layer == layer_filter)) return true;
        }
        return false;
    };
    CHECK(has_code("pth_to_copper_outer", "F.Cu"));
    CHECK(has_code("pth_to_copper_inner", "In1.Cu"));
    CHECK(has_code("npth_to_copper", "In1.Cu"));
    CHECK(has_code("pth_to_hole"));
    CHECK(has_code("via_to_via"));
    CHECK(has_code("via_to_copper", "F.Cu"));

    // Clean fixture where all clearances sit safely above profile limits passes with zero findings.
    const std::string clean_body = R"(
  (footprint "Test:PTH" (layer "F.Cu") (at 5 5)
    (property "Reference" "U1")
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.8) (layers "*.Cu" "*.Mask") (net 1 "SIG_A"))
  )
  (footprint "Test:PTH" (layer "F.Cu") (at 5 7.0)
    (property "Reference" "U2")
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.8) (layers "*.Cu" "*.Mask") (net 2 "SIG_B"))
  )
  (footprint "Test:NPTH" (layer "F.Cu") (at 20 20)
    (property "Reference" "H1")
    (pad "1" np_thru_hole circle (at 0 0) (size 2.0 2.0) (drill 2.0) (layers "*.Cu" "*.Mask"))
  )
  (segment (start 3 5.85) (end 7 5.85) (width 0.20) (layer "F.Cu") (net 2))
  (zone (net 3) (net_name "GND") (layer "In1.Cu")
    (polygon (pts (xy 5.80 3) (xy 9 3) (xy 9 7) (xy 5.80 7)))
    (filled_polygon (layer "In1.Cu") (pts (xy 5.80 3) (xy 9 3) (xy 9 7) (xy 5.80 7)))
  )
  (zone (net 3) (net_name "GND") (layer "In1.Cu")
    (polygon (pts (xy 21.30 18) (xy 25 18) (xy 25 22) (xy 21.30 22)))
    (filled_polygon (layer "In1.Cu") (pts (xy 21.30 18) (xy 25 18) (xy 25 22) (xy 21.30 22)))
  )
  (via (at 30 10) (size 0.60) (drill 0.30) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 31.0 10) (size 0.60) (drill 0.30) (layers "F.Cu" "B.Cu") (net 1))
)";
    const auto clean_pcb = kr::read_kicad_pcb(make_4layer_kicad_pcb(clean_body));
    const auto clean_rep = kr::audit_board_fab_profile(clean_pcb);
    CHECK(clean_rep.hard_limits_passed());
    CHECK_FALSE(clean_rep.has_surcharges());
}

TEST_CASE("fab_profile_audit: small_via_surcharge and filled_capped_via_required separate from hard limits",
          "[fab_profile_audit]") {
    // 1) Small via (0.18 mm drill, 0.35 mm pad): passes hard limit (>= 0.15/0.25), triggers small_via_surcharge.
    // 2) Mid via (0.22 mm drill, 0.40 mm pad): passes hard limit, triggers small_via_surcharge (< 0.45 mm pad).
    // 3) Control via (0.30 mm drill, 0.60 mm pad): clean, zero surcharges, zero hard limits.
    // 4) Via-in-pad on SMD pad U1-1 (untented): triggers filled_capped_via_required (declared_in_board=false).
    // 5) Via-in-pad on B.Paste SMD pad U2-1 with KiCad 10 filling+capping: triggers filled_capped_via_required (declared_in_board=true).
    const std::string body = R"(
  (footprint "Test:SMD" (layer "F.Cu") (at 10 10)
    (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 1.2 1.2) (layers "F.Cu" "F.Mask" "F.Paste") (net 1 "SIG_A"))
  )
  (footprint "Test:SMD" (layer "B.Cu") (at 15 10)
    (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 1.2 1.2) (layers "B.Cu" "B.Mask" "B.Paste") (net 1 "SIG_A"))
  )
  (via (at 5 5) (size 0.35) (drill 0.18) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 8 5) (size 0.40) (drill 0.22) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 20 5) (size 0.60) (drill 0.30) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 10 10) (size 0.50) (drill 0.30) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 15 10) (size 0.50) (drill 0.30) (layers "F.Cu" "B.Cu") (filling yes) (capping yes) (tenting (front yes) (back no)) (net 1))
)";
    const auto pcb = kr::read_kicad_pcb(make_4layer_kicad_pcb(body));
    const auto rep = kr::audit_board_fab_profile(pcb);

    CHECK(rep.hard_limits_passed());
    CHECK(rep.has_surcharges());

    int small_via_count = 0;
    int vip_bare_count = 0;
    int vip_declared_count = 0;
    for (const auto& s : rep.surcharge_findings) {
        CHECK(s.category == "process_surcharge");
        if (s.code == "small_via_surcharge") ++small_via_count;
        if (s.code == "filled_capped_via_required") {
            if (s.declared_in_board) ++vip_declared_count;
            else ++vip_bare_count;
        }
    }
    CHECK(small_via_count == 2);
    CHECK(vip_bare_count == 1);
    CHECK(vip_declared_count == 1);

    // Verify unified audit JSON and HTML include dated profile, non-quote disclaimer, and separated sections.
    kr::BoardAuditOptions ba_opts;
    const auto ba = kr::audit_board(pcb, nullptr, ba_opts);
    const std::string ba_json = kr::format_board_audit_json(ba);
    CHECK_THAT(ba_json, ContainsSubstring("\"fab_profile\":"));
    CHECK_THAT(ba_json, ContainsSubstring("\"is_live_price_quote\":false"));
    CHECK_THAT(ba_json, ContainsSubstring("\"small_via_surcharge\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"filled_capped_via_required\""));

    kr::UnifiedAuditOptions uopt;
    uopt.board_name = "vip_test";
    const auto ures = kr::run_unified_board_audit(pcb, nullptr, uopt);
    const std::string ujson = kr::format_unified_audit_json(ures);
    const std::string uhtml = kr::render_unified_audit_html(ures);
    CHECK_THAT(ujson, ContainsSubstring("\"fab_profile\":"));
    CHECK_THAT(uhtml, ContainsSubstring("Fabrication Profile Audit"));
    CHECK_THAT(uhtml, ContainsSubstring("small_via_surcharge"));
    CHECK_THAT(uhtml, ContainsSubstring("filled_capped_via_required"));
}

TEST_CASE("fab_profile_audit: native hard drill/pad/annular limits and Gerber hole-class + paste surcharge audit",
          "[fab_profile_audit]") {
    // Hard-limit violations on KiCadPcb: < 0.15 mm via drill, < 0.25 mm via pad, < 0.15 mm PTH annular ring.
    const std::string bad_drills = R"(
  (footprint "Test:PTH" (layer "F.Cu") (at 5 5)
    (property "Reference" "U1")
    (pad "1" thru_hole circle (at 0 0) (size 1.0 1.0) (drill 0.8) (layers "*.Cu" "*.Mask") (net 1 "SIG_A"))
  )
  (via (at 20 20) (size 0.22) (drill 0.12) (layers "F.Cu" "B.Cu") (net 1))
)";
    const auto pcb = kr::read_kicad_pcb(make_4layer_kicad_pcb(bad_drills));
    const auto rep = kr::audit_board_fab_profile(pcb);
    CHECK_FALSE(rep.hard_limits_passed());
    bool saw_annular = false, saw_drill = false, saw_pad = false;
    for (const auto& f : rep.hard_limit_findings) {
        if (f.code == "below_min_pth_annular_ring") saw_annular = true;
        if (f.code == "below_min_via_drill") saw_drill = true;
        if (f.code == "below_min_via_pad") saw_pad = true;
    }
    CHECK(saw_annular);
    CHECK(saw_drill);
    CHECK(saw_pad);

    // Gerber/drill package testing:
    //  - NPTH hole at (15, 15) inside In1.Cu pour with 0.15 mm gap -> npth_to_copper
    //  - Small via at (10, 5) with 0.18 mm drill / 0.35 mm pad overlapping F.Paste aperture -> small_via_surcharge + filled_capped_via_required
    //  - Neighboring via at (10.30, 5) with 0.18 mm drill -> wall gap 0.12 mm < 0.20 mm -> via_to_via
    //  - Two F.Cu pads at 0.05 mm spacing -> copper_spacing_violation
    kr::GerberPackage pkg;
    pkg.job_path = "manifest.json";
    pkg.job_text = R"({
      "manifest_version": 1,
      "unit": "mm",
      "copper_layers": ["F.Cu", "In1.Cu", "B.Cu"],
      "files": [
        {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
        {"path": "in1.g2", "role": "copper", "layer": "In1.Cu", "copper_index": 1},
        {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 2},
        {"path": "f.gtp", "role": "paste", "layer": "F.Paste"},
        {"path": "prof.gm1", "role": "profile"},
        {"path": "pth.drl", "role": "drill", "plating": "plated", "span": [0, 2]},
        {"path": "npth.drl", "role": "drill", "plating": "non_plated", "span": [0, 2]}
      ]
    })";
    pkg.files["prof.gm1"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GFAB190*%\n%TF.FileFunction,Profile,NP*%\n"
        "%ADD10C,0.100000*%\nD10*\nG01*\nX0Y0D02*\nX25000000Y0D01*\nX25000000Y25000000D01*\nX0Y25000000D01*\nX0Y0D01*\nM02*\n";
    pkg.files["f.gtl"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GFAB190*%\n%TF.FileFunction,Copper,L1,Top*%\n"
        "%TA.AperFunction,ViaPad*%\n%ADD10C,0.350000*%\n"
        "%TA.AperFunction,SMDPad,CuDef*%\n%ADD11R,0.800000X0.800000*%\n"
        "%TA.AperFunction,ComponentPad*%\n%ADD12C,1.200000*%\n"
        "%LPD*%\n"
        "D10*\nX10000000Y5000000D03*\nX10300000Y5000000D03*\n"
        "D11*\nX5000000Y10000000D03*\nX5850000Y10000000D03*\n"
        "D12*\nX5000000Y5000000D03*\nX5950000Y5000000D03*\nM02*\n";
    pkg.files["in1.g2"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GFAB190*%\n%TF.FileFunction,Copper,L2,Inr*%\n"
        "%ADD10C,1.300000*%\n%LPD*%\n"
        "G36*\nG01*\nX12000000Y12000000D02*\nX20000000Y12000000D01*\nX20000000Y20000000D01*\nX12000000Y20000000D01*\nX12000000Y12000000D01*\nG37*\n"
        "%LPC*%\nD10*\nX15000000Y15000000D03*\n%LPD*%\nM02*\n";
    pkg.files["b.gbl"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GFAB190*%\n%TF.FileFunction,Copper,L3,Bot*%\n"
        "%ADD10C,0.350000*%\n%ADD12C,1.200000*%\n%LPD*%\n"
        "D10*\nX10000000Y5000000D03*\nX10300000Y5000000D03*\n"
        "D12*\nX5000000Y5000000D03*\nX5950000Y5000000D03*\nM02*\n";
    pkg.files["f.gtp"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GFAB190*%\n%TF.FileFunction,Paste,Top*%\n"
        "%ADD10R,1.000000X1.000000*%\n%LPD*%\nD10*\nX10000000Y5000000D03*\nM02*\n";
    pkg.files["pth.drl"] =
        "M48\n;#@! TF.SameCoordinates,GFAB190\n;#@! TF.FileFunction,Plated,1,3,PTH\n"
        "FMAT,2\nMETRIC\nT1C0.180\nT2C0.600\n%\nG90\nG05\n"
        "T1\nX10.000Y5.000\nX10.300Y5.000\n"
        "T2\nX5.000Y5.000\nX5.950Y5.000\nM30\n";
    pkg.files["npth.drl"] =
        "M48\n;#@! TF.SameCoordinates,GFAB190\n;#@! TF.FileFunction,NonPlated,1,3,NPTH\n"
        "FMAT,2\nMETRIC\nT1C1.000\n%\nG90\nG05\nT1\nX15.000Y15.000\nM30\n";

    const auto gres = kr::read_gerber_package(pkg);
    const auto grep = kr::audit_gerber_fab_profile(gres);

    CHECK(grep.pth_holes_checked == 2);
    CHECK(grep.via_holes_checked == 2);
    CHECK(grep.npth_holes_checked == 1);

    auto has_hard = [&](const std::string& code) {
        for (const auto& f : grep.hard_limit_findings) {
            if (f.code == code) return true;
        }
        return false;
    };
    auto has_surcharge = [&](const std::string& code) {
        for (const auto& s : grep.surcharge_findings) {
            if (s.code == code) return true;
        }
        return false;
    };
    CHECK(has_hard("npth_to_copper"));
    CHECK(has_hard("pth_to_hole"));
    CHECK(has_hard("via_to_via"));
    CHECK(has_hard("copper_spacing_violation"));
    CHECK(has_surcharge("small_via_surcharge"));
    CHECK(has_surcharge("filled_capped_via_required"));

    const std::string json = kr::gerber_inspect_json(gres);
    CHECK_THAT(json, ContainsSubstring("\"fab_profile_audit\":"));
    CHECK_THAT(json, ContainsSubstring("\"npth_to_copper\""));
    CHECK_THAT(json, ContainsSubstring("\"small_via_surcharge\""));
    CHECK_THAT(json, ContainsSubstring("\"filled_capped_via_required\""));
    CHECK_THAT(json, ContainsSubstring("\"is_live_price_quote\":false"));

    // Additional Gerber fixture covering PTH outer/inner copper, via-to-copper, hard drill/pad/annular
    // limits, and SMDPad flash via-in-pad without a Paste file.
    kr::GerberPackage pkg2;
    pkg2.job_path = "manifest.json";
    pkg2.job_text = R"({
      "manifest_version": 1,
      "unit": "mm",
      "copper_layers": ["F.Cu", "In1.Cu", "B.Cu"],
      "files": [
        {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
        {"path": "in1.g2", "role": "copper", "layer": "In1.Cu", "copper_index": 1},
        {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 2},
        {"path": "prof.gm1", "role": "profile"},
        {"path": "pth.drl", "role": "drill", "plating": "plated", "span": [0, 2]}
      ]
    })";
    pkg2.files["prof.gm1"] = pkg.files["prof.gm1"];
    pkg2.files["f.gtl"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GFAB2*%\n%TF.FileFunction,Copper,L1,Top*%\n"
        "%TA.AperFunction,ComponentPad*%\n%ADD10C,1.000000*%\n"
        "%TA.AperFunction,ViaPad*%\n%ADD11C,0.220000*%\n"
        "%TA.AperFunction,Conductor*%\n%ADD12C,0.200000*%\n"
        "%TA.AperFunction,SMDPad,CuDef*%\n%ADD13R,1.200000X1.200000*%\n"
        "%LPD*%\n"
        // PTH pad at (5,5) with 0.80 mm drill (annular 0.10 < 0.15) and foreign F.Cu track at y=5.72 (gap 0.22 < 0.28)
        "D10*\nX5000000Y5000000D03*\n"
        "D12*\nG01*\nX3000000Y5720000D02*\nX7000000Y5720000D01*\n"
        // Micro-via at (15,5) with 0.12 mm drill (< 0.15) and 0.22 mm pad (< 0.25) + foreign F.Cu track at y=5.31 (gap 0.15 < 0.20)
        "D11*\nX15000000Y5000000D03*\n"
        "D12*\nG01*\nX13000000Y5310000D02*\nX17000000Y5310000D01*\n"
        // Via at (10,15) overlapping SMDPad flash without Paste file -> filled_capped_via_required
        "D13*\nX10000000Y15000000D03*\n"
        "M02*\n";
    pkg2.files["in1.g2"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GFAB2*%\n%TF.FileFunction,Copper,L2,Inr*%\n"
        "%ADD10C,1.300000*%\n%LPD*%\n"
        "G36*\nG01*\nX2000000Y2000000D02*\nX9000000Y2000000D01*\nX9000000Y9000000D01*\nX2000000Y9000000D01*\nX2000000Y2000000D01*\nG37*\n"
        "%LPC*%\nD10*\nX5000000Y5000000D03*\n%LPD*%\nM02*\n";
    pkg2.files["b.gbl"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,GFAB2*%\n%TF.FileFunction,Copper,L3,Bot*%\n"
        "%ADD10C,1.000000*%\n%ADD11C,0.220000*%\n%ADD14C,0.600000*%\n%LPD*%\n"
        "D10*\nX5000000Y5000000D03*\n"
        "D11*\nX15000000Y5000000D03*\n"
        "D14*\nX10000000Y15000000D03*\nM02*\n";
    pkg2.files["pth.drl"] =
        "M48\n;#@! TF.SameCoordinates,GFAB2\n;#@! TF.FileFunction,Plated,1,3,PTH\n"
        "FMAT,2\nMETRIC\nT1C0.800\nT2C0.120\nT3C0.300\n%\nG90\nG05\n"
        "T1\nX5.000Y5.000\n"
        "T2\nX15.000Y5.000\n"
        "T3\nX10.000Y15.000\nM30\n";

    const auto gres2 = kr::read_gerber_package(pkg2);
    const auto grep2 = kr::audit_gerber_fab_profile(gres2);
    auto has_hard2 = [&](const std::string& code) {
        for (const auto& f : grep2.hard_limit_findings) {
            if (f.code == code) return true;
        }
        return false;
    };
    auto has_sc2 = [&](const std::string& code) {
        for (const auto& s : grep2.surcharge_findings) {
            if (s.code == code) return true;
        }
        return false;
    };
    CHECK(has_hard2("below_min_pth_annular_ring"));
    CHECK(has_hard2("below_min_via_drill"));
    CHECK(has_hard2("below_min_via_pad"));
    CHECK(has_hard2("pth_to_copper_outer"));
    CHECK(has_hard2("pth_to_copper_inner"));
    CHECK(has_hard2("via_to_copper"));
    CHECK(has_sc2("filled_capped_via_required"));
}

TEST_CASE("fab_profile_audit: CLI --fab-profile validation", "[fab_profile_audit]") {
    std::ostringstream out, err;
    CHECK(kr::run_cli({"--fab-profile"}, out, err) == kr::kExitUsage);

    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--fab-profile", "unknown-profile"}, out, err) == kr::kExitUsage);
    CHECK_THAT(err.str(), ContainsSubstring("unknown --fab-profile"));
}

TEST_CASE("fab_profile_audit: via protection findings break ties by type", "[fab_profile_audit][via_protection]") {
    const auto audit = [](const std::string& first, const std::string& second) {
        const std::string text =
            "(kicad_pcb (version 20260206) (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))"
            " (via (at 1 2) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") " + first + " (net \"A\"))"
            " (via (at 1 2) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") " + second + " (net \"A\")))";
        return kr::audit_board_fab_profile(kr::read_kicad_pcb(text), kr::standard_2layer_fab_profile_2026());
    };
    const std::string type_ii = "(tenting (front yes) (back yes)) (covering (front yes) (back yes))";
    const std::string type_vi = "(filling yes)";
    const auto a = audit(type_vi, type_ii);
    const auto b = audit(type_ii, type_vi);
    REQUIRE(a.via_protection_findings.size() == 2);
    REQUIRE(b.via_protection_findings.size() == 2);
    CHECK(a.via_protection_findings[0].type == "II-b");
    CHECK(a.via_protection_findings[1].type == "VI-b");
    CHECK(b.via_protection_findings[0].type == "II-b");
    CHECK(b.via_protection_findings[1].type == "VI-b");
}

namespace {

// 0 layers: a board without a layer list.
std::string empty_board_text(int copper_layers) {
    if (copper_layers == 0) return "(kicad_pcb (version 20260206))";
    std::string text = "(kicad_pcb (version 20260206) (layers (0 \"F.Cu\" signal)";
    if (copper_layers == 1) return text + "))";
    for (int i = 1; i + 1 < copper_layers; ++i)
        text += " (" + std::to_string(2 * i + 2) + " \"In" + std::to_string(i) + ".Cu\" signal)";
    return text + " (2 \"B.Cu\" signal)))";
}

std::string limits_json(const std::string& audit_json) {
    const auto start = audit_json.find("\"limits_um\":{");
    REQUIRE(start != std::string::npos);
    return audit_json.substr(start, audit_json.find('}', start) - start);
}

// The profile name in report_meta, not the profile of the audit.
std::string report_name(const std::string& unified_json) {
    const auto start = unified_json.find("\"fab_profile\": \"");
    REQUIRE(start != std::string::npos);
    const auto name = start + std::string("\"fab_profile\": \"").size();
    return unified_json.substr(name, unified_json.find('"', name) - name);
}

}  // namespace

TEST_CASE("fab_profile_audit: each value of each built-in profile", "[fab_profile_audit][item330]") {
    // track, spacing, PTH-copper outer, inner, NPTH-copper, PTH-hole, via-via, via-copper, via drill, via pad, PTH ring,
    // extra cost: drill below, drill to, pad below
    const std::vector<std::pair<std::string, std::vector<double>>> expected = {
        {"2026-standard-2layer", {100, 100, 280, 300, 200, 450, 200, 200, 150, 250, 180, 200, 250, 450}},
        {"2026-standard-multilayer", {90, 90, 280, 300, 200, 450, 200, 200, 150, 250, 150, 200, 250, 450}},
        {"jlcpcb_2l_standard", {100, 100, 280, 300, 200, 450, 200, 200, 150, 250, 180, 200, 250, 450}},
        {"jlcpcb_2l_2oz", {160, 160, 280, 300, 200, 450, 200, 200, 150, 250, 254, 200, 250, 450}},
        {"jlcpcb_4l_standard", {90, 90, 280, 300, 200, 450, 200, 200, 150, 250, 150, 200, 250, 450}},
        {"jlcpcb_6l_standard", {90, 90, 280, 300, 200, 450, 200, 200, 150, 250, 150, 200, 250, 450}},
        {"jlcpcb_8l_hdi", {75, 75, 280, 300, 200, 450, 200, 200, 150, 250, 150, 200, 250, 450}},
        {"oshpark_2l", {152.4, 152.4, 280, 300, 200, 450, 200, 200, 254, 508, 150, 300, 300, 450}},
        {"oshpark_4l", {127, 127, 280, 300, 200, 450, 200, 200, 254, 457.2, 150, 200, 250, 450}},
    };
    for (const auto& [name, values] : expected) {
        INFO(name);
        const auto p = kr::lookup_fab_capability_profile(name);
        REQUIRE(p);
        CHECK(p->id == name);
        CHECK(p->effective_date == (name.starts_with("oshpark") ? "2026-12-16" :
                                    name == "jlcpcb_2l_2oz" ? "2026-12-25" : "2026-12-23"));
        CHECK(std::vector<double>{p->min_track_width_um, p->min_copper_spacing_um, p->pth_to_copper_outer_um,
                                  p->pth_to_copper_inner_um, p->npth_to_copper_um, p->pth_to_hole_um, p->via_to_via_um,
                                  p->via_to_copper_um, p->min_via_drill_um, p->min_via_pad_um, p->min_pth_annular_ring_um,
                                  p->small_via_drill_surcharge_um, p->small_via_mid_drill_max_um,
                                  p->small_via_mid_pad_min_um} == values);
        CHECK(p->via_protection_confirmed == !name.starts_with("oshpark"));
    }
    // Each layer profile has limits, and the test has each profile.
    const auto specs = kr::builtin_fab_profiles();
    CHECK(specs.size() + 2 == expected.size());
    for (const auto& spec : specs) {
        INFO(spec.name);
        CHECK(std::any_of(expected.begin(), expected.end(), [&](const auto& e) { return e.first == spec.name; }));
    }
}

TEST_CASE("fab_profile_audit: JLCPCB limits for vias, rings and extra cost", "[fab_profile_audit][item330]") {
    using V = std::vector<std::string>;
    const auto codes = [](int layers, const std::string& item) {
        std::string text = empty_board_text(layers);
        text.insert(text.size() - 1, item);
        const auto rep = kr::audit_board_fab_profile(kr::read_kicad_pcb(text), kr::default_fab_capability_profile(layers));
        V out;
        for (const auto& f : rep.hard_limit_findings) out.push_back(f.code);
        for (const auto& f : rep.surcharge_findings) out.push_back(f.code);
        return out;
    };
    const auto via = [](const std::string& drill, const std::string& pad) {
        return " (via (at 5 5) (size " + pad + ") (drill " + drill + ") (layers \"F.Cu\" \"B.Cu\") (net \"A\"))";
    };
    const auto pin = [](const std::string& pad) {
        return " (footprint \"T\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"J1\") (pad \"1\" thru_hole circle (at 0 0)"
               " (size " + pad + " " + pad + ") (drill 0.8) (layers \"*.Cu\") (net \"A\")))";
    };
    for (const int layers : {2, 4, 6, 8}) {
        INFO(layers);
        CHECK(codes(layers, via("0.15", "0.25")) == V{"small_via_surcharge"});
        CHECK(codes(layers, via("0.149", "0.25")) == V{"below_min_via_drill", "small_via_surcharge"});
        CHECK(codes(layers, via("0.15", "0.249")) ==
              V{"below_min_via_annular_ring", "below_min_via_pad", "small_via_surcharge"});
        CHECK(codes(layers, via("0.15", "0.6")) == V{"small_via_surcharge"});
        CHECK(codes(layers, via("0.2", "0.45")).empty());
        CHECK(codes(layers, via("0.25", "0.449")) == V{"small_via_surcharge"});
        CHECK(codes(layers, via("0.3", "0.4")).empty());
    }
    // The ring is (pad - 0.8 mm) / 2: 0.180, 0.179, 0.150 and 0.149 mm.
    CHECK(codes(2, pin("1.16")).empty());
    CHECK(codes(2, pin("1.158")) == V{"below_min_pth_annular_ring"});
    CHECK(codes(4, pin("1.1")).empty());
    CHECK(codes(4, pin("1.098")) == V{"below_min_pth_annular_ring"});
}

TEST_CASE("fab_profile_audit: the JLCPCB limits accept the small vias of public boards", "[fab_profile_audit][item330]") {
    // The old limits rejected `vias` vias on these boards.
    const auto [board, vias, rings] = GENERATE(std::tuple{"fb_t2q_human", 119, 0}, std::tuple{"fb_t2q_fresh", 9, 0},
                                               std::tuple{"orangecrab_ext_pll", 77, 2});
    INFO(board);
    std::ifstream in(std::string(KR_SOURCE_DIR) + "/bench/corpus/krt/" + board + ".kicad_pcb", std::ios::binary);
    REQUIRE(in);
    std::ostringstream text;
    text << in.rdbuf();
    const auto pcb = kr::read_kicad_pcb(text.str());
    auto profile = kr::default_fab_capability_profile(static_cast<int>(pcb.copper_layer_names().size()));
    const auto count = [&] {
        std::set<std::string> rejected;
        int small_rings = 0;
        for (const auto& f : kr::audit_board_fab_profile(pcb, profile).hard_limit_findings) {
            if (f.code == "below_min_via_drill" || f.code == "below_min_via_pad") rejected.insert(f.subject);
            small_rings += f.code == "below_min_pth_annular_ring";
        }
        return std::pair{static_cast<int>(rejected.size()), small_rings};
    };
    CHECK(count() == std::pair{0, rings});
    profile.min_via_drill_um = pcb.copper_layer_names().size() == 2 ? 300 : 200;
    profile.min_via_pad_um = pcb.copper_layer_names().size() == 2 ? 450 : 400;
    CHECK(count() == std::pair{vias, rings});
}

TEST_CASE("fab_profile_audit: the report names the profile that the audit used", "[fab_profile_audit][item330]") {
    const auto [layers, name] = GENERATE(std::pair{2, "jlcpcb_2l_standard"}, std::pair{4, "jlcpcb_4l_standard"},
                                         std::pair{6, "jlcpcb_6l_standard"}, std::pair{8, "2026-standard-multilayer"},
                                         std::pair{10, "2026-standard-multilayer"});
    INFO(name);
    const auto pcb = kr::read_kicad_pcb(empty_board_text(layers));
    REQUIRE(static_cast<int>(pcb.copper_layer_names().size()) == layers);
    kr::UnifiedAuditOptions options;
    const auto check = [&](const std::string& expected) {
        const auto result = kr::run_unified_board_audit(pcb, nullptr, options);
        CHECK(result.fab_profile == expected);
        CHECK(result.board_audit.fab_profile.profile.id == expected);
        const std::string json = kr::format_unified_audit_json(result);
        CHECK(report_name(json) == expected);
        return limits_json(json);
    };
    const auto wanted = [](const kr::FabCapabilityProfile& profile) {
        kr::FabProfileAuditReport report;
        report.profile = profile;
        return limits_json(kr::format_fab_profile_audit_json(report));
    };
    const auto profile = kr::lookup_fab_capability_profile(name);
    REQUIRE(profile);
    CHECK(check(name) == wanted(*profile));

    // A caller that gives its own limits gets its own name in both places.
    auto& own = options.board_audit.fab_profile.emplace(*profile);
    own.id = "own-limits";
    own.min_via_drill_um = 123;
    CHECK(check("own-limits") == wanted(own));
}

TEST_CASE("fab_profile_audit: each layer count gets one default profile that the user can give back",
          "[fab_profile_audit][cli][item330]") {
    const auto [layers, name, track_um] = GENERATE(
        std::tuple{0, "jlcpcb_2l_standard", 100}, std::tuple{1, "jlcpcb_2l_standard", 100},
        std::tuple{2, "jlcpcb_2l_standard", 100}, std::tuple{3, "2026-standard-multilayer", 90},
        std::tuple{4, "jlcpcb_4l_standard", 90}, std::tuple{6, "jlcpcb_6l_standard", 90},
        std::tuple{8, "2026-standard-multilayer", 90}, std::tuple{10, "2026-standard-multilayer", 90});
    INFO(layers << " layers");
    CHECK(kr::default_fab_capability_profile(layers).id == name);
    CHECK(kr::default_fab_capability_profile(layers).min_track_width_um == track_um);
    const auto selected = kr::select_fab_profile_for_layers(layers, name);
    CHECK(selected.ok);
    CHECK(selected.board_copper_layers == layers);

    const auto pcb = kr::read_kicad_pcb(empty_board_text(layers));
    REQUIRE(static_cast<int>(pcb.copper_layer_names().size()) == layers);
    CHECK(kr::audit_board(pcb).fab_profile.profile.id == name);
    const auto unified = kr::run_unified_board_audit(pcb);
    CHECK(unified.fab_profile == name);
    CHECK(unified.board_audit.fab_profile.profile.id == name);

    kr::Board board;
    for (int i = 0; i < layers; ++i) board.layers.push_back({"L" + std::to_string(i)});
    kr::RoutingPlan plan;
    plan.name = "route";
    plan.stages.emplace_back();
    plan.stages.back().id = "route_all";
    plan.stages.back().kind = kr::PlanStageKind::Route;
    CHECK(kr::RoutingPlanRunner(kr::RoutingPlanRunnerOptions{}).run(board, plan).fab_profile == name);

    const auto dir = std::filesystem::temp_directory_path() / ("kr_item330_layers_" + std::to_string(layers));
    std::filesystem::create_directories(dir);
    const auto path = (dir / "a.kicad_pcb").string(), json_path = (dir / "a.json").string();
    std::ofstream(path, std::ios::binary) << empty_board_text(layers);
    const auto audit = [&](std::vector<std::string> extra) {
        std::vector<std::string> args = {"--pcb-in", path, "--audit-board", "--audit-json", json_path};
        args.insert(args.end(), extra.begin(), extra.end());
        std::filesystem::remove(json_path);
        std::ostringstream out, err;
        const int rc = kr::run_cli(args, out, err);
        INFO(err.str());
        REQUIRE(rc == kr::kExitOk);
        std::ifstream in(json_path, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    const std::string automatic = audit({});
    CHECK(report_name(automatic) == name);
    CHECK(audit({"--fab-profile", report_name(automatic)}) == automatic);
    std::filesystem::remove_all(dir);
}

TEST_CASE("fab_profile_audit: --inspect-gerber uses the profile that the user names", "[fab_profile_audit][cli][item330]") {
    const std::string gerbers = std::string(KR_SOURCE_DIR) + "/tests/fixtures/gerber_metric";
    const auto inspect = [&](std::vector<std::string> extra, int expected_rc) {
        std::vector<std::string> args = {"--inspect-gerber", gerbers};
        args.insert(args.end(), extra.begin(), extra.end());
        std::ostringstream out, err;
        const int rc = kr::run_cli(args, out, err);
        INFO(err.str());
        CHECK(rc == expected_rc);
        return out.str();
    };
    const auto check = [](const std::string& json, const std::string& id, const std::string& track_um) {
        CHECK_THAT(json, ContainsSubstring("\"profile\":{\"id\":\"" + id + "\""));
        CHECK_THAT(json, ContainsSubstring("\"version\":\"2026-12-26.1\""));
        CHECK_THAT(limits_json(json), ContainsSubstring("\"min_track_width\":" + track_um + ","));
        const auto eroded = json.find("\"eroded_connectivity\":{");
        REQUIRE(eroded != std::string::npos);
        CHECK_THAT(json.substr(eroded, 200), ContainsSubstring("\"min_track_width_um\":" + track_um + ","));
    };
    check(inspect({}, kr::kExitOk), "2026-standard-multilayer", "90.00");
    // The metric job declares four copper layers. A matching non-default profile
    // still changes the erosion width, and a two-layer selection is refused.
    check(inspect({"--fab-profile", "OSHPARK_4L"}, kr::kExitOk), "oshpark_4l", "127.00");
    CHECK(inspect({"--fab-profile", "JLCPCB_2L_STANDARD"}, kr::kExitError).empty());
    CHECK(inspect({"--fab-profile", "no_such_fab"}, kr::kExitUsage).empty());
}

TEST_CASE("fab_profile_audit: the CLI gives one profile to the audit and to the report", "[fab_profile_audit][cli][item330]") {
    const auto dir = std::filesystem::temp_directory_path() / "kr_item330_one_profile";
    std::filesystem::create_directories(dir);
    const auto board = (dir / "a.kicad_pcb").string(), json_path = (dir / "a.json").string();
    std::ofstream(board, std::ios::binary) << empty_board_text(2);
    const auto audit = [&](std::vector<std::string> extra) {
        std::vector<std::string> args = {"--pcb-in", board, "--audit-board", "--audit-json", json_path};
        args.insert(args.end(), extra.begin(), extra.end());
        std::ostringstream out, err;
        const int rc = kr::run_cli(args, out, err);
        INFO(err.str());
        CHECK(rc == kr::kExitOk);
        std::ifstream in(json_path, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    const std::string automatic = audit({});
    CHECK(report_name(automatic) == "jlcpcb_2l_standard");
    CHECK_THAT(automatic, ContainsSubstring("{\"profile\":{\"id\":\"jlcpcb_2l_standard\""));
    CHECK(limits_json(automatic) == limits_json(audit({"--fab-profile", "jlcpcb_2l_standard"})));

    // The name is not case-sensitive. Each name gives its own limits.
    const std::string reference = audit({"--fab-profile", "2026-Standard-2Layer"});
    CHECK(report_name(reference) == "2026-standard-2layer");
    CHECK_THAT(reference, ContainsSubstring("{\"profile\":{\"id\":\"2026-standard-2layer\""));
    CHECK(report_name(audit({"--fab-profile", "OSHPARK_2L"})) == "oshpark_2l");

    // An 8-layer board gets the HDI profile, with its less strict track limit, only by name.
    std::ofstream(board, std::ios::binary) << empty_board_text(8);
    const std::string eight = audit({}), hdi = audit({"--fab-profile", "jlcpcb_8l_hdi"});
    CHECK(report_name(eight) == "2026-standard-multilayer");
    CHECK(limits_json(eight) == limits_json(audit({"--fab-profile", "2026-standard-multilayer"})));
    CHECK(report_name(hdi) == "jlcpcb_8l_hdi");
    CHECK(limits_json(hdi) != limits_json(eight));
    std::filesystem::remove_all(dir);
}

TEST_CASE("fab_profile_audit: each shipped limit lists dated evidence and its scope", "[fab_profile_audit][item263]") {
    std::vector<std::string> ids = {"2026-standard-2layer", "2026-standard-multilayer"};
    for (const auto& spec : kr::builtin_fab_profiles()) ids.push_back(spec.name);
    for (const auto& id : ids) {
        INFO(id);
        const auto p = kr::lookup_fab_capability_profile(id);
        REQUIRE(p);
        CHECK(p->version == "2026-12-26.1");
        CHECK_FALSE(p->layer_scope.empty());
        kr::FabProfileAuditReport report;
        report.profile = *p;
        const auto json = kr::format_fab_profile_audit_json(report);
        const auto limits = limits_json(json);
        std::set<std::string> names;
        for (const auto& s : p->sources) {
            CAPTURE(s.limit);
            CHECK(names.insert(s.limit).second);
            CHECK(s.page.starts_with("https://"));
            const bool osh = id.starts_with("oshpark");
            const bool price = s.limit.starts_with("small_via_");
            const bool hdi = id == "jlcpcb_8l_hdi" && (s.limit == "min_track_width" || s.limit == "min_copper_spacing");
            const bool inherited = osh && (s.limit == "min_pth_annular_ring" || s.limit.starts_with("pth_to_") ||
                s.limit == "npth_to_copper" || s.limit == "via_to_via" || s.limit == "via_to_copper");
            const bool reviewed = price || hdi || inherited || (osh && s.limit == "min_via_pad");
            CHECK(s.read_on == (reviewed ? "2026-12-26" : "2026-12-25"));
            CHECK_FALSE(s.conditions.empty());
            CHECK_THAT(json, ContainsSubstring("\"" + s.limit + "\":{\"page\":\"" + s.page + "\""));
            if (s.limit != "via_protection" && s.limit != "min_plated_slot_length_ratio") {
                CHECK_THAT(limits, ContainsSubstring("\"" + s.limit + "\":"));
            }
            if (s.limit == "min_plated_slot_length_ratio") {
                CHECK_THAT(json, ContainsSubstring("\"limits_ratio\":{\"min_plated_slot_length_ratio\":"));
            }
            if (price || hdi || inherited) CHECK_FALSE(s.confirmed);
            if (hdi || inherited) CHECK_FALSE(p->limit_confirmed(s.limit));
            if (price || inherited) CHECK_THAT(s.conditions, ContainsSubstring("74abc2bc8"));
            if (price) CHECK_THAT(s.conditions, ContainsSubstring("Price estimate only"));
            if (hdi) {
                CHECK_THAT(s.conditions, ContainsSubstring("5b77f97ae") && ContainsSubstring("76.2 um"));
            }
            if (osh && (price || inherited)) {
                CHECK(s.page.starts_with("https://docs.oshpark.com/"));
                CHECK_THAT(s.conditions, ContainsSubstring(id == "oshpark_4l" ? "2026-standard-multilayer"
                                                                              : "2026-standard-2layer"));
            }
            if (osh && s.limit == "min_via_pad") {
                CHECK(s.confirmed);
                CHECK(s.page.ends_with("/kicad-design-rules/"));
                CHECK_THAT(s.conditions, ContainsSubstring(id == "oshpark_4l" ? "18 mil" : "20 mil"));
            }
            if (osh && (s.limit == "pth_to_hole" || s.limit == "via_to_via"))
                CHECK_THAT(s.conditions, ContainsSubstring("recommends 127 um"));
            if (id == "oshpark_4l" && (s.limit == "pth_to_copper_inner" || s.limit == "via_to_copper")) {
                CHECK_THAT(s.conditions, ContainsSubstring("254 um from plated drills to inner copper"));
            }
            if (!id.starts_with("oshpark") && id != "2026-standard-2layer" && id != "jlcpcb_2l_standard" &&
                id != "jlcpcb_2l_2oz" && s.limit == "min_plated_slot_width") {
                CHECK_FALSE(s.confirmed);
            }
        }
        CHECK(names.contains("via_protection"));
        CHECK(names.size() == (id.starts_with("oshpark") ? 17 : 20));
    }
}

TEST_CASE("fab_profile_audit: OSH Park minimum vias meet physical limits independently of price estimates",
          "[fab_profile_audit][item263]") {
    for (const int layers : {2, 4}) {
        CAPTURE(layers);
        const auto profile = kr::lookup_fab_capability_profile(layers == 2 ? "oshpark_2l" : "oshpark_4l");
        REQUIRE(profile);
        auto text = empty_board_text(layers);
        const std::string pad = layers == 2 ? "0.508" : "0.4572";
        text.insert(text.size() - 1, " (via (at 5 5) (size " + pad +
                    ") (drill 0.254) (layers \"F.Cu\" \"B.Cu\") (net \"A\"))");
        const auto report = kr::audit_board_fab_profile(kr::read_kicad_pcb(text), *profile);
        CHECK(report.hard_limit_findings.empty());
        const auto& prices = report.surcharge_findings;
        REQUIRE(prices.size() == (layers == 2 ? 1u : 0u));
        if (layers == 2) CHECK(prices.front().code == "small_via_surcharge");
    }
}

TEST_CASE("fab_profile_audit: a direct audit refuses an incompatible layer profile", "[fab_profile_audit][item263]") {
    const auto pcb = kr::read_kicad_pcb(empty_board_text(4));
    const auto wrong = kr::audit_board_fab_profile(pcb, kr::standard_2layer_fab_profile_2026());
    CHECK(wrong.layer_mismatch);
    CHECK_FALSE(wrong.hard_limits_passed());
    REQUIRE(wrong.limits_not_checked.size() == 1);
    CHECK_THAT(wrong.limits_not_checked.front().reason, ContainsSubstring("board has 4"));
    CHECK_FALSE(kr::select_fab_profile_for_layers(1, "jlcpcb_2l_2oz").ok);
    CHECK_FALSE(kr::select_fab_profile_for_layers(1, "oshpark_2l").ok);
    CHECK(kr::audit_board_fab_profile(pcb).profile.id == "jlcpcb_4l_standard");
}

TEST_CASE("fab_profile_audit: four-layer OSH Park distinguishes plated outer and inner foil", "[fab_profile_audit][item263]") {
    auto pcb = kr::read_kicad_pcb(empty_board_text(4));
    for (const auto& name : pcb.copper_layer_names()) {
        auto& layer = pcb.stackup.copper_layers.emplace_back();
        layer.canonical_name = name;
        layer.thickness_um = name.starts_with("In") ? 17.5 : 43.2;
    }
    const auto profile = *kr::lookup_fab_capability_profile("oshpark_4l");
    const auto exact = kr::audit_board_fab_profile(pcb, profile);
    CHECK_FALSE(exact.condition_mismatch());
    CHECK_FALSE(exact.copper_assumed);
    pcb.stackup.copper_layers[1].thickness_um = 35;
    CHECK(kr::audit_board_fab_profile(pcb, profile).copper_mismatch);
    pcb.stackup.copper_layers.front().thickness_um.reset();
    const auto partial = kr::audit_board_fab_profile(pcb, profile);
    CHECK(partial.copper_assumed);
    CHECK(partial.copper_mismatch);
    CHECK_THAT(partial.limits_not_checked.front().reason, ContainsSubstring("In1.Cu"));
}

namespace {

kr::GerberReadResult read_single_layer_gerber(const std::string& body) {
    kr::GerberPackage pkg;
    pkg.job_path = "manifest.json";
    pkg.job_text = R"({"manifest_version": 1, "unit": "mm", "copper_layers": ["F.Cu"], "files": [
        {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0}]})";
    pkg.files["f.gtl"] = "%FSLAX46Y46*%\n%MOMM*%\n%TF.FileFunction,Copper,L1,Top*%\n%LPD*%\n" + body + "M02*\n";
    return kr::read_gerber_package(pkg);
}

std::string gbr_xy(double x_mm, double y_mm) {
    std::ostringstream o;
    o << 'X' << std::llround(x_mm * 1e6) << 'Y' << std::llround(y_mm * 1e6);
    return o.str();
}

std::pair<double, double> rot_pt(double x, double y, double rad, double cx = 5.0, double cy = 5.0) {
    return {cx + x * std::cos(rad) - y * std::sin(rad), cy + x * std::sin(rad) + y * std::cos(rad)};
}

std::string gbr_region(const std::vector<std::pair<double, double>>& pts) {
    std::ostringstream o;
    o << "G36*\nG01*\n";
    for (std::size_t i = 0; i < pts.size(); ++i) {
        o << gbr_xy(pts[i].first, pts[i].second) << (i == 0 ? "D02*\n" : "D01*\n");
    }
    o << gbr_xy(pts[0].first, pts[0].second) << "D01*\nG37*\n";
    return o.str();
}

kr::GerberPackage make_slot_pkg(int layers, const std::string& pth_drl, const std::string& npth_drl = "",
                                const std::string& unknown_drl = "") {
    kr::GerberPackage pkg;
    pkg.job_path = "manifest.json";
    std::ostringstream job;
    job << R"({"manifest_version":1,"unit":"mm","copper_layers":["F.Cu",)";
    for (int i = 1; i + 1 < layers; ++i) job << "\"In" << i << ".Cu\",";
    job << R"("B.Cu"],"files":[{"path":"prof.gm1","role":"profile"})";
    for (int i = 0; i < layers; ++i) {
        const std::string fname = "cu" + std::to_string(i) + ".gbr";
        const std::string lname =
            (i == 0) ? "F.Cu" : (i == layers - 1 ? "B.Cu" : "In" + std::to_string(i) + ".Cu");
        job << R"(,{"path":")" << fname << R"(","role":"copper","layer":")" << lname << R"(","copper_index":)" << i
            << "}";
        pkg.files[fname] =
            "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,SLOT399*%\n%TF.FileFunction,Copper,L" +
            std::to_string(i + 1) + "," + (i == 0 ? "Top" : (i == layers - 1 ? "Bot" : "Inr")) +
            "*%\n%LPD*%\nG36*\nG01*\nX1000000Y1000000D02*\nX29000000Y1000000D01*\nX29000000Y29000000D01*\n"
            "X1000000Y29000000D01*\nX1000000Y1000000D01*\nG37*\nM02*\n";
    }
    if (!pth_drl.empty()) {
        job << R"(,{"path":"board-PTH.drl","role":"drill","plating":"plated","span":[0,)" << (layers - 1) << "]}";
        pkg.files["board-PTH.drl"] = pth_drl;
    }
    if (!npth_drl.empty()) {
        job << R"(,{"path":"board-NPTH.drl","role":"drill","plating":"non_plated","span":[0,)" << (layers - 1) << "]}";
        pkg.files["board-NPTH.drl"] = npth_drl;
    }
    if (!unknown_drl.empty()) {
        job << R"(,{"path":"slots.drl","role":"drill","plating":"unknown","span":[0,)" << (layers - 1) << "]}";
        pkg.files["slots.drl"] = unknown_drl;
    }
    job << "]}";
    pkg.job_text = job.str();
    pkg.files["prof.gm1"] =
        "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,SLOT399*%\n%TF.FileFunction,Profile,NP*%\n"
        "%ADD10C,0.100000*%\nD10*\nG01*\nX0Y0D02*\nX30000000Y0D01*\nX30000000Y30000000D01*\n"
        "X0Y30000000D01*\nX0Y0D01*\nM02*\n";
    return pkg;
}

std::string pth_header(int layers, const std::string& tools) {
    return "M48\n;#@! TF.SameCoordinates,SLOT399\n;#@! TF.FileFunction,Plated,1," + std::to_string(layers) +
           ",PTH\nFMAT,2\nMETRIC\n" + tools + "%\nG90\nG05\n";
}

}  // namespace

TEST_CASE("fab_profile_audit: straight, bent, and curved tracks around the limit at five angles",
          "[fab_profile_audit][item392]") {
    const double angle_deg = GENERATE(0.0, 17.0, 33.0, 45.0, 71.0);
    const double rad = angle_deg * std::numbers::pi / 180.0;
    const double width_um = GENERATE(89.0, 90.0, 91.0, 93.0, 96.0);
    CAPTURE(angle_deg, width_um);

    const bool below = width_um < 90.0;
    const auto check_bridge = [&](const std::string& body, const char* kind) {
        CAPTURE(kind);
        const auto res = read_single_layer_gerber(body);
        const auto er = kr::evaluate_gerber_eroded_connectivity(res, 90.0);
        if (below) {
            CHECK_FALSE(er.passed());
            REQUIRE_FALSE(er.sliver_findings.empty());
            for (const auto& sf : er.sliver_findings) {
                CHECK(sf.code == "fragile_sliver_connection");
                CHECK(sf.measured_width_um == Approx(width_um).margin(0.5));
            }
        } else {
            CHECK(er.passed());
            CHECK(er.sliver_findings.empty());
            CHECK(er.eroded_islands.size() == 1);
            CHECK(er.eroded_groups.size() == 1);
        }
    };

    const auto check_isolated = [&](const std::string& body, const char* kind) {
        CAPTURE(kind);
        const auto res = read_single_layer_gerber(body);
        const auto er = kr::evaluate_gerber_eroded_connectivity(res, 90.0);
        if (below) {
            CHECK_FALSE(er.passed());
            REQUIRE(er.sliver_findings.size() == 1);
            CHECK(er.sliver_findings[0].code == "below_min_track_width");
            CHECK(er.sliver_findings[0].measured_width_um == Approx(width_um).margin(0.5));
        } else {
            CHECK(er.passed());
            CHECK(er.sliver_findings.empty());
        }
    };

    std::ostringstream hdr;
    hdr << std::fixed << std::setprecision(6) << "%ADD10C,0.800000*%\n%ADD11C," << (width_um / 1000.0) << "*%\n";

    // Straight track.
    {
        const auto p0 = rot_pt(-1.0, 0.0, rad);
        const auto p1 = rot_pt(1.0, 0.0, rad);
        std::ostringstream iso, br;
        iso << hdr.str() << "D11*\nG01*\n" << gbr_xy(p0.first, p0.second) << "D02*\n"
            << gbr_xy(p1.first, p1.second) << "D01*\n";
        br << hdr.str() << "D10*\n" << gbr_xy(p0.first, p0.second) << "D03*\n"
           << gbr_xy(p1.first, p1.second) << "D03*\n"
           << "D11*\nG01*\n" << gbr_xy(p0.first, p0.second) << "D02*\n"
           << gbr_xy(p1.first, p1.second) << "D01*\n";
        check_isolated(iso.str(), "straight-isolated");
        check_bridge(br.str(), "straight-bridge");
    }

    // Bent track (90-degree bend).
    {
        const auto p0 = rot_pt(-1.0, 0.0, rad);
        const auto pm = rot_pt(0.0, 0.0, rad);
        const auto p1 = rot_pt(0.0, 1.0, rad);
        std::ostringstream iso, br;
        iso << hdr.str() << "D11*\nG01*\n" << gbr_xy(p0.first, p0.second) << "D02*\n"
            << gbr_xy(pm.first, pm.second) << "D01*\n" << gbr_xy(p1.first, p1.second) << "D01*\n";
        br << hdr.str() << "D10*\n" << gbr_xy(p0.first, p0.second) << "D03*\n"
           << gbr_xy(p1.first, p1.second) << "D03*\n"
           << "D11*\nG01*\n" << gbr_xy(p0.first, p0.second) << "D02*\n"
           << gbr_xy(pm.first, pm.second) << "D01*\n" << gbr_xy(p1.first, p1.second) << "D01*\n";
        check_isolated(iso.str(), "bent-isolated");
        check_bridge(br.str(), "bent-bridge");
    }

    // Curved track (Gerber G03 circular arc of radius 1.2 mm spanning 90 degrees).
    {
        const double arc_r = 1.2;
        const auto pc = rot_pt(0.0, 0.0, rad);
        const auto p0 = rot_pt(arc_r, 0.0, rad);
        const auto p1 = rot_pt(0.0, arc_r, rad);
        const std::int64_t ix = std::llround((pc.first - p0.first) * 1e6);
        const std::int64_t iy = std::llround((pc.second - p0.second) * 1e6);
        std::ostringstream iso, br;
        iso << hdr.str() << "G75*\nD11*\n" << gbr_xy(p0.first, p0.second) << "D02*\nG03*\n"
            << gbr_xy(p1.first, p1.second) << 'I' << ix << 'J' << iy << "D01*\n";
        br << hdr.str() << "G75*\nD10*\n" << gbr_xy(p0.first, p0.second) << "D03*\n"
           << gbr_xy(p1.first, p1.second) << "D03*\n"
           << "D11*\n" << gbr_xy(p0.first, p0.second) << "D02*\nG03*\n"
           << gbr_xy(p1.first, p1.second) << 'I' << ix << 'J' << iy << "D01*\n";
        check_isolated(iso.str(), "curved-isolated");
        check_bridge(br.str(), "curved-bridge");
    }
}

TEST_CASE("fab_profile_audit: 4-point and 5-point stars wider and narrower than the limit",
          "[fab_profile_audit][item392]") {
    const double angle_deg = GENERATE(0.0, 17.0, 33.0, 45.0, 71.0);
    const double rad = angle_deg * std::numbers::pi / 180.0;
    const int arms = GENERATE(4, 5);
    CAPTURE(angle_deg, arms);

    const auto run_star = [&](double inner_dia_mm) {
        std::vector<std::pair<double, double>> pts;
        for (int i = 0; i < 2 * arms; ++i) {
            const double r = (i % 2 == 0) ? 0.6 : 0.5 * inner_dia_mm;
            const double a = std::numbers::pi * i / arms;
            pts.push_back(rot_pt(r * std::cos(a), r * std::sin(a), rad));
        }
        return kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(gbr_region(pts)), 90.0);
    };

    for (const double wide_mm : {0.095, 0.160, 0.200}) {
        CAPTURE(wide_mm);
        const auto er = run_star(wide_mm);
        CHECK(er.passed());
        CHECK(er.sliver_findings.empty());
        CHECK(er.eroded_islands.size() == 1);
    }
    for (const double narrow_mm : {0.080, 0.089}) {
        CAPTURE(narrow_mm);
        const auto er = run_star(narrow_mm);
        CHECK_FALSE(er.passed());
        REQUIRE(er.sliver_findings.size() == 1);
        CHECK(er.sliver_findings[0].code == "below_min_track_width");
        CHECK(er.sliver_findings[0].measured_width_um == Approx(1000.0 * narrow_mm).margin(0.5));
    }
}

TEST_CASE("fab_profile_audit: isolated zigzag with 90-degree bends and 0.1 to 0.3 mm parts",
          "[fab_profile_audit][item392]") {
    const double angle_deg = GENERATE(0.0, 17.0, 33.0, 45.0, 71.0);
    const double rad = angle_deg * std::numbers::pi / 180.0;
    const double part_mm = GENERATE(0.10, 0.12, 0.15, 0.20, 0.30);
    CAPTURE(angle_deg, part_mm);

    const auto run_zigzag = [&](double width_mm) {
        std::ostringstream body;
        body << std::fixed << std::setprecision(6) << "%ADD10C," << width_mm << "*%\nD10*\nG01*\n";
        double x = 0.0;
        double y = 0.0;
        const auto emit = [&](double px, double py, bool move) {
            const auto p = rot_pt(px, py, rad);
            body << gbr_xy(p.first, p.second) << (move ? "D02*\n" : "D01*\n");
        };
        emit(x, y, true);
        for (int s = 0; s < 6; ++s) {
            if (s % 2 == 0) x += part_mm;
            else y += part_mm;
            emit(x, y, false);
        }
        return kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(body.str()), 90.0);
    };

    const auto narrow = run_zigzag(0.080);
    CHECK_FALSE(narrow.passed());
    REQUIRE(narrow.sliver_findings.size() == 1);
    CHECK(narrow.sliver_findings[0].code == "below_min_track_width");
    CHECK(narrow.sliver_findings[0].measured_width_um == Approx(80.0).margin(0.5));

    const auto at_limit = run_zigzag(0.090);
    CHECK(at_limit.passed());
    CHECK(at_limit.sliver_findings.empty());
}

TEST_CASE("fab_profile_audit: narrow branch on a wide pad compares narrow length with width",
          "[fab_profile_audit][item392]") {
    const double angle_deg = GENERATE(0.0, 17.0, 33.0, 45.0, 71.0);
    const double rad = angle_deg * std::numbers::pi / 180.0;
    CAPTURE(angle_deg);

    // Square-ended branch (G36) on a 1.0 x 1.0 mm wide pad.
    const auto run_rect_branch = [&](double width_um, double length_um) {
        const double hw = 0.5 * width_um / 1000.0;
        const double len = length_um / 1000.0;
        std::vector<std::pair<double, double>> pts = {
            rot_pt(-1.0, -0.5, rad),
            rot_pt(0.0, -0.5, rad),
            rot_pt(0.0, -hw, rad),
            rot_pt(len, -hw, rad),
            rot_pt(len, hw, rad),
            rot_pt(0.0, hw, rad),
            rot_pt(0.0, 0.5, rad),
            rot_pt(-1.0, 0.5, rad),
        };
        return kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(gbr_region(pts)), 90.0);
    };

    // Round-capped Gerber track branch on a 1.0 x 1.0 mm wide pad.
    // The track starts inside the pad and ends at x = (length_um - width_um/2), so the copper extends by length_um.
    const auto run_round_branch = [&](double width_um, double length_um) {
        std::vector<std::pair<double, double>> pad = {
            rot_pt(-1.0, -0.5, rad),
            rot_pt(0.0, -0.5, rad),
            rot_pt(0.0, 0.5, rad),
            rot_pt(-1.0, 0.5, rad),
        };
        const auto p0 = rot_pt(-0.5, 0.0, rad);
        const auto p1 = rot_pt((length_um - 0.5 * width_um) / 1000.0, 0.0, rad);
        std::ostringstream body;
        body << std::fixed << std::setprecision(6) << "%ADD11C," << (width_um / 1000.0) << "*%\n"
             << gbr_region(pad)
             << "D11*\nG01*\n" << gbr_xy(p0.first, p0.second) << "D02*\n"
             << gbr_xy(p1.first, p1.second) << "D01*\n";
        return kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(body.str()), 90.0);
    };

    for (const double w_um : {60.0, 80.0}) {
        CAPTURE(w_um);
        // Just below width: no finding.
        CHECK(run_rect_branch(w_um, w_um - 2.0).passed());
        CHECK(run_round_branch(w_um, w_um - 2.0).passed());
        // Equal to width: no finding.
        CHECK(run_rect_branch(w_um, w_um).passed());
        CHECK(run_round_branch(w_um, w_um).passed());
        // Just above width: finding with accurate width.
        for (const auto& er : {run_rect_branch(w_um, w_um + 2.0), run_round_branch(w_um, w_um + 2.0)}) {
            CHECK_FALSE(er.passed());
            REQUIRE(er.sliver_findings.size() == 1);
            CHECK(er.sliver_findings[0].code == "fragile_sliver_connection");
            CHECK(er.sliver_findings[0].measured_width_um == Approx(w_um).margin(0.5));
        }
    }

    // A branch at the limit gives no finding regardless of length.
    CHECK(run_rect_branch(90.0, 400.0).passed());
    CHECK(run_round_branch(90.0, 400.0).passed());

    // Bent 60 um narrow branch (two 50 um legs with a 90-degree bend, narrow length > 60 um) on a wide pad.
    {
        std::vector<std::pair<double, double>> pad = {
            rot_pt(-1.0, -0.5, rad),
            rot_pt(0.0, -0.5, rad),
            rot_pt(0.0, 0.5, rad),
            rot_pt(-1.0, 0.5, rad),
        };
        const auto p0 = rot_pt(-0.5, 0.0, rad);
        const auto p1 = rot_pt(0.060, 0.0, rad);
        const auto p2 = rot_pt(0.060, 0.060, rad);
        std::ostringstream body;
        body << "%ADD11C,0.060000*%\n" << gbr_region(pad)
             << "D11*\nG01*\n" << gbr_xy(p0.first, p0.second) << "D02*\n"
             << gbr_xy(p1.first, p1.second) << "D01*\n"
             << gbr_xy(p2.first, p2.second) << "D01*\n";
        const auto er = kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(body.str()), 90.0);
        CHECK_FALSE(er.passed());
        REQUIRE(er.sliver_findings.size() == 1);
        CHECK(er.sliver_findings[0].code == "fragile_sliver_connection");
        CHECK(er.sliver_findings[0].measured_width_um == Approx(60.0).margin(0.5));
    }

    // Curved 60 um narrow branch (90-degree arc of radius 0.30 mm, narrow length > 60 um) on a wide pad.
    {
        std::vector<std::pair<double, double>> pad = {
            rot_pt(-1.0, -0.5, rad),
            rot_pt(0.0, -0.5, rad),
            rot_pt(0.0, 0.5, rad),
            rot_pt(-1.0, 0.5, rad),
        };
        const auto pc = rot_pt(0.0, 0.30, rad);
        const auto p0 = rot_pt(0.0, 0.0, rad);
        const auto p1 = rot_pt(0.30, 0.30, rad);
        const std::int64_t ix = std::llround((pc.first - p0.first) * 1e6);
        const std::int64_t iy = std::llround((pc.second - p0.second) * 1e6);
        std::ostringstream body;
        body << "%ADD11C,0.060000*%\nG75*\n" << gbr_region(pad)
             << "D11*\n" << gbr_xy(p0.first, p0.second) << "D02*\nG03*\n"
             << gbr_xy(p1.first, p1.second) << 'I' << ix << 'J' << iy << "D01*\n";
        const auto er = kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(body.str()), 90.0);
        CHECK_FALSE(er.passed());
        REQUIRE(er.sliver_findings.size() == 1);
        CHECK(er.sliver_findings[0].code == "fragile_sliver_connection");
        CHECK(er.sliver_findings[0].measured_width_um == Approx(60.0).margin(0.5));
    }
}

TEST_CASE("fab_profile_audit: teardrop and pointed pour corners give no finding",
          "[fab_profile_audit][item392]") {
    const double angle_deg = GENERATE(0.0, 17.0, 33.0, 45.0, 71.0);
    const double rad = angle_deg * std::numbers::pi / 180.0;
    CAPTURE(angle_deg);

    // 1) Teardrop shape: circle pad (diameter 0.8 mm) with two tangent sides meeting at a sharp point.
    {
        const double r = 0.4;
        const double tip_x = 1.2;
        const double alpha = std::acos(r / tip_x);
        std::vector<std::pair<double, double>> pts;
        pts.push_back(rot_pt(tip_x, 0.0, rad));
        constexpr int kSteps = 32;
        for (int i = 0; i <= kSteps; ++i) {
            const double a = alpha + (2.0 * std::numbers::pi - 2.0 * alpha) * (static_cast<double>(i) / kSteps);
            pts.push_back(rot_pt(r * std::cos(a), r * std::sin(a), rad));
        }
        const auto er = kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(gbr_region(pts)), 90.0);
        CHECK(er.passed());
        CHECK(er.sliver_findings.empty());
    }

    // 2) Wide pad with a teardrop tapering into a 100 um track (at/above 90 um limit).
    {
        const double r = 0.4;
        const auto p0 = rot_pt(0.0, 0.0, rad);
        const auto p1 = rot_pt(1.6, 0.0, rad);
        std::vector<std::pair<double, double>> fillet = {
            rot_pt(0.0, -r, rad),
            rot_pt(0.9, -0.05, rad),
            rot_pt(0.9, 0.05, rad),
            rot_pt(0.0, r, rad),
        };
        std::ostringstream body;
        body << "%ADD10C,0.800000*%\n%ADD11C,0.100000*%\n"
             << "D10*\n" << gbr_xy(p0.first, p0.second) << "D03*\n"
             << gbr_region(fillet)
             << "D11*\nG01*\n" << gbr_xy(p0.first, p0.second) << "D02*\n"
             << gbr_xy(p1.first, p1.second) << "D01*\n";
        const auto er = kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(body.str()), 90.0);
        CHECK(er.passed());
        CHECK(er.sliver_findings.empty());
    }

    // 3) Pour with pointed corners (15 deg, 30 deg, 45 deg, 90 deg).
    for (const double tip_deg : {15.0, 30.0, 45.0, 90.0}) {
        CAPTURE(tip_deg);
        const double half_rad = 0.5 * tip_deg * std::numbers::pi / 180.0;
        const double base_y = 0.5;
        const double tip_x = base_y / std::tan(half_rad);
        std::vector<std::pair<double, double>> pour = {
            rot_pt(-1.0, -base_y, rad),
            rot_pt(0.0, -base_y, rad),
            rot_pt(tip_x, 0.0, rad),
            rot_pt(0.0, base_y, rad),
            rot_pt(-1.0, base_y, rad),
        };
        const auto er = kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(gbr_region(pour)), 90.0);
        CHECK(er.passed());
        CHECK(er.sliver_findings.empty());
    }

    // 4) Triangle wide enough in the middle: point gives no finding.
    {
        std::vector<std::pair<double, double>> tri = {
            rot_pt(0.0, 0.0, rad),
            rot_pt(1.5, 0.0, rad),
            rot_pt(0.0, 0.4, rad),
        };
        const auto er = kr::evaluate_gerber_eroded_connectivity(read_single_layer_gerber(gbr_region(tri)), 90.0);
        CHECK(er.passed());
        CHECK(er.sliver_findings.empty());
    }
}

TEST_CASE("fab_profile_audit: plated slot width and length-to-width ratio boundaries (item 399)",
          "[fab_profile_audit][item399]") {
    const auto p2l = *kr::lookup_fab_capability_profile("jlcpcb_2l_standard");
    REQUIRE(p2l.min_plated_slot_width_um.has_value());
    REQUIRE(p2l.min_plated_slot_length_ratio.has_value());
    CHECK(*p2l.min_plated_slot_width_um == Approx(500.0));
    CHECK(*p2l.min_plated_slot_length_ratio == Approx(2.0));
    CHECK(p2l.limit_confirmed("min_plated_slot_width"));
    CHECK(p2l.limit_confirmed("min_plated_slot_length_ratio"));

    SECTION("exact equality passes (0.50 mm width, 0.50 mm travel -> 1.00 mm overall, ratio 2.0)") {
        const std::string drl = pth_header(2, "T1C0.500\n") + "T1\nX5.000Y5.000G85X5.500Y5.000\nM30\n";
        const auto res = kr::read_gerber_package(make_slot_pkg(2, drl));
        const auto rep = kr::audit_gerber_fab_profile(res, p2l);
        CHECK(rep.hard_limits_passed());
        CHECK(rep.board_limit_failures() == 0);
        REQUIRE(rep.plated_slots.has_value());
        CHECK(rep.plated_slots->straight_plated_checked == 1);
        CHECK(rep.plated_slots->breach_count == 0);
        CHECK(rep.plated_slots->confirmed_breach_count == 0);
        REQUIRE(rep.plated_slots->assessed_slots.size() == 1);
        const auto& s = rep.plated_slots->assessed_slots[0];
        CHECK(s.file == "board-PTH.drl");
        CHECK(s.tool_id == 1);
        CHECK(s.width_um == Approx(500.0));
        CHECK(s.travel_um == Approx(500.0));
        CHECK(s.overall_length_um == Approx(1000.0));
        CHECK(s.length_to_width_ratio == Approx(2.0));
        CHECK_FALSE(s.width_breached);
        CHECK_FALSE(s.ratio_breached);
        CHECK_THAT(s.width_source, ContainsSubstring("instructions-for-ordering"));
        CHECK_THAT(s.ratio_source, ContainsSubstring("instructions-for-ordering"));
    }

    SECTION("0.499 mm travel at 0.50 mm width fails ratio check once before rounding") {
        const std::string drl = pth_header(2, "T1C0.500\n") + "T1\nX5.000Y5.000G85X5.499Y5.000\nM30\n";
        const auto res = kr::read_gerber_package(make_slot_pkg(2, drl));
        const auto rep = kr::audit_gerber_fab_profile(res, p2l);
        CHECK_FALSE(rep.hard_limits_passed());
        CHECK(rep.board_limit_failures() == 1);
        REQUIRE(rep.hard_limit_findings.size() == 1);
        const auto& f = rep.hard_limit_findings[0];
        CHECK(f.code == "below_min_plated_slot_length_ratio");
        CHECK(f.subject == "board-PTH.drl:T1");
        CHECK(f.x_um == Approx(5249.5));
        CHECK(f.y_um == Approx(5000.0));
        CHECK(f.measured_um == Approx(999.0));
        CHECK(f.limit_um == Approx(1000.0));
        CHECK_THAT(f.message, ContainsSubstring("1.998000") && ContainsSubstring("instructions-for-ordering"));
        REQUIRE(rep.plated_slots.has_value());
        CHECK(rep.plated_slots->breach_count == 1);
        CHECK(rep.plated_slots->confirmed_breach_count == 1);
        CHECK_FALSE(rep.plated_slots->assessed_slots[0].width_breached);
        CHECK(rep.plated_slots->assessed_slots[0].ratio_breached);
        CHECK(rep.plated_slots->assessed_slots[0].length_to_width_ratio == Approx(999.0 / 500.0));
    }

    SECTION("0.499 mm width with ample travel fails width check once before rounding") {
        const std::string drl = pth_header(2, "T2C0.499\n") + "T2\nX5.000Y5.000G85X6.500Y5.000\nM30\n";
        const auto res = kr::read_gerber_package(make_slot_pkg(2, drl));
        const auto rep = kr::audit_gerber_fab_profile(res, p2l);
        CHECK_FALSE(rep.hard_limits_passed());
        CHECK(rep.board_limit_failures() == 1);
        REQUIRE(rep.hard_limit_findings.size() == 1);
        const auto& f = rep.hard_limit_findings[0];
        CHECK(f.code == "below_min_plated_slot_width");
        CHECK(f.subject == "board-PTH.drl:T2");
        CHECK(f.x_um == Approx(5750.0));
        CHECK(f.y_um == Approx(5000.0));
        CHECK(f.measured_um == Approx(499.0));
        CHECK(f.limit_um == Approx(500.0));
        CHECK_THAT(f.message, ContainsSubstring("board-PTH.drl") && ContainsSubstring("T2"));
        REQUIRE(rep.plated_slots.has_value());
        CHECK(rep.plated_slots->assessed_slots[0].width_breached);
        CHECK_FALSE(rep.plated_slots->assessed_slots[0].ratio_breached);
    }

    SECTION("longer slot, rotated cuts, reversed cuts, and equivalent G85 vs routed cuts") {
        // Equivalent cuts: G85 forward, G85 reversed, routed forward, routed reversed, all at (5,5)-(5.5,5).
        const std::string g85_fwd = pth_header(2, "T1C0.500\n") + "T1\nX5.000Y5.000G85X5.500Y5.000\nM30\n";
        const std::string g85_rev = pth_header(2, "T1C0.500\n") + "T1\nX5.500Y5.000G85X5.000Y5.000\nM30\n";
        const std::string rte_fwd =
            pth_header(2, "T1C0.500\n") + "T1\nG00X5.000Y5.000\nM15\nG01X5.500Y5.000\nM16\nM30\n";
        const std::string rte_rev =
            pth_header(2, "T1C0.500\n") + "T1\nG00X5.500Y5.000\nM15\nG01\nX5.000Y5.000\nM17\nM30\n";

        const auto r0 = kr::audit_gerber_fab_profile(kr::read_gerber_package(make_slot_pkg(2, g85_fwd)), p2l);
        for (const auto& variant : {g85_rev, rte_fwd, rte_rev}) {
            const auto rv = kr::audit_gerber_fab_profile(kr::read_gerber_package(make_slot_pkg(2, variant)), p2l);
            REQUIRE(rv.plated_slots.has_value());
            REQUIRE(rv.plated_slots->assessed_slots.size() == 1);
            const auto& a = r0.plated_slots->assessed_slots[0];
            const auto& b = rv.plated_slots->assessed_slots[0];
            CHECK(a.start_um.x == Approx(b.start_um.x));
            CHECK(a.start_um.y == Approx(b.start_um.y));
            CHECK(a.end_um.x == Approx(b.end_um.x));
            CHECK(a.end_um.y == Approx(b.end_um.y));
            CHECK(a.center_um.x == Approx(b.center_um.x));
            CHECK(a.center_um.y == Approx(b.center_um.y));
            CHECK(a.width_um == Approx(b.width_um));
            CHECK(a.travel_um == Approx(b.travel_um));
            CHECK(a.overall_length_um == Approx(b.overall_length_um));
            CHECK(a.length_to_width_ratio == Approx(b.length_to_width_ratio));
            CHECK(rv.hard_limits_passed());
        }

        // Same equivalence on a failing short slot (G85 vs routed vs reversed).
        const std::string bad_g85 = pth_header(2, "T1C0.500\n") + "T1\nX5.000Y5.000G85X5.499Y5.000\nM30\n";
        const std::string bad_rte =
            pth_header(2, "T1C0.500\n") + "T1\nG00X5.499Y5.000\nM15\nG01X5.000Y5.000\nM16\nM30\n";
        const auto fg = kr::audit_gerber_fab_profile(kr::read_gerber_package(make_slot_pkg(2, bad_g85)), p2l);
        const auto fr = kr::audit_gerber_fab_profile(kr::read_gerber_package(make_slot_pkg(2, bad_rte)), p2l);
        REQUIRE(fg.hard_limit_findings.size() == 1);
        REQUIRE(fr.hard_limit_findings.size() == 1);
        CHECK(fg.hard_limit_findings[0].x_um == Approx(fr.hard_limit_findings[0].x_um));
        CHECK(fg.hard_limit_findings[0].y_um == Approx(fr.hard_limit_findings[0].y_um));
        CHECK(fg.hard_limit_findings[0].measured_um == Approx(fr.hard_limit_findings[0].measured_um));
        CHECK(fg.hard_limit_findings[0].limit_um == Approx(fr.hard_limit_findings[0].limit_um));

        // Longer slot (0.60 mm width, 1.20 mm travel -> 1.80 mm overall, ratio 3.0) + rotated 3-4-5 pass (0.50 mm travel)
        // + rotated short fail (0.30 mm, 0.398 mm -> travel 0.4984 mm < 0.50 mm).
        const std::string combo = pth_header(2, "T1C0.600\nT2C0.500\n") +
                                  "T1\nX4.000Y4.000G85X5.200Y4.000\n"
                                  "T2\nX10.000Y10.000G85X10.300Y10.400\n"
                                  "X15.000Y15.000G85X15.300Y15.398\nM30\n";
        const auto rc = kr::audit_gerber_fab_profile(kr::read_gerber_package(make_slot_pkg(2, combo)), p2l);
        REQUIRE(rc.plated_slots.has_value());
        CHECK(rc.plated_slots->straight_plated_checked == 3);
        CHECK(rc.plated_slots->breach_count == 1);
        REQUIRE(rc.hard_limit_findings.size() == 1);
        CHECK(rc.hard_limit_findings[0].code == "below_min_plated_slot_length_ratio");
        CHECK(rc.hard_limit_findings[0].x_um == Approx(15150.0));
        CHECK(rc.hard_limit_findings[0].y_um == Approx(15199.0));
    }

    SECTION("round holes and unplated slots excluded; unknown plating and multi-move cuts unassessed") {
        const std::string pth_drl =
            pth_header(2, "T1C0.300\nT2C0.500\n") +
            // Round plated hole (0.30 mm) -> excluded from slot check
            "T1\nX3.000Y3.000\n"
            // Valid straight plated slot -> passes
            "T2\nX8.000Y5.000G85X8.500Y5.000\n"
            // Multi-move cut (two 0.30 mm segments) -> ONE unassessed compound cut, NOT two short slots or pth_to_hole
            "G00X15.000Y5.000\nM15\nG01X15.300Y5.000\nG01X15.600Y5.000\nM16\n"
            // Arc cut -> ONE unassessed compound cut, no round hole
            "G00X20.000Y5.000\nM15\nG02X21.000Y5.000A0.500\nM16\nM30\n";
        const std::string npth_drl =
            "M48\n;#@! TF.SameCoordinates,SLOT399\n;#@! TF.FileFunction,NonPlated,1,2,NPTH\n"
            "FMAT,2\nMETRIC\nT1C0.300\n%\nG90\nG05\nT1\nX5.000Y15.000G85X5.100Y15.000\nM30\n";

        auto pkg = make_slot_pkg(2, pth_drl, npth_drl);
        // Clear copper around NPTH hole at (5,15) so npth_to_copper does not fire.
        for (const char* cu : {"cu0.gbr", "cu1.gbr"}) {
            pkg.files[cu] =
                "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,SLOT399*%\n%TF.FileFunction,Copper,L" +
                std::string(cu[2] == '0' ? "1,Top" : "2,Bot") +
                "*%\n%ADD10C,4.000000*%\n%LPD*%\nG36*\nG01*\nX1000000Y1000000D02*\nX29000000Y1000000D01*\n"
                "X29000000Y29000000D01*\nX1000000Y29000000D01*\nX1000000Y1000000D01*\nG37*\n"
                "%LPC*%\nD10*\nX5000000Y15000000D03*\n%LPD*%\nM02*\n";
        }
        const auto res = kr::read_gerber_package(pkg);
        const auto rep = kr::audit_gerber_fab_profile(res, p2l);
        CHECK(rep.hard_limit_findings.empty());
        CHECK(rep.board_limit_failures() == 0);
        REQUIRE(rep.plated_slots.has_value());
        CHECK(rep.plated_slots->straight_plated_checked == 1);
        CHECK(rep.plated_slots->excluded_round_holes == 1);
        CHECK(rep.plated_slots->excluded_unplated_slots == 1);
        CHECK(rep.plated_slots->unassessed_count == 2);
        CHECK(rep.plated_slots->breach_count == 0);
        for (const auto& u : rep.plated_slots->unassessed_slots) {
            CHECK(u.reason == "unsupported_compound_path");
        }

        // Unknown plating slot (and unknown plating + compound path) reported as unassessed with zero slot breaches.
        const std::string unk_drl =
            "M48\n;#@! TF.SameCoordinates,SLOT399\nFMAT,2\nMETRIC\nT1C0.300\n%\nG90\nG05\nT1\n"
            "X15.000Y15.000G85X15.100Y15.000\n"
            "G00X20.000Y15.000\nM15\nG01X20.300Y15.000\nG01X20.600Y15.000\nM16\nM30\n";
        const auto res_unk = kr::read_gerber_package(make_slot_pkg(2, "", "", unk_drl));
        const auto rep_unk = kr::audit_gerber_fab_profile(res_unk, p2l);
        REQUIRE(rep_unk.plated_slots.has_value());
        CHECK(rep_unk.plated_slots->straight_plated_checked == 0);
        CHECK(rep_unk.plated_slots->unassessed_count == 2);
        CHECK(rep_unk.plated_slots->breach_count == 0);
        CHECK(rep_unk.plated_slots->confirmed_breach_count == 0);
        for (const auto& f : rep_unk.hard_limit_findings) {
            CHECK(f.code != "below_min_plated_slot_width");
            CHECK(f.code != "below_min_plated_slot_length_ratio");
        }
        std::set<std::string> reasons;
        for (const auto& u : rep_unk.plated_slots->unassessed_slots) reasons.insert(u.reason);
        CHECK(reasons.contains("unknown_plating"));
        CHECK(reasons.contains("unknown_plating_and_compound_path"));

        const std::string json = kr::format_fab_profile_audit_json(rep_unk);
        CHECK_THAT(json, ContainsSubstring("\"plated_slots\":{") &&
                             ContainsSubstring("\"unknown_plating\"") &&
                             ContainsSubstring("\"unknown_plating_and_compound_path\""));
    }

    SECTION("different profiles separate missing, conflicting, and unconfirmed limits") {
        // OSH Park 2L: missing both width and ratio limits -> 0 breaches, both reported as missing.
        const std::string bad_2l = pth_header(2, "T1C0.400\n") + "T1\nX5.000Y5.000G85X5.200Y5.000\nM30\n";
        const auto res_2l = kr::read_gerber_package(make_slot_pkg(2, bad_2l));
        const auto osh2 = *kr::lookup_fab_capability_profile("oshpark_2l");
        const auto rep_osh = kr::audit_gerber_fab_profile(res_2l, osh2);
        CHECK(rep_osh.hard_limit_findings.empty());
        CHECK(rep_osh.board_limit_failures() == 0);
        REQUIRE(rep_osh.plated_slots.has_value());
        REQUIRE(rep_osh.plated_slots->limit_statuses.size() == 2);
        CHECK(rep_osh.plated_slots->limit_statuses[0].status == "missing");
        CHECK(rep_osh.plated_slots->limit_statuses[1].status == "missing");

        // JLCPCB 4L: width is conflicting (0.35 mm table vs 0.50 mm text/guide), ratio 2.0 is confirmed.
        const std::string narrow_long_4l = pth_header(4, "T1C0.400\n") + "T1\nX5.000Y5.000G85X6.000Y5.000\nM30\n";
        const auto res_4l = kr::read_gerber_package(make_slot_pkg(4, narrow_long_4l));
        const auto jlc4 = *kr::lookup_fab_capability_profile("jlcpcb_4l_standard");
        const auto rep_4l = kr::audit_gerber_fab_profile(res_4l, jlc4);
        CHECK(rep_4l.hard_limit_findings.empty());
        CHECK(rep_4l.board_limit_failures() == 0);
        REQUIRE(rep_4l.plated_slots.has_value());
        CHECK(rep_4l.plated_slots->limit_statuses[0].limit == "min_plated_slot_width");
        CHECK(rep_4l.plated_slots->limit_statuses[0].status == "conflicting");
        CHECK(rep_4l.plated_slots->limit_statuses[1].limit == "min_plated_slot_length_ratio");
        CHECK(rep_4l.plated_slots->limit_statuses[1].status == "confirmed");

        // JLCPCB 4L still rejects a short slot (ratio < 2.0) because ratio 2.0 is confirmed.
        const std::string short_4l = pth_header(4, "T1C0.400\n") + "T1\nX5.000Y5.000G85X5.300Y5.000\nM30\n";
        const auto rep_4l_short =
            kr::audit_gerber_fab_profile(kr::read_gerber_package(make_slot_pkg(4, short_4l)), jlc4);
        CHECK(rep_4l_short.board_limit_failures() == 1);
        REQUIRE(rep_4l_short.hard_limit_findings.size() == 1);
        CHECK(rep_4l_short.hard_limit_findings[0].code == "below_min_plated_slot_length_ratio");

        // Unconfirmed custom limit reports finding with confirmed=false and does not increment board_limit_failures().
        auto unconf = p2l;
        unconf.unconfirmed_limits.insert("min_plated_slot_width");
        const std::string narrow_2l = pth_header(2, "T1C0.499\n") + "T1\nX5.000Y5.000G85X6.500Y5.000\nM30\n";
        const auto rep_unconf =
            kr::audit_gerber_fab_profile(kr::read_gerber_package(make_slot_pkg(2, narrow_2l)), unconf);
        REQUIRE(rep_unconf.hard_limit_findings.size() == 1);
        CHECK(rep_unconf.hard_limit_findings[0].code == "below_min_plated_slot_width");
        CHECK(rep_unconf.board_limit_failures() == 0);
        CHECK(rep_unconf.plated_slots->breach_count == 1);
        CHECK(rep_unconf.plated_slots->confirmed_breach_count == 0);
    }
}

TEST_CASE("fab_profile_audit: user-supplied fab limits file validation and mm/um parsing", "[fab_profile_audit]") {
    SECTION("valid mm file with full limits and metadata converts accurately and labels user-supplied") {
        const std::string json = R"({
            "schema_version": 1,
            "name": "internal-shop-4l",
            "description": "In-house 4-layer fabrication rules",
            "effective_date": "2026-12-25",
            "units": "mm",
            "copper_layers": 4,
            "outer_copper_oz": 1,
            "via_protection": ["none", "I", "IV", "VII"],
            "limits": {
                "min_track_width": 0.12,
                "min_copper_spacing": 0.125,
                "pth_to_copper_outer": 0.30,
                "pth_to_copper_inner": 0.35,
                "npth_to_copper": 0.25,
                "pth_to_hole": 0.50,
                "via_to_via": 0.22,
                "via_to_copper": 0.22,
                "min_via_drill": 0.20,
                "min_via_pad": 0.40,
                "min_pth_annular_ring": 0.15,
                "min_via_annular_ring": 0.08,
                "min_copper_to_routed_edge": 0.30,
                "min_copper_to_vcut_edge": 0.50,
                "min_plated_slot_width": 0.60,
                "min_plated_slot_length_ratio": 2.25,
                "small_via_drill_surcharge": 0.20,
                "small_via_mid_drill_max": 0.25,
                "small_via_mid_pad_min": 0.45
            }
        })";
        const auto parsed = kr::parse_fab_limits_json(json);
        REQUIRE(parsed.ok);
        const auto& p = parsed.profile;
        CHECK(p.source == "user-supplied");
        CHECK(p.is_user_supplied());
        CHECK(p.id == "internal-shop-4l");
        CHECK(p.version == "user-supplied");
        CHECK(p.layer_scope == "4");
        CHECK(p.expected_copper_layers == 4);
        CHECK(p.outer_copper_oz == 1);
        CHECK(p.min_track_width_um == Approx(120.0));
        CHECK(p.min_copper_spacing_um == Approx(125.0));
        CHECK(p.pth_to_copper_outer_um == Approx(300.0));
        CHECK(p.pth_to_copper_inner_um == Approx(350.0));
        CHECK(p.npth_to_copper_um == Approx(250.0));
        CHECK(p.pth_to_hole_um == Approx(500.0));
        CHECK(p.via_to_via_um == Approx(220.0));
        CHECK(p.via_to_copper_um == Approx(220.0));
        CHECK(p.min_via_drill_um == Approx(200.0));
        CHECK(p.min_via_pad_um == Approx(400.0));
        CHECK(p.min_pth_annular_ring_um == Approx(150.0));
        REQUIRE(p.min_via_annular_ring_um.has_value());
        CHECK(*p.min_via_annular_ring_um == Approx(80.0));
        REQUIRE(p.min_copper_to_routed_edge_um.has_value());
        CHECK(*p.min_copper_to_routed_edge_um == Approx(300.0));
        REQUIRE(p.min_copper_to_vcut_edge_um.has_value());
        CHECK(*p.min_copper_to_vcut_edge_um == Approx(500.0));
        REQUIRE(p.min_plated_slot_width_um.has_value());
        CHECK(*p.min_plated_slot_width_um == Approx(600.0));
        REQUIRE(p.min_plated_slot_length_ratio.has_value());
        CHECK(*p.min_plated_slot_length_ratio == Approx(2.25));
        CHECK(p.via_protection_confirmed);
        CHECK(p.via_protection_source == "user-supplied");
        CHECK(p.offers(kr::ViaProtectionType::VII));
    }

    SECTION("valid um file leaves omitted fields unset and via protection unconfirmed") {
        const auto parsed = kr::parse_fab_limits_json(
            R"({"units": "um", "limits": {"min_track_width": 140, "min_copper_spacing": 150}})",
            "shop_um");
        REQUIRE(parsed.ok);
        CHECK(parsed.profile.source == "user-supplied");
        CHECK(parsed.profile.id == "shop_um");
        CHECK(parsed.profile.min_track_width_um == Approx(140.0));
        CHECK(parsed.profile.min_copper_spacing_um == Approx(150.0));
        CHECK(parsed.profile.min_via_drill_um == Approx(0.0));
        CHECK_FALSE(parsed.profile.min_via_annular_ring_um.has_value());
        CHECK_FALSE(parsed.profile.via_protection_confirmed);
        CHECK(parsed.profile.via_protection_types.empty());
    }

    SECTION("malformed inputs are strictly rejected") {
        const std::vector<std::pair<std::string, std::string>> bad_cases = {
            {"missing units", R"({"limits": {"min_track_width": 0.15}})"},
            {"invalid unit mil", R"({"units": "mil", "limits": {"min_track_width": 6}})"},
            {"non-string unit", R"({"units": 1000, "limits": {"min_track_width": 0.15}})"},
            {"missing limits", R"({"units": "mm"})"},
            {"non-object limits", R"({"units": "mm", "limits": []})"},
            {"unknown top-level key", R"({"units": "mm", "vendor": "acme", "limits": {}})"},
            {"unknown limit key", R"({"units": "mm", "limits": {"bogus_clearance": 0.2}})"},
            {"duplicate key", R"({"units": "mm", "units": "um", "limits": {}})"},
            {"negative limit", R"({"units": "mm", "limits": {"min_track_width": -0.1}})"},
            {"zero limit", R"({"units": "mm", "limits": {"min_copper_spacing": 0}})"},
            {"negative ratio", R"({"units": "mm", "limits": {"min_plated_slot_length_ratio": -2.0}})"},
            {"NaN token", R"({"units": "mm", "limits": {"min_track_width": NaN}})"},
            {"Inf token", R"({"units": "mm", "limits": {"min_track_width": Infinity}})"},
            {"string limit", R"({"units": "mm", "limits": {"min_track_width": "0.15"}})"},
            {"bool limit", R"({"units": "mm", "limits": {"min_track_width": true}})"},
            {"null limit", R"({"units": "mm", "limits": {"min_track_width": null}})"},
            {"bad schema_version", R"({"schema_version": 2, "units": "mm", "limits": {}})"},
            {"empty name", R"({"name": "", "units": "mm", "limits": {}})"},
            {"non-string description", R"({"description": 5, "units": "mm", "limits": {}})"},
            {"non-string effective_date", R"({"effective_date": 2026, "units": "mm", "limits": {}})"},
            {"bad copper_layers", R"({"copper_layers": 0, "units": "mm", "limits": {}})"},
            {"bad outer_copper_oz", R"({"outer_copper_oz": 0, "units": "mm", "limits": {}})"},
            {"empty via_protection", R"({"via_protection": [], "units": "mm", "limits": {}})"},
            {"unknown via_protection", R"({"via_protection": ["IX"], "units": "mm", "limits": {}})"},
            {"duplicate via_protection", R"({"via_protection": ["I", "I"], "units": "mm", "limits": {}})"},
            {"non-string via_protection", R"({"via_protection": [1], "units": "mm", "limits": {}})"},
            {"non-object root", R"([1, 2, 3])"},
            {"trailing data", R"({"units": "mm", "limits": {}} extra)"},
        };
        for (const auto& [label, body] : bad_cases) {
            INFO("Case: " << label);
            const auto r = kr::parse_fab_limits_json(body);
            CHECK_FALSE(r.ok);
            CHECK_FALSE(r.error.empty());
        }
        const auto missing = kr::load_fab_limits_file("/nonexistent_item414_fab_limits_xyz.json");
        CHECK_FALSE(missing.ok);
        CHECK_FALSE(missing.error.empty());
    }
}

TEST_CASE("fab_profile_audit: CLI --fab-limits-file audits boards and Gerbers and reports unchecked_limits",
          "[fab_profile_audit]") {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "kr_item414_cli_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp);

    const fs::path limits_path = tmp / "shop_partial.json";
    {
        std::ofstream f(limits_path, std::ios::binary);
        f << R"({"schema_version": 1, "name": "shop-partial", "units": "mm", "limits": {"min_track_width": 0.15, "min_copper_spacing": 0.15}})";
    }
    const fs::path bad_limits_path = tmp / "shop_bad.json";
    {
        std::ofstream f(bad_limits_path, std::ios::binary);
        f << R"({"units": "mm", "limits": {"unknown_rule": 0.2}})";
    }

    // 1. Mutual exclusion with --fab-profile in both argument orders + malformed file rejection.
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--fab-profile", "jlcpcb_2l_standard", "--fab-limits-file", limits_path.string()},
                          out, err) == kr::kExitUsage);
        CHECK_THAT(err.str(), ContainsSubstring("cannot be combined"));
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--fab-limits-file", limits_path.string(), "--fab-profile", "jlcpcb_2l_standard"},
                          out, err) == kr::kExitUsage);
        CHECK_THAT(err.str(), ContainsSubstring("cannot be combined"));
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--fab-limits-file"}, out, err) == kr::kExitUsage);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--fab-limits-file", bad_limits_path.string()}, out, err) == kr::kExitUsage);
        CHECK_THAT(err.str(), ContainsSubstring("unknown limit key"));
    }

    // 2. Partial user limits on clean and failing .kicad_pcb (JSON + HTML).
    const fs::path clean_pcb = tmp / "clean.kicad_pcb";
    {
        std::ofstream f(clean_pcb, std::ios::binary);
        f << make_4layer_kicad_pcb(
            "  (segment (start 5 5) (end 15 5) (width 0.20) (layer \"F.Cu\") (net 1))\n"
            "  (segment (start 5 8) (end 15 8) (width 0.20) (layer \"F.Cu\") (net 2))\n"
            "  (via (at 10 12) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n");
    }
    const fs::path clean_json = tmp / "clean_audit.json";
    const fs::path clean_html = tmp / "clean_audit.html";
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--pcb-in", clean_pcb.string(), "--audit-board",
                                    "--fab-limits-file", limits_path.string(),
                                    "--audit-json", clean_json.string(),
                                    "--report-html", clean_html.string()},
                                   out, err);
        CAPTURE(out.str(), err.str());
        CHECK(rc == kr::kExitOk);
        std::ifstream jf(clean_json, std::ios::binary);
        const std::string jtext((std::istreambuf_iterator<char>(jf)), {});
        std::ifstream hf(clean_html, std::ios::binary);
        const std::string htext((std::istreambuf_iterator<char>(hf)), {});
        CHECK_THAT(jtext, ContainsSubstring("\"source\":\"user-supplied\""));
        CHECK_THAT(jtext, ContainsSubstring("\"all_limits_checked\":false"));
        CHECK_THAT(jtext, ContainsSubstring("\"unchecked_limit_count\":15"));
        CHECK_THAT(jtext, ContainsSubstring("\"unchecked_limits\":[\"min_copper_to_routed_edge\","
                                            "\"min_copper_to_vcut_edge\",\"min_plated_slot_length_ratio\","
                                            "\"min_plated_slot_width\",\"min_pth_annular_ring\","
                                            "\"min_via_annular_ring\",\"min_via_drill\",\"min_via_pad\","
                                            "\"npth_to_copper\",\"pth_to_copper_inner\",\"pth_to_copper_outer\","
                                            "\"pth_to_hole\",\"via_protection\",\"via_to_copper\",\"via_to_via\"]"));
        CHECK_THAT(jtext, ContainsSubstring("\"hard_limit_count\":0"));
        CHECK_THAT(htext, ContainsSubstring("User-supplied limits:"));
        CHECK_THAT(htext, ContainsSubstring("Source: <code>user-supplied</code>"));
        CHECK_THAT(htext, ContainsSubstring("<h3>Unchecked Limits</h3>"));
        CHECK_THAT(htext, ContainsSubstring("min_via_drill"));
        CHECK_THAT(htext, ContainsSubstring("via_protection"));
    }

    const fs::path narrow_pcb = tmp / "narrow.kicad_pcb";
    {
        std::ofstream f(narrow_pcb, std::ios::binary);
        f << make_4layer_kicad_pcb(
            "  (segment (start 5 5) (end 15 5) (width 0.10) (layer \"F.Cu\") (net 1))\n");
    }
    const fs::path narrow_json = tmp / "narrow_audit.json";
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--pcb-in", narrow_pcb.string(), "--audit-board",
                                    "--fab-limits-file", limits_path.string(),
                                    "--audit-json", narrow_json.string()},
                                   out, err);
        CAPTURE(out.str(), err.str());
        CHECK(rc == kr::kExitDrcFailed);
        std::ifstream jf(narrow_json, std::ios::binary);
        const std::string jtext((std::istreambuf_iterator<char>(jf)), {});
        CHECK_THAT(jtext, ContainsSubstring("\"source\":\"user-supplied\"") &&
                              ContainsSubstring("\"code\":\"below_min_track_width\"") &&
                              ContainsSubstring("\"confirmed\":true"));
    }

    // 3. Layer mismatch with user-supplied copper_layers=2 on 4-layer board (CLI + direct board/Gerber API).
    const fs::path two_layer_limits = tmp / "shop_2l.json";
    {
        std::ofstream f(two_layer_limits, std::ios::binary);
        f << R"({"units": "mm", "copper_layers": 2, "limits": {"min_track_width": 0.15}})";
    }
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--pcb-in", clean_pcb.string(), "--audit-board",
                                    "--fab-limits-file", two_layer_limits.string()},
                                   out, err);
        CHECK(rc == kr::kExitError);
        CHECK_THAT(err.str(), ContainsSubstring("requires 2 copper layers"));

        const auto loaded_2l = kr::load_fab_limits_file(two_layer_limits.string());
        REQUIRE(loaded_2l.ok);
        const auto direct_board = kr::audit_board_fab_profile(
            kr::read_kicad_pcb(make_4layer_kicad_pcb("")), loaded_2l.profile);
        CHECK(direct_board.layer_mismatch);
        CHECK(direct_board.unchecked_limit_names().size() == 17);

        const auto loaded_4l = kr::parse_fab_limits_json(
            R"({"units": "mm", "copper_layers": 4, "limits": {"min_track_width": 0.15}})");
        REQUIRE(loaded_4l.ok);
        const auto direct_gerber = kr::audit_gerber_fab_profile(build_sliver_gerber(0.200), loaded_4l.profile);
        CHECK(direct_gerber.layer_mismatch);
        CHECK(direct_gerber.unchecked_limit_names().size() == 17);
    }

    // 4. Gerber package audit with user-supplied limits (deterministic JSON).
    const fs::path gdir = tmp / "gerber_pkg";
    fs::create_directories(gdir);
    {
        const auto pkg_res = build_sliver_gerber(0.080);
        (void)pkg_res;
        std::ofstream(gdir / "manifest.json", std::ios::binary) << R"({
          "manifest_version": 1, "unit": "mm", "copper_layers": ["F.Cu", "B.Cu"],
          "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 1},
            {"path": "prof.gm1", "role": "profile"},
            {"path": "board-PTH.drl", "role": "drill", "plating": "plated", "span": [0, 1]}
          ]
        })";
        std::ofstream(gdir / "prof.gm1", std::ios::binary)
            << "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,U414*%\n%TF.FileFunction,Profile,NP*%\n"
               "%ADD10C,0.100000*%\nD10*\nG01*\nX0Y0D02*\nX20000000Y0D01*\nX20000000Y20000000D01*\n"
               "X0Y20000000D01*\nX0Y0D01*\nM02*\n";
        std::ofstream(gdir / "f.gtl", std::ios::binary)
            << "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,U414*%\n%TF.FileFunction,Copper,L1,Top*%\n"
               "%TA.AperFunction,ComponentPad*%\n%ADD10C,1.600000*%\n%TA.AperFunction,Conductor*%\n"
               "%ADD11C,0.120000*%\n%LPD*%\n%TO.N,SIG_A*%\nD10*\nX5000000Y5000000D03*\nX15000000Y5000000D03*\n"
               "D11*\nG01*\nX5000000Y5000000D02*\nX15000000Y5000000D01*\nM02*\n";
        std::ofstream(gdir / "b.gbl", std::ios::binary)
            << "%FSLAX46Y46*%\n%MOMM*%\n%TF.SameCoordinates,U414*%\n%TF.FileFunction,Copper,L2,Bot*%\n"
               "%ADD10C,1.600000*%\n%LPD*%\n%TO.N,SIG_A*%\nD10*\nX5000000Y5000000D03*\nX15000000Y5000000D03*\nM02*\n";
        std::ofstream(gdir / "board-PTH.drl", std::ios::binary)
            << "M48\n;#@! TF.SameCoordinates,U414\n;#@! TF.FileFunction,Plated,1,2,PTH\n"
               "FMAT,2\nMETRIC\nT1C0.800\n%\nG90\nG05\nT1\nX5.000Y5.000\nX15.000Y5.000\nM30\n";
    }
    const fs::path gerb_rep1 = tmp / "gerb1.json";
    const fs::path gerb_rep2 = tmp / "gerb2.json";
    for (const fs::path& outp : {gerb_rep1, gerb_rep2}) {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--inspect-gerber", (gdir / "manifest.json").string(),
                                    "--fab-limits-file", limits_path.string(),
                                    "--report", outp.string()},
                                   out, err);
        CAPTURE(out.str(), err.str());
        CHECK(rc == kr::kExitOk);
    }
    std::ifstream g1(gerb_rep1, std::ios::binary), g2(gerb_rep2, std::ios::binary);
    const std::string gt1((std::istreambuf_iterator<char>(g1)), {});
    const std::string gt2((std::istreambuf_iterator<char>(g2)), {});
    CHECK(gt1 == gt2);
    CHECK_THAT(gt1, ContainsSubstring("\"source\":\"user-supplied\"") &&
                        ContainsSubstring("\"code\":\"fragile_sliver_connection\"") &&
                        ContainsSubstring("\"unchecked_limits\":[") &&
                        ContainsSubstring("\"via_protection\"") &&
                        ContainsSubstring("\"min_plated_slot_width\""));

    fs::remove_all(tmp, ec);
}

TEST_CASE("fab_profile_audit: unchecked_limits is explicit and sorted across all built-in profiles",
          "[fab_profile_audit]") {
    const auto pcb = kr::read_kicad_pcb(make_4layer_kicad_pcb(
        "  (segment (start 5 5) (end 15 5) (width 0.25) (layer \"F.Cu\") (net 1))\n"));
    const std::vector<std::string> all_profiles = {
        "2026-standard-multilayer", "2026-standard-2layer",
        "jlcpcb_2l_standard", "jlcpcb_2l_2oz", "jlcpcb_4l_standard",
        "jlcpcb_6l_standard", "jlcpcb_8l_hdi", "oshpark_2l", "oshpark_4l",
    };
    for (const auto& name : all_profiles) {
        INFO("Profile: " << name);
        const auto prof = kr::lookup_fab_capability_profile(name);
        REQUIRE(prof.has_value());
        CHECK(prof->source == "built-in");
        const auto rep = kr::audit_board_fab_profile(pcb, *prof);
        const auto unchecked = rep.unchecked_limit_names();
        CHECK(std::is_sorted(unchecked.begin(), unchecked.end()));
        CHECK(std::adjacent_find(unchecked.begin(), unchecked.end()) == unchecked.end());
        // V-cut edge clearance and plated drill slots are always unchecked on a board file.
        CHECK(std::find(unchecked.begin(), unchecked.end(), "min_copper_to_vcut_edge") != unchecked.end());
        CHECK(std::find(unchecked.begin(), unchecked.end(), "min_plated_slot_width") != unchecked.end());
        CHECK(std::find(unchecked.begin(), unchecked.end(), "min_plated_slot_length_ratio") != unchecked.end());
        if (name.rfind("oshpark_", 0) == 0) {
            CHECK(std::find(unchecked.begin(), unchecked.end(), "via_protection") != unchecked.end());
            CHECK(std::find(unchecked.begin(), unchecked.end(), "min_pth_annular_ring") != unchecked.end());
            CHECK(std::find(unchecked.begin(), unchecked.end(), "pth_to_hole") != unchecked.end());
        }
        if (name == "jlcpcb_8l_hdi") {
            CHECK(std::find(unchecked.begin(), unchecked.end(), "min_track_width") != unchecked.end());
            CHECK(std::find(unchecked.begin(), unchecked.end(), "min_copper_spacing") != unchecked.end());
        }
        const std::string json = kr::format_fab_profile_audit_json(rep);
        CHECK_THAT(json, ContainsSubstring("\"source\":\"built-in\"") &&
                             ContainsSubstring("\"unchecked_limits\":[") &&
                             ContainsSubstring("\"all_limits_checked\":false"));
    }

    // Gerber audit with jlcpcb_2l_standard checks both plated slot limits, so they are NOT in unchecked_limits.
    const auto gres = build_sliver_gerber(0.200);
    const auto grep_2l = kr::audit_gerber_fab_profile(gres, *kr::lookup_fab_capability_profile("jlcpcb_2l_standard"));
    const auto gunchecked = grep_2l.unchecked_limit_names();
    CHECK(std::find(gunchecked.begin(), gunchecked.end(), "min_plated_slot_width") == gunchecked.end());
    CHECK(std::find(gunchecked.begin(), gunchecked.end(), "min_plated_slot_length_ratio") == gunchecked.end());
    CHECK(std::find(gunchecked.begin(), gunchecked.end(), "min_copper_to_vcut_edge") != gunchecked.end());
    CHECK(std::find(gunchecked.begin(), gunchecked.end(), "via_protection") != gunchecked.end());
}

TEST_CASE("531 Dated surface-pad limits use the true width on both axes and after rotation", "[fab_profile_audit]") {
    auto limits = [](const std::string& date) {
        return kr::parse_fab_limits_json(R"({"schema_version":1,"units":"mm","effective_date":")" + date +
                                         R"(","limits":{"min_surface_pad_width":0.2}})");
    };
    CHECK_FALSE(limits("").ok);
    CHECK_FALSE(limits("2026-02-29").ok);
    CHECK_FALSE(limits("2026-1x-15").ok);
    const auto parsed = limits("2026-12-27");
    REQUIRE(parsed.ok);
    const auto& p = parsed.profile;
    REQUIRE(p.min_surface_pad_width_um == 200);
    const auto board = kr::read_kicad_pcb(R"((kicad_pcb (version 20260206)
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
        (footprint "U" (at 10 10) (layer "F.Cu") (property "Reference" "U1")
          (pad "1" smd rect (at 0 0 45) (size 1 0.15) (layers "F.Cu"))
          (pad "2" smd oval (at 3 0) (size 0.2 1) (layers "F.Cu"))
          (pad "3" smd rect (at 6 0) (size 0.12 1) (layers "B.Cu")))))");
    const auto native = kr::audit_board_fab_profile(board, p);
    REQUIRE(native.hard_limit_findings.size() == 2);
    for (const auto& f : native.hard_limit_findings) {
        CHECK(f.code == "below_min_surface_pad_width");
        CHECK(f.measured_um == Approx(f.layer == "F.Cu" ? 150 : 120));
    }
    auto gerber = read_single_layer_gerber(
        "%TA.AperFunction,SMDPad,CuDef*%\n%ADD10R,0.150X1.000*%\n%ADD11O,0.200X1.000*%\n"
        "%TD*%\n%ADD12C,0.100*%\nD10*\nX1000000Y1000000D03*\n%LR45*%\nX3000000Y1000000D03*\n"
        "D11*\nX5000000Y1000000D03*\nD12*\nX7000000Y1000000D03*\n");
    const auto report = kr::audit_gerber_fab_profile(gerber, p);
    REQUIRE(report.hard_limit_findings.size() == 2);
    for (const auto& f : report.hard_limit_findings) {
        CHECK(f.measured_um == Approx(150).margin(0.002));
        CHECK(f.limit_um == 200);
    }
    CHECK_THAT(kr::format_fab_profile_audit_json(report), ContainsSubstring("\"min_surface_pad_width\":200"));
    auto other = p;
    other.effective_date.clear();
    const auto undated = kr::audit_gerber_fab_profile(gerber, other);
    CHECK(undated.hard_limit_findings.empty());
    const auto unchecked = [](const auto& audit) {
        const auto names = audit.unchecked_limit_names();
        return std::find(names.begin(), names.end(), "min_surface_pad_width") != names.end();
    };
    CHECK(unchecked(undated));
    CHECK(unchecked(kr::audit_gerber_fab_profile(kr::GerberReadResult{}, p)));
    other.min_surface_pad_width_um.reset();
    other.sources.clear();
    const auto absent = kr::audit_gerber_fab_profile(gerber, other);
    CHECK_FALSE(unchecked(absent));
    CHECK(kr::format_fab_profile_audit_json(absent).find("surface_pad_width") == std::string::npos);
    gerber.layers.front().ops.front().shape.holes.push_back(kr::Shape::circle({1000, 1000}, 25));
    CHECK(unchecked(kr::audit_gerber_fab_profile(gerber, p)));
}

TEST_CASE("531 Gerber indexed hole audit retains every exhaustive pair and its order", "[fab_profile_audit]") {
    kr::GerberReadResult panel;
    panel.job.copper_layer_count = 2;
    panel.job.copper_layer_names = {"F.Cu", "B.Cu"};
    kr::FabCapabilityProfile profile;
    profile.via_to_via_um = 120;
    for (int i = 0; i < 1024; ++i) {
        kr::GerberHole h;
        const int id = (i * 509) % 1024;
        const int pair = id / 2;
        h.start_um = {1000.0 * pair + 300 * (id % 2), 0};
        h.end_um = h.start_um;
        h.diameter_um = 200;
        h.plating = kr::GerberDrillPlating::Plated;
        h.span_from = 0;
        h.span_to = 1;
        panel.holes.push_back(h);
    }
    std::vector<double> expected;
    for (std::size_t i = 0; i < panel.holes.size(); ++i)
        for (auto j = i + 1; j < panel.holes.size(); ++j) {
            const auto& a = panel.holes[i];
            const auto& b = panel.holes[j];
            if (kr::dist_shape_shape(a.shape(), b.shape()) < profile.via_to_via_um)
                expected.push_back((a.start_um.x + b.start_um.x) / 2);
        }
    std::sort(expected.begin(), expected.end());
    const auto report = kr::audit_gerber_fab_profile(panel, profile);
    REQUIRE(report.hard_limit_findings.size() == expected.size());
    REQUIRE(expected.size() == 512);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& f = report.hard_limit_findings[i];
        CHECK(f.code == "via_to_via");
        CHECK(f.x_um == expected[i]);
        CHECK(f.measured_um == Approx(100));
    }
    CHECK(kr::format_fab_profile_audit_json(report) ==
          kr::format_fab_profile_audit_json(kr::audit_gerber_fab_profile(panel, profile)));
}

TEST_CASE("531 Plated drills and slots touch only the walls of nearby plane cutouts", "[fab_profile_audit]") {
    kr::GerberReadResult panel;
    auto& plane = panel.islands.emplace_back();
    plane.id = 0;
    plane.layer_index = 0;
    plane.layer_name = "F.Cu";
    plane.outer_um = {{0, 0}, {6000, 0}, {6000, 3000}, {0, 3000}};
    plane.bbox_um = {0, 0, 6000, 3000};
    // More than one index leaf. The short edges also exercise the fine Y strips.
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 6; ++col) {
            auto& ring = plane.holes_um.emplace_back();
            for (int i = 0; i < 160; ++i) {
                const double angle = -2 * std::numbers::pi * i / 160;
                ring.push_back({500 + col * 1000 + 300 * std::cos(angle),
                                500 + row * 1000 + 300 * std::sin(angle)});
            }
        }
    }
    const auto drill = [&](double x, double end_x) {
        auto& h = panel.holes.emplace_back();
        h.start_um = {x, 1500};
        h.end_um = {end_x, 1500};
        h.is_slot = x != end_x;
        h.diameter_um = 100;
        h.plating = kr::GerberDrillPlating::Plated;
        h.span_from = h.span_to = 0;
    };
    drill(3500, 3500);  // Inside an opening
    drill(3751, 3751);  // Wall contact
    drill(3500, 3700);  // Slot inside the opening
    drill(3500, 4000);  // End in copper
    drill(3500, 4500);  // Both ends in openings, copper between
    drill(6000, 6000);  // Outer edge
    const auto eroded = kr::evaluate_gerber_eroded_connectivity(panel, 90);
    REQUIRE(eroded.eroded_groups.size() == 1);
    CHECK(eroded.eroded_groups.front().hole_indices == std::vector<int>{1, 3, 4, 5});
    const auto profile = kr::standard_multilayer_fab_profile_2026();
    const auto expected = kr::format_fab_profile_audit_json(kr::audit_gerber_fab_profile(panel, profile));
    CHECK_THAT(kr::gerber_inspect_json(panel, profile), ContainsSubstring("\"fab_profile_audit\":" + expected));
}
