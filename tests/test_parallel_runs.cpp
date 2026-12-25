// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/parallel_runs.hpp"
#include "kr/routing_plan.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using Catch::Approx;
using namespace kr;

namespace {

struct PcbFixtureBuilder {
    int num_layers = 4;
    bool include_stackup = true;
    double diel_top_mm = 0.2;
    double diel_mid_mm = 0.8;
    double diel_bot_mm = 0.2;
    double er = 4.5;
    double cu_outer_mm = 0.035;
    double cu_inner_mm = 0.0175;
    std::vector<std::string> nets{"GND"};
    std::vector<std::string> items;

    int ensure_net(const std::string& name) {
        for (std::size_t i = 0; i < nets.size(); ++i) {
            if (nets[i] == name) return static_cast<int>(i + 1);
        }
        nets.push_back(name);
        return static_cast<int>(nets.size());
    }

    void add_seg(double x1, double y1, double x2, double y2, double w_mm,
                 const std::string& layer, const std::string& net) {
        const int id = ensure_net(net);
        std::ostringstream o;
        o << "  (segment (start " << x1 << " " << y1 << ") (end " << x2 << " " << y2
          << ") (width " << w_mm << ") (layer \"" << layer << "\") (net " << id << "))\n";
        items.push_back(o.str());
    }

    void add_arc(double x1, double y1, double xm, double ym, double x2, double y2, double w_mm,
                 const std::string& layer, const std::string& net) {
        const int id = ensure_net(net);
        std::ostringstream o;
        o << "  (arc (start " << x1 << " " << y1 << ") (mid " << xm << " " << ym
          << ") (end " << x2 << " " << y2 << ") (width " << w_mm << ") (layer \"" << layer
          << "\") (net " << id << "))\n";
        items.push_back(o.str());
    }

    void add_rect_zone(const std::string& layer, const std::string& net,
                       double x0, double y0, double x1, double y1) {
        const int id = ensure_net(net);
        std::ostringstream o;
        o << "  (zone (net " << id << ") (net_name \"" << net << "\") (layer \"" << layer << "\")\n"
          << "    (polygon (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0
          << ") (xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n"
          << "    (filled_polygon (layer \"" << layer << "\") (pts (xy " << x0 << " " << y0
          << ") (xy " << x1 << " " << y0 << ") (xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << "))))\n";
        items.push_back(o.str());
    }

    std::string build() const {
        std::ostringstream o;
        o << "(kicad_pcb (version 20240108) (generator \"test\")\n";
        o << "  (layers\n";
        o << "    (0 \"F.Cu\" signal)\n";
        if (num_layers == 4) {
            o << "    (1 \"In1.Cu\" signal)\n";
            o << "    (2 \"In2.Cu\" signal)\n";
            o << "    (31 \"B.Cu\" signal)\n";
        } else if (num_layers == 6) {
            o << "    (1 \"In1.Cu\" signal)\n";
            o << "    (2 \"In2.Cu\" signal)\n";
            o << "    (3 \"In3.Cu\" signal)\n";
            o << "    (4 \"In4.Cu\" signal)\n";
            o << "    (31 \"B.Cu\" signal)\n";
        } else {
            o << "    (31 \"B.Cu\" signal)\n";
        }
        o << "    (44 \"Edge.Cuts\" user)\n";
        o << "  )\n";
        if (include_stackup) {
            o << "  (setup (stackup\n";
            o << "    (layer \"F.Cu\" (type \"copper\") (thickness " << cu_outer_mm << "))\n";
            if (num_layers == 2) {
                o << "    (layer \"dielectric 1\" (type \"core\") (thickness " << diel_mid_mm
                  << ") (epsilon_r " << er << "))\n";
            } else if (num_layers == 4) {
                o << "    (layer \"dielectric 1\" (type \"prepreg\") (thickness " << diel_top_mm
                  << ") (epsilon_r " << er << "))\n";
                o << "    (layer \"In1.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                o << "    (layer \"dielectric 2\" (type \"core\") (thickness " << diel_mid_mm
                  << ") (epsilon_r " << er << "))\n";
                o << "    (layer \"In2.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                o << "    (layer \"dielectric 3\" (type \"prepreg\") (thickness " << diel_bot_mm
                  << ") (epsilon_r " << er << "))\n";
            } else if (num_layers == 6) {
                o << "    (layer \"dielectric 1\" (type \"prepreg\") (thickness " << diel_top_mm
                  << ") (epsilon_r " << er << "))\n";
                o << "    (layer \"In1.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                o << "    (layer \"dielectric 2\" (type \"core\") (thickness " << diel_top_mm
                  << ") (epsilon_r " << er << "))\n";
                o << "    (layer \"In2.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                o << "    (layer \"dielectric 3\" (type \"prepreg\") (thickness " << diel_top_mm
                  << ") (epsilon_r " << er << "))\n";
                o << "    (layer \"In3.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                o << "    (layer \"dielectric 4\" (type \"core\") (thickness " << diel_top_mm
                  << ") (epsilon_r " << er << "))\n";
                o << "    (layer \"In4.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                o << "    (layer \"dielectric 5\" (type \"prepreg\") (thickness " << diel_bot_mm
                  << ") (epsilon_r " << er << "))\n";
            }
            o << "    (layer \"B.Cu\" (type \"copper\") (thickness " << cu_outer_mm << "))\n";
            o << "  ))\n";
        }
        o << "  (net 0 \"\")\n";
        for (std::size_t i = 0; i < nets.size(); ++i) {
            o << "  (net " << (i + 1) << " \"" << nets[i] << "\")\n";
        }
        o << "  (gr_rect (start 0 0) (end 60 40) (layer \"Edge.Cuts\"))\n";
        for (const auto& s : items) o << s;
        o << ")\n";
        return o.str();
    }
};

}  // namespace

TEST_CASE("parallel_runs: item 142 fixture distinguishes 20 mm from 2 mm and lists without verdict by default",
          "[parallel_runs][item338][item142]") {
    auto build_fixture = [](double gap_mm, double overlap_mm) {
        PcbFixtureBuilder bb;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
        bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "CLK");
        bb.add_seg(25 - overlap_mm, 10.2 + gap_mm, 45 - overlap_mm, 10.2 + gap_mm, 0.2, "F.Cu", "HV");
        return read_kicad_pcb(bb.build());
    };

    const KiCadPcb pcb_long = build_fixture(0.3, 20.0);
    const KiCadPcb pcb_short = build_fixture(0.3, 2.0);

    // Without limits: list_only and no findings.
    const ParallelRunReport rep_long = audit_parallel_runs(pcb_long);
    CHECK(rep_long.status == "list_only");
    CHECK_FALSE(rep_long.has_limits);
    CHECK(rep_long.findings.empty());
    REQUIRE(rep_long.pairs.size() == 1);
    CHECK(rep_long.pairs[0].net_a == "CLK");
    CHECK(rep_long.pairs[0].net_b == "HV");
    CHECK(rep_long.pairs[0].total_same_layer_length_um == Approx(20000.0).margin(1.0));
    CHECK(rep_long.pairs[0].min_gap_um == Approx(300.0).margin(0.5));
    REQUIRE(rep_long.pairs[0].height_above_ref_um.has_value());
    CHECK(*rep_long.pairs[0].height_above_ref_um == Approx(200.0).margin(0.5));
    REQUIRE(rep_long.pairs[0].max_backward_coupling_kb.has_value());
    CHECK(*rep_long.pairs[0].max_backward_coupling_kb > 0.03);
    CHECK(*rep_long.pairs[0].max_backward_coupling_kb < 0.08);

    const ParallelRunReport rep_short = audit_parallel_runs(pcb_short);
    REQUIRE(rep_short.pairs.size() == 1);
    CHECK(rep_short.pairs[0].total_same_layer_length_um == Approx(2000.0).margin(1.0));

    // With a 10 mm limit: 20 mm fails and 2 mm passes.
    ParallelRunAuditOptions opt;
    opt.spec.max_length_mm = 10.0;
    opt.spec.max_gap_mm = 0.5;
    const ParallelRunReport fail_rep = audit_parallel_runs(pcb_long, nullptr, opt);
    CHECK(fail_rep.status == "fail");
    REQUIRE(fail_rep.findings.size() == 1);
    CHECK(fail_rep.findings[0].kind == ParallelRunFindingKind::LengthExceeded);
    CHECK(fail_rep.findings[0].measured_value == Approx(20.0).margin(0.01));
    CHECK(fail_rep.findings[0].limit_value == Approx(10.0).margin(0.01));

    const ParallelRunReport pass_rep = audit_parallel_runs(pcb_short, nullptr, opt);
    CHECK(pass_rep.status == "pass");
    CHECK(pass_rep.findings.empty());
}

TEST_CASE("parallel_runs: gap limit boundary and Allegro-style four-tier net-class rules",
          "[parallel_runs][item338]") {
    KiCadDesignRules rules;
    rules.netclass_assignments.push_back({"CLK_MAIN", {"CLK"}});

    ParallelRunAuditOptions opt;
    NetClassParallelRule cr;
    std::string err;
    REQUIRE(parse_max_parallel_spec("CLK:0.2=5,0.4=12,0.8=25,1.2=40", cr, err));
    REQUIRE(cr.limits.size() == 4);
    opt.spec.class_rules.push_back(cr);

    // Reject a fifth (gap, length) pair.
    NetClassParallelRule bad;
    CHECK_FALSE(parse_max_parallel_spec("CLK:0.1=2,0.2=5,0.4=12,0.8=25,1.2=40", bad, err));
    CHECK(err.find("4") != std::string::npos);

    auto run_at_gap = [&](double gap_mm, double len_mm) {
        PcbFixtureBuilder bb;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
        bb.add_seg(5, 10, 5 + len_mm, 10, 0.2, "F.Cu", "CLK_MAIN");
        bb.add_seg(5, 10.2 + gap_mm, 5 + len_mm, 10.2 + gap_mm, 0.2, "F.Cu", "DATA0");
        const auto pcb = read_kicad_pcb(bb.build());
        return audit_parallel_runs(pcb, &rules, opt);
    };

    // Inside tier 1 (gap 0.19 mm <= 0.2 mm, length 8 mm > 5 mm): fails.
    const auto inside = run_at_gap(0.19, 8.0);
    CHECK(inside.status == "fail");
    REQUIRE(inside.findings.size() == 1);
    CHECK(inside.findings[0].kind == ParallelRunFindingKind::LengthExceeded);
    CHECK(inside.findings[0].rule_source == "class:CLK");

    // Just outside tier 1 (gap 0.21 mm > 0.2 mm, inside tier 2 limit 12 mm): passes.
    const auto outside = run_at_gap(0.21, 8.0);
    CHECK(outside.status == "pass");
    CHECK(outside.findings.empty());

    // Inside tier 2 (gap 0.35 mm <= 0.4 mm, length 14 mm > 12 mm): fails.
    const auto tier2_fail = run_at_gap(0.35, 14.0);
    CHECK(tier2_fail.status == "fail");
    REQUIRE(tier2_fail.findings.size() == 1);
}

TEST_CASE("parallel_runs: adjacent-layer overlap with and without a reference plane",
          "[parallel_runs][item338]") {
    ParallelRunAuditOptions opt;
    opt.spec.max_length_mm = 5.0;

    // 1. Without a plane between adjacent signal layers (F.Cu and In1.Cu over In2.Cu GND).
    {
        PcbFixtureBuilder bb;
        bb.num_layers = 4;
        bb.add_rect_zone("In2.Cu", "GND", 0, 0, 50, 30);
        bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "SIG_A");
        bb.add_seg(5, 10, 25, 10, 0.2, "In1.Cu", "SIG_B");
        const auto pcb = read_kicad_pcb(bb.build());
        const auto rep = audit_parallel_runs(pcb, nullptr, opt);
        CHECK(rep.status == "fail");
        REQUIRE(rep.pairs.size() == 1);
        CHECK(rep.pairs[0].total_adjacent_unshielded_length_um == Approx(20000.0).margin(1.0));
        CHECK(rep.pairs[0].total_adjacent_shielded_length_um == Approx(0.0).margin(1.0));
        REQUIRE(rep.pairs[0].by_layer.size() == 1);
        CHECK_FALSE(rep.pairs[0].by_layer[0].same_layer);
        CHECK_FALSE(rep.pairs[0].by_layer[0].reference_plane_between);
        CHECK(rep.pairs[0].by_layer[0].topology == "broadside_microstrip");
        REQUIRE(rep.pairs[0].max_backward_coupling_kb.has_value());
        CHECK(*rep.pairs[0].max_backward_coupling_kb > 0.10);
        REQUIRE(rep.findings.size() == 1);
        CHECK(rep.findings[0].kind == ParallelRunFindingKind::LengthExceeded);
    }

    // 2. With a solid GND reference plane on In1.Cu between F.Cu and In2.Cu: shielded, passes!
    {
        PcbFixtureBuilder bb;
        bb.num_layers = 4;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
        bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "SIG_A");
        bb.add_seg(5, 10, 25, 10, 0.2, "In2.Cu", "SIG_B");
        const auto pcb = read_kicad_pcb(bb.build());
        const auto rep = audit_parallel_runs(pcb, nullptr, opt);
        CHECK(rep.status == "pass");
        CHECK(rep.findings.empty());
        REQUIRE(rep.pairs.size() == 1);
        CHECK(rep.pairs[0].total_adjacent_unshielded_length_um == Approx(0.0).margin(1.0));
        CHECK(rep.pairs[0].total_adjacent_shielded_length_um == Approx(20000.0).margin(1.0));
        REQUIRE(rep.pairs[0].by_layer.size() == 1);
        CHECK(rep.pairs[0].by_layer[0].reference_plane_between);
        CHECK(rep.pairs[0].by_layer[0].intervening_plane_layer == "In1.Cu");
    }

    // 3. Partial plane on In1.Cu covering only x in [0, 15]: 10 mm shielded + 10 mm unshielded!
    {
        PcbFixtureBuilder bb;
        bb.num_layers = 4;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 15, 30);
        bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "SIG_A");
        bb.add_seg(5, 10, 25, 10, 0.2, "In2.Cu", "SIG_B");
        const auto pcb = read_kicad_pcb(bb.build());
        const auto rep = audit_parallel_runs(pcb, nullptr, opt);
        CHECK(rep.status == "fail");
        REQUIRE(rep.pairs.size() == 1);
        CHECK(rep.pairs[0].total_adjacent_shielded_length_um == Approx(10000.0).margin(2.0));
        CHECK(rep.pairs[0].total_adjacent_unshielded_length_um == Approx(10000.0).margin(2.0));
    }
}

TEST_CASE("parallel_runs: diagonal runs, perpendicular crossings, concentric arcs, and subdivision invariance",
          "[parallel_runs][item338]") {
    // 1. 45-degree diagonal parallel tracks vs 90-degree crossing.
    {
        PcbFixtureBuilder bb;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 40);
        const double inv_sqrt2 = 1.0 / std::sqrt(2.0);
        const double offset = 0.5;  // center-to-center 0.5 mm -> edge gap 0.3 mm for 0.2 mm tracks
        bb.add_seg(5, 5, 15, 15, 0.2, "F.Cu", "DIAG_A");
        bb.add_seg(5 + offset * inv_sqrt2, 5 - offset * inv_sqrt2,
                   15 + offset * inv_sqrt2, 15 - offset * inv_sqrt2, 0.2, "F.Cu", "DIAG_B");
        // Perpendicular crossing net (must not be counted as parallel).
        bb.add_seg(5, 15, 15, 5, 0.2, "F.Cu", "CROSS_C");
        const auto pcb = read_kicad_pcb(bb.build());
        const auto rep = audit_parallel_runs(pcb);
        REQUIRE(rep.pairs.size() == 1);
        CHECK(rep.pairs[0].net_a == "DIAG_A");
        CHECK(rep.pairs[0].net_b == "DIAG_B");
        CHECK(rep.pairs[0].total_same_layer_length_um == Approx(10000.0 * std::sqrt(2.0)).margin(2.0));
        CHECK(rep.pairs[0].min_gap_um == Approx(300.0).margin(1.0));
    }

    // 2. Two concentric 90-degree arcs: radius 10.0 mm and 10.5 mm (0.2 mm width, 0.3 mm gap).
    {
        PcbFixtureBuilder bb;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 40);
        const double cx = 10.0, cy = 10.0;
        const double r1 = 10.0, r2 = 10.5;
        const double s45 = std::sqrt(0.5);
        bb.add_arc(cx + r1, cy, cx + r1 * s45, cy + r1 * s45, cx, cy + r1, 0.2, "F.Cu", "ARC_A");
        bb.add_arc(cx + r2, cy, cx + r2 * s45, cy + r2 * s45, cx, cy + r2, 0.2, "F.Cu", "ARC_B");
        const auto pcb = read_kicad_pcb(bb.build());
        const auto rep = audit_parallel_runs(pcb);
        REQUIRE(rep.pairs.size() == 1);
        const double expected_um = 0.5 * (r1 + r2) * (3.14159265358979323846 * 0.5) * 1000.0;
        CHECK(rep.pairs[0].total_same_layer_length_um == Approx(expected_um).margin(150.0));
        CHECK(rep.pairs[0].min_gap_um == Approx(300.0).margin(5.0));
    }

    // 3. Subdivision invariance: splitting both tracks into arbitrary unequal pieces keeps exact sum.
    {
        PcbFixtureBuilder whole_bb;
        whole_bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
        whole_bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "NET_A");
        whole_bb.add_seg(5, 10.5, 25, 10.5, 0.2, "F.Cu", "NET_B");
        const auto whole_rep = audit_parallel_runs(read_kicad_pcb(whole_bb.build()));

        PcbFixtureBuilder split_bb;
        split_bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
        const std::vector<double> xs_a{5.0, 7.3, 12.1, 12.4, 19.8, 25.0};
        const std::vector<double> xs_b{5.0, 6.0, 9.5, 14.2, 16.0, 21.7, 24.9, 25.0};
        for (std::size_t i = 0; i + 1 < xs_a.size(); ++i)
            split_bb.add_seg(xs_a[i], 10, xs_a[i + 1], 10, 0.2, "F.Cu", "NET_A");
        for (std::size_t i = 0; i + 1 < xs_b.size(); ++i)
            split_bb.add_seg(xs_b[i], 10.5, xs_b[i + 1], 10.5, 0.2, "F.Cu", "NET_B");
        const auto split_rep = audit_parallel_runs(read_kicad_pcb(split_bb.build()));

        REQUIRE(whole_rep.pairs.size() == 1);
        REQUIRE(split_rep.pairs.size() == 1);
        CHECK(split_rep.pairs[0].total_same_layer_length_um ==
              Approx(whole_rep.pairs[0].total_same_layer_length_um).margin(1e-3));
        CHECK(split_rep.pairs[0].min_gap_um == Approx(whole_rep.pairs[0].min_gap_um).margin(1e-3));
        CHECK(split_rep.pairs[0].by_layer[0].weighted_avg_gap_um ==
              Approx(whole_rep.pairs[0].by_layer[0].weighted_avg_gap_um).margin(1e-3));
        REQUIRE(whole_rep.pairs[0].max_backward_coupling_kb.has_value());
        REQUIRE(split_rep.pairs[0].max_backward_coupling_kb.has_value());
        CHECK(*split_rep.pairs[0].max_backward_coupling_kb ==
              Approx(*whole_rep.pairs[0].max_backward_coupling_kb).margin(1e-6));
    }
}

TEST_CASE("parallel_runs: differential pairs, length groups, and permitted groups are exempt by default",
          "[parallel_runs][item338]") {
    PcbFixtureBuilder bb;
    bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
    // Differential pair by KiCad naming convention.
    bb.add_seg(5, 5, 35, 5, 0.2, "F.Cu", "USB_D+");
    bb.add_seg(5, 5.35, 35, 5.35, 0.2, "F.Cu", "USB_D-");
    // Length group members.
    bb.add_seg(5, 15, 35, 15, 0.2, "F.Cu", "DQ0");
    bb.add_seg(5, 15.4, 35, 15.4, 0.2, "F.Cu", "DQ1");
    // Permitted bus group members.
    bb.add_seg(5, 25, 35, 25, 0.2, "F.Cu", "SPI_MOSI");
    bb.add_seg(5, 25.4, 35, 25.4, 0.2, "F.Cu", "SPI_MISO");
    const auto pcb = read_kicad_pcb(bb.build());

    ParallelRunAuditOptions opt;
    opt.spec.max_length_mm = 5.0;
    opt.length_groups.push_back({"ddr_byte0", {"DQ*"}});
    opt.spec.permitted_groups.push_back({"spi_bus", {"SPI_*"}});

    const auto rep = audit_parallel_runs(pcb, nullptr, opt);
    CHECK(rep.status == "pass");
    CHECK(rep.findings.empty());
    CHECK(rep.pairs_exempt == 3);

    // Turning off diff-pair exemption flags USB_D+/USB_D-.
    opt.spec.exempt_diff_pairs = false;
    const auto strict_rep = audit_parallel_runs(pcb, nullptr, opt);
    CHECK(strict_rep.status == "fail");
    REQUIRE(strict_rep.findings.size() == 1);
    CHECK(strict_rep.findings[0].net_a == "USB_D+");
    CHECK(strict_rep.findings[0].net_b == "USB_D-");
}

TEST_CASE("parallel_runs: backward coupling agrees with 2D field solver and refuses pass without stackup",
          "[parallel_runs][item338]") {
    // 3 canonical cross sections cross-checked against 2D Finite-Volume Laplace field solver:
    // 1. Microstrip (w=200um, s=200um, t=35um, h=200um, er=4.5): FVM reference Kb = 0.0874.
    const auto ms = estimate_backward_coupling("microstrip", 200.0, 200.0, 200.0, 35.0, 200.0, 4.5);
    REQUIRE(ms.available);
    CHECK(ms.kb == Approx(0.0874).epsilon(0.05));

    // 2. Symmetric stripline (w=150um, s=150um, t=17.5um, h1=h2=200um, er=4.5): FVM reference Kb = 0.0743.
    const auto sl = estimate_backward_coupling("stripline", 150.0, 150.0, 150.0, 17.5, 200.0, 4.5, 200.0, 4.5);
    REQUIRE(sl.available);
    CHECK(sl.kb == Approx(0.0743).epsilon(0.06));

    // 3. Broadside dual-stripline (w=150um, h_sep=200um, t=17.5um, h1=h2=200um, er=4.5): FVM reference Kb = 0.1487.
    const auto bs = estimate_backward_coupling(
        "broadside_stripline", 150.0, 150.0, 0.0, 17.5, 200.0, 4.5, 200.0, 4.5, 200.0, 4.5);
    REQUIRE(bs.available);
    CHECK(bs.kb == Approx(0.1487).epsilon(0.05));

    // 4. Coupling limit with stackup: close pair fails, wide pair passes.
    ParallelRunAuditOptions opt;
    opt.spec.aggressors = {"CLK"};
    opt.spec.victims = {"SENS"};
    opt.spec.max_backward_coupling = 0.05;

    {
        PcbFixtureBuilder bb;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
        bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "CLK");
        bb.add_seg(5, 10.4, 25, 10.4, 0.2, "F.Cu", "SENS");  // gap = 0.2 mm -> Kb ~ 0.084 > 0.05
        const auto fail_rep = audit_parallel_runs(read_kicad_pcb(bb.build()), nullptr, opt);
        CHECK(fail_rep.status == "fail");
        REQUIRE(fail_rep.findings.size() == 1);
        CHECK(fail_rep.findings[0].kind == ParallelRunFindingKind::CouplingExceeded);
    }
    {
        PcbFixtureBuilder bb;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
        bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "CLK");
        bb.add_seg(5, 10.8, 25, 10.8, 0.2, "F.Cu", "SENS");  // gap = 0.6 mm -> Kb ~ 0.022 < 0.05
        const auto pass_rep = audit_parallel_runs(read_kicad_pcb(bb.build()), nullptr, opt);
        CHECK(pass_rep.status == "pass");
        CHECK(pass_rep.findings.empty());
    }

    // 5. Coupling limit WITHOUT stackup: must emit parallel-run.unassessed and NEVER pass!
    {
        PcbFixtureBuilder bb;
        bb.include_stackup = false;
        bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
        bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "CLK");
        bb.add_seg(5, 10.8, 25, 10.8, 0.2, "F.Cu", "SENS");
        const auto unassessed_rep = audit_parallel_runs(read_kicad_pcb(bb.build()), nullptr, opt);
        CHECK(unassessed_rep.status == "unassessed");
        REQUIRE(unassessed_rep.findings.size() == 1);
        CHECK(unassessed_rep.findings[0].kind == ParallelRunFindingKind::Unassessed);
        CHECK_FALSE(unassessed_rep.pairs[0].max_backward_coupling_kb.has_value());
    }
    // Even with zero tracks, a coupling limit without a stackup must never return "pass".
    {
        PcbFixtureBuilder bb;
        bb.include_stackup = false;
        const auto empty_unassessed = audit_parallel_runs(read_kicad_pcb(bb.build()), nullptr, opt);
        CHECK(empty_unassessed.status == "unassessed");
    }
}

TEST_CASE("parallel_runs: routing plan JSON round-trip, unified JSON/HTML reports, and CLI --max-parallel",
          "[parallel_runs][item338]") {
    const std::string plan_json = R"({
      "schema_version": 1,
      "name": "crosstalk-plan",
      "parallel_runs": {
        "aggressors": ["CLK*"],
        "victims": ["ADC_*"],
        "permitted_groups": [{"name": "bus_a", "net_patterns": ["D0", "D1"]}],
        "class_rules": [
          {
            "net_class": "CLK",
            "limits": [
              {"max_gap_mm": 0.2, "max_length_mm": 5.0},
              {"max_gap_mm": 0.5, "max_length_mm": 15.0}
            ]
          }
        ],
        "max_length_mm": 10.0,
        "max_gap_mm": 0.6,
        "max_backward_coupling": 0.05,
        "exempt_diff_pairs": true,
        "exempt_length_groups": true
      },
      "stages": [{"id": "check", "stage": "verify"}]
    })";

    const auto parsed = parse_routing_plan_json(plan_json);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan.parallel_runs.aggressors == std::vector<std::string>{"CLK*"});
    CHECK(parsed.plan.parallel_runs.victims == std::vector<std::string>{"ADC_*"});
    REQUIRE(parsed.plan.parallel_runs.class_rules.size() == 1);
    REQUIRE(parsed.plan.parallel_runs.class_rules[0].limits.size() == 2);

    const std::string ser = serialize_routing_plan_json(parsed.plan);
    const auto reparsed = parse_routing_plan_json(ser);
    REQUIRE(reparsed.ok);
    CHECK(reparsed.plan == parsed.plan);
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(parsed.plan), std::invalid_argument);

    // Non-default exemption toggles alone must still serialize and round-trip cleanly.
    const std::string toggles_only_json = R"({
      "schema_version": 1,
      "parallel_runs": {
        "exempt_diff_pairs": false
      },
      "stages": [{"id": "check", "stage": "verify"}]
    })";
    const auto parsed_toggles = parse_routing_plan_json(toggles_only_json);
    REQUIRE(parsed_toggles.ok);
    CHECK_FALSE(parsed_toggles.plan.parallel_runs.empty());
    const auto reparsed_toggles = parse_routing_plan_json(serialize_routing_plan_json(parsed_toggles.plan));
    REQUIRE(reparsed_toggles.ok);
    CHECK(reparsed_toggles.plan == parsed_toggles.plan);

    // Reject more than 4 (gap, length) pairs in a class rule.
    const std::string too_many_json = R"({
      "schema_version": 1,
      "parallel_runs": {
        "class_rules": [{
          "net_class": "CLK",
          "limits": [
            {"max_gap_mm": 0.1, "max_length_mm": 2},
            {"max_gap_mm": 0.2, "max_length_mm": 4},
            {"max_gap_mm": 0.3, "max_length_mm": 6},
            {"max_gap_mm": 0.4, "max_length_mm": 8},
            {"max_gap_mm": 0.5, "max_length_mm": 10}
          ]
        }]
      },
      "stages": [{"id": "check", "stage": "verify"}]
    })";
    const auto bad_parsed = parse_routing_plan_json(too_many_json);
    CHECK_FALSE(bad_parsed.ok);

    // Unified JSON + HTML + FindingOrder include parallel-run findings.
    PcbFixtureBuilder bb;
    bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
    bb.add_seg(5, 10, 25, 10, 0.2, "F.Cu", "CLK_0");
    bb.add_seg(5, 10.4, 25, 10.4, 0.2, "F.Cu", "ADC_0");
    const std::string pcb_text = bb.build();
    const auto pcb = read_kicad_pcb(pcb_text);

    UnifiedAuditOptions uopt;
    uopt.board_name = "parallel_demo";
    uopt.board_audit.parallel_runs.spec = parsed.plan.parallel_runs;
    const auto ures = run_unified_board_audit(pcb, nullptr, uopt);
    CHECK(ures.board_audit.parallel_runs.status == "fail");
    CHECK(ures.board_audit.parallel_runs.findings.size() == 2);

    const std::string json_out = format_unified_audit_json(ures);
    CHECK(json_out.find("\"parallel_runs\":") != std::string::npos);
    CHECK(json_out.find("parallel-run.length-exceeded") != std::string::npos);
    CHECK(json_out.find("parallel-run.coupling-exceeded") != std::string::npos);

    const std::string html_out = render_unified_audit_html(ures);
    CHECK(html_out.find("Parallel Runs and Backward Coupling") != std::string::npos);
    CHECK(html_out.find("parallel-run.length-exceeded") != std::string::npos);
    CHECK(html_out.find("parallel-run.coupling-exceeded") != std::string::npos);

    // Also verify unassessed code appears in unified JSON/HTML when stackup is missing.
    PcbFixtureBuilder no_stack = bb;
    no_stack.include_stackup = false;
    UnifiedAuditOptions uopt_un;
    uopt_un.board_audit.parallel_runs.spec.max_backward_coupling = 0.05;
    const auto ures_un = run_unified_board_audit(read_kicad_pcb(no_stack.build()), nullptr, uopt_un);
    CHECK(format_unified_audit_json(ures_un).find("parallel-run.unassessed") != std::string::npos);
    CHECK(render_unified_audit_html(ures_un).find("parallel-run.unassessed") != std::string::npos);

    // End-to-end CLI test with --max-parallel and --audit-json / --report-html.
    const auto tmp_dir = std::filesystem::temp_directory_path() / "hr_test_parallel_runs_338";
    std::filesystem::create_directories(tmp_dir);
    const auto pcb_path = tmp_dir / "board.kicad_pcb";
    const auto json_path = tmp_dir / "audit.json";
    const auto html_path = tmp_dir / "audit.html";
    {
        std::ofstream f(pcb_path);
        f << pcb_text;
    }
    std::ostringstream cli_out, cli_err;
    const int rc = run_cli(
        {"--pcb-in", pcb_path.string(), "--audit-board",
         "--max-parallel", "*:0.3=5", "--audit-json", json_path.string(),
         "--report-html", html_path.string()},
        cli_out, cli_err);
    CHECK(rc == 0);
    std::ifstream jf(json_path);
    const std::string cli_json((std::istreambuf_iterator<char>(jf)), {});
    jf.close();
    CHECK(cli_json.find("parallel-run.length-exceeded") != std::string::npos);

    // Invalid --max-parallel rejected with usage error.
    std::ostringstream bad_out, bad_err;
    const int bad_rc = run_cli(
        {"--pcb-in", pcb_path.string(), "--max-parallel", "CLK:0.1=1,0.2=2,0.3=3,0.4=4,0.5=5"},
        bad_out, bad_err);
    CHECK(bad_rc != 0);
    CHECK(bad_err.str().find("invalid --max-parallel") != std::string::npos);
    std::filesystem::remove_all(tmp_dir);
}
