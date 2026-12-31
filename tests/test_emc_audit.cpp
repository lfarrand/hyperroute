// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/emc_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

using namespace kr;

struct TestPcbBuilder {
    int num_layers = 4;
    double width_mm = 60.0;
    double height_mm = 40.0;
    bool include_stackup = true;
    std::vector<std::string> nets{"GND", "VCC"};
    std::vector<std::string> footprints;
    std::vector<std::string> segments;
    std::vector<std::string> vias;
    std::vector<std::string> zones;

    int net_id(const std::string& name) {
        if (name.empty()) return 0;
        for (std::size_t i = 0; i < nets.size(); ++i) {
            if (nets[i] == name) return static_cast<int>(i) + 1;
        }
        nets.push_back(name);
        return static_cast<int>(nets.size());
    }

    void add_seg(double x1, double y1, double x2, double y2, double w,
                 const std::string& layer, const std::string& net) {
        const int nid = net_id(net);
        std::ostringstream o;
        o << "  (segment (start " << x1 << " " << y1 << ") (end " << x2 << " " << y2
          << ") (width " << w << ") (layer \"" << layer << "\") (net " << nid << "))";
        segments.push_back(o.str());
    }

    void add_via(double x, double y, double size, double drill, const std::string& net,
                 const std::string& l1 = "F.Cu", const std::string& l2 = "B.Cu") {
        const int nid = net_id(net);
        std::ostringstream o;
        o << "  (via (at " << x << " " << y << ") (size " << size << ") (drill " << drill
          << ") (layers \"" << l1 << "\" \"" << l2 << "\") (net " << nid << "))";
        vias.push_back(o.str());
    }

    void add_rect_zone(const std::string& net, const std::string& layer,
                       double x0, double y0, double x1, double y1) {
        const int nid = net_id(net);
        std::ostringstream o;
        o << "  (zone (net " << nid << ") (net_name \"" << net << "\") (layer \"" << layer << "\")\n"
          << "    (connect_pads (clearance 0.2))\n"
          << "    (min_thickness 0.2)\n"
          << "    (fill yes)\n"
          << "    (polygon (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0
          << ") (xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n"
          << "    (filled_polygon (layer \"" << layer << "\") (pts (xy " << x0 << " " << y0
          << ") (xy " << x1 << " " << y0 << ") (xy " << x1 << " " << y1
          << ") (xy " << x0 << " " << y1 << "))))";
        zones.push_back(o.str());
    }

    void add_part(const std::string& lib, const std::string& ref, const std::string& val,
                  double x, double y, const std::string& pads_sexpr) {
        std::ostringstream o;
        o << "  (footprint \"" << lib << "\" (layer \"F.Cu\") (at " << x << " " << y << ")\n"
          << "    (property \"Reference\" \"" << ref << "\" (at 0 -2 0) (layer \"F.SilkS\"))\n"
          << "    (property \"Value\" \"" << val << "\" (at 0 2 0) (layer \"F.Fab\"))\n"
          << pads_sexpr << "\n  )";
        footprints.push_back(o.str());
    }

    std::string smd_pad(const std::string& num, double dx, double dy,
                        double sx, double sy, const std::string& net,
                        const std::string& layer = "F.Cu") {
        const int nid = net_id(net);
        std::ostringstream o;
        o << "    (pad \"" << num << "\" smd rect (at " << dx << " " << dy << ") (size "
          << sx << " " << sy << ") (layers \"" << layer << "\") (net " << nid << " \"" << net << "\"))";
        return o.str();
    }

    std::string th_pad(const std::string& num, double dx, double dy,
                       double sx, double drill, const std::string& net) {
        const int nid = net_id(net);
        std::ostringstream o;
        o << "    (pad \"" << num << "\" thru_hole circle (at " << dx << " " << dy << ") (size "
          << sx << " " << sx << ") (drill " << drill << ") (layers \"*.Cu\" \"*.Mask\") (net "
          << nid << " \"" << net << "\"))";
        return o.str();
    }

    std::string build() const {
        std::ostringstream o;
        o << "(kicad_pcb (version 20240108) (generator \"test_emc_audit\")\n"
          << "  (general (thickness 1.6))\n"
          << "  (layers\n"
          << "    (0 \"F.Cu\" signal)\n";
        if (num_layers >= 4) {
            o << "    (1 \"In1.Cu\" power)\n"
              << "    (2 \"In2.Cu\" power)\n";
        }
        o << "    (31 \"B.Cu\" signal)\n"
          << "    (44 \"Edge.Cuts\" user)\n"
          << "  )\n"
          << "  (setup\n";
        if (include_stackup) {
            o << "    (stackup\n"
              << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n";
            if (num_layers >= 4) {
                o << "      (layer \"dielectric 1\" (type \"prepreg\") (thickness 0.2) (epsilon_r 4.4))\n"
                  << "      (layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
                  << "      (layer \"dielectric 2\" (type \"core\") (thickness 1.06) (epsilon_r 4.4))\n"
                  << "      (layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
                  << "      (layer \"dielectric 3\" (type \"prepreg\") (thickness 0.2) (epsilon_r 4.4))\n";
            } else {
                o << "      (layer \"dielectric 1\" (type \"core\") (thickness 1.53) (epsilon_r 4.4))\n";
            }
            o << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
              << "    )\n";
        }
        o << "  )\n"
          << "  (net 0 \"\")\n";
        for (std::size_t i = 0; i < nets.size(); ++i) {
            o << "  (net " << (i + 1) << " \"" << nets[i] << "\")\n";
        }
        o << "  (gr_rect (start 0 0) (end " << width_mm << " " << height_mm
          << ") (stroke (width 0.1) (type default)) (fill none) (layer \"Edge.Cuts\"))\n";
        for (const auto& fp : footprints) o << fp << "\n";
        for (const auto& s : segments) o << s << "\n";
        for (const auto& v : vias) o << v << "\n";
        for (const auto& z : zones) o << z << "\n";
        o << ")\n";
        return o.str();
    }
};

bool has_rule(const EmcAuditReport& r, EmcRuleKind kind, std::string_view net = "") {
    for (const auto& f : r.findings) {
        if (f.kind != kind) continue;
        if (!net.empty() && f.net_name != net) continue;
        return true;
    }
    return false;
}

double net_risk_score(const EmcAuditReport& r, std::string_view net) {
    for (const auto& nr : r.net_risks) {
        if (nr.net_name == net) return nr.max_risk_score;
    }
    return 0.0;
}

}  // namespace

TEST_CASE("EMC regulatory profiles map FCC Part 15, CISPR 32 and CISPR 25 bands", "[emc_audit]") {
    CHECK(parse_emc_profile("fcc_part15_b") == EmcProfile::FccPart15ClassB);
    CHECK(parse_emc_profile("FCC-Part15-A") == EmcProfile::FccPart15ClassA);
    CHECK(parse_emc_profile("cispr32_b") == EmcProfile::Cispr32ClassB);
    CHECK(parse_emc_profile("cispr_32_a") == EmcProfile::Cispr32ClassA);
    CHECK(parse_emc_profile("cispr25") == EmcProfile::Cispr25);
    CHECK_FALSE(parse_emc_profile("unknown_standard").has_value());

    const auto fcc_b = emc_profile_bands(EmcProfile::FccPart15ClassB);
    const auto fcc_a = emc_profile_bands(EmcProfile::FccPart15ClassA);
    const auto c32_b = emc_profile_bands(EmcProfile::Cispr32ClassB);
    const auto c32_a = emc_profile_bands(EmcProfile::Cispr32ClassA);
    const auto c25 = emc_profile_bands(EmcProfile::Cispr25);

    REQUIRE(fcc_b.size() == 7);
    REQUIRE(fcc_a.size() == 6);
    REQUIRE(c32_b.size() == 7);
    REQUIRE(c32_a.size() == 6);
    REQUIRE(c25.size() == 7);

    // Check FCC Part 15 Class B radiated boundary at 88 / 216 / 960 MHz.
    CHECK(fcc_b[3].min_mhz == Catch::Approx(30.0));
    CHECK(fcc_b[3].max_mhz == Catch::Approx(88.0));
    CHECK(fcc_b[4].max_mhz == Catch::Approx(216.0));
    CHECK(fcc_b[5].max_mhz == Catch::Approx(960.0));

    // Check CISPR 32 radiated boundary at 230 / 1000 / 3000 / 6000 MHz.
    CHECK(c32_b[3].max_mhz == Catch::Approx(230.0));
    CHECK(c32_b[4].max_mhz == Catch::Approx(1000.0));
    CHECK(c32_b[6].max_mhz == Catch::Approx(6000.0));

    // Check CISPR 25 automotive bands (LW 0.15-0.3, MW 0.53-1.8, FM 30-108, up to 2500 MHz).
    CHECK(c25[0].min_mhz == Catch::Approx(0.15));
    CHECK(c25[1].min_mhz == Catch::Approx(0.53));
    CHECK(c25[3].max_mhz == Catch::Approx(108.0));
    CHECK(c25[6].max_mhz == Catch::Approx(2500.0));

    // Run harmonic mapping on a simple board across all 5 profiles.
    TestPcbBuilder bb;
    bb.add_rect_zone("GND", "In1.Cu", 1.0, 1.0, 59.0, 39.0);
    bb.add_part("Package_SO:SOIC-8", "U1", "MCU", 20.0, 20.0,
                bb.smd_pad("1", 0, 0, 1.0, 1.0, "CLK25") + "\n" + bb.smd_pad("2", 0, 2, 1.0, 1.0, "SW_BUCK"));
    bb.add_part("Package_SO:SOIC-8", "U2", "LOAD", 40.0, 20.0,
                bb.smd_pad("1", 0, 0, 1.0, 1.0, "CLK25") + "\n" + bb.smd_pad("2", 0, 2, 1.0, 1.0, "SW_BUCK"));
    bb.add_seg(20.0, 20.0, 40.0, 20.0, 0.2, "F.Cu", "CLK25");
    bb.add_seg(20.0, 22.0, 40.0, 22.0, 0.4, "F.Cu", "SW_BUCK");
    const KiCadPcb pcb = read_kicad_pcb(bb.build());

    for (EmcProfile p : {EmcProfile::FccPart15ClassB, EmcProfile::FccPart15ClassA,
                         EmcProfile::Cispr32ClassB, EmcProfile::Cispr32ClassA, EmcProfile::Cispr25}) {
        EmcAuditOptions opt;
        opt.profile = p;
        opt.signals.push_back({"CLK25", "clock", 25.0, 1.0});                // f_knee = 500 MHz
        opt.signals.push_back({"SW_BUCK", "switching_regulator", 0.5, 10.0}); // f_knee = 50 MHz
        const auto rep = audit_emc(pcb, nullptr, opt);
        CHECK(rep.profile == p);
        CHECK_FALSE(rep.chamber_compliance_claim);
        REQUIRE(rep.harmonic_analyses.size() == 2);
        CHECK(rep.harmonic_analyses[0].status == "assessed");
        CHECK(rep.harmonic_analyses[0].knee_frequency_mhz == Catch::Approx(500.0));
        CHECK(rep.harmonic_analyses[0].odd_harmonics_up_to_knee == 10);  // 1,3,5,...,19 * 25 MHz = 475 MHz
        CHECK_FALSE(rep.harmonic_analyses[0].affected_bands.empty());
        CHECK(rep.harmonic_analyses[1].knee_frequency_mhz == Catch::Approx(50.0));
        CHECK(has_rule(rep, EmcRuleKind::HarmonicBandExposure, "CLK25"));
        CHECK_FALSE(has_rule(rep, EmcRuleKind::Unassessed));
    }
}

TEST_CASE("EMC audit detects clock crossing ground plane split and clears when fixed", "[emc_audit]") {
    auto build_board = [](bool bridge_split) {
        TestPcbBuilder bb;
        bb.add_part("Package_SO:SOIC-8", "U1", "MCU", 12.0, 15.0,
                    bb.smd_pad("1", 0, 0, 1.0, 1.0, "CLK_MAIN") + "\n" +
                    bb.smd_pad("2", 0, 10, 1.0, 1.0, "DATA0"));
        bb.add_part("Package_SO:SOIC-8", "U2", "FPGA", 48.0, 15.0,
                    bb.smd_pad("1", 0, 0, 1.0, 1.0, "CLK_MAIN") + "\n" +
                    bb.smd_pad("2", 0, 10, 1.0, 1.0, "DATA0"));
        bb.add_seg(12.0, 15.0, 48.0, 15.0, 0.2, "F.Cu", "CLK_MAIN");
        bb.add_seg(12.0, 25.0, 48.0, 25.0, 0.2, "F.Cu", "DATA0");

        if (!bridge_split) {
            // Split In1.Cu GND with a 6 mm gap from x = 27..33 mm on the upper half (y = 1..20 mm),
            // while keeping solid GND under DATA0 (y = 20..39 mm).
            bb.add_rect_zone("GND", "In1.Cu", 1.0, 1.0, 27.0, 20.0);
            bb.add_rect_zone("GND", "In1.Cu", 33.0, 1.0, 59.0, 20.0);
            bb.add_rect_zone("GND", "In1.Cu", 1.0, 20.0, 59.0, 39.0);
        } else {
            bb.add_rect_zone("GND", "In1.Cu", 1.0, 1.0, 59.0, 39.0);
        }
        return read_kicad_pcb(bb.build());
    };

    EmcAuditOptions opt;
    opt.profile = EmcProfile::FccPart15ClassB;
    opt.signals.push_back({"CLK_MAIN", "clock", 50.0, 1.0});

    const auto faulty = audit_emc(build_board(false), nullptr, opt);
    CHECK(has_rule(faulty, EmcRuleKind::ClockPlaneSplit, "CLK_MAIN"));
    CHECK(has_rule(faulty, EmcRuleKind::SlotAntennaResonance, "CLK_MAIN"));
    CHECK(faulty.aggregated_item_140_count >= 1);
    CHECK(net_risk_score(faulty, "CLK_MAIN") > net_risk_score(faulty, "DATA0"));
    CHECK(faulty.net_risks.front().net_name == "CLK_MAIN");

    const auto fixed = audit_emc(build_board(true), nullptr, opt);
    CHECK_FALSE(has_rule(fixed, EmcRuleKind::ClockPlaneSplit, "CLK_MAIN"));
    CHECK_FALSE(has_rule(fixed, EmcRuleKind::SlotAntennaResonance, "CLK_MAIN"));
}

TEST_CASE("EMC audit detects high-area switching loop and clears when reduced", "[emc_audit]") {
    auto build_board = [](double cap_x) {
        TestPcbBuilder bb;
        bb.num_layers = 2;
        bb.add_part("Capacitor_SMD:C_0805", "C1", "10uF", cap_x, 10.0,
                    bb.smd_pad("1", -1.0, 0.0, 1.0, 1.2, "VIN") + "\n" +
                    bb.smd_pad("2", 1.0, 0.0, 1.0, 1.2, "GND"));
        bb.add_part("Package_TO_SOT_SMD:SOT-23", "Q1", "HS_FET", 12.0, 10.0,
                    bb.smd_pad("1", -1.0, 0.0, 1.0, 1.0, "VIN") + "\n" +
                    bb.smd_pad("2", 1.0, 0.0, 1.0, 1.0, "SW"));
        bb.add_part("Package_TO_SOT_SMD:SOT-23", "Q2", "LS_FET", 12.0, 16.0,
                    bb.smd_pad("1", 1.0, 0.0, 1.0, 1.0, "SW") + "\n" +
                    bb.smd_pad("2", -1.0, 0.0, 1.0, 1.0, "GND"));
        // Clean interior signal net.
        bb.add_part("Resistor_SMD:R_0603", "R9", "10k", 20.0, 30.0,
                    bb.smd_pad("1", 0.0, 0.0, 0.8, 0.8, "SIG0"));
        bb.add_part("Resistor_SMD:R_0603", "R10", "10k", 30.0, 30.0,
                    bb.smd_pad("1", 0.0, 0.0, 0.8, 0.8, "SIG0"));
        bb.add_seg(20.0, 30.0, 30.0, 30.0, 0.2, "F.Cu", "SIG0");

        // Forward VIN path from C1.1 to Q1.1, SW bridge Q1.2 to Q2.1, return GND path Q2.2 to C1.2.
        bb.add_seg(cap_x - 1.0, 10.0, 11.0, 10.0, 0.6, "F.Cu", "VIN");
        bb.add_seg(13.0, 10.0, 13.0, 16.0, 0.6, "F.Cu", "SW");
        bb.add_seg(11.0, 16.0, 11.0, 22.0, 0.6, "F.Cu", "GND");
        bb.add_seg(11.0, 22.0, cap_x + 1.0, 22.0, 0.6, "F.Cu", "GND");
        bb.add_seg(cap_x + 1.0, 22.0, cap_x + 1.0, 10.0, 0.6, "F.Cu", "GND");
        return read_kicad_pcb(bb.build());
    };

    BoardAuditOptions bopt;
    CommutationLoopSpec spec;
    spec.name = "BUCK_MAIN";
    spec.topology = "buck_discrete";
    spec.input_cap_ref = "C1";
    spec.high_switch_ref = "Q1";
    spec.low_switch_ref = "Q2";
    spec.supply_net = "VIN";
    spec.switch_net = "SW";
    spec.return_net = "GND";
    bopt.commutation_loops.declared_loops.push_back(spec);
    bopt.emc.profile = EmcProfile::Cispr32ClassB;
    bopt.emc.max_switching_loop_area_mm2 = 25.0;
    bopt.emc.signals.push_back({"SW", "switching_regulator", 0.5, 10.0});

    // Large loop: cap at x = 35 mm (~23 mm x 12 mm > 200 mm^2).
    const auto faulty_board = audit_board(build_board(35.0), nullptr, bopt);
    CHECK(has_rule(faulty_board.emc, EmcRuleKind::SwitchingLoopArea, "SW"));
    CHECK(faulty_board.emc.aggregated_item_196_count == 1);
    CHECK(net_risk_score(faulty_board.emc, "SW") > net_risk_score(faulty_board.emc, "SIG0"));

    // Tight loop: cap right next to FETs (x = 9 mm, return tight along y = 16 mm -> < 25 mm^2).
    TestPcbBuilder tight;
    tight.num_layers = 4;
    tight.add_rect_zone("GND", "In1.Cu", 1.0, 1.0, 59.0, 39.0);
    tight.add_part("Capacitor_SMD:C_0805", "C1", "10uF", 9.0, 12.0,
                   tight.smd_pad("1", 0.0, -1.0, 1.0, 1.0, "VIN") + "\n" +
                   tight.smd_pad("2", 0.0, 1.0, 1.0, 1.0, "GND"));
    tight.add_part("Package_TO_SOT_SMD:SOT-23", "Q1", "HS_FET", 12.0, 11.0,
                   tight.smd_pad("1", -1.0, 0.0, 1.0, 1.0, "VIN") + "\n" +
                   tight.smd_pad("2", 1.0, 0.0, 1.0, 1.0, "SW"));
    tight.add_part("Package_TO_SOT_SMD:SOT-23", "Q2", "LS_FET", 12.0, 13.0,
                   tight.smd_pad("1", 1.0, 0.0, 1.0, 1.0, "SW") + "\n" +
                   tight.smd_pad("2", -1.0, 0.0, 1.0, 1.0, "GND"));
    tight.add_seg(9.0, 11.0, 11.0, 11.0, 0.6, "F.Cu", "VIN");
    tight.add_seg(13.0, 11.0, 13.0, 13.0, 0.6, "F.Cu", "SW");
    tight.add_seg(11.0, 13.0, 9.0, 13.0, 0.6, "F.Cu", "GND");
    const auto fixed_board = audit_board(read_kicad_pcb(tight.build()), nullptr, bopt);
    CHECK_FALSE(has_rule(fixed_board.emc, EmcRuleKind::SwitchingLoopArea, "SW"));
}

TEST_CASE("EMC audit detects unshielded perimeter clock track and clears with stitching vias", "[emc_audit]") {
    auto build_board = [](bool add_stitching_vias, bool move_inward) {
        TestPcbBuilder bb;
        bb.add_rect_zone("GND", "In1.Cu", 0.5, 0.5, 59.5, 39.5);
        const double clk_y = move_inward ? 12.0 : 1.3;
        bb.add_part("Package_SO:SOIC-8", "U1", "CLKGEN", 10.0, clk_y,
                    bb.smd_pad("1", 0, 0, 0.8, 0.8, "CLK_FAST") + "\n" +
                    bb.smd_pad("2", 0, 15.0, 0.8, 0.8, "CLEAN0"));
        bb.add_part("Package_SO:SOIC-8", "U2", "RECEIVER", 45.0, clk_y,
                    bb.smd_pad("1", 0, 0, 0.8, 0.8, "CLK_FAST") + "\n" +
                    bb.smd_pad("2", 0, 15.0, 0.8, 0.8, "CLEAN0"));
        bb.add_seg(10.0, clk_y, 45.0, clk_y, 0.2, "F.Cu", "CLK_FAST");
        bb.add_seg(10.0, clk_y + 15.0, 45.0, clk_y + 15.0, 0.2, "F.Cu", "CLEAN0");

        if (add_stitching_vias) {
            // f_knee = 1000 MHz -> lambda / 20 ~ 7.9 mm; place stitching vias every 5 mm along y = 0.6 mm.
            for (double x = 10.0; x <= 45.0; x += 5.0) {
                bb.add_via(x, 0.6, 0.6, 0.3, "GND");
            }
        }
        return read_kicad_pcb(bb.build());
    };

    EmcAuditOptions opt;
    opt.profile = EmcProfile::Cispr25;
    opt.signals.push_back({"CLK_FAST", "clock", 100.0, 0.5});  // f_knee = 1000 MHz

    const auto faulty = audit_emc(build_board(false, false), nullptr, opt);
    CHECK(has_rule(faulty, EmcRuleKind::EdgeRadiationPerimeter, "CLK_FAST"));
    CHECK(net_risk_score(faulty, "CLK_FAST") > net_risk_score(faulty, "CLEAN0"));

    // Fix 1: add perimeter ground stitching vias at <= lambda / 20.
    const auto fixed_vias = audit_emc(build_board(true, false), nullptr, opt);
    CHECK_FALSE(has_rule(fixed_vias, EmcRuleKind::EdgeRadiationPerimeter, "CLK_FAST"));

    // Fix 2: move clock track inward away from Edge.Cuts.
    const auto fixed_inward = audit_emc(build_board(false, true), nullptr, opt);
    CHECK_FALSE(has_rule(fixed_inward, EmcRuleKind::EdgeRadiationPerimeter, "CLK_FAST"));
}

TEST_CASE("EMC audit detects distant external I/O ESD TVS at 25 mm and clears when moved near pins", "[emc_audit]") {
    auto build_board = [](double tvs_x, bool add_tvs_gnd_via, bool include_tvs) {
        TestPcbBuilder bb;
        bb.add_rect_zone("GND", "In1.Cu", 1.0, 1.0, 59.0, 39.0);
        bb.add_part("Connector_USB:USB_C_Receptacle", "J1", "USB_C", 5.0, 20.0,
                    bb.smd_pad("1", 0.0, -1.0, 0.8, 0.8, "USB_DP") + "\n" +
                    bb.smd_pad("2", 0.0, 1.0, 0.8, 0.8, "USB_DM") + "\n" +
                    bb.th_pad("S1", 0.0, 4.0, 1.6, 1.0, "GND"));
        if (include_tvs) {
            bb.add_part("Package_TO_SOT_SMD:SOT-23-6", "D1", "USBLC6-2SC6", tvs_x, 20.0,
                        bb.smd_pad("1", 0.0, -1.0, 0.8, 0.8, "USB_DP") + "\n" +
                        bb.smd_pad("2", 0.0, 1.0, 0.8, 0.8, "USB_DM") + "\n" +
                        bb.smd_pad("3", 0.0, 3.0, 0.8, 0.8, "GND"));
            if (add_tvs_gnd_via) {
                bb.add_via(tvs_x, 24.0, 0.6, 0.3, "GND");
            }
        }
        bb.add_part("Package_QFP:LQFP-32", "U1", "USB_PHY", 45.0, 20.0,
                    bb.smd_pad("1", 0.0, -1.0, 0.8, 0.8, "USB_DP") + "\n" +
                    bb.smd_pad("2", 0.0, 1.0, 0.8, 0.8, "USB_DM") + "\n" +
                    bb.smd_pad("3", 0.0, 8.0, 0.8, 0.8, "LED0"));
        bb.add_part("LED_SMD:LED_0603", "D2", "LED", 50.0, 28.0,
                    bb.smd_pad("1", 0.0, 0.0, 0.8, 0.8, "LED0"));
        bb.add_seg(5.0, 19.0, 45.0, 19.0, 0.2, "F.Cu", "USB_DP");
        bb.add_seg(5.0, 21.0, 45.0, 21.0, 0.2, "F.Cu", "USB_DM");
        bb.add_seg(45.0, 28.0, 50.0, 28.0, 0.2, "F.Cu", "LED0");
        return read_kicad_pcb(bb.build());
    };

    EmcAuditOptions opt;
    opt.profile = EmcProfile::FccPart15ClassB;
    opt.io_protection_max_mm = 10.0;
    opt.io_return_max_mm = 5.0;

    // Seeded fault (d): TVS placed 25 mm from connector pins (x = 30 mm vs J1 at x = 5 mm).
    const auto faulty = audit_emc(build_board(30.0, true, true), nullptr, opt);
    CHECK(has_rule(faulty, EmcRuleKind::IoEsdDistance, "USB_DP"));
    CHECK(has_rule(faulty, EmcRuleKind::IoEsdDistance, "USB_DM"));
    CHECK(net_risk_score(faulty, "USB_DP") > net_risk_score(faulty, "LED0"));
    for (const auto& f : faulty.findings) {
        if (f.kind == EmcRuleKind::IoEsdDistance && f.net_name == "USB_DP") {
            REQUIRE(f.measured_value.has_value());
            CHECK(*f.measured_value == Catch::Approx(25.0).margin(0.5));
        }
    }

    // Missing TVS entirely also triggers emc.io-esd-distance.
    const auto unprotected = audit_emc(build_board(30.0, false, false), nullptr, opt);
    CHECK(has_rule(unprotected, EmcRuleKind::IoEsdDistance, "USB_DP"));

    // Near TVS (3 mm from J1) without local ground return via (place J1 shield far away so return > 5 mm).
    {
        TestPcbBuilder no_ret;
        no_ret.add_part("Connector_RJ:RJ45_Amphenol", "J2", "RJ45", 5.0, 20.0,
                        no_ret.smd_pad("1", 0.0, 0.0, 0.8, 0.8, "ETH_TXP"));
        no_ret.add_part("Package_TO_SOT_SMD:SOT-23", "D3", "TVS_ETH", 8.0, 20.0,
                        no_ret.smd_pad("1", 0.0, 0.0, 0.8, 0.8, "ETH_TXP") + "\n" +
                        no_ret.smd_pad("2", 0.0, 2.0, 0.8, 0.8, "GND"));
        no_ret.add_seg(5.0, 20.0, 8.0, 20.0, 0.2, "F.Cu", "ETH_TXP");
        const auto rep = audit_emc(read_kicad_pcb(no_ret.build()), nullptr, opt);
        CHECK(has_rule(rep, EmcRuleKind::IoEsdDistance, "ETH_TXP"));
    }

    // Fixed: TVS placed 3 mm from J1 pins with local ground return via -> finding disappears.
    const auto fixed = audit_emc(build_board(8.0, true, true), nullptr, opt);
    CHECK_FALSE(has_rule(fixed, EmcRuleKind::IoEsdDistance, "USB_DP"));
    CHECK_FALSE(has_rule(fixed, EmcRuleKind::IoEsdDistance, "USB_DM"));

    // Common-mode choke and ferrite bead near external connector also clear the finding.
    {
        TestPcbBuilder filter_bb;
        filter_bb.include_stackup = false;  // Also exercise missing-stackup uncertainty bounds path.
        filter_bb.add_part("Connector_RJ:RJ45_Amphenol", "J3", "ETH_RJ45", 5.0, 20.0,
                           filter_bb.smd_pad("1", 0.0, -1.0, 0.8, 0.8, "ETH_TXP") + "\n" +
                           filter_bb.smd_pad("2", 0.0, 1.0, 0.8, 0.8, "ETH_TXN"));
        filter_bb.add_part("Inductor_SMD:L_CommonMode", "FL1", "DLW21_CMC", 9.0, 19.0,
                           filter_bb.smd_pad("1", 0.0, 0.0, 0.8, 0.8, "ETH_TXP"));
        filter_bb.add_part("Inductor_SMD:L_0603", "FB1", "BLM18_FERRITE", 9.0, 21.0,
                           filter_bb.smd_pad("1", 0.0, 0.0, 0.8, 0.8, "ETH_TXN"));
        const auto rep = audit_emc(read_kicad_pcb(filter_bb.build()), nullptr, opt);
        CHECK_FALSE(has_rule(rep, EmcRuleKind::IoEsdDistance, "ETH_TXP"));
        CHECK_FALSE(has_rule(rep, EmcRuleKind::IoEsdDistance, "ETH_TXN"));
        CHECK(rep.uncertainty_bounds.slot_frequency_uncertainty.find("absent") != std::string::npos);
    }
}

TEST_CASE("EMC kill criterion reports unassessed inputs and never alters BoardVerdict", "[emc_audit]") {
    TestPcbBuilder bb;
    bb.add_rect_zone("GND", "In1.Cu", 1.0, 1.0, 59.0, 39.0);
    bb.add_part("Package_SO:SOIC-8", "U1", "OSC", 15.0, 20.0,
                bb.smd_pad("1", 0, 0, 1.0, 1.0, "MCLK"));
    bb.add_part("Package_SO:SOIC-8", "U2", "MCU", 35.0, 20.0,
                bb.smd_pad("1", 0, 0, 1.0, 1.0, "MCLK"));
    bb.add_seg(15.0, 20.0, 35.0, 20.0, 0.2, "F.Cu", "MCLK");
    const KiCadPcb pcb = read_kicad_pcb(bb.build());

    // No frequency_mhz or rise_time_ns supplied -> must report unassessed, never invent a default pass.
    const auto unassessed = audit_emc(pcb);
    CHECK(has_rule(unassessed, EmcRuleKind::Unassessed, "MCLK"));
    CHECK(unassessed.unassessed_count == 1);
    CHECK(unassessed.screening_status == "unassessed_inputs");
    CHECK_FALSE(unassessed.chamber_compliance_claim);
    REQUIRE(unassessed.harmonic_analyses.size() == 1);
    CHECK(unassessed.harmonic_analyses[0].status == "unassessed");
    CHECK(unassessed.harmonic_analyses[0].missing_inputs ==
          std::vector<std::string>{"frequency_mhz", "rise_time_ns"});

    // Kill criterion: unified audit BoardVerdict and exit code must stay CompleteClean (0) even with EMC findings.
    UnifiedAuditOptions uopt;
    uopt.board_name = "emc_kill_check";
    const auto ures_unassessed = run_unified_board_audit(pcb, nullptr, uopt);
    CHECK(ures_unassessed.verdict.verdict == BoardVerdict::CompleteClean);
    CHECK(ures_unassessed.verdict.exit_code == 0);
    CHECK(has_rule(ures_unassessed.board_audit.emc, EmcRuleKind::Unassessed, "MCLK"));

    uopt.board_audit.emc.signals.push_back({"MCLK", "clock", 24.0, 1.0});
    const auto ures_assessed = run_unified_board_audit(pcb, nullptr, uopt);
    CHECK(ures_assessed.verdict.verdict == BoardVerdict::CompleteClean);
    CHECK(ures_assessed.verdict.exit_code == 0);
    CHECK_FALSE(has_rule(ures_assessed.board_audit.emc, EmcRuleKind::Unassessed, "MCLK"));
}

TEST_CASE("EMC audit aggregates return vias, antipad slots, parallel runs, via stubs and ground joins", "[emc_audit]") {
    TestPcbBuilder bb;
    bb.add_rect_zone("GND", "In1.Cu", 1.0, 1.0, 59.0, 39.0);
    bb.add_via(25.0, 20.0, 0.6, 0.3, "SIG_STUB");
    const KiCadPcb pcb = read_kicad_pcb(bb.build());

    // Clean control with empty pre-computed sub-reports.
    SiAuditReport clean_si;
    clean_si.audited_net_count = 1;
    AntipadSliverAuditReport clean_antipad;
    CommutationLoopAuditReport clean_comm;
    ParallelRunReport clean_parallel;
    ViaStubReport clean_stubs;
    SignalBoundaryAuditReport clean_bounds;
    GroundJoinAuditReport clean_ground;
    EmcAuditInputs clean_in{&clean_si, &clean_antipad, &clean_comm, &clean_parallel,
                            &clean_stubs, &clean_bounds, &clean_ground};
    const auto clean_rep = audit_emc(pcb, nullptr, {}, &clean_in);
    CHECK(clean_rep.findings.empty());
    CHECK(clean_rep.screening_status == "no_geometry_hazards_detected");

    // Seed one fault in every aggregated sub-report (Items 140, 191, 193, 338, 340, 341, 344).
    SiAuditReport si = clean_si;
    ReturnViaFinding rv;
    rv.net_name = "SPI_CLK";
    rv.via_pos_um = {15000.0, 15000.0};
    rv.from_layer = "F.Cu";
    rv.to_layer = "B.Cu";
    rv.nearest_return_via_um = 6500.0;
    rv.max_allowed_um = 2500.0;
    si.return_via_findings.push_back(rv);

    GateLoopHazard gl;
    gl.loop_name = "GATE_HS";
    gl.drive_net = "HG_DRV";
    gl.loop_area_mm2 = 38.0;
    gl.max_allowed_loop_area_mm2 = 15.0;
    gl.pos_um = {18000.0, 12000.0};
    gl.reason = "loop area exceeds 15 mm^2";
    si.gate_loop_hazards.push_back(gl);

    AntipadSliverAuditReport antipad;
    MergedPlaneAntipadSlotFinding slot;
    slot.reference_layer = "In1.Cu";
    slot.reference_net = "GND";
    slot.start_um = {20000.0, 10000.0};
    slot.end_um = {25000.0, 10000.0};
    slot.slot_length_um = 5000.0;
    slot.crossed_nets = {"SPI_CLK"};
    CrossedSignalTrace ct;
    ct.net_name = "SPI_CLK";
    ct.classification = "clock_high_speed";
    slot.crossed_traces.push_back(ct);
    antipad.merged_plane_antipad_slots.push_back(slot);

    ParallelRunReport parallel;
    parallel.has_limits = true;
    ParallelRunFinding pf;
    pf.kind = ParallelRunFindingKind::CouplingExceeded;
    pf.net_a = "SPI_CLK";
    pf.net_b = "ANALOG_IN";
    pf.layer_a = "F.Cu";
    pf.layer_b = "F.Cu";
    pf.measured_value = 0.08;
    pf.limit_value = 0.03;
    pf.units = "ratio";
    pf.pos_um = {22000.0, 18000.0};
    pf.message = "Kb exceeds 0.03";
    parallel.findings.push_back(pf);

    ViaStubReport stubs;
    ViaStub st;
    st.via_index = 0;
    st.net = "SIG_STUB";
    st.contact_layer = "F.Cu";
    st.end_layer = "B.Cu";
    st.length_um = 1400.0;
    st.limit_um = 350.0;
    st.quarter_wave_ghz = 25.0;
    stubs.exceeded.push_back(st);

    SignalBoundaryAuditReport sbounds;
    SignalEdgeFinding sef;
    sef.kind = SignalEdgeKind::PlaneEdge;
    sef.net_name = "SPI_CLK";
    sef.signal_layer = "F.Cu";
    sef.reference_layer = "In1.Cu";
    sef.min_distance_h = 0.8;
    sef.limit_h = 3.0;
    sef.worst_pos_um = {30000.0, 5000.0};
    sef.worst_edge_pos_um = {30000.0, 4800.0};
    sef.reason = "fast track within 3 H of plane edge";
    sbounds.edge_findings.push_back(sef);

    GroundJoinAuditReport gjoins;
    GroundJoinVariantReport gv;
    GroundJoinFinding gj;
    gj.kind = GroundJoinFindingKind::MissingJoin;
    gj.net_a = "AGND";
    gj.net_b = "DGND";
    gj.reason = "expected 1 join, found 0";
    gv.findings.push_back(gj);
    gjoins.variants.push_back(gv);

    EmcAuditInputs dirty_in{&si, &antipad, &clean_comm, &parallel, &stubs, &sbounds, &gjoins};
    EmcAuditOptions opt;
    opt.signals.push_back({"SPI_CLK", "clock", 40.0, 1.0});
    const auto rep = audit_emc(pcb, nullptr, opt, &dirty_in);

    CHECK(rep.aggregated_item_140_count == 1);
    CHECK(rep.aggregated_item_191_count == 1);
    CHECK(rep.aggregated_item_193_count == 1);
    CHECK(rep.aggregated_item_338_count == 1);
    CHECK(rep.aggregated_item_340_count == 1);
    CHECK(rep.aggregated_item_341_count == 1);
    CHECK(rep.aggregated_item_344_count == 1);
    CHECK(has_rule(rep, EmcRuleKind::ReturnPathDiscontinuity, "SPI_CLK"));
    CHECK(has_rule(rep, EmcRuleKind::SwitchingLoopArea, "HG_DRV"));
    CHECK(has_rule(rep, EmcRuleKind::SlotAntennaResonance, "SPI_CLK"));
    CHECK(has_rule(rep, EmcRuleKind::CrosstalkCoupling, "SPI_CLK"));
    CHECK(has_rule(rep, EmcRuleKind::ViaStubResonance, "SIG_STUB"));
    CHECK(has_rule(rep, EmcRuleKind::EdgeRadiationPerimeter, "SPI_CLK"));
    CHECK(has_rule(rep, EmcRuleKind::GroundJoinRisk));
}

TEST_CASE("EMC config parser, JSON and offline HTML reports are deterministic with uncertainty bounds", "[emc_audit]") {
    const std::string cfg_text = R"({
        "schema_version": 1,
        "profile": "cispr32_a",
        "max_switching_loop_area_mm2": 20.0,
        "perimeter_margin_mm": 2.5,
        "io_protection_max_mm": 8.0,
        "io_return_max_mm": 4.0,
        "min_slot_length_mm": 2.0,
        "max_harmonics_per_source": 15,
        "reference_nets": ["GND"],
        "signals": [
            {"net": "CLK_SYS", "source_type": "clock", "frequency_mhz": 50.0, "rise_time_ns": 1.0}
        ],
        "io_connectors": [
            {"ref": "J1", "interface_type": "usb", "signal_nets": ["USB_DP"], "protection_refs": ["D1"], "max_protection_distance_mm": 9.0}
        ]
    })";
    const auto parsed_cfg = parse_emc_config_json(cfg_text);
    CHECK(parsed_cfg.profile == EmcProfile::Cispr32ClassA);
    CHECK(parsed_cfg.max_switching_loop_area_mm2 == Catch::Approx(20.0));
    CHECK(parsed_cfg.signals.size() == 1);
    CHECK(parsed_cfg.io_connectors.size() == 1);

    CHECK_THROWS_AS(parse_emc_config_json("not json"), std::invalid_argument);
    CHECK_THROWS_AS(parse_emc_config_json("[]"), std::invalid_argument);
    CHECK_THROWS_AS(parse_emc_config_json(R"({"unknown_key": 1})"), std::invalid_argument);
    CHECK_THROWS_AS(parse_emc_config_json(R"({"profile": "bad_std"})"), std::invalid_argument);
    CHECK_THROWS_AS(parse_emc_config_json(R"({"schema_version": 2})"), std::invalid_argument);
    CHECK_THROWS_AS(parse_emc_config_json(R"({"max_switching_loop_area_mm2": -5})"), std::invalid_argument);
    CHECK_THROWS_AS(parse_emc_config_json(R"({"signals": [{"net": "A", "source_type": "bad"}]})"), std::invalid_argument);

    TestPcbBuilder bb;
    bb.add_part("Package_SO:SOIC-8", "U1", "MCU", 10.0, 1.0,
                bb.smd_pad("1", 0, 0, 0.8, 0.8, "CLK_SYS"));
    bb.add_part("Package_SO:SOIC-8", "U2", "FPGA", 40.0, 1.0,
                bb.smd_pad("1", 0, 0, 0.8, 0.8, "CLK_SYS"));
    bb.add_seg(10.0, 1.0, 40.0, 1.0, 0.2, "F.Cu", "CLK_SYS");
    bb.add_rect_zone("GND", "In1.Cu", 1.0, 1.0, 22.0, 39.0);
    bb.add_rect_zone("GND", "In1.Cu", 28.0, 1.0, 59.0, 39.0);

    const fs::path tmp_dir = fs::temp_directory_path() / "kr_emc_audit_cli_test";
    fs::create_directories(tmp_dir);
    const fs::path pcb_path = tmp_dir / "board.kicad_pcb";
    const fs::path cfg_path = tmp_dir / "emc_cfg.json";
    const fs::path j1_path = tmp_dir / "emc_out_1.json";
    const fs::path j2_path = tmp_dir / "emc_out_2.json";
    const fs::path h1_path = tmp_dir / "emc_out_1.html";
    const fs::path h2_path = tmp_dir / "emc_out_2.html";
    const fs::path ujson_path = tmp_dir / "unified.json";
    const fs::path uhtml_path = tmp_dir / "unified.html";

    {
        std::ofstream f(pcb_path, std::ios::binary);
        f << bb.build();
    }
    {
        std::ofstream f(cfg_path, std::ios::binary);
        f << cfg_text;
    }

    auto read_all = [](const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    };

    std::ostringstream out1, err1, out2, err2;
    const int rc1 = run_cli({"--pcb-in", pcb_path.string(), "--emc-config", cfg_path.string(),
                             "--emc-profile", "cispr32_b", "--emc-json", j1_path.string(),
                             "--emc-html", h1_path.string(), "--audit-json", ujson_path.string(),
                             "--report-html", uhtml_path.string()},
                            out1, err1);
    INFO(err1.str());
    const int rc2 = run_cli({"--pcb-in", pcb_path.string(), "--emc-config", cfg_path.string(),
                             "--emc-profile", "cispr32_b", "--emc-json", j2_path.string(),
                             "--emc-html", h2_path.string()},
                            out2, err2);
    INFO(err2.str());
    REQUIRE(rc1 == 0);
    REQUIRE(rc2 == 0);

    const std::string j1 = read_all(j1_path);
    const std::string j2 = read_all(j2_path);
    const std::string h1 = read_all(h1_path);
    const std::string h2 = read_all(h2_path);
    const std::string ujson = read_all(ujson_path);
    const std::string uhtml = read_all(uhtml_path);

    // Byte-identical repeated runs.
    CHECK(j1 == j2);
    CHECK(h1 == h2);

    // Strict JSON validity and required fields.
    detail::JsonValue jval;
    std::string jerr;
    REQUIRE(detail::StrictJsonParser(j1).parse(jval, jerr));
    CHECK(j1.find("\"chamber_compliance_claim\": false") != std::string::npos);
    CHECK(j1.find("\"profile\": \"cispr32_b\"") != std::string::npos);
    CHECK(j1.find("\"uncertainty_bounds\"") != std::string::npos);
    CHECK(j1.find("\"lab_test_plan\"") != std::string::npos);
    CHECK(j1.find("\"emc.clock-plane-split\"") != std::string::npos);
    CHECK(j1.find("\"emc.edge-radiation-perimeter\"") != std::string::npos);
    CHECK(ujson.find("\"emc_audit\"") != std::string::npos);

    // Offline HTML checks: zero <script> tags and zero external URLs.
    CHECK(h1.find("<!doctype html>") != std::string::npos);
    CHECK(h1.find("<script") == std::string::npos);
    CHECK(h1.find("http://") == std::string::npos);
    CHECK(h1.find("https://") == std::string::npos);
    CHECK(h1.find("CISPR 32 Class B") != std::string::npos);
    CHECK(h1.find("Ordered Pre-Compliance Lab Test Plan") != std::string::npos);
    CHECK(uhtml.find("EMC Pre-Compliance Screening") != std::string::npos);

    // CLI error handling for invalid profile, missing args, and bad config file.
    std::ostringstream bad_out, bad_err;
    CHECK(run_cli({"--pcb-in", pcb_path.string(), "--emc-profile", "nope"}, bad_out, bad_err) != 0);
    CHECK(run_cli({"--pcb-in", pcb_path.string(), "--emc-profile"}, bad_out, bad_err) != 0);
    CHECK(run_cli({"--pcb-in", pcb_path.string(), "--emc-config"}, bad_out, bad_err) != 0);
    CHECK(run_cli({"--pcb-in", pcb_path.string(), "--emc-json"}, bad_out, bad_err) != 0);
    CHECK(run_cli({"--pcb-in", pcb_path.string(), "--emc-html"}, bad_out, bad_err) != 0);
    CHECK(run_cli({"--pcb-in", pcb_path.string(), "--emc-config", (tmp_dir / "missing.json").string()},
                  bad_out, bad_err) != 0);

    fs::remove_all(tmp_dir);
}

namespace {
EmcAuditOptions shell_options() {
    return parse_emc_config_json(R"({
        "shell_esd": {
            "ground_net":"GND", "layer":"In1.Cu", "cell_mm":1,
            "shell_pads":{"J1":["S"]}, "exit_pads":{"P1":"1"},
            "sensitive_ic_a":{"U1":5}, "capacitor_ratings_v":{"C1":50},
            "tab_nh":0.8, "via_nh":0.2, "stitch_radius_mm":2, "spike_limit_v":20
        }
    })");
}

KiCadPcb shell_board(bool rc, bool same_edge = false, int tabs = 1) {
    TestPcbBuilder b;
    b.width_mm = 31;
    b.height_mm = 21;
    b.add_rect_zone("GND", "In1.Cu", 0, 0, 31, 21);
    std::string pads;
    for (int i = 0; i < tabs; ++i) {
        const double dy = (i - (tabs - 1) * 0.5) * 0.8;
        pads += b.smd_pad("S", 0, dy, 0.4, 0.4, rc ? "SHIELD" : "GND");
        if (!rc) b.add_via(0.95, 10.5 + dy, 0.35, 0.15, "GND");
    }
    b.add_part("Connector", "J1", "USB_C", 0.5, 10.5, pads);
    b.add_via(1, 11, 0.35, 0.15, "VCC");
    b.add_via(10, 11, 0.35, 0.15, "GND");
    if (rc) {
        const auto pair = b.smd_pad("1", 1, 0, 0.4, 0.4, "SHIELD") + b.smd_pad("2", 0, 0, 0.4, 0.4, "GND");
        b.add_part("Device:R", "R1", "1M", 0.5, 9.5, pair);
        b.add_part("Device:C", "C1", "4.7nF", 0.5, 11.5, pair);
    }
    b.add_part("Power", "P1", "Power", same_edge ? 0.5 : 30.5, same_edge ? 5.5 : 10.5,
               b.th_pad("1", 0, 0, 0.6, 0.3, "GND"));
    b.add_part("IC", "U1", "SoC", 15.5, 10.5,
               R"((fp_rect (start -3 -3) (end 3 3) (stroke (width 0.05) (type solid))
                   (fill none) (layer "F.CrtYd")))");
    return read_kicad_pcb(b.build());
}
}  // namespace

TEST_CASE("The EMC audit checks both shell capacitor voltages and requires a rating", "[795][emc_audit]") {
    auto opt = shell_options();
    auto pcb = shell_board(true);
    auto report = audit_emc(pcb, nullptr, opt);
    REQUIRE(report.shells.size() == 1);
    const auto& s = report.shells.front();
    REQUIRE(s.contact_8kv.bond == ShellBond::HybridRC);
    CHECK(s.contact_8kv.bleed_s == Catch::Approx(0.0047));
    CHECK(s.capacitor == "C1");
    std::vector<double> voltages;
    for (const auto& f : report.findings) {
        if (f.kind != EmcRuleKind::ShellCapOvervoltage) continue;
        REQUIRE(f.threshold_value == 50);
        voltages.push_back(f.measured_value.value());
    }
    REQUIRE(voltages.size() == 2);
    CHECK(std::round(voltages[0]) == 124);
    CHECK(std::round(voltages[1]) == 249);
    CHECK(render_emc_audit_html(report).find("HybridRC") != std::string::npos);
    CHECK(format_emc_audit_json(report).find("emc.shell_rc_cap_overvoltage") != std::string::npos);

    opt.shell_esd->capacitor_ratings_v["C1"] = 1000;
    const auto safe = audit_emc(pcb, nullptr, opt);
    REQUIRE(safe.shells.at(0).contact_8kv.assessed);
    CHECK_FALSE(has_rule(safe, EmcRuleKind::ShellCapOvervoltage));
    opt.shell_esd->capacitor_ratings_v.clear();
    const auto unknown = audit_emc(pcb, nullptr, opt);
    CHECK_FALSE(unknown.shells.at(0).contact_8kv.assessed);
    CHECK(has_rule(unknown, EmcRuleKind::Unassessed));
    CHECK(has_rule(unknown, EmcRuleKind::EsdReturnCrossing));
    CHECK(format_emc_audit_json(unknown).find(R"("rating_v":null)") != std::string::npos);
    CHECK(render_emc_audit_html(unknown).find("Stress unassessed") != std::string::npos);
    pcb.footprints.at(1).dnp = true;
    CHECK(audit_emc(pcb, nullptr, opt).shells.at(0).contact_8kv.bond == ShellBond::Unknown);
}

TEST_CASE("The EMC audit counts each local ground via once and checks the spike", "[795][emc_audit]") {
    auto opt = shell_options();
    const auto one = audit_emc(shell_board(false), nullptr, opt);
    REQUIRE(one.shells.size() == 1);
    CHECK(has_rule(one, EmcRuleKind::ShellSingleTab));
    CHECK(one.shells[0].contact_8kv.spike_v == Catch::Approx(37.5));
    CHECK(render_emc_audit_html(one).find("37.5 V") != std::string::npos);
    auto pcb = shell_board(false, false, 4);
    const auto four = audit_emc(pcb, nullptr, opt);
    CHECK_FALSE(has_rule(four, EmcRuleKind::ShellSingleTab));
    CHECK(four.shells.at(0).connection.stitching_vias == 4);
    CHECK(four.shells.at(0).contact_8kv.spike_v == Catch::Approx(9.375));
    opt.shell_esd->spike_limit_v = 9;
    CHECK(has_rule(audit_emc(pcb, nullptr, opt), EmcRuleKind::GroundJoinRisk));
    pcb.vias.clear();
    CHECK_FALSE(audit_emc(pcb, nullptr, opt).shells.at(0).contact_8kv.assessed);
}

TEST_CASE("The EMC audit conserves return current and screens each IC courtyard", "[795][emc_audit]") {
    const auto opt = shell_options();
    const auto pcb = shell_board(false);
    const auto opposite = audit_emc(pcb, nullptr, opt);
    const auto same = audit_emc(shell_board(false, true), nullptr, opt);
    for (const auto* report : {&opposite, &same}) {
        const auto& s = report->shells.at(0);
        REQUIRE(s.relative_error.has_value());
        CHECK(*s.relative_error <= 0.01);
        CHECK(s.exit_a.at("P1.1") == Catch::Approx(30).epsilon(0.01));
    }
    const double across = opposite.shells.at(0).courtyard_inflow_a.at("U1");
    CHECK(std::round(across) == 11);
    CHECK(same.shells.at(0).courtyard_inflow_a.at("U1") * 3 <= across);
    CHECK(has_rule(opposite, EmcRuleKind::EsdReturnCrossing));
    CHECK_FALSE(has_rule(same, EmcRuleKind::EsdReturnCrossing));
    const auto json = format_emc_audit_json(opposite);
    CHECK(json == format_emc_audit_json(audit_emc(pcb, nullptr, opt)));
    CHECK(json.find("emc.esd_return_crosses_sensitive_ic") != std::string::npos);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("shell_esd").arr_val.size() == 1);
}

TEST_CASE("Incomplete shell and return evidence cannot pass the EMC audit", "[795][emc_audit]") {
    auto opt = shell_options();
    auto pcb = shell_board(false);
    opt.shell_esd->exit_pads.clear();
    const auto missing = audit_emc(pcb, nullptr, opt);
    CHECK_FALSE(missing.shells.at(0).relative_error);
    CHECK(has_rule(missing, EmcRuleKind::Unassessed));
    opt.shell_esd->exit_pads["P1"] = "9";
    CHECK_FALSE(audit_emc(pcb, nullptr, opt).shells.at(0).relative_error);
    opt = shell_options();
    opt.shell_esd->sensitive_ic_a["U2"] = 1;
    CHECK_FALSE(audit_emc(pcb, nullptr, opt).shells.at(0).relative_error);
    opt = shell_options();
    opt.shell_esd->cell_mm = 0.001;
    CHECK_FALSE(audit_emc(pcb, nullptr, opt).shells.at(0).relative_error);
    pcb.zones.clear();
    CHECK_FALSE(audit_emc(pcb, nullptr, shell_options()).shells.at(0).relative_error);
    pcb.footprints.front().pads.front().net_name.clear();
    const auto floating = audit_emc(pcb, nullptr, opt);
    CHECK(has_rule(floating, EmcRuleKind::ShellFloating));
    CHECK(render_emc_audit_html(floating).find("Floating") != std::string::npos);
    opt.shell_esd->shell_pads["J1"].insert("X");
    const auto unknown = audit_emc(pcb, nullptr, opt);
    CHECK(unknown.shells.at(0).contact_8kv.bond == ShellBond::Unknown);
    CHECK(format_emc_audit_json(unknown).find("Unknown") != std::string::npos);
    CHECK_FALSE(esd_partition({1, 1, {1}, {}, {}}, {0, 0}, 30));
    for (double invalid : {0.0, -1.0}) {
        ShellConnection s{};
        s.traced = true;
        s.rating_v = 1000;
        s.capacitance_f = invalid;
        s.bleed_ohm = 1e6;
        CHECK_FALSE(audit_shell(s, 8).assessed);
        s.capacitance_f = 4.7e-9;
        s.bleed_ohm = invalid;
        CHECK_FALSE(audit_shell(s, 8).assessed);
    }
}

TEST_CASE("The EMC configuration rejects invalid shell data", "[795][emc_audit]") {
    for (const auto* text : {R"({"shell_esd":false})", R"({"shell_esd":{"layer":""}})",
                             R"({"shell_esd":{"cell_mm":0}})", R"({"shell_esd":{"typo":5}})",
                             R"({"shell_esd":{"shell_pads":{"J1":[]}}})"})
        CHECK_THROWS_AS(parse_emc_config_json(text), std::invalid_argument);
}

TEST_CASE("Shell pin functions identify external connectors without signal nets", "[795][emc_audit]") {
    auto pcb = shell_board(false);
    auto& first = pcb.footprints.front();
    first.pads.front().pin_function = "SHIELD";
    auto second = first;
    second.reference = "J2";
    second.pads.front().pin_function = "SHELL";
    second.pads.front().net_name.clear();
    pcb.footprints.push_back(second);
    auto opt = shell_options();
    opt.shell_esd->shell_pads.clear();
    CHECK(audit_emc(pcb).shells.empty());
    const auto report = audit_emc(pcb, nullptr, opt);
    REQUIRE(report.shells.size() == 2);
    CHECK(report.shells[0].reference == "J1");
    CHECK(report.shells[0].contact_8kv.bond == ShellBond::DirectGround);
    CHECK(report.shells[1].contact_8kv.bond == ShellBond::Floating);
    std::swap(pcb.footprints.front(), pcb.footprints.back());
    CHECK(format_emc_audit_json(audit_emc(pcb, nullptr, opt)) == format_emc_audit_json(report));
}

TEST_CASE("The shell audit rejects ambiguous RC branches and exit pads", "[795][emc_audit]") {
    auto pcb = shell_board(true);
    auto extra = pcb.footprints.at(2);
    extra.reference = "C2";
    pcb.footprints.push_back(extra);
    const auto unknown = audit_emc(pcb, nullptr, shell_options());
    CHECK(unknown.shells.at(0).contact_8kv.bond == ShellBond::Unknown);
    CHECK(unknown.shells.at(0).capacitor.empty());

    pcb = shell_board(false);
    auto opt = shell_options();
    auto other = pcb.footprints.at(1);
    other.reference = "P2";
    other.pads.front().position_um.y = 500;
    pcb.footprints.push_back(other);
    opt.shell_esd->exit_pads["P2"] = "1";
    const auto report = audit_emc(pcb, nullptr, opt);
    const auto& currents = report.shells.at(0).exit_a;
    REQUIRE(currents.size() == 2);
    CHECK(currents.at("P1.1") + currents.at("P2.1") == Catch::Approx(30).epsilon(0.01));
    CHECK(render_emc_audit_html(report).find("Exit P2.1") != std::string::npos);
    pcb.footprints.back().pads.push_back(other.pads.front());
    CHECK_FALSE(audit_emc(pcb, nullptr, opt).shells.at(0).relative_error);
}
