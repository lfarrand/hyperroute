// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <clocale>
#include <cmath>
#include <filesystem>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board.hpp"
#include "kr/board_audit.hpp"
#include "kr/routing_plan.hpp"
#include "kr/teardrops.hpp"
#include "kr/board_workflow_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct MiniPcbBuilder {
    int num_layers = 4;
    bool include_stackup = true;
    bool include_solder_mask = true;
    double h_outer_mm = 0.2104;
    double er_outer = 4.6;
    double h_inner_mm = 0.20;
    double er_inner = 4.4;
    double cu_outer_mm = 0.035;
    double cu_inner_mm = 0.035;

    std::vector<std::string> extra_nets;
    std::vector<std::string> footprints;
    std::vector<std::string> segments;
    std::vector<std::string> vias;
    std::vector<std::string> zones;
    std::vector<std::string> graphics;

    void add_smd_pad_fp(const std::string& ref, double x_mm, double y_mm,
                        double sx_mm, double sy_mm, const std::string& layer,
                        const std::string& net, const std::string& shape = "rect",
                        double rot_deg = 0.0, const std::string& extra_fp_body = "") {
        std::ostringstream os;
        os << "\t(footprint \"Test:SMD\" (layer \"" << layer << "\") (at " << x_mm << " " << y_mm;
        if (rot_deg != 0.0) os << " " << rot_deg;
        os << ")\n";
        os << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n";
        os << "\t\t(pad \"1\" smd " << shape << " (at 0 0) (size " << sx_mm << " " << sy_mm
           << ") (layers \"" << layer << "\") (net \"" << net << "\"))\n";
        if (!extra_fp_body.empty()) os << extra_fp_body << "\n";
        os << "\t)\n";
        footprints.push_back(os.str());
        if (!net.empty()) extra_nets.push_back(net);
    }

    void add_th_pad_fp(const std::string& ref, double x_mm, double y_mm,
                       double size_mm, double drill_mm, const std::string& net,
                       const std::string& pad_type = "thru_hole",
                       const std::string& lib = "Test:TH") {
        std::ostringstream os;
        os << "\t(footprint \"" << lib << "\" (layer \"F.Cu\") (at " << x_mm << " " << y_mm << ")\n";
        os << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n";
        os << "\t\t(pad \"1\" " << pad_type << " circle (at 0 0) (size " << size_mm << " " << size_mm
           << ") (drill " << drill_mm << ") (layers \"*.Cu\")";
        if (!net.empty()) os << " (net \"" << net << "\")";
        os << ")\n\t)\n";
        footprints.push_back(os.str());
        if (!net.empty()) extra_nets.push_back(net);
    }

    void add_seg(double x0, double y0, double x1, double y1, double w_mm,
                 const std::string& layer, const std::string& net, bool locked = false) {
        std::ostringstream os;
        os << "\t(segment (start " << x0 << " " << y0 << ") (end " << x1 << " " << y1
           << ") (width " << w_mm << ") (layer \"" << layer << "\")";
        if (locked) os << " (locked yes)";
        os << " (net \"" << net << "\"))\n";
        segments.push_back(os.str());
        if (!net.empty()) extra_nets.push_back(net);
    }

    void add_via(double x, double y, double size_mm, double drill_mm,
                 const std::string& l0, const std::string& l1, const std::string& net,
                 bool locked = false) {
        std::ostringstream os;
        os << "\t(via (at " << x << " " << y << ") (size " << size_mm << ") (drill " << drill_mm
           << ") (layers \"" << l0 << "\" \"" << l1 << "\")";
        if (locked) os << " (locked yes)";
        os << " (net \"" << net << "\"))\n";
        vias.push_back(os.str());
        if (!net.empty()) extra_nets.push_back(net);
    }

    void add_rect_zone(const std::string& layer, const std::string& net,
                       double x0, double y0, double x1, double y1) {
        std::ostringstream os;
        os << "\t(zone (net \"" << net << "\") (net_name \"" << net << "\") (layer \"" << layer << "\")\n";
        os << "\t\t(polygon (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0
           << ") (xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n";
        os << "\t\t(filled_polygon (layer \"" << layer << "\") (pts (xy " << x0 << " " << y0
           << ") (xy " << x1 << " " << y0 << ") (xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n";
        os << "\t)\n";
        zones.push_back(os.str());
        if (!net.empty()) extra_nets.push_back(net);
    }

    std::string build() const {
        std::ostringstream os;
        os << "(kicad_pcb\n\t(version 20260206)\n\t(generator \"pcbnew\")\n";
        os << "\t(layers\n";
        os << "\t\t(0 \"F.Cu\" signal)\n";
        if (num_layers >= 4) {
            os << "\t\t(4 \"In1.Cu\" power)\n";
            os << "\t\t(6 \"In2.Cu\" power)\n";
        }
        if (num_layers == 6) {
            os << "\t\t(8 \"In3.Cu\" signal)\n";
            os << "\t\t(10 \"In4.Cu\" power)\n";
        }
        os << "\t\t(2 \"B.Cu\" signal)\n";
        os << "\t\t(36 \"B.SilkS\" user)\n";
        os << "\t\t(37 \"F.SilkS\" user)\n";
        os << "\t\t(38 \"B.Mask\" user)\n";
        os << "\t\t(39 \"F.Mask\" user)\n";
        os << "\t)\n";
        if (include_stackup) {
            os << "\t(setup\n\t\t(stackup\n";
            if (include_solder_mask) {
                os << "\t\t\t(layer \"F.Mask\" (type \"Top Solder Mask\") (thickness 0.015) (epsilon_r 3.8))\n";
            }
            os << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness " << cu_outer_mm << "))\n";
            os << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness " << h_outer_mm
               << ") (epsilon_r " << er_outer << "))\n";
            if (num_layers == 4) {
                os << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                os << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.0) (epsilon_r 4.5))\n";
                os << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                os << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness " << h_outer_mm
                   << ") (epsilon_r " << er_outer << "))\n";
            } else if (num_layers == 6) {
                os << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                os << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness " << h_inner_mm
                   << ") (epsilon_r " << er_inner << "))\n";
                os << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                os << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness " << h_inner_mm
                   << ") (epsilon_r " << er_inner << "))\n";
                os << "\t\t\t(layer \"In3.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                os << "\t\t\t(layer \"dielectric 4\" (type \"core\") (thickness " << h_inner_mm
                   << ") (epsilon_r " << er_inner << "))\n";
                os << "\t\t\t(layer \"In4.Cu\" (type \"copper\") (thickness " << cu_inner_mm << "))\n";
                os << "\t\t\t(layer \"dielectric 5\" (type \"prepreg\") (thickness " << h_outer_mm
                   << ") (epsilon_r " << er_outer << "))\n";
            }
            os << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness " << cu_outer_mm << "))\n";
            if (include_solder_mask) {
                os << "\t\t\t(layer \"B.Mask\" (type \"Bottom Solder Mask\") (thickness 0.015) (epsilon_r 3.8))\n";
            }
            os << "\t\t)\n\t)\n";
        }
        os << "\t(net 0 \"\")\n";
        std::vector<std::string> uniq_nets;
        for (const auto& n : extra_nets) {
            if (std::find(uniq_nets.begin(), uniq_nets.end(), n) == uniq_nets.end()) {
                uniq_nets.push_back(n);
            }
        }
        for (std::size_t i = 0; i < uniq_nets.size(); ++i) {
            os << "\t(net " << (i + 1) << " \"" << uniq_nets[i] << "\")\n";
        }
        for (const auto& f : footprints) os << f;
        for (const auto& g : graphics) os << g;
        for (const auto& s : segments) os << s;
        for (const auto& v : vias) os << v;
        for (const auto& z : zones) os << z;
        os << ")\n";
        return os.str();
    }
};

}  // namespace

// ===========================================================================
// 1. Stackup Impedance Solver Tests
// ===========================================================================

TEST_CASE("board_audit: analytical impedance solver matches published references and round-trips",
          "[board_audit][impedance]") {
    SECTION("50 ohm FR-4 outer microstrip (Hammerstad-Jensen + solder mask)") {
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.signal_layer = "F.Cu";
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 210.4;  // JLCPCB 4L 7628 prepreg
        ms.dielectric_er1 = 4.6;

        const auto fwd = solve_impedance(ms, 380.0);
        REQUIRE(fwd.ok);
        CHECK(fwd.equation_id == "hammerstad_jensen_1980_microstrip");
        CHECK(fwd.z0_ohm == Approx(48.50).margin(0.5));
        CHECK(fwd.epsilon_eff == Approx(3.32).margin(0.15));
        CHECK(fwd.delay_ps_per_mm == Approx(6.08).margin(0.25));
        CHECK_FALSE(fwd.solder_mask_applied);

        // Inverse solver round-trip for 50 ohm within < 0.5 ohm.
        const auto inv = solve_width_for_z0(ms, 50.0);
        REQUIRE(inv.ok);
        CHECK(std::abs(inv.error_ohm) < 0.01);
        CHECK(inv.solved_width_um == Approx(359.0).margin(10.0));
        const auto check = solve_impedance(ms, inv.solved_width_um);
        REQUIRE(check.ok);
        CHECK(std::abs(check.z0_ohm - 50.0) < 0.01);

        // Solder mask conformal correction lowers microstrip impedance slightly (~1-3 ohm).
        ms.solder_mask_thickness_um = 15.0;
        ms.solder_mask_er = 3.8;
        ms.model_solder_mask = true;
        const auto masked = solve_impedance(ms, 380.0);
        REQUIRE(masked.ok);
        CHECK(masked.solder_mask_applied);
        CHECK(masked.equation_id == "hammerstad_jensen_1980_microstrip_soldermask");
        CHECK(masked.z0_ohm < fwd.z0_ohm);
        CHECK(fwd.z0_ohm - masked.z0_ohm == Approx(1.5).margin(1.2));
    }

    SECTION("90 ohm USB and 100 ohm LVDS/PCIe differential microstrip (Kirschning-Jansen)") {
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 200.0;
        ms.dielectric_er1 = 4.4;

        // 90 ohm USB inverse + round-trip at 150 um gap.
        const auto inv90 = solve_width_for_zdiff(ms, 90.0, 150.0);
        REQUIRE(inv90.ok);
        CHECK(inv90.equation_id == "kirschning_jansen_1984_coupled_microstrip");
        CHECK(std::abs(inv90.error_ohm) < 0.01);
        const auto fwd90 = solve_impedance(ms, inv90.solved_width_um, 150.0);
        REQUIRE(fwd90.ok);
        REQUIRE(fwd90.z_diff_ohm.has_value());
        CHECK(*fwd90.z_diff_ohm == Approx(90.0).margin(0.05));
        CHECK(*fwd90.z_even_ohm > *fwd90.z_odd_ohm);

        // 100 ohm LVDS/PCIe inverse with proportional gap = 0.75 * w.
        const auto inv100 = solve_width_for_zdiff(ms, 100.0, std::nullopt, 0.75);
        REQUIRE(inv100.ok);
        REQUIRE(inv100.solved_gap_um.has_value());
        CHECK(*inv100.solved_gap_um == Approx(0.75 * inv100.solved_width_um).margin(0.01));
        CHECK(std::abs(inv100.error_ohm) < 0.01);

        // Solder-mask coupled microstrip + wide-gap uncoupled limit (g > 10).
        ms.solder_mask_thickness_um = 15.0;
        ms.solder_mask_er = 3.8;
        ms.model_solder_mask = true;
        const auto masked_diff = solve_impedance(ms, inv90.solved_width_um, 150.0);
        REQUIRE(masked_diff.ok);
        CHECK(masked_diff.solder_mask_applied);
        CHECK(*masked_diff.z_diff_ohm < *fwd90.z_diff_ohm);

        ms.model_solder_mask = false;
        const auto uncoupled = solve_impedance(ms, 350.0, 3000.0);  // s/h = 15 > 10
        REQUIRE(uncoupled.ok);
        CHECK(*uncoupled.z_diff_ohm == Approx(2.0 * uncoupled.z0_ohm).margin(1e-6));
    }

    SECTION("50 ohm & 100 ohm symmetric and asymmetric stripline (Cohn / Wadell)") {
        ImpedanceLayerGeometry sym;
        sym.topology = ImpedanceTopology::SymmetricStripline;
        sym.copper_thickness_um = 35.0;
        sym.dielectric_h1_um = 200.0;
        sym.dielectric_h2_um = 200.0;
        sym.dielectric_er1 = 4.4;
        sym.dielectric_er2 = 4.4;

        const auto inv50 = solve_width_for_z0(sym, 50.0);
        REQUIRE(inv50.ok);
        CHECK(inv50.equation_id == "cohn_1955_symmetric_stripline");
        CHECK(inv50.solved_width_um == Approx(141.0).margin(10.0));
        CHECK(std::abs(inv50.error_ohm) < 0.01);
        const auto fwd158 = solve_impedance(sym, 158.0);
        REQUIRE(fwd158.ok);
        CHECK(fwd158.z0_ohm == Approx(47.59).margin(0.5));

        const auto inv100 = solve_width_for_zdiff(sym, 100.0, 150.0);
        REQUIRE(inv100.ok);
        CHECK(inv100.equation_id == "cohn_1955_coupled_symmetric_stripline");
        CHECK(std::abs(inv100.error_ohm) < 0.01);
        const auto fwd100 = solve_impedance(sym, inv100.solved_width_um, 150.0);
        REQUIRE(fwd100.ok);
        CHECK(*fwd100.z_diff_ohm == Approx(100.0).margin(0.05));
        CHECK(*fwd100.z_even_ohm > *fwd100.z_odd_ohm);

        // Asymmetric stripline (h1 = 150 um, h2 = 300 um).
        ImpedanceLayerGeometry asym = sym;
        asym.topology = ImpedanceTopology::AsymmetricStripline;
        asym.dielectric_h1_um = 150.0;
        asym.dielectric_h2_um = 300.0;
        const auto asym50 = solve_width_for_z0(asym, 50.0);
        REQUIRE(asym50.ok);
        CHECK(asym50.equation_id == "wadell_cohn_asymmetric_stripline");
        CHECK(std::abs(asym50.error_ohm) < 0.01);
        const auto asym100 = solve_width_for_zdiff(asym, 100.0, 150.0);
        REQUIRE(asym100.ok);
        CHECK(asym100.equation_id == "wadell_cohn_coupled_asymmetric_stripline");
        CHECK(std::abs(asym100.error_ohm) < 0.01);
    }

    SECTION("50 ohm single-ended & 100 ohm differential CPWG") {
        ImpedanceLayerGeometry cpw;
        cpw.topology = ImpedanceTopology::CoplanarWaveguideGround;
        cpw.copper_thickness_um = 35.0;
        cpw.dielectric_h1_um = 200.0;
        cpw.dielectric_er1 = 4.4;
        cpw.coplanar_gap_um = 150.0;

        const auto inv50 = solve_width_for_z0(cpw, 50.0);
        REQUIRE(inv50.ok);
        CHECK(inv50.equation_id == "veyres_fouad_hanna_1980_cpwg");
        CHECK(inv50.solved_width_um == Approx(250.0).margin(25.0));
        CHECK(std::abs(inv50.error_ohm) < 0.01);

        const auto inv100 = solve_width_for_zdiff(cpw, 100.0, 150.0);
        REQUIRE(inv100.ok);
        CHECK(inv100.equation_id == "ghione_naldi_1987_coupled_cpwg");
        CHECK(std::abs(inv100.error_ohm) < 0.01);
        const auto fwd100 = solve_impedance(cpw, inv100.solved_width_um, 150.0);
        REQUIRE(fwd100.ok);
        CHECK(*fwd100.z_diff_ohm == Approx(100.0).margin(0.05));
    }

    SECTION("Missing stackup fields and out-of-bounds inputs refuse cleanly") {
        // Empty stackup.
        KiCadStackup empty;
        StackupLayerImpedanceRequest req;
        req.target_z0_ohm = 50.0;
        const auto empty_res = solve_stackup_impedances(empty, req);
        REQUIRE(empty_res.size() == 1);
        CHECK_FALSE(empty_res[0].stackup_ready);
        CHECK_THAT(empty_res[0].refusal_reason, ContainsSubstring("missing"));

        // Unknown layer and missing copper/dielectric fields.
        MiniPcbBuilder bb;
        bb.num_layers = 6;
        const KiCadPcb pcb6 = read_kicad_pcb(bb.build());
        ImpedanceLayerGeometry geom;
        std::vector<std::string> missing;
        std::string refusal;
        CHECK_FALSE(extract_layer_impedance_geometry(pcb6.stackup, "In9.Cu", geom, missing, refusal));
        CHECK_THAT(refusal, ContainsSubstring("not present"));
        CHECK_FALSE(extract_layer_impedance_geometry(pcb6.stackup, "In2.Cu", geom, missing, refusal, 150.0));
        CHECK_THAT(refusal, ContainsSubstring("CPWG"));

        // Missing dielectric epsilon_r / thickness.
        KiCadStackup bad_stack = pcb6.stackup;
        bad_stack.copper_layers[0].thickness_um = std::nullopt;
        CHECK_FALSE(extract_layer_impedance_geometry(bad_stack, "F.Cu", geom, missing, refusal));
        CHECK_THAT(refusal, ContainsSubstring("copper thickness"));

        bad_stack = pcb6.stackup;
        bad_stack.dielectrics[0].epsilon_r = std::nullopt;
        bad_stack.dielectrics[0].thickness_um = std::nullopt;
        CHECK_FALSE(extract_layer_impedance_geometry(bad_stack, "F.Cu", geom, missing, refusal));
        CHECK(missing.size() >= 2);

        // Out-of-bounds checks.
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 200.0;
        ms.dielectric_er1 = 4.4;

        CHECK_FALSE(solve_impedance(ms, -10.0).ok);
        CHECK_FALSE(solve_impedance(ms, 50000.0).ok);      // w/h = 250 > 100
        CHECK_FALSE(solve_impedance(ms, 300.0, 2.0).ok);   // s/h = 0.01 < 0.05
        CHECK_FALSE(solve_impedance(ms, 300.0, 50.0).ok);  // t = 35 > 0.5*50
        ms.dielectric_er1 = 25.0;
        CHECK_FALSE(solve_impedance(ms, 300.0).ok);        // er > 20
        ms.dielectric_er1 = 4.4;
        ms.copper_thickness_um = 80.0;
        CHECK_FALSE(solve_impedance(ms, 300.0).ok);        // t/h = 0.4 > 0.25

        // Unreachable inverse target (below w/h=100 min Z0 ~1.8 ohm, and above max Z0).
        ms.copper_thickness_um = 35.0;
        const auto bad_inv = solve_width_for_z0(ms, 0.5);
        CHECK_FALSE(bad_inv.ok);
        CHECK_THAT(bad_inv.refusal_reason, ContainsSubstring("outside achievable range"));
        const auto bad_inv_hi = solve_width_for_z0(ms, 500.0);
        CHECK_FALSE(bad_inv_hi.ok);
        CHECK_THAT(bad_inv_hi.refusal_reason, ContainsSubstring("outside achievable range"));
        CHECK_FALSE(solve_width_for_z0(ms, -50.0).ok);
        CHECK_FALSE(solve_width_for_zdiff(ms, 5.0, 150.0).ok);

    // Full 6-layer stackup solve (outer + inner stripline).
        StackupLayerImpedanceRequest req6;
        req6.target_z0_ohm = 50.0;
        req6.target_zdiff_ohm = 100.0;
        req6.diff_gap_um = 150.0;
        const auto sum6 = solve_stackup_impedances(pcb6.stackup, req6);
        REQUIRE(sum6.size() == 6);
        CHECK(sum6[0].topology == ImpedanceTopology::Microstrip);
        CHECK(sum6[0].single_ended->ok);
        CHECK(sum6[0].differential->ok);
        CHECK(sum6[2].topology == ImpedanceTopology::SymmetricStripline);
        CHECK(sum6[2].single_ended->ok);

        // Single-layer CPWG extraction & solve via stackup.
        StackupLayerImpedanceRequest req_cpw;
        req_cpw.layer = "F.Cu";
        req_cpw.target_z0_ohm = 50.0;
        req_cpw.coplanar_gap_um = 150.0;
        const auto sum_cpw = solve_stackup_impedances(pcb6.stackup, req_cpw);
        REQUIRE(sum_cpw.size() == 1);
        CHECK(sum_cpw[0].topology == ImpedanceTopology::CoplanarWaveguideGround);
        CHECK(sum_cpw[0].single_ended->ok);
        CHECK_FALSE(sum_cpw[0].differential.has_value());

        // Single-layer stackup (no reference copper) & missing dielectric layer between coppers.
        KiCadStackup one_cu = pcb6.stackup;
        one_cu.copper_layers.resize(1);
        CHECK_FALSE(extract_layer_impedance_geometry(one_cu, "F.Cu", geom, missing, refusal));
        CHECK_THAT(refusal, ContainsSubstring("no adjacent reference"));

        KiCadStackup no_die = pcb6.stackup;
        no_die.dielectrics.clear();
        CHECK_FALSE(extract_layer_impedance_geometry(no_die, "F.Cu", geom, missing, refusal));
        CHECK_THAT(refusal, ContainsSubstring("no dielectric"));

        KiCadStackup bad_er_only = pcb6.stackup;
        bad_er_only.dielectrics[0].epsilon_r = 0.5;
        CHECK_FALSE(extract_layer_impedance_geometry(bad_er_only, "F.Cu", geom, missing, refusal));
        CHECK_THAT(refusal, ContainsSubstring("epsilon_r"));

        // Additional forward/inverse validation branches across all topologies.
        ImpedanceLayerGeometry unk;
        CHECK_FALSE(solve_impedance(unk, 200.0).ok);
        CHECK_FALSE(solve_width_for_z0(unk, 50.0).ok);
        CHECK_FALSE(solve_width_for_zdiff(unk, 100.0).ok);
        CHECK_FALSE(solve_width_for_zdiff(ms, -10.0).ok);

        CHECK_FALSE(solve_impedance(ms, 200.0, -5.0).ok);
        ImpedanceLayerGeometry bad_ms = ms;
        bad_ms.copper_thickness_um = -1.0;
        CHECK_FALSE(solve_impedance(bad_ms, 200.0).ok);
        bad_ms = ms;
        bad_ms.dielectric_h1_um = 0.0;
        CHECK_FALSE(solve_impedance(bad_ms, 200.0).ok);
        bad_ms = ms;
        bad_ms.model_solder_mask = true;
        bad_ms.solder_mask_thickness_um = 150.0;  // t_m / h = 0.75 > 0.5
        bad_ms.solder_mask_er = 3.8;
        CHECK_FALSE(solve_impedance(bad_ms, 200.0).ok);

        // Stripline out-of-bounds.
        ImpedanceLayerGeometry sl;
        sl.topology = ImpedanceTopology::AsymmetricStripline;
        sl.copper_thickness_um = 35.0;
        sl.dielectric_h1_um = 200.0;
        sl.dielectric_h2_um = 0.0;
        sl.dielectric_er1 = 4.4;
        sl.dielectric_er2 = 4.4;
        CHECK_FALSE(solve_impedance(sl, 200.0).ok);
        sl.dielectric_h2_um = 200.0;
        sl.dielectric_er2 = 25.0;
        CHECK_FALSE(solve_impedance(sl, 200.0).ok);
        sl.dielectric_er2 = 4.4;
        CHECK_FALSE(solve_impedance(sl, 5.0).ok);            // w/b < 0.05
        CHECK_FALSE(solve_impedance(sl, 200.0, 5.0).ok);     // s/b < 0.05
        CHECK_FALSE(solve_impedance(sl, 200.0, 50.0).ok);    // t > 0.5*s
        sl.copper_thickness_um = 200.0;
        CHECK_FALSE(solve_impedance(sl, 200.0).ok);          // t/b > 0.25
        sl.copper_thickness_um = 35.0;
        sl.dielectric_h1_um = 10.0;
        sl.dielectric_h2_um = 500.0;
        CHECK_FALSE(solve_impedance(sl, 200.0).ok);          // sym_ratio < 0.1

        // CPWG out-of-bounds.
        ImpedanceLayerGeometry cpw_bad;
        cpw_bad.topology = ImpedanceTopology::CoplanarWaveguideGround;
        cpw_bad.copper_thickness_um = 35.0;
        cpw_bad.dielectric_h1_um = 200.0;
        cpw_bad.dielectric_er1 = 4.4;
        CHECK_FALSE(solve_impedance(cpw_bad, 200.0).ok);     // missing coplanar_gap_um
        cpw_bad.coplanar_gap_um = 150.0;
        CHECK_FALSE(solve_impedance(cpw_bad, 5.0).ok);       // w/h < 0.05
        CHECK_FALSE(solve_impedance(cpw_bad, 200.0, 5.0).ok);   // s/h < 0.05
        CHECK_FALSE(solve_impedance(cpw_bad, 200.0, 50.0).ok);  // t > 0.5*s
        cpw_bad.coplanar_gap_um = 5.0;
        CHECK_FALSE(solve_impedance(cpw_bad, 200.0).ok);     // g/h < 0.05
        cpw_bad.coplanar_gap_um = 60.0;
        CHECK_FALSE(solve_impedance(cpw_bad, 200.0).ok);     // t > 0.5*g_cpw

        // Enum name helpers.
        CHECK(std::string(impedance_topology_name(ImpedanceTopology::Unknown)) == "unknown");
        CHECK(std::string(impedance_topology_name(ImpedanceTopology::CoplanarWaveguideGround)) == "coplanar_waveguide_ground");
        CHECK(std::string(reference_split_kind_name(ReferenceSplitKind::PlaneVoid)) == "plane_void");
        CHECK(std::string(reference_split_kind_name(ReferenceSplitKind::PlaneNetSplit)) == "plane_net_split");
        CHECK(std::string(reference_split_kind_name(ReferenceSplitKind::NoReferenceCopper)) == "no_reference_copper");
    }
}

// ===========================================================================
// 2. Whole-Board Signal-Integrity Audit Tests
// ===========================================================================

namespace {

// Run the same audit after each physical change. A repair must reproduce
// the complete reports, including the absence of the original defect.
struct AuditSnapshot {
    UnifiedAuditResult result;
    std::string json;
    std::string html;

    AuditSnapshot(const MiniPcbBuilder& board, const UnifiedAuditOptions& options)
        : result(run_unified_board_audit(read_kicad_pcb(board.build()), nullptr, options)),
          json(format_unified_audit_json(result)), html(render_unified_audit_html(result)) {}

    void check_reports(const std::string& json_field, const std::string& html_field) const {
        CHECK_THAT(json, ContainsSubstring(json_field));
        CHECK_THAT(html, ContainsSubstring(html_field));
    }

    void check_restored(const AuditSnapshot& original) const {
        CHECK(json == original.json);
        CHECK(html == original.html);
    }
};

}  // namespace

TEST_CASE("board_audit: narrowing a supply track reduces the loaded pin voltage",
          "[board_audit][net_bounds][vmin_signoff][degradation]") {
    UnifiedAuditOptions options;
    options.board_audit.net_bounds["+3V3"].min_width_mm = 0.5;
    VminCaseSpec load;
    load.name = "supply";
    load.net = "+3V3";
    load.reference = {"J1", "1"};
    load.v_source_nom_v = 3.3;
    load.v_source_min_v = 3.3;
    // About 10 mm of 35 um copper between the pad edges. At 1 A the
    // expected drops are about 6, 25 and 50 mV. Allow 15 mV.
    load.case_v_min_v = 3.285;
    load.grid_pitch_um = 50;
    load.coupled_thermal = false;
    load.terminals.push_back({"U1", "1", -1.0, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});
    options.board_audit.vmin_signoff_cases.push_back(load);

    const auto audit = [&](double width_mm) {
        CAPTURE(width_mm);
        MiniPcbBuilder board;
        board.add_smd_pad_fp("J1", 5, 10, 2, 2, "F.Cu", "+3V3");
        board.add_smd_pad_fp("U1", 17, 10, 2, 2, "F.Cu", "+3V3");
        board.add_seg(5, 10, 17, 10, width_mm, "F.Cu", "+3V3");
        const AuditSnapshot snap(board, options);
        const auto& report = snap.result.board_audit;
        REQUIRE(report.net_bounds.size() == 1);
        const auto& rail = report.net_bounds.front();
        REQUIRE(rail.net == "+3V3");
        REQUIRE(rail.reason.empty());
        REQUIRE(rail.checks.size() == 1);
        const auto& check = rail.checks.front();
        REQUIRE(check.bound == "min_width_mm");
        REQUIRE(check.measured.has_value());
        CHECK(*check.measured == Approx(width_mm));
        CHECK(check.permitted == Approx(0.5));
        const bool good = width_mm >= 0.5;
        CHECK(rail.passed == good);
        CHECK(check.passed == good);
        CHECK(snap.result.verdict.verdict == BoardVerdict::CompleteClean);
        REQUIRE(report.vmin_signoff.size() == 1);
        const auto& dc = report.vmin_signoff.front();
        INFO(dc.error);
        REQUIRE(dc.ok);
        REQUIRE(dc.pins.size() == 1);
        CHECK(dc.pins.front().vmin_passed == good);
        CHECK(dc.vmin_failures == (good ? 0 : 1));
        CHECK(dc.passed == good);
        snap.check_reports(good ? "\"passed\":true,\"permitted\":0.5" : "\"passed\":false,\"permitted\":0.5",
                           good ? "</td><td>0.5</td><td>PASS" : "</td><td>0.5</td><td>FAIL");
        const auto failure = std::find_if(dc.findings.begin(), dc.findings.end(), [](const auto& f) {
            return f.code == "vmin.pin_undervoltage";
        });
        if (good) {
            CHECK(failure == dc.findings.end());
            CHECK_THAT(snap.html, !ContainsSubstring("vmin.pin_undervoltage"));
        } else {
            REQUIRE(failure != dc.findings.end());
            CHECK(failure->severity == "error");
            CHECK(failure->element == "U1-1");
            snap.check_reports("vmin.pin_undervoltage", "vmin.pin_undervoltage");
        }
        return snap;
    };

    const auto intact = audit(0.8);
    const auto narrow = audit(0.2);
    const auto worse = audit(0.1);
    const auto& first = narrow.result.board_audit.vmin_signoff.front();
    const auto& second = worse.result.board_audit.vmin_signoff.front();
    CHECK(first.pins.front().v_pin_v < intact.result.board_audit.vmin_signoff.front().pins.front().v_pin_v);
    CHECK(second.pins.front().v_pin_v < first.pins.front().v_pin_v);
    CHECK(second.findings.size() >= first.findings.size());
    audit(0.8).check_restored(intact);
}

TEST_CASE("board_audit: removal of the ground zone breaks the signal reference",
          "[board_audit][degradation]") {
    MiniPcbBuilder board;
    board.add_smd_pad_fp("U1", 5, 10, 1, 1, "F.Cu", "CLK");
    board.add_smd_pad_fp("U2", 35, 10, 1, 1, "F.Cu", "CLK");
    board.add_seg(5, 10, 35, 10, 0.38, "F.Cu", "CLK");
    board.add_rect_zone("In1.Cu", "GND", 0, 0, 40, 20);

    UnifiedAuditOptions options;
    options.board_audit.si.targets.push_back({"CLK", "", false, "", 50.0, 5.0, std::nullopt});
    const AuditSnapshot intact(board, options);
    const auto& before = intact.result.board_audit.si;
    REQUIRE(before.audited_net_count == 1);
    REQUIRE(before.check_reference_planes == CheckStatus::Pass);
    REQUIRE(before.reference_splits.empty());
    CHECK_THAT(intact.html, !ContainsSubstring("no_reference_copper"));

    const auto ground = board.zones;
    board.zones.clear();
    const AuditSnapshot removed(board, options);
    const auto& after = removed.result.board_audit.si;
    CHECK(after.audited_net_count == before.audited_net_count);
    CHECK(after.check_reference_planes == CheckStatus::Fail);
    REQUIRE(after.reference_splits.size() == 1);
    const auto& split = after.reference_splits.front();
    CHECK(split.kind == ReferenceSplitKind::NoReferenceCopper);
    CHECK(split.net_name == "CLK");
    CHECK(split.signal_layer == "F.Cu");
    CHECK(split.reference_layer == "In1.Cu");
    CHECK(split.gap_length_um == Approx(30000.0));
    CHECK(removed.result.verdict.verdict == intact.result.verdict.verdict);
    removed.check_reports("\"kind\":\"no_reference_copper\"", "no_reference_copper");
    board.zones = ground;
    AuditSnapshot(board, options).check_restored(intact);
}

TEST_CASE("board_audit: tighter copper gaps retain the original finding",
          "[board_audit][antipad_sliver_audit][degradation]") {
    UnifiedAuditOptions options;
    SECTION("narrow the gap from a track to a pad of the same net") {
        const auto audit = [&](double gap_um) {
            MiniPcbBuilder board;
            board.add_smd_pad_fp("U1", 10, 10, 1, 1, "F.Cu", "TUNE");
            const double y = 9.4 - gap_um / 1000;
            board.add_seg(9, y, 11, y, 0.2, "F.Cu", "TUNE");
            const AuditSnapshot snap(board, options);
            const auto& findings = snap.result.board_audit.antipad_sliver.same_net_etch_slivers;
            const bool clear = gap_um >= 90;
            REQUIRE(findings.size() == (clear ? 0u : 1u));
            if (!clear) {
                CHECK(findings.front().pair_kind == "track_pad");
                CHECK(findings.front().gap_um == Approx(gap_um));
                CHECK(findings.front().severity == "warning");
            }
            snap.check_reports(clear ? "\"same_net_etch_slivers\":0" : "\"same_net_etch_slivers\":1",
                               clear ? "Same-net etch slivers: 0" : "Same-net etch slivers: 1");
            return snap;
        };
        const auto intact = audit(150);
        CHECK(audit(60).result.verdict.verdict == intact.result.verdict.verdict);
        CHECK(audit(25).result.verdict.verdict == intact.result.verdict.verdict);
        audit(150).check_restored(intact);
    }

    SECTION("merge antipads under a clock trace") {
        const auto audit = [&](double pitch_mm) {
            MiniPcbBuilder board;
            board.add_seg(10, 5, 10, 15, 0.1, "F.Cu", "CLK");
            for (int i = 0; i < 4; ++i) {
                board.add_via(10 + (i - 1.5) * pitch_mm, 10, 0.6, 0.3,
                              "F.Cu", "B.Cu", "SIG_" + std::to_string(i));
            }
            // Let the audit compute the antipad union from the unfilled zone.
            board.extra_nets.push_back("GND");
            board.zones.push_back(R"((zone (net "GND") (net_name "GND") (layer "In1.Cu")
                (connect_pads (clearance 0.2))
                (polygon (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))))");
            const AuditSnapshot snap(board, options);
            const auto& slots = snap.result.board_audit.antipad_sliver.merged_plane_antipad_slots;
            const bool clear = pitch_mm >= 1.2;
            REQUIRE(slots.size() == (clear ? 0u : 1u));
            if (!clear) {
                CHECK(slots.front().hole_count == 4);
                CHECK(slots.front().crossed_nets == std::vector<std::string>{"CLK"});
                CHECK(slots.front().severity == "error");
            }
            snap.check_reports(clear ? "\"merged_plane_antipad_slots\":0" : "\"merged_plane_antipad_slots\":1",
                               clear ? "Merged antipad slots: 0" : "Merged antipad slots: 1");
            return snap;
        };
        const auto intact = audit(1.2);
        const auto merged = audit(0.95);
        const auto tighter = audit(0.85);
        CHECK(merged.result.verdict.verdict == intact.result.verdict.verdict);
        CHECK(tighter.result.verdict.verdict == merged.result.verdict.verdict);
        CHECK(tighter.result.drc_unique_count >= merged.result.drc_unique_count);
        audit(1.2).check_restored(intact);
    }
}

TEST_CASE("board_audit: assembly warning persists as a resistor approaches a large pad",
          "[board_audit][assembly_placement_audit][degradation]") {
    UnifiedAuditOptions options;
    const auto audit = [&](double gap_mm) {
        MiniPcbBuilder board;
        board.add_smd_pad_fp("Q1", 20, 10, 5, 4, "F.Cu", "VIN");
        board.extra_nets.push_back("B");
        board.add_smd_pad_fp("R1", 17 - gap_mm, 10, 1, 1, "F.Cu", "A", "rect", 0,
            R"((pad "2" smd rect (at -1.5 0) (size 1 1) (layers "F.Cu") (net "B")))");
        const AuditSnapshot snap(board, options);
        const auto& report = snap.result.board_audit.assembly_placement;
        const bool clear = gap_mm >= 2.7;
        REQUIRE(report.findings.size() == (clear ? 0u : 1u));
        if (!clear) {
            const auto& heat = report.findings.front();
            CHECK(heat.audit_class == AssemblyAuditClass::SolderHeatNear);
            CHECK(heat.primary_ref == "R1");
            CHECK(heat.secondary_ref == "Q1");
            CHECK(heat.severity == AssemblyAuditSeverity::Warning);
            CHECK(heat.measured_mm == Approx(gap_mm));
        }
        snap.check_reports(clear ? "\"solder_heat_near\":0" : "\"solder_heat_near\":1",
                           clear ? "solder-heat-near=<strong>0" : "solder-heat-near=<strong>1");
        return snap;
    };
    const auto intact = audit(3);
    CHECK(audit(2).result.verdict.verdict == intact.result.verdict.verdict);
    CHECK(audit(1).result.verdict.verdict == intact.result.verdict.verdict);
    audit(3).check_restored(intact);
}

TEST_CASE("board_audit: a narrower filled switch bridge keeps both terminals connected",
          "[board_audit][power_stage_pours][degradation]") {
    BoardAuditOptions options;
    ZoneFamilyMemberSpec sw;
    sw.name = "Bridge";
    sw.net = "SW";
    sw.role = PowerStageRole::SwitchNode;
    sw.layers = {"F.Cu"};
    sw.required_pads = {"Q1-1", "L1-1"};
    sw.min_neck_um = 250;
    ZoneFamilySpec family;
    family.id = "buck";
    family.members.push_back(sw);
    options.zone_families.push_back(family);
    // Only the board JSON serializer publishes the post-refill neck audit.
    const auto audit = [&](double width_mm) {
        MiniPcbBuilder board;
        board.add_smd_pad_fp("Q1", 1, 1, 1, 1, "F.Cu", "SW");
        board.add_smd_pad_fp("L1", 5, 1, 1, 1, "F.Cu", "SW");
        board.add_rect_zone("F.Cu", "SW", 0, 1 - width_mm / 2, 6, 1 + width_mm / 2);
        const auto result = audit_board(read_kicad_pcb(board.build()), nullptr, options);
        const auto& report = result.power_stage_pours;
        REQUIRE(report.members.size() == 1);
        REQUIRE(report.members.front().all_terminals_connected);
        const bool good = width_mm >= 0.25;
        CHECK(report.passed == good);
        REQUIRE(report.findings.size() == (good ? 0u : 1u));
        if (!good) CHECK(report.findings.front().code == PowerStageAuditCode::NeckTooNarrow);
        const auto json = format_board_audit_json(result);
        CHECK((json.find("power_stage.neck_too_narrow") == std::string::npos) == good);
        return std::pair{report.members.front().measured_neck_um, json};
    };
    const auto intact = audit(0.8);
    const auto thin = audit(0.2);
    const auto thinner = audit(0.12);
    CHECK(thin.first < intact.first);
    CHECK(thinner.first < thin.first);
    CHECK(audit(0.8).second == intact.second);
}

TEST_CASE("board_audit: layer changes add vias to the pulsed path of a half bridge",
          "[board_audit][commutation_loop][degradation]") {
    UnifiedAuditOptions options;
    CommutationLoopSpec loop;
    loop.name = "bridge";
    loop.topology = "half_bridge";
    loop.input_cap_ref = "C1";
    loop.high_switch_ref = "Q1";
    loop.low_switch_ref = "Q2";
    loop.supply_net = "VIN";
    loop.switch_net = "SW";
    loop.return_net = "GND";
    options.board_audit.commutation_loops.auto_infer_loops = false;
    options.board_audit.commutation_loops.declared_loops.push_back(loop);

    const auto audit = [&](int pairs) {
        MiniPcbBuilder board;
        board.extra_nets.push_back("GND");
        board.add_smd_pad_fp("C1", 6, 8, 1, 1, "F.Cu", "VIN", "rect", 0,
            R"((pad "2" smd rect (at 0 8) (size 1 1) (layers "F.Cu") (net "GND")))");
        board.add_smd_pad_fp("Q1", 20, 8, 1, 1, "F.Cu", "VIN", "rect", 0,
            R"((pad "2" smd rect (at 0 3) (size 1 1) (layers "F.Cu") (net "SW")))");
        board.add_smd_pad_fp("Q2", 20, 13, 1, 1, "F.Cu", "SW", "rect", 0,
            R"((pad "2" smd rect (at 0 3) (size 1 1) (layers "F.Cu") (net "GND")))");
        board.add_seg(20, 11, 20, 13, 0.6, "F.Cu", "SW");
        board.add_seg(20, 16, 6, 16, 0.6, "F.Cu", "GND");
        // Keep the plan view unchanged. Each excursion adds two through vias.
        double x = 6;
        for (int i = 0; i < pairs; ++i) {
            board.add_seg(x, 8, x + 3, 8, 0.6, "F.Cu", "VIN");
            board.add_via(x + 3, 8, 0.6, 0.3, "F.Cu", "B.Cu", "VIN");
            board.add_seg(x + 3, 8, x + 6, 8, 0.6, "B.Cu", "VIN");
            board.add_via(x + 6, 8, 0.6, 0.3, "F.Cu", "B.Cu", "VIN");
            x += 6;
        }
        board.add_seg(x, 8, 20, 8, 0.6, "F.Cu", "VIN");
        const AuditSnapshot snap(board, options);
        const auto& report = snap.result.board_audit.commutation_loops;
        REQUIRE(report.loops.size() == 1);
        const auto& path = report.loops.front();
        INFO(path.geometry_refusal_reason);
        REQUIRE(path.geometry_ok);
        CHECK(path.pulsed_forward_via_count == 2 * pairs);
        CHECK(path.total_loop_via_count == 2 * pairs);
        CHECK(path.via_transitions.size() == static_cast<std::size_t>(2 * pairs));
        CHECK(report.loops_with_pulsed_vias == (pairs ? 1 : 0));
        CHECK(snap.result.verdict.verdict == BoardVerdict::CompleteClean);
        const auto count = std::to_string(2 * pairs);
        snap.check_reports("\"pulsed_forward_via_count\": " + count, ">" + count + " / 0</td>");
        return snap;
    };
    const auto intact = audit(0);
    const auto one = audit(1);
    const auto two = audit(2);
    const auto via_height_mm = [](const AuditSnapshot& snap) {
        double total = 0.0;
        for (const auto& vt : snap.result.board_audit.commutation_loops.loops.front().via_transitions) {
            total += vt.height_mm;
        }
        return total;
    };
    CHECK(via_height_mm(one) > via_height_mm(intact));
    CHECK(via_height_mm(two) > via_height_mm(one));
    audit(0).check_restored(intact);
}

TEST_CASE("board_audit: whole-board SI audit flags impedance, reference splits, and missing return vias",
          "[board_audit][si]") {
    MiniPcbBuilder bb;
    bb.num_layers = 4;
    bb.h_outer_mm = 0.2104;
    bb.er_outer = 4.6;

    // 1. Single-ended 50 ohm net routed too narrow (0.12 mm => ~82 ohm vs 50 +/- 5 ohm).
    bb.add_smd_pad_fp("U1", 5.0, 10.0, 0.8, 0.8, "F.Cu", "CLK_50");
    bb.add_smd_pad_fp("U2", 35.0, 10.0, 0.8, 0.8, "F.Cu", "CLK_50");
    bb.add_seg(5.0, 10.0, 35.0, 10.0, 0.12, "F.Cu", "CLK_50");

    // 2. Differential pair USB_D+/USB_D- crossing a split on In1.Cu (void from x=18..22 mm)
    //    and transitioning F.Cu -> B.Cu at x=30 without a nearby GND return via.
    bb.add_smd_pad_fp("J1", 5.0, 20.0, 0.6, 0.6, "F.Cu", "USB_D+");
    bb.add_smd_pad_fp("J2", 5.0, 20.4, 0.6, 0.6, "F.Cu", "USB_D-");
    bb.add_seg(5.0, 20.0, 30.0, 20.0, 0.25, "F.Cu", "USB_D+");
    bb.add_seg(5.0, 20.4, 30.0, 20.4, 0.25, "F.Cu", "USB_D-");
    bb.add_via(30.0, 20.0, 0.6, 0.3, "F.Cu", "B.Cu", "USB_D+");
    bb.add_via(30.0, 20.4, 0.6, 0.3, "F.Cu", "B.Cu", "USB_D-");
    bb.add_seg(30.0, 20.0, 40.0, 20.0, 0.25, "B.Cu", "USB_D+");
    bb.add_seg(30.0, 20.4, 40.0, 20.4, 0.25, "B.Cu", "USB_D-");

    // In1.Cu: split GND/VCC under CLK_50 (y=[0..15]: GND [0..18], void [18..22], VCC [22..45]),
    // and continuous GND under USB_D+/USB_D- (y=[16..35]) so a GND via at (30.5, 20.2) contacts GND on both planes.
    bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 18.0, 15.0);
    bb.add_rect_zone("In1.Cu", "VCC", 22.0, 0.0, 45.0, 15.0);
    bb.add_rect_zone("In1.Cu", "GND", 0.0, 16.0, 45.0, 35.0);
    // In2.Cu continuous GND plane, and a far-away GND via at (5, 25) (> 25 mm from transition at 30,20).
    bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 45.0, 35.0);
    bb.add_via(5.0, 25.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");

    const KiCadPcb pcb = read_kicad_pcb(bb.build());

    SiAuditOptions opts;
    opts.targets.push_back({"CLK_50", "", false, "", 50.0, 5.0, std::nullopt});
    opts.auto_discover_diff_pairs = true;
    opts.return_via_max_distance_um = 2500.0;

    const SiAuditReport rep = audit_board_signal_integrity(pcb, nullptr, opts);
    CHECK(rep.audited_net_count == 3);
    CHECK(rep.check_impedance == CheckStatus::Fail);
    CHECK(rep.check_reference_planes == CheckStatus::Fail);
    CHECK(rep.check_return_vias == CheckStatus::Fail);

    // Check exact impedance deviation for CLK_50.
    bool saw_clk_dev = false;
    for (const auto& d : rep.impedance_deviations) {
        if (d.net_name == "CLK_50") {
            saw_clk_dev = true;
            CHECK(d.layer == "F.Cu");
            CHECK(d.measured_ohm > 70.0);
            CHECK(d.deviation_ohm > 20.0);
            CHECK(d.start_um.x == Approx(5000.0));
            CHECK(d.end_um.x == Approx(35000.0));
        }
    }
    CHECK(saw_clk_dev);

    // Check reference void [18..22 mm] and net split GND -> VCC on In1.Cu.
    bool saw_void = false;
    bool saw_net_split = false;
    for (const auto& sp : rep.reference_splits) {
        if (sp.net_name == "CLK_50" && sp.kind == ReferenceSplitKind::PlaneVoid) {
            saw_void = true;
            CHECK(sp.reference_layer == "In1.Cu");
            CHECK(sp.start_um.x == Approx(18000.0).margin(10.0));
            CHECK(sp.end_um.x == Approx(22000.0).margin(10.0));
            CHECK(sp.gap_length_um == Approx(4000.0).margin(10.0));
        }
        if (sp.net_name == "CLK_50" && sp.kind == ReferenceSplitKind::PlaneNetSplit) {
            saw_net_split = true;
            CHECK(sp.ref_net_before == "GND");
            CHECK(sp.ref_net_after == "VCC");
        }
    }
    CHECK(saw_void);
    CHECK(saw_net_split);

    // Check missing return via at (30, 20) and (30, 20.4) in physical stackup order (F.Cu -> B.Cu).
    REQUIRE(rep.return_via_findings.size() == 2);
    CHECK(rep.return_via_findings[0].via_pos_um.x == Approx(30000.0));
    CHECK(rep.return_via_findings[0].from_ref_layer == "In1.Cu");
    CHECK(rep.return_via_findings[0].to_ref_layer == "In2.Cu");
    REQUIRE(rep.return_via_findings[0].nearest_return_via_um.has_value());
    CHECK(*rep.return_via_findings[0].nearest_return_via_um > 25000.0);

    // Adding a nearby GND return via at (30.5, 20.2) resolves return-via check to Pass.
    bb.add_via(30.5, 20.2, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
    const KiCadPcb pcb_fixed_rv = read_kicad_pcb(bb.build());
    const SiAuditReport rep2 = audit_board_signal_integrity(pcb_fixed_rv, nullptr, opts);
    CHECK(rep2.check_return_vias == CheckStatus::Pass);
    CHECK(rep2.return_via_findings.empty());

    // Without stackup, impedance check reports Unavailable cleanly.
    bb.include_stackup = false;
    const KiCadPcb pcb_nostack = read_kicad_pcb(bb.build());
    const SiAuditReport rep3 = audit_board_signal_integrity(pcb_nostack, nullptr, opts);
    CHECK(rep3.check_impedance == CheckStatus::Unavailable);
    CHECK_FALSE(rep3.impedance_unavailable_reasons.empty());

    // Serialize full report with SI findings (deviations, splits, return vias) + missing stackup.
    BoardAuditOptions full_opts;
    full_opts.si = opts;
    full_opts.si.audit_all_signal_nets_for_ref_and_return = true;
    const BoardAuditReport full_rep = audit_board(pcb, nullptr, full_opts);
    const std::string full_json = format_board_audit_json(full_rep);
    CHECK_THAT(full_json, ContainsSubstring("\"plane_void\""));
    CHECK_THAT(full_json, ContainsSubstring("\"plane_net_split\""));
    CHECK_THAT(full_json, ContainsSubstring("\"impedance_deviations\""));
    CHECK_THAT(full_json, ContainsSubstring("\"return_via_findings\""));

    UnifiedAuditResult unified;
    unified.board_audit = full_rep;
    const auto html = render_unified_audit_html(unified);
    CHECK_THAT(html, ContainsSubstring("<h3>Impedance Deviations</h3>"));
    CHECK_THAT(html, ContainsSubstring("<h3>Return-Via Proximity</h3>"));
    CHECK_THAT(html, ContainsSubstring("<td>plane_void</td>"));
    CHECK_THAT(html, ContainsSubstring("<td>plane_net_split</td>"));

    // Power layer with zero filled polygons -> NoReferenceCopper, plus zero return vias and net-class target.
    MiniPcbBuilder bb_nocu;
    bb_nocu.num_layers = 4;
    bb_nocu.add_smd_pad_fp("U1", 5.0, 10.0, 0.8, 0.8, "F.Cu", "HS_SIG");
    bb_nocu.add_seg(5.0, 10.0, 15.0, 10.0, 0.12, "F.Cu", "HS_SIG");
    bb_nocu.add_via(15.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "HS_SIG");
    bb_nocu.add_seg(15.0, 10.0, 25.0, 10.0, 0.12, "B.Cu", "HS_SIG");
    const KiCadPcb pcb_nocu = read_kicad_pcb(bb_nocu.build());

    KiCadDesignRules rules;
    KiCadNetClass nc;
    nc.name = "HighSpeed50";
    rules.net_classes.push_back(nc);
    rules.netclass_assignments.push_back({"HS_SIG", {"HighSpeed50"}});

    SiAuditOptions cls_opts;
    cls_opts.targets.push_back({"", "HighSpeed*", false, "", 50.0, 5.0, std::nullopt});
    const SiAuditReport rep_nocu = audit_board_signal_integrity(pcb_nocu, &rules, cls_opts);
    CHECK(rep_nocu.check_reference_planes == CheckStatus::Fail);
    REQUIRE_FALSE(rep_nocu.reference_splits.empty());
    CHECK(rep_nocu.reference_splits[0].kind == ReferenceSplitKind::NoReferenceCopper);
    REQUIRE(rep_nocu.return_via_findings.size() == 1);
    CHECK_FALSE(rep_nocu.return_via_findings[0].nearest_return_via_um.has_value());
    unified.board_audit.si = rep_nocu;
    CHECK_THAT(format_unified_audit_json(unified), ContainsSubstring(R"("kind":"no_reference_copper")"));
    CHECK_THAT(render_unified_audit_html(unified), ContainsSubstring("<td>no_reference_copper</td>"));
}

// ===========================================================================
// 3. Manufacturing & Hygiene Audit (all 10 classes) + Safe Repairs
// ===========================================================================

TEST_CASE("board_audit: generated via mask openings follow KiCad tenting on each face",
          "[board_audit][via_protection]") {
    // The two tracks are 150 um from the via copper. The 100 um mask margin leaves
    // only 50 um on an open face, below the 100 um mask clearance.
    auto check = [](const std::string& setup, const std::string& via, bool open_f, bool open_b) {
        CAPTURE(setup, via);
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        bb.include_stackup = false;
        bb.add_seg(9, 10.55, 11, 10.55, 0.2, "F.Cu", "A");
        bb.add_seg(9, 10.55, 11, 10.55, 0.2, "B.Cu", "A");
        bb.add_via(10, 10, 0.6, 0.3, "F.Cu", "B.Cu", "B");
        bb.vias.front().insert(bb.vias.front().rfind(')'), " (solder_mask_margin 0.1) " + via);
        auto text = bb.build();
        if (!setup.empty()) text.insert(text.find("(net 0"), "(setup " + setup + ")\n");
        const auto report = audit_board_hygiene(read_kicad_pcb(text));
        std::vector<std::string> layers;
        for (const auto& f : report.findings) {
            if (f.kind != HygieneKind::SolderMaskHazard) continue;
            CHECK(f.reference == "via#0");
            REQUIRE(f.measured_value.has_value());
            CHECK(*f.measured_value == Approx(50.0));
            layers.push_back(f.layer);
        }
        CHECK(std::count(layers.begin(), layers.end(), "F.Mask") == (open_f ? 1 : 0));
        CHECK(std::count(layers.begin(), layers.end(), "B.Mask") == (open_b ? 1 : 0));
    };
    check("", "", false, false);
    check("(tenting none)", "", true, true);
    check("(tenting front)", "", false, true);
    check("(tenting back)", "", true, false);
    check("(tenting none) (pcbplotparams (viasonmask no))", "", false, false);
    check("(tenting front back) (pcbplotparams (viasonmask yes))", "", true, true);
    check("(pcbplotparams (viasonmask yes)) (tenting back)", "", true, false);
    check("", "(tenting (front no) (back none))", true, false);
    check("(tenting none)", "(tenting (front yes) (back none))", false, true);
    check("(tenting front)", "(tenting (front no) (back yes))", true, false);
}

TEST_CASE("board_audit: hygiene audit detects the original 10 hazard classes with exact coordinates",
          "[board_audit][hygiene]") {
    MiniPcbBuilder bb;
    bb.num_layers = 4;

    // 1. Orphan stub on NET_STUB: main track (10,10)->(20,10) between pads + stub (15,10)->(15,13).
    bb.add_smd_pad_fp("R1", 10.0, 10.0, 0.8, 0.8, "F.Cu", "NET_STUB");
    bb.add_smd_pad_fp("R2", 20.0, 10.0, 0.8, 0.8, "F.Cu", "NET_STUB");
    bb.add_seg(10.0, 10.0, 15.0, 10.0, 0.25, "F.Cu", "NET_STUB");
    bb.add_seg(15.0, 10.0, 20.0, 10.0, 0.25, "F.Cu", "NET_STUB");
    bb.add_seg(15.0, 10.0, 15.0, 13.0, 0.25, "F.Cu", "NET_STUB");  // orphan stub tip at (15, 13)

    // 2. Redundant loop on NET_LOOP: square (30,10)-(34,10)-(34,14)-(30,14)-(30,10).
    bb.add_smd_pad_fp("R3", 30.0, 10.0, 0.8, 0.8, "F.Cu", "NET_LOOP");
    bb.add_smd_pad_fp("R4", 34.0, 14.0, 0.8, 0.8, "F.Cu", "NET_LOOP");
    bb.add_seg(30.0, 10.0, 34.0, 10.0, 0.25, "F.Cu", "NET_LOOP");
    bb.add_seg(34.0, 10.0, 34.0, 14.0, 0.25, "F.Cu", "NET_LOOP");
    bb.add_seg(34.0, 14.0, 30.0, 14.0, 0.25, "F.Cu", "NET_LOOP");
    bb.add_seg(30.0, 14.0, 30.0, 10.0, 0.25, "F.Cu", "NET_LOOP");

    // 3. Acute-angle acid trap (45 deg V-corner) on NET_ACUTE at (50, 10).
    bb.add_smd_pad_fp("R5", 45.0, 10.0, 0.8, 0.8, "F.Cu", "NET_ACUTE");
    bb.add_smd_pad_fp("R6", 46.0, 14.0, 0.8, 0.8, "F.Cu", "NET_ACUTE");
    bb.add_seg(45.0, 10.0, 50.0, 10.0, 0.25, "F.Cu", "NET_ACUTE");
    bb.add_seg(50.0, 10.0, 46.0, 14.0, 0.25, "F.Cu", "NET_ACUTE");  // 45 deg acute interior angle!

    // 4. Soft/sliver joint + micro-segment on NET_SLIVER.
    bb.add_smd_pad_fp("R7", 10.0, 25.0, 0.8, 0.8, "F.Cu", "NET_SLIVER");
    bb.add_smd_pad_fp("R8", 16.0, 25.0, 0.8, 0.8, "F.Cu", "NET_SLIVER");
    bb.add_seg(10.0, 25.0, 13.0, 25.0, 0.25, "F.Cu", "NET_SLIVER");
    bb.add_seg(13.0, 25.0, 13.02, 25.0, 0.25, "F.Cu", "NET_SLIVER");   // 20 um micro-segment
    bb.add_seg(13.02, 25.0, 16.0, 25.0, 0.25, "F.Cu", "NET_SLIVER");
    bb.add_seg(12.0, 25.025, 12.0, 27.0, 0.25, "F.Cu", "NET_SLIVER");  // 25 um near-miss sliver

    // 5. Dangling via on NET_DVIA (touches only F.Cu track, nothing on other layers).
    bb.add_smd_pad_fp("R9", 25.0, 25.0, 0.8, 0.8, "F.Cu", "NET_DVIA");
    bb.add_seg(25.0, 25.0, 28.0, 25.0, 0.25, "F.Cu", "NET_DVIA");
    bb.add_via(28.0, 25.0, 0.6, 0.3, "F.Cu", "B.Cu", "NET_DVIA");

    // 6. Long off-grid / non-octilinear segment on NET_OFFGRID (20 deg angle, > 2 mm).
    bb.add_smd_pad_fp("R10", 35.0, 25.0, 0.8, 0.8, "F.Cu", "NET_OFFGRID");
    bb.add_smd_pad_fp("R11", 39.0, 26.5, 0.8, 0.8, "F.Cu", "NET_OFFGRID");
    bb.add_seg(35.0, 25.0, 39.0, 26.5, 0.25, "F.Cu", "NET_OFFGRID");

    // 7. Awkward pad entry on fine-pitch rectangular SMD pad U10 (0.3 x 1.2 mm) at 45 deg.
    bb.add_smd_pad_fp("U10", 50.0, 25.0, 0.3, 1.2, "F.Cu", "NET_PADENTRY", "rect", 0.0);
    bb.add_smd_pad_fp("U11", 53.0, 28.0, 0.8, 0.8, "F.Cu", "NET_PADENTRY");
    bb.add_seg(50.0, 25.0, 53.0, 28.0, 0.15, "F.Cu", "NET_PADENTRY");  // 45 deg diagonal exit!

    // 8. Mounting-hole clearance hazard: NPTH 3.2 mm drill at (70, 10), track passes at y=11.8 (0.075 mm gap < 0.5 mm).
    bb.add_th_pad_fp("MH1", 70.0, 10.0, 3.2, 3.2, "", "np_thru_hole", "MountingHole:MountingHole_3.2mm");
    bb.add_smd_pad_fp("R12", 65.0, 11.8, 0.8, 0.8, "F.Cu", "NET_MH");
    bb.add_smd_pad_fp("R13", 75.0, 11.8, 0.8, 0.8, "F.Cu", "NET_MH");
    bb.add_seg(65.0, 11.8, 75.0, 11.8, 0.25, "F.Cu", "NET_MH");

    // 9. Solder-mask opening hazard: solid F.Mask logo rect at (65..75, 24..26) bridging two nets.
    bb.graphics.push_back("\t(gr_rect (start 65 24) (end 75 26) (stroke (width 0.1)) (fill solid) (layer \"F.Mask\"))\n");
    bb.add_smd_pad_fp("R14", 63.0, 24.5, 0.6, 0.6, "F.Cu", "NET_MASK_A");
    bb.add_smd_pad_fp("R15", 77.0, 24.5, 0.6, 0.6, "F.Cu", "NET_MASK_A");
    bb.add_seg(63.0, 24.5, 77.0, 24.5, 0.25, "F.Cu", "NET_MASK_A");
    bb.add_smd_pad_fp("R16", 63.0, 25.5, 0.6, 0.6, "F.Cu", "NET_MASK_B");
    bb.add_smd_pad_fp("R17", 77.0, 25.5, 0.6, 0.6, "F.Cu", "NET_MASK_B");
    bb.add_seg(63.0, 25.5, 77.0, 25.5, 0.25, "F.Cu", "NET_MASK_B");

    // 10. Silkscreen hazard: F.SilkS line crossing right over pad U20.1 at (85, 10).
    bb.add_smd_pad_fp("U20", 85.0, 10.0, 1.0, 1.0, "F.Cu", "NET_SILK");
    bb.graphics.push_back("\t(gr_line (start 83 10) (end 87 10) (stroke (width 0.15)) (layer \"F.SilkS\"))\n");

    // 11. Extra edge cases: acute T-junction, via-to-MH hazard, single-net mask exposure, off-grid endpoints,
    //     TH-pad 3D loop bridge, and zone-anchored stub/via.
    bb.add_smd_pad_fp("T1", 10.0, 40.0, 0.8, 0.8, "F.Cu", "NET_TJUNCT");
    bb.add_smd_pad_fp("T2", 20.0, 40.0, 0.8, 0.8, "F.Cu", "NET_TJUNCT");
    bb.add_smd_pad_fp("T3", 17.0, 42.0, 0.8, 0.8, "F.Cu", "NET_TJUNCT");
    bb.add_seg(10.0, 40.0, 20.0, 40.0, 0.25, "F.Cu", "NET_TJUNCT");
    bb.add_seg(15.0, 40.0, 17.0, 42.0, 0.25, "F.Cu", "NET_TJUNCT");  // 45 deg acute T-junction on interior!

    bb.add_via(70.0, 12.0, 0.6, 0.3, "F.Cu", "B.Cu", "NET_MH");  // via near MH1 (edge dist 0.1 mm < 0.6 mm)
    bb.graphics.push_back("\t(gr_rect (start 82 24) (end 86 26) (stroke (width 0.1)) (fill solid) (layer \"F.Mask\"))\n");
    bb.add_seg(80.0, 25.0, 88.0, 25.0, 0.25, "F.Cu", "NET_MASK_SINGLE");  // single-net mask exposure

    bb.add_seg(30.017, 40.013, 35.017, 40.013, 0.25, "F.Cu", "NET_OFFGRID_PT");  // octilinear but off 50um grid

    // TH-pad bridging F.Cu & B.Cu into a redundant loop, plus zone-anchored via/stub.
    bb.add_th_pad_fp("P1", 50.0, 40.0, 1.2, 0.6, "NET_THLOOP");
    bb.add_th_pad_fp("P2", 55.0, 40.0, 1.2, 0.6, "NET_THLOOP");
    bb.add_seg(50.0, 40.0, 55.0, 40.0, 0.25, "F.Cu", "NET_THLOOP");
    bb.add_seg(50.0, 40.0, 55.0, 40.0, 0.25, "B.Cu", "NET_THLOOP");

    bb.add_rect_zone("In1.Cu", "GND_Z", 60.0, 35.0, 75.0, 45.0);
    bb.add_seg(62.0, 40.0, 68.0, 40.0, 0.25, "In1.Cu", "GND_Z");  // both ends inside GND_Z zone => NOT stub
    bb.add_via(65.0, 40.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND_Z");    // hits F.Cu? no, only In1.Cu (1 layer)
    bb.add_seg(65.0, 40.0, 70.0, 40.0, 0.25, "F.Cu", "GND_Z");    // now via touches F.Cu + In1.Cu zone => 2 layers!

    KiCadDesignRules mh_rules;
    mh_rules.board_rules.min_hole_clearance_um = 600.0;

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    const HygieneAuditReport rep = audit_board_hygiene(pcb, &mh_rules);

    CHECK(rep.counts.orphan_stubs >= 1);
    CHECK(rep.counts.redundant_loops == 2);
    CHECK(rep.counts.acute_acid_traps == 2);
    CHECK(rep.counts.soft_sliver_joints >= 2);
    CHECK(rep.counts.dangling_vias == 2);  // NET_DVIA + NET_MH via (GND_Z via touches F.Cu + In1.Cu zone!)
    CHECK(rep.counts.long_off_grid_segments >= 2);
    CHECK(rep.counts.awkward_pad_entries >= 1);
    CHECK(rep.counts.mounting_hole_hazards == 2);  // track + via near MH1
    CHECK(rep.counts.solder_mask_hazards == 3);    // 2 bridge + 1 single-net
    CHECK(rep.counts.silkscreen_hazards == 1);

    // Format JSON including all hygiene findings to exercise all HygieneKind strings & serializer paths.
    BoardAuditReport hrep;
    hrep.hygiene = rep;
    const std::string hjson = format_board_audit_json(hrep);
    CHECK_THAT(hjson, ContainsSubstring("\"mounting_hole_clearance\""));
    CHECK_THAT(hjson, ContainsSubstring("\"solder_mask_hazard\""));
    CHECK_THAT(hjson, ContainsSubstring("\"silkscreen_hazard\""));

    UnifiedAuditResult unified;
    unified.board_audit = hrep;
    const auto html = render_unified_audit_html(unified);
    const auto json = format_unified_audit_json(unified);
    for (const std::string kind : {"orphan_stub", "redundant_loop", "acute_acid_trap", "soft_sliver_joint",
                                   "dangling_via", "long_off_grid_segment", "awkward_pad_entry",
                                   "mounting_hole_clearance", "solder_mask_hazard", "silkscreen_hazard"}) {
        CAPTURE(kind);
        const auto field = "\"kind\":\"" + kind + "\"";
        CHECK_THAT(hjson, ContainsSubstring(field));
        CHECK_THAT(json, ContainsSubstring(field));
        CHECK_THAT(html, ContainsSubstring("<td><code>" + kind + "</code></td>"));
    }

    // Spot-check exact coordinates of key findings.
    auto find_kind = [&](HygieneKind k, const std::string& net) -> const HygieneFinding* {
        for (const auto& f : rep.findings) {
            if (f.kind == k && (net.empty() || f.net_name == net)) return &f;
        }
        return nullptr;
    };

    const auto* stub_f = find_kind(HygieneKind::OrphanStub, "NET_STUB");
    REQUIRE(stub_f != nullptr);
    CHECK(stub_f->pos_um.x == Approx(15000.0));
    CHECK(stub_f->pos_um.y == Approx(13000.0));

    const auto* acute_f = find_kind(HygieneKind::AcuteAcidTrap, "NET_ACUTE");
    REQUIRE(acute_f != nullptr);
    CHECK(acute_f->pos_um.x == Approx(50000.0));
    CHECK(acute_f->pos_um.y == Approx(10000.0));
    CHECK(*acute_f->measured_value == Approx(45.0).margin(0.5));

    const auto* dvia_f = find_kind(HygieneKind::DanglingVia, "NET_DVIA");
    REQUIRE(dvia_f != nullptr);
    CHECK(dvia_f->pos_um.x == Approx(28000.0));
    CHECK(dvia_f->pos_um.y == Approx(25000.0));

    const auto* mask_f = find_kind(HygieneKind::SolderMaskHazard, "NET_MASK_A");
    REQUIRE(mask_f != nullptr);
    CHECK_THAT(mask_f->reason, ContainsSubstring("bridge"));

    const auto* silk_f = find_kind(HygieneKind::SilkscreenHazard, "NET_SILK");
    REQUIRE(silk_f != nullptr);
    CHECK(silk_f->pos_um.x == Approx(85000.0));
    CHECK(silk_f->pos_um.y == Approx(10000.0));
}

TEST_CASE("board_audit: safe hygiene repairs prune stubs and dangling vias while preserving connectivity",
          "[board_audit][hygiene][repair]") {
    MiniPcbBuilder bb;
    bb.num_layers = 4;

    // Two connected pads on NET_A with a 2-segment cascading stub and a locked stub.
    bb.add_smd_pad_fp("U1", 10.0, 10.0, 0.8, 0.8, "F.Cu", "NET_A");
    bb.add_smd_pad_fp("U2", 20.0, 10.0, 0.8, 0.8, "F.Cu", "NET_A");
    bb.add_seg(10.0, 10.0, 15.0, 10.0, 0.25, "F.Cu", "NET_A");
    bb.add_seg(15.0, 10.0, 20.0, 10.0, 0.25, "F.Cu", "NET_A");
    bb.add_seg(15.0, 10.0, 15.0, 13.0, 0.25, "F.Cu", "NET_A");  // stub parent
    bb.add_seg(15.0, 13.0, 17.0, 13.0, 0.25, "F.Cu", "NET_A");  // stub tip
    bb.add_seg(15.0, 10.0, 15.0, 7.0, 0.25, "F.Cu", "NET_A", true);  // locked stub (must stay)

    // Unlocked dangling via (must be removed) + locked dangling via (must stay) + functional via + zone-connected net.
    bb.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "NET_A");         // unlocked dangling
    bb.add_via(10.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "NET_A", true);   // locked dangling (must stay)
    bb.add_smd_pad_fp("U3", 30.0, 10.0, 0.8, 0.8, "F.Cu", "NET_B");
    bb.add_smd_pad_fp("U4", 35.0, 10.0, 0.8, 0.8, "B.Cu", "NET_B");
    bb.add_seg(30.0, 10.0, 32.5, 10.0, 0.25, "F.Cu", "NET_B");
    bb.add_via(32.5, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "NET_B");         // needed for U3-U4!
    bb.add_seg(32.5, 10.0, 35.0, 10.0, 0.25, "B.Cu", "NET_B");

    bb.add_smd_pad_fp("Z1", 40.0, 10.0, 0.8, 0.8, "F.Cu", "GND_Z");
    bb.add_smd_pad_fp("Z2", 45.0, 10.0, 0.8, 0.8, "F.Cu", "GND_Z");
    bb.add_rect_zone("In1.Cu", "GND_Z", 38.0, 8.0, 48.0, 12.0);
    bb.add_via(40.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND_Z");
    bb.add_via(45.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND_Z");
    bb.add_seg(40.0, 10.0, 42.0, 10.0, 0.25, "In1.Cu", "GND_Z");  // ends inside zone

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    const HygieneRepairResult res = apply_safe_hygiene_repairs(pcb);

    CHECK(res.connectivity_preserved);
    CHECK(res.removed_stub_segments == 2);
    CHECK(res.removed_dangling_vias == 1);
    CHECK(res.skipped_locked_elements == 2);
    REQUIRE_FALSE(res.repaired_pcb_text.empty());

    // Re-parse repaired board and verify only the locked stub & locked via remain, while NET_B & GND_Z stayed intact.
    const KiCadPcb repaired = read_kicad_pcb(res.repaired_pcb_text);
    CHECK(repaired.segments.size() == pcb.segments.size() - 2);
    CHECK(repaired.vias.size() == 4);
    const HygieneAuditReport after = audit_board_hygiene(repaired);
    CHECK(after.counts.dangling_vias == 1);  // only the locked dangling via
    CHECK(after.counts.orphan_stubs == 1);   // only the locked stub
}

// ===========================================================================
// 4. ImprovementGate, Single Designer Verdict & Deterministic JSON
// ===========================================================================

TEST_CASE("board_audit: ImprovementGate accepts improvements and rolls back regressions cleanly",
          "[board_audit][gate]") {
    struct ToyState {
        int drc = 0;
        int unrouted = 0;
        double objective = 100.0;
        std::string tag = "initial";
    };

    auto grade = [](const ToyState& s) {
        BoardGrade g;
        g.drc_violations = s.drc;
        g.unrouted_connections = s.unrouted;
        g.objective_score = s.objective;
        return g;
    };

    ToyState st;
    ImprovementGate gate;

    // 1. Improving objective -> accepted.
    const auto r1 = gate.run_step("pull_tight", st,
                                  [](ToyState& s) { s.objective = 85.0; s.tag = "pulled"; }, grade);
    CHECK(r1.accepted);
    CHECK_FALSE(r1.rolled_back);
    CHECK(st.tag == "pulled");
    CHECK(st.objective == Approx(85.0));

    // 2. Added DRC violation -> rolled back even if objective drops drastically.
    const auto r2 = gate.run_step("bad_drc_pass", st,
                                  [](ToyState& s) { s.drc = 1; s.objective = 10.0; s.tag = "broken"; }, grade);
    CHECK_FALSE(r2.accepted);
    CHECK(r2.rolled_back);
    CHECK_THAT(r2.reason, ContainsSubstring("drc_violations increased"));
    CHECK(st.tag == "pulled");
    CHECK(st.drc == 0);

    // 3. Lost connection -> rolled back.
    const auto r3 = gate.run_step("lost_conn_pass", st,
                                  [](ToyState& s) { s.unrouted = 1; s.objective = 20.0; s.tag = "dropped"; }, grade);
    CHECK_FALSE(r3.accepted);
    CHECK(r3.rolled_back);
    CHECK_THAT(r3.reason, ContainsSubstring("unrouted_connections increased"));
    CHECK(st.tag == "pulled");

    // 4. Worse objective -> rolled back.
    const auto r4 = gate.run_step("worse_obj_pass", st,
                                  [](ToyState& s) { s.objective = 95.0; s.tag = "worse"; }, grade);
    CHECK_FALSE(r4.accepted);
    CHECK(r4.rolled_back);
    CHECK_THAT(r4.reason, ContainsSubstring("objective_score worsened"));
    CHECK(st.tag == "pulled");

    // 5. Equal objective rejected under default policy, accepted under allow_equal_objective.
    const auto r5 = gate.run_step("noop_pass", st, [](ToyState& s) { s.tag = "same"; }, grade);
    CHECK_FALSE(r5.accepted);
    CHECK(r5.rolled_back);
    CHECK(st.tag == "pulled");

    CHECK(gate.history().size() == 5);

    ImprovementGate permissive(GatePolicy{true, 1e-9});
    const auto r6 = permissive.run_step("equal_ok", st, [](ToyState& s) { s.tag = "same_ok"; }, grade);
    CHECK(r6.accepted);
    CHECK(st.tag == "same_ok");

    // 6. DRC reduction accepted when unrouted does not increase, rejected if unrouted increases.
    ToyState st_drc{2, 1, 50.0, "dirty"};
    const auto r7 = gate.run_step("fix_drc_drop_conn", st_drc,
                                  [](ToyState& s) { s.drc = 0; s.unrouted = 2; }, grade);
    CHECK_FALSE(r7.accepted);
    CHECK(r7.rolled_back);
    CHECK(st_drc.drc == 2);

    const auto r8 = gate.run_step("fix_drc_clean", st_drc,
                                  [](ToyState& s) { s.drc = 0; s.objective = 99.0; }, grade);
    CHECK(r8.accepted);
    CHECK(st_drc.drc == 0);

    // 7. Unrouted reduction accepted.
    const auto r9 = gate.run_step("route_last", st_drc,
                                  [](ToyState& s) { s.unrouted = 0; s.objective = 120.0; }, grade);
    CHECK(r9.accepted);
    CHECK(st_drc.unrouted == 0);
}

TEST_CASE("board_audit: single designer verdict classifies all 4 states and deterministic JSON matches",
          "[board_audit][verdict][json]") {
    // 1. CompleteClean
    BoardVerdictInput in;
    in.total_connections = 50;
    in.routed_connections = 50;
    in.drc_violations = 0;
    const auto v_clean = classify_board_verdict(in);
    CHECK(v_clean.verdict == BoardVerdict::CompleteClean);
    CHECK(v_clean.verdict_name == "complete-clean");
    CHECK(v_clean.exit_code == 0);

    // 2. CompleteEscalated (default exit 0 vs strict exit 2; with & without escalated_nets)
    in.used_fab_floor_escalation = true;
    CHECK(classify_board_verdict(in).verdict == BoardVerdict::Incomplete);
    in.rule_checks.requested = FabTier::Advanced;
    in.rule_checks.original_kicad_violations = 1;
    CHECK(classify_board_verdict(in).verdict == BoardVerdict::DrcFailed);
    in.rule_checks.original_kicad_violations = 0;
    const auto v_esc_flag_only = classify_board_verdict(in);
    CHECK(v_esc_flag_only.verdict == BoardVerdict::CompleteEscalated);
    CHECK(v_esc_flag_only.exit_code == 0);

    in.escalated_nets = {"DDR_D0", "DDR_D1"};
    const auto v_esc_default = classify_board_verdict(in);
    CHECK(v_esc_default.verdict == BoardVerdict::CompleteEscalated);
    CHECK(v_esc_default.rule_checks.escalated_nets == in.escalated_nets);
    CHECK(v_esc_default.verdict_name == "complete-escalated");
    CHECK(v_esc_default.exit_code == 0);

    in.strict_escalation_exit = true;
    const auto v_esc_strict = classify_board_verdict(in);
    CHECK(v_esc_strict.verdict == BoardVerdict::CompleteEscalated);
    CHECK(v_esc_strict.exit_code == 2);

    // 3. Incomplete (including connections_not_attempted)
    in.routed_connections = 48;
    in.unrouted_connections = 2;
    in.connections_not_attempted = 1;
    const auto v_inc = classify_board_verdict(in);
    CHECK(v_inc.verdict == BoardVerdict::Incomplete);
    CHECK(v_inc.verdict_name == "incomplete");
    CHECK(v_inc.exit_code == 1);
    CHECK(v_inc.reasons.size() == 2);

    // 4. DrcFailed (takes precedence over unrouted & escalated)
    in.drc_violations = 3;
    const auto v_drc = classify_board_verdict(in);
    CHECK(v_drc.verdict == BoardVerdict::DrcFailed);
    CHECK(v_drc.verdict_name == "drc-failed");
    CHECK(v_drc.exit_code == 2);

    // Full board audit + deterministic JSON equality.
    MiniPcbBuilder bb;
    bb.add_smd_pad_fp("U1", 10.0, 10.0, 0.8, 0.8, "F.Cu", "SIG");
    bb.add_smd_pad_fp("U2", 20.0, 10.0, 0.8, 0.8, "F.Cu", "SIG");
    bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.38, "F.Cu", "SIG");
    bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0);
    const KiCadPcb pcb = read_kicad_pcb(bb.build());

    BoardAuditOptions opts;
    opts.impedance_request.target_z0_ohm = 50.0;
    opts.impedance_request.target_zdiff_ohm = 100.0;
    opts.impedance_request.diff_gap_um = 150.0;
    opts.si.targets.push_back({"SIG", "", false, "", 50.0, 5.0, std::nullopt});
    auto& input = opts.verdict_input.emplace();
    input.total_connections = input.routed_connections = 1;

    BoardAuditReport rep1 = audit_board(pcb, nullptr, opts);
    BoardAuditReport rep2 = audit_board(pcb, nullptr, opts);
    CHECK(compute_board_objective(pcb, &rep1.si, &rep1.hygiene) > 0.0);

    // Attach a gate record to exercise gate_history serialization.
    ImprovementGate gate;
    BoardGrade before, after;
    before.objective_score = 100.0;
    after.objective_score = 80.0;
    gate.evaluate("hygiene_cleanup", before, after);
    rep1.gate_history = gate.history();
    rep2.gate_history = gate.history();

    const std::string j1 = format_board_audit_json(rep1);
    const std::string j2 = format_board_audit_json(rep2);
    CHECK(j1 == j2);
    CHECK_THAT(j1, ContainsSubstring("\"schema_version\": 1"));
    CHECK_THAT(j1, ContainsSubstring("\"read_only\": true"));
    CHECK_THAT(j1, ContainsSubstring("\"complete-clean\""));
    CHECK_THAT(j1, ContainsSubstring("\"hammerstad_jensen_1980_microstrip\""));
    CHECK_THAT(j1, ContainsSubstring("\"hygiene_cleanup\""));
}

// ===========================================================================
// 5. Real Corpus Read-Only Smoke Test
// ===========================================================================

TEST_CASE("board_audit: read-only smoke audit on real KRT corpus boards is deterministic",
          "[board_audit][corpus]") {
    const std::vector<std::string> board_names = {
        "haasoscope_pro_max_test.kicad_pcb",
        "ulx3s.kicad_pcb",
        "glasgow_revC.kicad_pcb",
        "fb_t2q_human.kicad_pcb",
        "flat_hierarchy.kicad_pcb",
        "lvds_converter_dualclk.kicad_pcb",
    };

    const fs::path corpus_dir = fs::path(KR_SOURCE_DIR) / "bench" / "corpus" / "krt";
    int checked = 0;
    for (const auto& name : board_names) {
        const fs::path p = corpus_dir / name;
        if (!fs::exists(p)) continue;
        ++checked;

        const KiCadPcb pcb = read_kicad_pcb_file(p.string());
        BoardAuditOptions opts;
        opts.impedance_request.target_z0_ohm = 50.0;
        opts.impedance_request.target_zdiff_ohm = 100.0;
        opts.impedance_request.diff_gap_um = 150.0;
        opts.si.auto_discover_diff_pairs = true;

        const BoardAuditReport r1 = audit_board(pcb, nullptr, opts);
        const BoardAuditReport r2 = audit_board(pcb, nullptr, opts);
        const std::string j1 = format_board_audit_json(r1);
        const std::string j2 = format_board_audit_json(r2);

        INFO("Corpus board: " << name);
        CHECK(j1 == j2);
        CHECK_FALSE(r1.stackup_impedances.empty());
        CHECK(r1.read_only);
    }
    REQUIRE(checked >= 1);
}

// ===========================================================================
// 6. PR #216 Review Regressions (all 9 Copilot findings)
// ===========================================================================

TEST_CASE("board_audit: PR #216 review regressions cover all 9 findings",
          "[board_audit][regression]") {
    SECTION("1. Return via must match reference net and contact copper on both reference layers") {
        // Two GND planes (In1.Cu and In2.Cu); F.Cu -> B.Cu signal transition at (20, 10).
        // Case A: nearby VCC via does NOT satisfy GND-to-GND return path.
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_smd_pad_fp("U1", 10.0, 10.0, 0.8, 0.8, "F.Cu", "SIG_RV");
        bb.add_smd_pad_fp("U2", 30.0, 10.0, 0.8, 0.8, "B.Cu", "SIG_RV");
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.37, "F.Cu", "SIG_RV");
        bb.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "SIG_RV");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.37, "B.Cu", "SIG_RV");
        // In1.Cu has GND everywhere EXCEPT a 0.9 mm antipad gap [20.25..21.15] around (20.7, 10.0)
        // so a 0.6 mm GND via at (20.7, 10.0) (copper [20.4..21.0]) sits cleanly inside an antipad!
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 20.25, 20.0);
        bb.add_rect_zone("In1.Cu", "GND", 21.15, 0.0, 40.0, 20.0);
        bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 40.0, 20.0);
        bb.add_via(20.2, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "VCC");   // wrong reference net!
        bb.add_via(20.7, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");   // inside In1.Cu void/antipad!

        SiAuditOptions opts;
        opts.targets.push_back({"SIG_RV", "", false, "", 50.0, 5.0, std::nullopt});
        opts.return_via_max_distance_um = 2500.0;

        const KiCadPcb pcb_fail = read_kicad_pcb(bb.build());
        const SiAuditReport r_fail = audit_board_signal_integrity(pcb_fail, nullptr, opts);
        CHECK(r_fail.check_return_vias == CheckStatus::Fail);
        REQUIRE(r_fail.return_via_findings.size() == 1);
        CHECK_FALSE(r_fail.return_via_findings[0].nearest_return_via_um.has_value());

        // Case B: placing a GND via at (19.5, 10.0) contacts GND copper on BOTH In1.Cu and In2.Cu -> Pass.
        bb.add_via(19.5, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
        const KiCadPcb pcb_pass = read_kicad_pcb(bb.build());
        const SiAuditReport r_pass = audit_board_signal_integrity(pcb_pass, nullptr, opts);
        CHECK(r_pass.check_return_vias == CheckStatus::Pass);
        CHECK(r_pass.return_via_findings.empty());

        // Case C: mismatched reference nets (GND on In1.Cu vs VCC on In2.Cu) -> Fail even with GND via.
        MiniPcbBuilder bb_split;
        bb_split.num_layers = 4;
        bb_split.add_seg(10.0, 10.0, 20.0, 10.0, 0.37, "F.Cu", "SIG_SPLIT");
        bb_split.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "SIG_SPLIT");
        bb_split.add_seg(20.0, 10.0, 30.0, 10.0, 0.37, "B.Cu", "SIG_SPLIT");
        bb_split.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 40.0, 20.0);
        bb_split.add_rect_zone("In2.Cu", "VCC", 0.0, 0.0, 40.0, 20.0);
        bb_split.add_via(19.5, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
        SiAuditOptions opts_split;
        opts_split.targets.push_back({"SIG_SPLIT", "", false, "", 50.0, 5.0, std::nullopt});
        const SiAuditReport r_split =
            audit_board_signal_integrity(read_kicad_pcb(bb_split.build()), nullptr, opts_split);
        CHECK(r_split.check_return_vias == CheckStatus::Fail);
        REQUIRE(r_split.return_via_findings.size() == 1);
        CHECK_THAT(r_split.return_via_findings[0].reason, ContainsSubstring("differ"));
    }

    SECTION("2. Repair guard models copper widths so overlapping wide end-cap tracks are never pruned") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Two 200 um-wide tracks from (0,0)->(1,0) and (1,0.15)->(2,0.15) mm with pads at outer ends.
        // Centerlines are 150 um apart at x=1 mm, but copper end-caps overlap (r1 + r2 = 200 um > 150 um).
        bb.add_smd_pad_fp("P1", 0.0, 0.0, 0.5, 0.5, "F.Cu", "NET_CAP");
        bb.add_smd_pad_fp("P2", 2.0, 0.15, 0.5, 0.5, "F.Cu", "NET_CAP");
        bb.add_seg(0.0, 0.0, 1.0, 0.0, 0.20, "F.Cu", "NET_CAP");
        bb.add_seg(1.0, 0.15, 2.0, 0.15, 0.20, "F.Cu", "NET_CAP");

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneRepairResult res = apply_safe_hygiene_repairs(pcb);
        CHECK_FALSE(res.refused);
        CHECK(res.connectivity_preserved);
        CHECK(res.removed_stub_segments == 0);
        CHECK(res.edits.empty());
    }

    SECTION("3. Safe repairs refuse boards containing top-level routed copper (arc ...) tracks") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_smd_pad_fp("P1", 0.0, 0.0, 0.5, 0.5, "F.Cu", "NET_ARC");
        bb.add_smd_pad_fp("P2", 4.0, 2.0, 0.5, 0.5, "F.Cu", "NET_ARC");
        bb.add_seg(0.0, 0.0, 2.0, 0.0, 0.25, "F.Cu", "NET_ARC");
        // Top-level routed copper arc connecting (2,0) to (4,2).
        bb.segments.push_back(
            "\t(arc (start 2 0) (mid 3.414 0.586) (end 4 2) (width 0.25) (layer \"F.Cu\") (net \"NET_ARC\"))\n");

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneRepairResult res = apply_safe_hygiene_repairs(pcb);
        CHECK(res.refused);
        CHECK_THAT(res.refusal_reason, ContainsSubstring("arc"));
        CHECK(res.removed_stub_segments == 0);
        CHECK(res.removed_dangling_vias == 0);
        CHECK(res.edits.empty());
        CHECK(res.repaired_pcb_text == pcb.raw_text);
    }

    SECTION("4. Return-via check detects via-in-pad F.Cu SMD pad transitioning to B.Cu track") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_smd_pad_fp("U1", 10.0, 10.0, 1.0, 1.0, "F.Cu", "VIP_SIG");
        bb.add_smd_pad_fp("U2", 25.0, 10.0, 1.0, 1.0, "B.Cu", "VIP_SIG");
        // No F.Cu segment at all: through-via directly inside F.Cu SMD pad -> departing B.Cu track.
        bb.add_via(10.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "VIP_SIG");
        bb.add_seg(10.0, 10.0, 25.0, 10.0, 0.37, "B.Cu", "VIP_SIG");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 35.0, 20.0);
        bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 35.0, 20.0);

        SiAuditOptions opts;
        opts.targets.push_back({"VIP_SIG", "", false, "", 50.0, 5.0, std::nullopt});
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const SiAuditReport rep = audit_board_signal_integrity(pcb, nullptr, opts);
        CHECK(rep.audited_transition_count == 1);
        CHECK(rep.check_return_vias == CheckStatus::Fail);
        REQUIRE(rep.return_via_findings.size() == 1);
        CHECK(rep.return_via_findings[0].via_pos_um.x == Approx(10000.0));
    }

    SECTION("5. Partial unevaluated impedance segments return Unavailable (or Fail if any deviates)") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.h_outer_mm = 0.2104;
        bb.er_outer = 4.6;
        // F.Cu segment is in-band (~50 ohm at 0.374 mm); B.Cu segment will have missing epsilon_r.
        bb.add_seg(5.0, 10.0, 15.0, 10.0, 0.374, "F.Cu", "PARTIAL_NET");
        bb.add_seg(15.0, 10.0, 25.0, 10.0, 0.374, "B.Cu", "PARTIAL_NET");

        KiCadPcb pcb = read_kicad_pcb(bb.build());
        // Remove epsilon_r from dielectric 3 (between In2.Cu and B.Cu) so B.Cu cannot be evaluated.
        for (auto& d : pcb.stackup.dielectrics) {
            if (d.name == "dielectric 3") d.epsilon_r = std::nullopt;
        }

        SiAuditOptions opts;
        opts.targets.push_back({"PARTIAL_NET", "", false, "", 50.0, 5.0, std::nullopt});
        const SiAuditReport rep_unavail = audit_board_signal_integrity(pcb, nullptr, opts);
        CHECK(rep_unavail.check_impedance == CheckStatus::Unavailable);
        CHECK_FALSE(rep_unavail.impedance_unavailable_reasons.empty());

        // Adding a known out-of-band segment on F.Cu must still report Fail.
        bb.add_seg(5.0, 15.0, 15.0, 15.0, 0.10, "F.Cu", "PARTIAL_NET");
        KiCadPcb pcb_dev = read_kicad_pcb(bb.build());
        for (auto& d : pcb_dev.stackup.dielectrics) {
            if (d.name == "dielectric 3") d.epsilon_r = std::nullopt;
        }
        const SiAuditReport rep_fail = audit_board_signal_integrity(pcb_dev, nullptr, opts);
        CHECK(rep_fail.check_impedance == CheckStatus::Fail);
        CHECK_FALSE(rep_fail.impedance_deviations.empty());
        CHECK_FALSE(rep_fail.impedance_unavailable_reasons.empty());
    }

    SECTION("6. Unfilled fp_rect / gr_rect / fp_circle outlines do not create false interior hazards") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Pad at (10, 10), size 1x1 mm, surrounded by an unfilled F.SilkS rect outline at [-2..2, -2..2] mm
        // (1.44 mm clearance from pad edge >> 0.15 mm) and an unfilled F.SilkS circle of radius 2.5 mm.
        bb.add_smd_pad_fp(
            "U1", 10.0, 10.0, 1.0, 1.0, "F.Cu", "NET_OUTLINE", "rect", 0.0,
            "\t\t(fp_rect (start -2 -2) (end 2 2) (stroke (width 0.12)) (fill none) (layer \"F.SilkS\"))\n"
            "\t\t(fp_circle (center 0 0) (end 2.5 0) (stroke (width 0.12)) (fill none) (layer \"F.SilkS\"))");

        // Track strictly inside a well-cleared unfilled F.Mask gr_rect (fill none) -> 0 mask hazards.
        bb.graphics.push_back(
            "\t(gr_rect (start 20 8) (end 30 12) (stroke (width 0.1)) (fill none) (layer \"F.Mask\"))\n");
        bb.add_seg(22.0, 10.0, 28.0, 10.0, 0.25, "F.Cu", "NET_INSIDE_UNFILLED");

        const HygieneAuditReport clean = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(clean.counts.silkscreen_hazards == 0);
        CHECK(clean.counts.solder_mask_hazards == 0);

        // Changing the mask rect to (fill solid) exposes the interior track -> 1 mask hazard.
        bb.graphics.back() =
            "\t(gr_rect (start 20 8) (end 30 12) (stroke (width 0.1)) (fill solid) (layer \"F.Mask\"))\n";
        const HygieneAuditReport solid_rep = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(solid_rep.counts.solder_mask_hazards == 1);
    }

    SECTION("7. Adaptive arc subdivision catches silkscreen hazard on 90-deg R=5mm arc") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // 90-deg arc centered at (10, 10), radius 5 mm: start=(15,10), mid=(13.53553,13.53553), end=(10,15).
        // Place a 0.2x0.2 mm SMD pad right on the true arc at 22.5 deg: (14.6194, 11.9134) mm.
        // A 2-chord approximation deviates by ~381 um here and would miss it; adaptive subdivision catches it.
        bb.graphics.push_back(
            "\t(gr_arc (start 15 10) (mid 13.535534 13.535534) (end 10 15) (stroke (width 0.12)) (layer \"F.SilkS\"))\n");
        bb.add_smd_pad_fp("U1", 14.619398, 11.913417, 0.2, 0.2, "F.Cu", "NET_ARC_PAD");

        const HygieneAuditReport rep = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(rep.counts.silkscreen_hazards == 1);
    }

    SECTION("8. Mask-opening check detects multi-net bridges across pads, vias, and filled zones") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Case A: solid F.Mask opening exposing two different-net SMD pads with ZERO segments.
        bb.graphics.push_back(
            "\t(gr_rect (start 9 9) (end 13 11) (stroke (width 0.05)) (fill solid) (layer \"F.Mask\"))\n");
        bb.add_smd_pad_fp("U1", 10.0, 10.0, 0.8, 0.8, "F.Cu", "PAD_NET_A");
        bb.add_smd_pad_fp("U2", 12.0, 10.0, 0.8, 0.8, "F.Cu", "PAD_NET_B");

        // Case B: solid F.Mask opening exposing a via on VIA_NET and a filled F.Cu zone on ZONE_NET.
        bb.graphics.push_back(
            "\t(gr_rect (start 29 9) (end 33 11) (stroke (width 0.05)) (fill solid) (layer \"F.Mask\"))\n");
        bb.add_via(30.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "VIA_NET");
        bb.add_rect_zone("F.Cu", "ZONE_NET", 31.5, 9.0, 35.0, 11.0);

        const HygieneAuditReport rep = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(rep.counts.solder_mask_hazards == 4);
        int bridge_reasons = 0;
        for (const auto& f : rep.findings) {
            if (f.kind == HygieneKind::SolderMaskHazard &&
                f.reason.find("solder-mask bridge hazard") != std::string::npos) {
                ++bridge_reasons;
            }
        }
        CHECK(bridge_reasons == 4);
    }

    SECTION("9. JSON report serializes impedance_unavailable_reasons") {
        MiniPcbBuilder bb;
        bb.include_stackup = false;
        bb.add_seg(5.0, 10.0, 15.0, 10.0, 0.30, "F.Cu", "SIG_NOSTACK");

        BoardAuditOptions opts;
        opts.si.targets.push_back({"SIG_NOSTACK", "", false, "", 50.0, 5.0, std::nullopt});
        const BoardAuditReport rep = audit_board(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.si.check_impedance == CheckStatus::Unavailable);
        REQUIRE_FALSE(rep.si.impedance_unavailable_reasons.empty());

        const std::string json = format_board_audit_json(rep);
        CHECK_THAT(json, ContainsSubstring("\"impedance_unavailable_reasons\": [\"board stackup section is missing\"]"));
    }
}

// ===========================================================================
// 7. PR #216 Round-2 Review Regressions (all 10 follow-up Copilot findings)
// ===========================================================================

TEST_CASE("board_audit: PR #216 round-2 review regressions cover all 10 findings",
          "[board_audit][regression]") {
    SECTION("1. Stacked same-net blind vias connect opposite-face pads and are not dangling") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_smd_pad_fp("P1", 10.0, 10.0, 0.8, 0.8, "F.Cu", "STACK_NET");
        bb.add_smd_pad_fp("P2", 10.0, 10.0, 0.8, 0.8, "B.Cu", "STACK_NET");
        // Stacked blind vias sharing In1.Cu at (10, 10): F.Cu..In1.Cu + In1.Cu..B.Cu.
        bb.vias.push_back(
            "\t(via blind (at 10 10) (size 0.5) (drill 0.25) (layers \"F.Cu\" \"In1.Cu\") (net \"STACK_NET\"))\n");
        bb.vias.push_back(
            "\t(via blind (at 10 10) (size 0.5) (drill 0.25) (layers \"In1.Cu\" \"B.Cu\") (net \"STACK_NET\"))\n");

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneAuditReport h = audit_board_hygiene(pcb);
        CHECK(h.counts.dangling_vias == 0);

        const HygieneRepairResult r = apply_safe_hygiene_repairs(pcb);
        CHECK_FALSE(r.refused);
        CHECK(r.connectivity_preserved);
        CHECK(r.removed_dangling_vias == 0);
        CHECK(r.edits.empty());
    }

    SECTION("2. Safe repairs refuse boards containing custom-shape pads") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.footprints.push_back(
            "\t(footprint \"Test:CustomPad\" (layer \"F.Cu\") (at 10 10)\n"
            "\t\t(property \"Reference\" \"U1\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n"
            "\t\t(pad \"1\" smd custom (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CUST_NET\")\n"
            "\t\t\t(primitives (gr_poly (pts (xy 0 -0.25) (xy 2.0 -0.25) (xy 2.0 0.25) (xy 0 0.25)))))\n"
            "\t)\n");
        bb.add_smd_pad_fp("U2", 15.0, 10.0, 0.6, 0.6, "F.Cu", "CUST_NET");
        bb.add_seg(11.8, 10.0, 15.0, 10.0, 0.25, "F.Cu", "CUST_NET");

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneRepairResult res = apply_safe_hygiene_repairs(pcb);
        CHECK(res.refused);
        CHECK_THAT(res.refusal_reason, ContainsSubstring("custom"));
        CHECK(res.removed_stub_segments == 0);
        CHECK(res.edits.empty());
        CHECK(res.repaired_pcb_text == pcb.raw_text);
    }

    SECTION("3. Microstrip with model_solder_mask=true refuses cleanly when mask thickness or er is missing") {
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 200.0;
        ms.dielectric_er1 = 4.4;
        ms.model_solder_mask = true;
        ms.solder_mask_thickness_um = 15.0;  // missing solder_mask_er!

        const auto r_no_er = solve_impedance(ms, 350.0);
        CHECK_FALSE(r_no_er.ok);
        CHECK_THAT(r_no_er.refusal_reason, ContainsSubstring("solder-mask"));
        CHECK(std::find(r_no_er.missing_fields.begin(), r_no_er.missing_fields.end(),
                        "solder_mask.epsilon_r") != r_no_er.missing_fields.end());

        ms.solder_mask_thickness_um = std::nullopt;
        ms.solder_mask_er = 3.8;  // missing thickness!
        const auto r_no_t = solve_impedance(ms, 350.0);
        CHECK_FALSE(r_no_t.ok);
        CHECK(std::find(r_no_t.missing_fields.begin(), r_no_t.missing_fields.end(),
                        "solder_mask.thickness") != r_no_t.missing_fields.end());
        CHECK_FALSE(solve_width_for_z0(ms, 50.0).ok);

        // Also via stackup extraction when F.Mask lacks epsilon_r.
        MiniPcbBuilder bb;
        bb.include_solder_mask = false;
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        ImpedanceLayerGeometry g;
        std::vector<std::string> missing;
        std::string refusal;
        CHECK_FALSE(extract_layer_impedance_geometry(pcb.stackup, "F.Cu", g, missing, refusal,
                                                     std::nullopt, true));
        CHECK_THAT(refusal, ContainsSubstring("solder-mask"));
        CHECK(missing.size() == 2);
    }

    SECTION("4. CPWG explicitly refuses model_solder_mask=true instead of silently returning bare impedance") {
        ImpedanceLayerGeometry cpw;
        cpw.topology = ImpedanceTopology::CoplanarWaveguideGround;
        cpw.copper_thickness_um = 35.0;
        cpw.dielectric_h1_um = 200.0;
        cpw.dielectric_er1 = 4.4;
        cpw.coplanar_gap_um = 150.0;
        cpw.solder_mask_thickness_um = 15.0;
        cpw.solder_mask_er = 3.8;
        cpw.model_solder_mask = true;

        const auto fwd = solve_impedance(cpw, 250.0);
        CHECK_FALSE(fwd.ok);
        CHECK_THAT(fwd.refusal_reason, ContainsSubstring("CPWG"));
        CHECK_FALSE(solve_width_for_z0(cpw, 50.0).ok);

        MiniPcbBuilder bb;
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        ImpedanceLayerGeometry g;
        std::vector<std::string> missing;
        std::string refusal;
        CHECK_FALSE(extract_layer_impedance_geometry(pcb.stackup, "F.Cu", g, missing, refusal,
                                                     150.0, true));
        CHECK_THAT(refusal, ContainsSubstring("CPWG"));
    }

    SECTION("5. Diff-pair impedance splits at mate-span projections so uncoupled tails are flagged") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.h_outer_mm = 0.20;
        bb.er_outer = 4.4;
        // Solve exact width for 90 ohm coupled at 120 um gap -> coupled Zdiff = 90 ohm,
        // while uncoupled 2*Z0 is ~112 ohm (far outside 90 +/- 6 ohm!).
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 200.0;
        ms.dielectric_er1 = 4.4;
        const auto inv90 = solve_width_for_zdiff(ms, 90.0, 120.0);
        REQUIRE(inv90.ok);
        const double w_mm = inv90.solved_width_um / 1000.0;
        const double pitch_mm = (inv90.solved_width_um + 120.0) / 1000.0;

        // Long P track [0..30 mm], short N mate only alongside the middle [10..20 mm]!
        bb.add_seg(0.0, 10.0, 30.0, 10.0, w_mm, "F.Cu", "USB_D+");
        bb.add_seg(10.0, 10.0 + pitch_mm, 20.0, 10.0 + pitch_mm, w_mm, "F.Cu", "USB_D-");
        bb.add_rect_zone("In1.Cu", "GND", -5.0, 0.0, 35.0, 20.0);

        SiAuditOptions opts;
        opts.auto_discover_diff_pairs = true;
        opts.default_diff_tolerance_ohm = 6.0;
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.check_impedance == CheckStatus::Fail);
        // Both uncoupled tails [0..10 mm] and [20..30 mm] of USB_D+ must be flagged, while [10..20 mm] passes!
        int p_tail_findings = 0;
        for (const auto& f : rep.impedance_deviations) {
            if (f.net_name == "USB_D+") {
                ++p_tail_findings;
                CHECK_FALSE(f.gap_um.has_value());
                CHECK_THAT(f.reason, ContainsSubstring("uncoupled"));
            }
        }
        CHECK(p_tail_findings == 2);
    }

    SECTION("6. Reference-plane continuity merges voids and detects splits across segment junctions") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Two connected F.Cu segments meeting at x=20 mm, right in the center of an 80 um GND/VCC gap
        // [19.96..20.04 mm]. Each half is 40 um (< 50 um threshold), but merged void is 80 um + GND->VCC split!
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.30, "F.Cu", "JUNC_SIG");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.30, "F.Cu", "JUNC_SIG");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 19.96, 20.0);
        bb.add_rect_zone("In1.Cu", "VCC", 20.04, 0.0, 40.0, 20.0);

        SiAuditOptions opts;
        opts.targets.push_back({"JUNC_SIG", "", false, "", 50.0, 10.0, std::nullopt});
        opts.min_split_gap_um = 50.0;
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.check_reference_planes == CheckStatus::Fail);

        bool saw_merged_void = false;
        bool saw_junc_split = false;
        for (const auto& sp : rep.reference_splits) {
            if (sp.kind == ReferenceSplitKind::PlaneVoid) {
                saw_merged_void = true;
                CHECK(sp.gap_length_um == Approx(80.0).margin(2.0));
            }
            if (sp.kind == ReferenceSplitKind::PlaneNetSplit) {
                saw_junc_split = true;
            }
        }
        CHECK(saw_merged_void);
        CHECK(saw_junc_split);

        // Also test a zero-gap direct GND/VCC boundary right at the segment junction x=20 mm.
        MiniPcbBuilder bb_zero;
        bb_zero.num_layers = 4;
        bb_zero.add_seg(10.0, 10.0, 20.0, 10.0, 0.30, "F.Cu", "ZERO_SPLIT");
        bb_zero.add_seg(20.0, 10.0, 30.0, 10.0, 0.30, "F.Cu", "ZERO_SPLIT");
        bb_zero.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 20.0, 20.0);
        bb_zero.add_rect_zone("In1.Cu", "VCC", 20.0, 0.0, 40.0, 20.0);
        SiAuditOptions opts0;
        opts0.targets.push_back({"ZERO_SPLIT", "", false, "", 50.0, 10.0, std::nullopt});
        const SiAuditReport rep0 = audit_board_signal_integrity(read_kicad_pcb(bb_zero.build()), nullptr, opts0);
        CHECK(rep0.check_reference_planes == CheckStatus::Fail);
        REQUIRE_FALSE(rep0.reference_splits.empty());
        CHECK(rep0.reference_splits[0].kind == ReferenceSplitKind::PlaneNetSplit);
    }

    SECTION("7. Signal layer transitions through plated through-hole (PTH) pads are audited for return vias") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Zero standalone signal vias: signal transitions F.Cu -> B.Cu solely via PTH pad J1.1!
        bb.add_th_pad_fp("J1", 20.0, 10.0, 1.4, 0.8, "PTH_SIG");
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.37, "F.Cu", "PTH_SIG");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.37, "B.Cu", "PTH_SIG");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 40.0, 20.0);
        bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 40.0, 20.0);

        SiAuditOptions opts;
        opts.targets.push_back({"PTH_SIG", "", false, "", 50.0, 5.0, std::nullopt});
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.audited_transition_count == 1);
        CHECK(rep.check_return_vias == CheckStatus::Fail);
        REQUIRE(rep.return_via_findings.size() == 1);
        CHECK(rep.return_via_findings[0].via_pos_um.x == Approx(20000.0));
    }

    SECTION("8. Branched 3-layer signal via audits every distinct reference-layer transition") {
        MiniPcbBuilder bb;
        bb.num_layers = 6;  // F.Cu / In1(GND) / In2(GND) / In3(sig) / In4(GND) / B.Cu
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.37, "F.Cu", "BRANCH_SIG");
        bb.add_seg(20.0, 10.0, 20.0, 18.0, 0.16, "In3.Cu", "BRANCH_SIG");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.37, "B.Cu", "BRANCH_SIG");
        bb.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "BRANCH_SIG");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 40.0, 25.0);
        bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 40.0, 25.0);
        bb.add_rect_zone("In4.Cu", "GND", 0.0, 0.0, 40.0, 25.0);
        // Buried GND return via stitches ONLY In2.Cu..In4.Cu — leaving F.Cu's In1.Cu unstitched!
        bb.vias.push_back(
            "\t(via blind (at 20.5 10) (size 0.5) (drill 0.25) (layers \"In2.Cu\" \"In4.Cu\") (net \"GND\"))\n");

        SiAuditOptions opts;
        opts.targets.push_back({"BRANCH_SIG", "", false, "", 50.0, 10.0, std::nullopt});
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        // In3.Cu and B.Cu share continuous In4.Cu GND (no stitch needed); F.Cu -> In3.Cu must stitch In1 -> In2.
        CHECK(rep.audited_transition_count == 1);
        CHECK(rep.check_return_vias == CheckStatus::Fail);
        REQUIRE(rep.return_via_findings.size() == 1);
        CHECK(rep.return_via_findings[0].from_ref_layer == "In1.Cu");
        CHECK(rep.return_via_findings[0].to_ref_layer == "In2.Cu");
    }

    SECTION("9. Read-only orphan stub audit uses width-aware copper contacts matching repair path") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Two 200 um-wide tracks with ends 150 um apart (joined by overlapping end caps).
        bb.add_smd_pad_fp("P1", 0.0, 0.0, 0.5, 0.5, "F.Cu", "CAP_JOIN");
        bb.add_smd_pad_fp("P2", 2.0, 0.15, 0.5, 0.5, "F.Cu", "CAP_JOIN");
        bb.add_seg(0.0, 0.0, 1.0, 0.0, 0.20, "F.Cu", "CAP_JOIN");
        bb.add_seg(1.0, 0.15, 2.0, 0.15, 0.20, "F.Cu", "CAP_JOIN");

        const HygieneAuditReport rep = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(rep.counts.orphan_stubs == 0);
    }

    SECTION("10. Read-only dangling-via audit includes track half-width (matching repair path)") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // 600 um via at (10, 10): F.Cu track hits center, 300 um-wide B.Cu track passes 400 um from center
        // (via_r 300 + track_half_w 150 = 450 um > 400 um => contacts both F.Cu and B.Cu!).
        bb.add_smd_pad_fp("P1", 5.0, 10.0, 0.8, 0.8, "F.Cu", "VIA_HALF_W");
        bb.add_smd_pad_fp("P2", 15.0, 10.4, 0.8, 0.8, "B.Cu", "VIA_HALF_W");
        bb.add_seg(5.0, 10.0, 10.0, 10.0, 0.25, "F.Cu", "VIA_HALF_W");
        bb.add_via(10.0, 10.0, 0.60, 0.30, "F.Cu", "B.Cu", "VIA_HALF_W");
        bb.add_seg(10.0, 10.4, 15.0, 10.4, 0.30, "B.Cu", "VIA_HALF_W");

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneAuditReport h = audit_board_hygiene(pcb);
        CHECK(h.counts.dangling_vias == 0);
        const HygieneRepairResult r = apply_safe_hygiene_repairs(pcb);
        CHECK(r.removed_dangling_vias == 0);
    }
}

// ===========================================================================
// 8. PR #216 Round-3 Review Regressions (all 23 Copilot findings)
// ===========================================================================

TEST_CASE("board_audit: PR #216 round-3 review regressions cover all 23 findings",
          "[board_audit][regression]") {
    SECTION("1. Hammerstad-Jensen microstrip does not double-apply thickness correction") {
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 210.4;
        ms.dielectric_er1 = 4.6;
        const auto res = solve_impedance(ms, 380.0);
        REQUIRE(res.ok);
        // With z0 = z_a1 / sqrt(er_eff), Z0 = 48.50 ohm (old buggy z_ar / sqrt(er_eff) gave 49.59 ohm).
        CHECK(res.z0_ohm == Approx(48.498).margin(0.05));
    }

    SECTION("2. Cohn/Wadell finite-thickness stripline scales fringe term by 1/(1 - t/b)") {
        ImpedanceLayerGeometry sym;
        sym.topology = ImpedanceTopology::SymmetricStripline;
        sym.copper_thickness_um = 35.0;
        sym.dielectric_h1_um = 200.0;
        sym.dielectric_h2_um = 200.0;
        sym.dielectric_er1 = 4.4;
        sym.dielectric_er2 = 4.4;
        const auto res = solve_impedance(sym, 158.0);
        REQUIRE(res.ok);
        // With cf/(1 - x), Z0 = 47.59 ohm (old buggy unscaled cf gave 49.97 ohm).
        CHECK(res.z0_ohm == Approx(47.594).margin(0.05));
    }

    SECTION("3. Read-only SI and hygiene audits model top-level routed copper (arc ...) tracks") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.h_outer_mm = 0.2104;
        bb.er_outer = 4.6;
        bb.add_smd_pad_fp("P1", 0.0, 0.0, 0.6, 0.6, "F.Cu", "ARC_NET");
        bb.add_smd_pad_fp("P2", 4.0, 2.0, 0.6, 0.6, "B.Cu", "ARC_NET");
        bb.add_seg(0.0, 0.0, 2.0, 0.0, 0.36, "F.Cu", "ARC_NET");
        // Narrow routed copper arc (0.10 mm -> ~84 ohm!) connecting (2,0) to via at (4,2).
        bb.segments.push_back(
            "\t(arc (start 2 0) (mid 3.414 0.586) (end 4 2) (width 0.10) (layer \"F.Cu\") (net \"ARC_NET\"))\n");
        bb.add_via(4.0, 2.0, 0.6, 0.3, "F.Cu", "B.Cu", "ARC_NET");
        bb.add_rect_zone("In1.Cu", "GND", -5.0, -5.0, 10.0, 10.0);
        bb.add_rect_zone("In2.Cu", "GND", -5.0, -5.0, 10.0, 10.0);

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        SiAuditOptions si_opts;
        si_opts.targets.push_back({"ARC_NET", "", false, "", 50.0, 5.0, std::nullopt});
        const SiAuditReport si = audit_board_signal_integrity(pcb, nullptr, si_opts);
        // Narrow arc must trigger impedance deviation and via transition must see F.Cu arc -> B.Cu pad!
        CHECK(si.check_impedance == CheckStatus::Fail);
        CHECK_FALSE(si.impedance_deviations.empty());
        CHECK(si.audited_transition_count == 1);

        // Hygiene audit must NOT falsely flag the straight segment as OrphanStub or the via as DanglingVia.
        const HygieneAuditReport hy = audit_board_hygiene(pcb);
        CHECK(hy.counts.orphan_stubs == 0);
        CHECK(hy.counts.dangling_vias == 0);
    }

    SECTION("4. Return-via audit excludes PTH self-pad and rejects disconnected same-net reference islands") {
        // Case A: Isolated GND PTH pad inside antipad voids must NOT satisfy return path via self-hit.
        MiniPcbBuilder bb_self;
        bb_self.num_layers = 4;
        bb_self.add_seg(10.0, 10.0, 20.0, 10.0, 0.36, "F.Cu", "SIG_SELF");
        bb_self.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "SIG_SELF");
        bb_self.add_seg(20.0, 10.0, 30.0, 10.0, 0.36, "B.Cu", "SIG_SELF");
        bb_self.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 20.3, 20.0);
        bb_self.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 20.3, 20.0);
        // GND PTH pad at (21.5, 10.0) sits completely outside both GND planes (antipad/void).
        bb_self.add_th_pad_fp("J_ISO", 21.5, 10.0, 1.0, 0.5, "GND");
        SiAuditOptions opts;
        opts.targets.push_back({"SIG_SELF", "", false, "", 50.0, 5.0, std::nullopt});
        opts.return_via_max_distance_um = 3000.0;
        const SiAuditReport r_self = audit_board_signal_integrity(read_kicad_pcb(bb_self.build()), nullptr, opts);
        CHECK(r_self.check_return_vias == CheckStatus::Fail);
        REQUIRE(r_self.return_via_findings.size() == 1);

        // Case B: GND via contacting a DISCONNECTED same-net GND island on In1.Cu must NOT pass.
        MiniPcbBuilder bb_isl;
        bb_isl.num_layers = 4;
        bb_isl.add_seg(10.0, 10.0, 20.0, 10.0, 0.36, "F.Cu", "SIG_ISL");
        bb_isl.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "SIG_ISL");
        bb_isl.add_seg(20.0, 10.0, 30.0, 10.0, 0.36, "B.Cu", "SIG_ISL");
        // Main GND plane under signal (0..20.5) and disconnected GND island (21.2..24.0) on In1.Cu.
        bb_isl.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 20.5, 20.0);
        bb_isl.add_rect_zone("In1.Cu", "GND", 21.2, 8.0, 24.0, 12.0);
        bb_isl.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 35.0, 20.0);
        // GND via sits on the disconnected island at (21.8, 10.0) — within 2.5 mm but wrong island!
        bb_isl.add_via(21.8, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
        SiAuditOptions opts_isl;
        opts_isl.targets.push_back({"SIG_ISL", "", false, "", 50.0, 5.0, std::nullopt});
        opts_isl.return_via_max_distance_um = 3000.0;
        const SiAuditReport r_isl = audit_board_signal_integrity(read_kicad_pcb(bb_isl.build()), nullptr, opts_isl);
        CHECK(r_isl.check_return_vias == CheckStatus::Fail);
        REQUIRE(r_isl.return_via_findings.size() == 1);

        // Adding a GND via on the ACTUAL main GND plane at (19.5, 10.0) stitches both planes -> Pass.
        bb_isl.add_via(19.5, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
        const SiAuditReport r_ok = audit_board_signal_integrity(read_kicad_pcb(bb_isl.build()), nullptr, opts_isl);
        CHECK(r_ok.check_return_vias == CheckStatus::Pass);
    }

    SECTION("5. Normal via antipad clearance is excluded from PlaneVoid while genuine wide splits still fail") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.36, "F.Cu", "ANTIPAD_SIG");
        bb.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "ANTIPAD_SIG");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.36, "B.Cu", "ANTIPAD_SIG");
        // 450 um antipad clearance cutout around the via at x=20 mm ([19.55..20.45]) on In1.Cu and In2.Cu.
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 19.55, 20.0);
        bb.add_rect_zone("In1.Cu", "GND", 20.45, 0.0, 40.0, 20.0);
        bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 19.55, 20.0);
        bb.add_rect_zone("In2.Cu", "GND", 20.45, 0.0, 40.0, 20.0);
        bb.add_via(19.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");

        SiAuditOptions opts;
        opts.targets.push_back({"ANTIPAD_SIG", "", false, "", 50.0, 5.0, std::nullopt});
        const SiAuditReport r_clean = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(r_clean.check_reference_planes == CheckStatus::Pass);
        CHECK(r_clean.reference_splits.empty());

        // Widen the In1.Cu void to 1.5 mm ([18.5..20.45]) -> extends well beyond antipad -> PlaneVoid!
        MiniPcbBuilder bb_wide = bb;
        bb_wide.zones.clear();
        bb_wide.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 18.5, 20.0);
        bb_wide.add_rect_zone("In1.Cu", "GND", 20.45, 0.0, 40.0, 20.0);
        bb_wide.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 40.0, 20.0);
        const SiAuditReport r_wide = audit_board_signal_integrity(read_kicad_pcb(bb_wide.build()), nullptr, opts);
        CHECK(r_wide.check_reference_planes == CheckStatus::Fail);
        CHECK_FALSE(r_wide.reference_splits.empty());
    }

    SECTION("6. Stacked blind vias (F.Cu-In1.Cu + In1.Cu-B.Cu) are audited as one layer transition") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.36, "F.Cu", "STACK_SIG");
        bb.vias.push_back(
            "\t(via blind (at 20 10) (size 0.5) (drill 0.25) (layers \"F.Cu\" \"In1.Cu\") (net \"STACK_SIG\"))\n");
        bb.vias.push_back(
            "\t(via blind (at 20 10) (size 0.5) (drill 0.25) (layers \"In1.Cu\" \"B.Cu\") (net \"STACK_SIG\"))\n");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.36, "B.Cu", "STACK_SIG");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 40.0, 20.0);
        bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 40.0, 20.0);

        SiAuditOptions opts;
        opts.targets.push_back({"STACK_SIG", "", false, "", 50.0, 5.0, std::nullopt});
        const SiAuditReport r_fail = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(r_fail.audited_transition_count == 1);
        CHECK(r_fail.check_return_vias == CheckStatus::Fail);
        REQUIRE(r_fail.return_via_findings.size() == 1);

        bb.add_via(20.8, 10.0, 0.5, 0.25, "F.Cu", "B.Cu", "GND");
        const SiAuditReport r_pass = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(r_pass.audited_transition_count == 1);
        CHECK(r_pass.check_return_vias == CheckStatus::Pass);
    }

    SECTION("7. Repair connectivity guard uses zero-gap copper contact (does not bridge a 1 um air gap)") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Two 200 um-wide F.Cu tracks whose end centers are 201 um apart (1 um air gap, < 2 um connect_tol_um!).
        // A bridging via touches both tracks on F.Cu (via_r=300 um), so removing the via would OPEN the net!
        bb.add_smd_pad_fp("P1", 0.0, 0.0, 0.5, 0.5, "F.Cu", "GAP_NET");
        bb.add_smd_pad_fp("P2", 3.0, 0.201, 0.5, 0.5, "F.Cu", "GAP_NET");
        bb.add_seg(0.0, 0.0, 1.0, 0.0, 0.20, "F.Cu", "GAP_NET");
        bb.add_seg(1.0, 0.201, 3.0, 0.201, 0.20, "F.Cu", "GAP_NET");
        // Single-layer-connected via (only F.Cu) bridging the 1 um air gap between the two tracks!
        bb.add_via(1.0, 0.10, 0.60, 0.30, "F.Cu", "B.Cu", "GAP_NET");

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneRepairResult res = apply_safe_hygiene_repairs(pcb);
        CHECK_FALSE(res.refused);
        CHECK(res.connectivity_preserved);
        // Zero-gap guard detects that removing the bridging via breaks P1-P2 connectivity and rolls it back!
        CHECK(res.removed_dangling_vias == 0);
        CHECK(res.rolled_back_for_connectivity >= 1);
    }

    SECTION("8. Repair connectivity guard merges touching same-net filled zone polygons on the same layer") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Two pads connected through two touching same-net F.Cu filled zones ([0..5] and [5..10]),
        // plus a harmless stub segment on the same net that should be safely pruned.
        bb.add_smd_pad_fp("P1", 1.0, 1.0, 0.6, 0.6, "F.Cu", "TOUCH_Z");
        bb.add_smd_pad_fp("P2", 9.0, 1.0, 0.6, 0.6, "F.Cu", "TOUCH_Z");
        bb.add_rect_zone("F.Cu", "TOUCH_Z", 0.0, 0.0, 5.0, 2.0);
        bb.add_rect_zone("F.Cu", "TOUCH_Z", 5.0, 0.0, 10.0, 2.0);
        // A redundant track bridging P1..P2 with a free tail (so it's a stub candidate, and pruning it
        // preserves P1-P2 connectivity ONLY if the two touching zones are merged in the connectivity graph!).
        bb.add_seg(1.0, 1.0, 12.0, 1.0, 0.25, "F.Cu", "TOUCH_Z");

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneRepairResult res = apply_safe_hygiene_repairs(pcb);
        CHECK_FALSE(res.refused);
        CHECK(res.connectivity_preserved);
        CHECK(res.removed_stub_segments == 1);
    }

    SECTION("9. Safe repairs refuse roundrect and trapezoid pads cleanly") {
        for (const std::string shape : {"roundrect", "trapezoid"}) {
            MiniPcbBuilder bb;
            bb.num_layers = 4;
            bb.add_smd_pad_fp("U1", 10.0, 10.0, 1.0, 0.6, "F.Cu", "NET_SH", shape);
            bb.add_seg(10.0, 10.0, 14.0, 10.0, 0.25, "F.Cu", "NET_SH");
            const KiCadPcb pcb = read_kicad_pcb(bb.build());
            const HygieneRepairResult res = apply_safe_hygiene_repairs(pcb);
            CHECK(res.refused);
            CHECK_THAT(res.refusal_reason, ContainsSubstring(shape));
            CHECK(res.edits.empty());
        }
    }

    SECTION("10. Safe repairs refuse boards containing unfilled netted zones") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_smd_pad_fp("U1", 10.0, 10.0, 0.8, 0.8, "F.Cu", "GND");
        bb.add_via(10.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
        bb.extra_nets.push_back("GND");
        bb.zones.push_back(
            "\t(zone (net 1) (net_name \"GND\") (layer \"In1.Cu\")\n"
            "\t\t(polygon (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))\n"
            "\t)\n");
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneRepairResult res = apply_safe_hygiene_repairs(pcb);
        CHECK(res.refused);
        CHECK_THAT(res.refusal_reason, ContainsSubstring("unfilled"));
        CHECK(res.removed_dangling_vias == 0);
        CHECK(res.edits.empty());
    }

    SECTION("11. ImprovementGate::run_step rolls back state when step_fn or grade_fn throws") {
        struct ToyState {
            int val = 42;
            std::string label = "clean";
        };
        ToyState st;
        ImprovementGate gate;
        bool caught = false;
        try {
            (void)gate.run_step(
                "throwing_step", st,
                [](ToyState& s) {
                    s.val = 999;
                    s.label = "corrupted";
                    throw std::runtime_error("boom");
                },
                [](const ToyState& s) {
                    BoardGrade g;
                    g.objective_score = static_cast<double>(s.val);
                    return g;
                });
        } catch (const std::runtime_error&) {
            caught = true;
        }
        CHECK(caught);
        CHECK(st.val == 42);
        CHECK(st.label == "clean");
        CHECK(gate.history().empty());
    }

    SECTION("12. JSON numeric formatting is locale-independent (uses '.' decimal point)") {
        struct LocaleGuard {
            std::string saved;
            LocaleGuard() {
                const char* cur = std::setlocale(LC_NUMERIC, nullptr);
                if (cur) saved = cur;
            }
            ~LocaleGuard() {
                if (!saved.empty()) std::setlocale(LC_NUMERIC, saved.c_str());
            }
        } guard;
        // Probe common comma-decimal locales on Windows/Linux/macOS; even if none are installed,
        // std::to_chars guarantees '.' independently of LC_NUMERIC.
        for (const char* loc : {"de_DE.UTF-8", "de_DE", "German_Germany.1252", "fr_FR.UTF-8"}) {
            if (std::setlocale(LC_NUMERIC, loc) != nullptr) break;
        }
        BoardAuditReport rep;
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 210.4;
        ms.dielectric_er1 = 4.6;
        StackupLayerImpedanceSummary s;
        s.layer = "F.Cu";
        s.topology = ImpedanceTopology::Microstrip;
        s.stackup_ready = true;
        s.single_ended = solve_width_for_z0(ms, 50.0);
        rep.stackup_impedances.push_back(std::move(s));

        const std::string json = format_board_audit_json(rep);
        CHECK_THAT(json, ContainsSubstring("\"target_ohm\":50"));
        CHECK(json.find("\"solved_width_um\":359.") != std::string::npos);
        CHECK(json.find("\"epsilon_eff\":3.") != std::string::npos);
        CHECK(json.find("\"solved_width_um\":359,") == std::string::npos);
        CHECK(json.find("\"epsilon_eff\":3,") == std::string::npos);
    }

    SECTION("13. Non-positive or NaN coplanar_gap_um refuses cleanly instead of falling back") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        for (double bad : {0.0, -50.0, std::numeric_limits<double>::quiet_NaN()}) {
            ImpedanceLayerGeometry geom;
            std::vector<std::string> missing;
            std::string reason;
            CHECK_FALSE(extract_layer_impedance_geometry(pcb.stackup, "F.Cu", geom, missing, reason, bad, false));
            CHECK_THAT(reason, ContainsSubstring("coplanar_gap_um"));
            CHECK_FALSE(missing.empty());
        }
        StackupLayerImpedanceRequest req;
        req.layer = "In1.Cu";
        req.coplanar_gap_um = -10.0;
        const auto sums = solve_stackup_impedances(pcb.stackup, req);
        REQUIRE(sums.size() == 1);
        CHECK_FALSE(sums[0].stackup_ready);
        CHECK_THAT(sums[0].refusal_reason, ContainsSubstring("coplanar_gap_um"));
    }

    SECTION("14. Non-positive or NaN gap_to_width_ratio refuses cleanly in solve_width_for_zdiff") {
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 200.0;
        ms.dielectric_er1 = 4.4;
        for (double bad : {0.0, -0.5, std::numeric_limits<double>::quiet_NaN()}) {
            const auto inv = solve_width_for_zdiff(ms, 100.0, std::nullopt, bad);
            CHECK_FALSE(inv.ok);
            CHECK_THAT(inv.refusal_reason, ContainsSubstring("gap_to_width_ratio"));
        }
    }

    SECTION("15. Explicit differential target without mate_net preserves auto-discovered mate") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.h_outer_mm = 0.20;
        bb.er_outer = 4.4;
        // Coupled pair USB_D+ / USB_D- at 150 um edge gap, 260 um width (~90 ohm coupled, ~110 ohm uncoupled).
        bb.add_seg(5.0, 10.0, 20.0, 10.0, 0.26, "F.Cu", "USB_D+");
        bb.add_seg(5.0, 10.41, 20.0, 10.41, 0.26, "F.Cu", "USB_D-");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0);

        SiAuditOptions opts;
        opts.auto_discover_diff_pairs = true;
        // Override target for USB_* without repeating mate_net!
        opts.targets.push_back({"USB_*", "", true, "", 90.0, 8.0, std::nullopt});

        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        // Must preserve discovered mate_net -> evaluates coupled ~90 ohm -> Pass!
        CHECK(rep.check_impedance == CheckStatus::Pass);
        CHECK(rep.impedance_deviations.empty());
    }

    SECTION("16. Coupled-pair gap cutoff scales with dielectric height h (1.1 mm gap on 1.6 mm FR-4)") {
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        bb.h_outer_mm = 1.6;
        bb.er_outer = 4.4;
        // On 1.6 mm FR-4, w=2.0 mm, edge gap s=1.1 mm (s/h = 0.6875): center-to-center = 3.1 mm.
        // Coupled Zdiff is ~108 ohm while uncoupled 2*Z0 is ~127 ohm!
        ImpedanceLayerGeometry ms;
        ms.topology = ImpedanceTopology::Microstrip;
        ms.copper_thickness_um = 35.0;
        ms.dielectric_h1_um = 1600.0;
        ms.dielectric_er1 = 4.4;
        const auto expected = solve_impedance(ms, 2000.0, 1100.0);
        REQUIRE(expected.ok);
        REQUIRE(expected.z_diff_ohm.has_value());

        bb.add_seg(0.0, 10.0, 30.0, 10.0, 2.0, "F.Cu", "WIDE_D+");
        bb.add_seg(0.0, 13.1, 30.0, 13.1, 2.0, "F.Cu", "WIDE_D-");
        bb.add_rect_zone("B.Cu", "GND", -5.0, 0.0, 40.0, 25.0);

        SiAuditOptions opts;
        opts.targets.push_back({"WIDE_D+", "", true, "WIDE_D-", *expected.z_diff_ohm, 3.0, std::nullopt});
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.check_impedance == CheckStatus::Pass);
        CHECK(rep.impedance_deviations.empty());
    }

    SECTION("17. Partial unevaluated reference-plane segments report Unavailable instead of Pass") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // In1.Cu has filled GND under F.Cu, while In2.Cu is a signal layer with NO filled reference copper!
        bb.add_seg(5.0, 10.0, 15.0, 10.0, 0.36, "F.Cu", "REF_PARTIAL");
        bb.add_seg(15.0, 10.0, 25.0, 10.0, 0.36, "B.Cu", "REF_PARTIAL");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0);

        SiAuditOptions opts;
        opts.targets.push_back({"REF_PARTIAL", "", false, "", 50.0, 5.0, std::nullopt});
        KiCadPcb pcb = read_kicad_pcb(bb.build());
        for (auto& l : pcb.layers) {
            if (l.canonical_name == "In2.Cu") l.kind = KiCadLayerKind::Signal;
        }
        const SiAuditReport rep = audit_board_signal_integrity(pcb, nullptr, opts);
        CHECK(rep.check_reference_planes == CheckStatus::Unavailable);
    }

    SECTION("18. Signal transition sharing a continuous reference plane requires no return stitching via") {
        MiniPcbBuilder bb;
        bb.num_layers = 6;
        // 6-layer: In2.Cu is a continuous GND plane shared by In1.Cu (above) and In3.Cu (below).
        // Transitioning In1.Cu -> In3.Cu at (20, 10) shares In2.Cu GND -> NO return via required!
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.15, "In1.Cu", "SHARED_REF_SIG");
        bb.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "SHARED_REF_SIG");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.15, "In3.Cu", "SHARED_REF_SIG");
        bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 40.0, 20.0);

        SiAuditOptions opts;
        opts.targets.push_back({"SHARED_REF_SIG", "", false, "", 50.0, 15.0, std::nullopt});
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.audited_transition_count == 0);
        CHECK(rep.check_return_vias == CheckStatus::Pass);
        CHECK(rep.return_via_findings.empty());
    }

    SECTION("19 & 20. Silkscreen text honors multiline, justify, stroke thickness, and absolute KiCad rotation") {
        // Test 19: Left-justified multiline text anchored at (10, 10) extends to +X and +Y, hitting a pad at (13, 12.2).
        MiniPcbBuilder bb19;
        bb19.num_layers = 2;
        bb19.add_smd_pad_fp("U1", 13.0, 12.2, 0.6, 0.6, "F.Cu", "N1");
        bb19.graphics.push_back(
            "\t(gr_text \"LINE1\\nLINE2\" (at 10 10 0) (layer \"F.SilkS\")\n"
            "\t\t(effects (font (size 1 1) (thickness 0.2)) (justify left top))\n"
            "\t)\n");
        const HygieneAuditReport h19 = audit_board_hygiene(read_kicad_pcb(bb19.build()));
        CHECK(h19.counts.silkscreen_hazards == 1);

        // Test 20: Footprint rotated 90 deg with fp_text explicitly at absolute angle 0 deg (horizontal).
        // If fp_rot were erroneously added, text would become vertical and miss the pad at +X=(12.2, 10.0)
        // or falsely hit a pad at +Y=(10.0, 12.2)!
        MiniPcbBuilder bb20;
        bb20.num_layers = 2;
        // Footprint at (10, 10) rotated 90 deg; pad at (10, 12.5) is above/below; pad at (12.0, 10.0) is to the right.
        bb20.add_smd_pad_fp(
            "U_ROT", 10.0, 10.0, 0.4, 0.4, "F.Cu", "N_A", "rect", 90.0,
            "\t\t(fp_text user \"ABCDEF\" (at 0 0 0) (layer \"F.SilkS\") "
            "(effects (font (size 1 1) (thickness 0.15))))\n");
        bb20.add_smd_pad_fp("P_HORIZ", 12.0, 10.0, 0.5, 0.5, "F.Cu", "N_H");
        bb20.add_smd_pad_fp("P_VERT", 10.0, 12.0, 0.5, 0.5, "F.Cu", "N_V");
        const HygieneAuditReport h20 = audit_board_hygiene(read_kicad_pcb(bb20.build()));
        bool hit_horiz = false;
        bool hit_vert = false;
        for (const auto& f : h20.findings) {
            if (f.kind == HygieneKind::SilkscreenHazard) {
                if (f.net_name == "N_H") hit_horiz = true;
                if (f.net_name == "N_V") hit_vert = true;
            }
        }
        CHECK(hit_horiz);
        CHECK_FALSE(hit_vert);
    }

    SECTION("21. Mounting-hole clearance checks other copper pads and filled zones") {
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        bb.add_th_pad_fp("MH1", 20.0, 20.0, 3.2, 3.2, "", "np_thru_hole", "MountingHole:MH_3.2mm");  // radius 1.6 mm
        // SMD pad at (21.9, 20.0), width 0.4 mm -> edge at 21.7 -> 100 um clearance (< 500 um default!).
        bb.add_smd_pad_fp("U_CLOSE", 21.9, 20.0, 0.4, 0.4, "F.Cu", "PAD_MH");
        // Filled zone approaching to x = 21.7 mm (100 um clearance < 500 um default!).
        bb.add_rect_zone("F.Cu", "ZONE_MH", 21.7, 19.0, 25.0, 21.0);

        const HygieneAuditReport h = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(h.counts.mounting_hole_hazards == 2);
        bool saw_pad = false;
        bool saw_zone = false;
        for (const auto& f : h.findings) {
            if (f.kind == HygieneKind::MountingHoleClearance) {
                if (f.net_name == "PAD_MH") saw_pad = true;
                if (f.net_name == "ZONE_MH") saw_zone = true;
            }
        }
        CHECK(saw_pad);
        CHECK(saw_zone);
    }

    SECTION("22. Hygiene findings preserve deterministic tie order across identical sort keys") {
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        // One pad overlapped by two distinct silkscreen graphics (identical pad pos, net, layer).
        bb.add_smd_pad_fp("U1", 10.0, 10.0, 1.0, 1.0, "F.Cu", "TIE_NET");
        bb.graphics.push_back(
            "\t(gr_line (start 9.5 10) (end 10.5 10) (stroke (width 0.15)) (layer \"F.SilkS\"))\n");
        bb.graphics.push_back(
            "\t(gr_line (start 10 9.5) (end 10 10.5) (stroke (width 0.15)) (layer \"F.SilkS\"))\n");
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const HygieneAuditReport r1 = audit_board_hygiene(pcb);
        const HygieneAuditReport r2 = audit_board_hygiene(pcb);
        REQUIRE(r1.counts.silkscreen_hazards == 2);
        REQUIRE(r1.findings.size() == r2.findings.size());
        for (std::size_t i = 0; i < r1.findings.size(); ++i) {
            CHECK(r1.findings[i].reason == r2.findings[i].reason);
            CHECK(r1.findings[i].element_index == r2.findings[i].element_index);
        }
    }

    SECTION("23. Per-net repair connectivity does not retry rejected candidates across unrelated removals") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Net A: two tracks with 1 um air gap bridged by one via -> via is rejected once for connectivity.
        bb.add_smd_pad_fp("A1", 0.0, 0.0, 0.5, 0.5, "F.Cu", "NET_A");
        bb.add_smd_pad_fp("A2", 3.0, 0.201, 0.5, 0.5, "F.Cu", "NET_A");
        bb.add_seg(0.0, 0.0, 1.0, 0.0, 0.20, "F.Cu", "NET_A");
        bb.add_seg(1.0, 0.201, 3.0, 0.201, 0.20, "F.Cu", "NET_A");
        bb.add_via(1.0, 0.10, 0.60, 0.30, "F.Cu", "B.Cu", "NET_A");
        // Net B: 3-segment cascading stub requiring 3 while-loop iterations to prune!
        bb.add_smd_pad_fp("B1", 10.0, 0.0, 0.5, 0.5, "F.Cu", "NET_B");
        bb.add_smd_pad_fp("B2", 14.0, 0.0, 0.5, 0.5, "F.Cu", "NET_B");
        bb.add_seg(10.0, 0.0, 14.0, 0.0, 0.25, "F.Cu", "NET_B");
        bb.add_seg(12.0, 0.0, 12.0, 2.0, 0.25, "F.Cu", "NET_B");
        bb.add_seg(12.0, 2.0, 14.0, 2.0, 0.25, "F.Cu", "NET_B");
        bb.add_seg(14.0, 2.0, 14.0, 4.0, 0.25, "F.Cu", "NET_B");

        const HygieneRepairResult res = apply_safe_hygiene_repairs(read_kicad_pcb(bb.build()));
        CHECK_FALSE(res.refused);
        CHECK(res.connectivity_preserved);
        CHECK(res.removed_stub_segments == 3);
        CHECK(res.removed_dangling_vias == 0);
        // NET_A's bridging via must be rolled back ONLY ONCE (not retried on every NET_B stub iteration!).
        CHECK(res.rolled_back_for_connectivity == 1);
    }
}

// ===========================================================================
// 9. PR #216 Round-4 Review Regressions (all 19 Copilot findings)
// ===========================================================================

TEST_CASE("board_audit: PR #216 round-4 review regressions cover all 19 findings",
          "[board_audit][regression]") {
    SECTION("1. Asymmetric stripline with unequal er1 != er2 uses per-side capacitance weighting") {
        ImpedanceLayerGeometry asym;
        asym.topology = ImpedanceTopology::AsymmetricStripline;
        asym.copper_thickness_um = 1.0;  // thin copper to verify wide-strip parallel-plate limit
        asym.dielectric_h1_um = 100.0;
        asym.dielectric_er1 = 10.0;
        asym.dielectric_h2_um = 400.0;
        asym.dielectric_er2 = 2.0;

        // Wide strip (w = 2000 um >> h1, h2): er_eff must converge toward (10/100 + 2/400) / (1/100 + 1/400) = 8.4
        // (old buggy thickness weighting gave (100*10 + 400*2)/500 = 3.6!).
        const auto wide = solve_impedance(asym, 2000.0);
        REQUIRE(wide.ok);
        CHECK(wide.epsilon_eff == Approx(8.4).margin(0.35));
        CHECK(wide.epsilon_eff > 7.5);
    }

    SECTION("2. Empty reference-net detection does not index arbitrary signal pours as reference copper") {
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        bb.add_seg(5.0, 10.0, 20.0, 10.0, 0.36, "F.Cu", "CLK_SIG");
        // B.Cu is a signal layer with a filled pour on a signal net (no GND/VCC nets on board).
        bb.add_rect_zone("B.Cu", "RANDOM_SIG_POUR", 0.0, 0.0, 30.0, 20.0);

        SiAuditOptions opts;
        opts.targets.push_back({"CLK_SIG", "", false, "", 50.0, 10.0, std::nullopt});
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.check_reference_planes == CheckStatus::Unavailable);
    }

    SECTION("3. Return-via PTH contact uses exact pad copper shape, not max-half-dim circle") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.36, "F.Cu", "SIG_PTH_RECT");
        bb.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "SIG_PTH_RECT");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.36, "B.Cu", "SIG_PTH_RECT");
        // GND planes end at x = 20.4 mm on In1.Cu, full on In2.Cu.
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 20.4, 20.0);
        bb.add_rect_zone("In2.Cu", "GND", 0.0, 0.0, 35.0, 20.0);
        // 1.0 x 3.0 mm rectangular GND PTH pad centered at (21.2, 10.0):
        // X-edge is at 21.2 - 0.5 = 20.7 mm (300 um clear of In1.Cu plane at 20.4 mm!),
        // whereas old max-half-dim circle (r = 1.5 mm) reached 19.7 mm and falsely contacted In1.Cu!
        bb.extra_nets.push_back("GND");
        bb.footprints.push_back(
            "\t(footprint \"Test:RectPTH\" (layer \"F.Cu\") (at 21.2 10)\n"
            "\t\t(property \"Reference\" \"J_RECT\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n"
            "\t\t(pad \"1\" thru_hole rect (at 0 0) (size 1 3) (drill 0.6) (layers \"*.Cu\") (net \"GND\"))\n"
            "\t)\n");

        SiAuditOptions opts;
        opts.targets.push_back({"SIG_PTH_RECT", "", false, "", 50.0, 5.0, std::nullopt});
        opts.return_via_max_distance_um = 2500.0;
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.check_return_vias == CheckStatus::Fail);
        REQUIRE(rep.return_via_findings.size() == 1);
    }

    SECTION("4 & 13. CPWG gap validated before cache lookup, exact key, forwarded only on outer layers") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.h_outer_mm = 0.2104;
        bb.er_outer = 4.6;
        bb.h_inner_mm = 0.20;
        bb.er_inner = 4.4;
        bb.add_seg(5.0, 10.0, 15.0, 10.0, 0.36, "F.Cu", "NET_OK");
        bb.add_seg(5.0, 12.0, 15.0, 12.0, 0.36, "F.Cu", "NET_BAD_CPW");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0);

        // #4: -0.1 um CPWG gap must NOT alias std::nullopt (-1 key) and must refuse cleanly.
        SiAuditOptions opts_bad;
        opts_bad.targets.push_back({"NET_OK", "", false, "", 50.0, 5.0, std::nullopt});
        opts_bad.targets.push_back({"NET_BAD_CPW", "", false, "", 50.0, 5.0, -0.1});
        const SiAuditReport r_bad = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts_bad);
        CHECK(r_bad.check_impedance == CheckStatus::Unavailable);
        REQUIRE_FALSE(r_bad.impedance_unavailable_reasons.empty());
        CHECK_THAT(r_bad.impedance_unavailable_reasons[0], ContainsSubstring("coplanar_gap_um"));

        // #13: Valid CPWG gap on a multi-layer net applies CPWG on F.Cu and stripline on In2.Cu.
        MiniPcbBuilder bb_ml;
        bb_ml.num_layers = 6;
        bb_ml.h_outer_mm = 0.2104;
        bb_ml.er_outer = 4.6;
        bb_ml.h_inner_mm = 0.20;
        bb_ml.er_inner = 4.4;
        // Outer F.Cu trace with CPWG gap 200 um (~46.7 ohm at 360 um) + inner In2.Cu stripline (~50 ohm at 141 um).
        bb_ml.add_seg(5.0, 10.0, 15.0, 10.0, 0.36, "F.Cu", "ML_CPW");
        bb_ml.add_seg(15.0, 10.0, 25.0, 10.0, 0.141, "In2.Cu", "ML_CPW");
        bb_ml.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0);
        bb_ml.add_rect_zone("In3.Cu", "GND", 0.0, 0.0, 30.0, 20.0);
        SiAuditOptions opts_ml;
        opts_ml.targets.push_back({"ML_CPW", "", false, "", 50.0, 6.0, 200.0});
        const SiAuditReport r_ml = audit_board_signal_integrity(read_kicad_pcb(bb_ml.build()), nullptr, opts_ml);
        CHECK(r_ml.check_impedance == CheckStatus::Pass);
        CHECK(r_ml.impedance_unavailable_reasons.empty());
    }

    SECTION("5. Unequal-width coupled differential pair is marked Unavailable instead of mis-evaluated") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.h_outer_mm = 0.20;
        bb.er_outer = 4.4;
        // P trace is 100 um wide, N mate is 400 um wide (edge gap 150 um -> center-to-center 400 um).
        bb.add_seg(5.0, 10.0, 20.0, 10.0, 0.10, "F.Cu", "ASYM_D+");
        bb.add_seg(5.0, 10.40, 20.0, 10.40, 0.40, "F.Cu", "ASYM_D-");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 30.0, 20.0);

        SiAuditOptions opts;
        opts.targets.push_back({"ASYM_D+", "", true, "ASYM_D-", 90.0, 10.0, std::nullopt});
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.check_impedance == CheckStatus::Unavailable);
        REQUIRE_FALSE(rep.impedance_unavailable_reasons.empty());
        CHECK_THAT(rep.impedance_unavailable_reasons[0], ContainsSubstring("unequal conductor widths"));
    }

    SECTION("6. Unresolved shared reference layer (In1.Cu -> In3.Cu over unfilled In2.Cu) returns Unavailable") {
        MiniPcbBuilder bb;
        bb.num_layers = 6;
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.15, "In1.Cu", "UNRES_SIG");
        bb.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "UNRES_SIG");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.15, "In3.Cu", "UNRES_SIG");
        // No filled zone on In2.Cu (power layer, completely unfilled!).

        SiAuditOptions opts;
        opts.targets.push_back({"UNRES_SIG", "", false, "", 50.0, 15.0, std::nullopt});
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.check_return_vias == CheckStatus::Unavailable);
    }

    SECTION("7. Zero audited nets returns Unavailable for return-via check") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 20.0, 20.0);
        SiAuditOptions opts;
        opts.audit_all_signal_nets_for_ref_and_return = false;
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.audited_net_count == 0);
        CHECK(rep.check_return_vias == CheckStatus::Unavailable);
    }

    SECTION("8. Generated pad and via solder-mask openings detect different-net solder-mask bridges") {
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        bb.extra_nets.push_back("PAD_A");
        bb.extra_nets.push_back("PAD_B");
        // Two SMD pads on F.Cu + F.Mask with edge gap 80 um and solder_mask_margin 50 um each:
        // expanded mask openings overlap by 20 um -> dam = -20 um < 50 um -> SolderMaskHazard!
        bb.footprints.push_back(
            "\t(footprint \"Test:FinePitch\" (layer \"F.Cu\") (at 10 10)\n"
            "\t\t(property \"Reference\" \"U_FP\" (at 0 -3) (layer \"F.SilkS\") (hide yes))\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 1.0) (layers \"F.Cu\" \"F.Mask\") (solder_mask_margin 0.05) (net \"PAD_A\"))\n"
            "\t\t(pad \"2\" smd rect (at 0.58 0) (size 0.5 1.0) (layers \"F.Cu\" \"F.Mask\") (solder_mask_margin 0.05) (net \"PAD_B\"))\n"
            "\t)\n");
        // Zero explicit gr_rect/fp_rect mask graphics on the board!
        const HygieneAuditReport h = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(h.counts.solder_mask_hazards >= 1);
        bool saw_bridge = false;
        for (const auto& f : h.findings) {
            if (f.kind == HygieneKind::SolderMaskHazard &&
                f.reason.find("bridge") != std::string::npos) {
                saw_bridge = true;
            }
        }
        CHECK(saw_bridge);
    }

    SECTION("9. Safe repairs refuse partially filled multi-layer netted zones") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        bb.add_smd_pad_fp("U1", 10.0, 10.0, 0.8, 0.8, "F.Cu", "GND");
        bb.add_via(10.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
        bb.extra_nets.push_back("GND");
        // Multi-layer zone declares BOTH In1.Cu and In2.Cu, but only In1.Cu has a filled_polygon!
        bb.zones.push_back(
            "\t(zone (net \"GND\") (net_name \"GND\") (layers \"In1.Cu\" \"In2.Cu\")\n"
            "\t\t(polygon (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))\n"
            "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))\n"
            "\t)\n");
        const HygieneRepairResult res = apply_safe_hygiene_repairs(read_kicad_pcb(bb.build()));
        CHECK(res.refused);
        CHECK_THAT(res.refusal_reason, ContainsSubstring("unfilled"));
        CHECK(res.edits.empty());
    }

    SECTION("10. Repair connectivity guard preserves pad-to-zone connectivity on 1-pad nets") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Single-pad net ONE_GND: one SMD pad on F.Cu connected to an In1.Cu GND pour via an
        // overshooting F.Cu segment (free tip at x=14 -> stub candidate!) and a via at (12, 10).
        // Deleting the overshooting segment would disconnect the pad from the In1.Cu pour!
        bb.add_smd_pad_fp("U1", 10.0, 10.0, 0.6, 0.6, "F.Cu", "ONE_GND");
        bb.add_seg(10.0, 10.0, 14.0, 10.0, 0.25, "F.Cu", "ONE_GND");
        bb.add_via(12.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "ONE_GND");
        bb.add_rect_zone("In1.Cu", "ONE_GND", 8.0, 8.0, 16.0, 12.0);

        const HygieneRepairResult res = apply_safe_hygiene_repairs(read_kicad_pcb(bb.build()));
        CHECK_FALSE(res.refused);
        CHECK(res.connectivity_preserved);
        // Overshooting segment must be rolled back because removing it severs U1 from In1.Cu pour!
        CHECK(res.removed_stub_segments == 0);
        CHECK(res.rolled_back_for_connectivity >= 1);
    }

    SECTION("11. ImprovementGate wirelength objective includes routed copper (arc ...) tracks") {
        MiniPcbBuilder bb_straight;
        bb_straight.num_layers = 2;
        bb_straight.add_seg(0.0, 0.0, 2.0, 2.0, 0.25, "F.Cu", "N1");  // length = 2*sqrt(2) ~= 2.828 mm

        MiniPcbBuilder bb_arc;
        bb_arc.num_layers = 2;
        bb_arc.extra_nets.push_back("N1");
        // 90-deg circular arc of radius 2 mm from (0,0) through (1.4142, 0.5858) to (2,2): length = pi ~= 3.142 mm!
        bb_arc.segments.push_back(
            "\t(arc (start 0 0) (mid 1.4142 0.5858) (end 2 2) (width 0.25) (layer \"F.Cu\") (net \"N1\"))\n");

        const double obj_straight = compute_board_objective(read_kicad_pcb(bb_straight.build()));
        const double obj_arc = compute_board_objective(read_kicad_pcb(bb_arc.build()));
        CHECK(obj_straight == Approx(2.8284).margin(0.01));
        CHECK(obj_arc == Approx(3.1416).margin(0.05));
        CHECK(obj_arc > obj_straight);
    }

    SECTION("12. ImprovementGate rejects violation swaps and connected-pair swaps even when counts improve") {
        ImprovementGate gate;

        // Swap violation A+B for new violation C (aggregate count drops 2 -> 1, MUST reject!).
        BoardGrade b_v;
        b_v.drc_violations = 2;
        b_v.objective_score = 100.0;
        b_v.violation_ids = {"clear:N1:N2", "clear:N3:N4"};
        BoardGrade a_v;
        a_v.drc_violations = 1;
        a_v.objective_score = 50.0;
        a_v.violation_ids = {"short:N5:N6"};
        const auto rec_v = gate.evaluate("swap_drc", b_v, a_v);
        CHECK_FALSE(rec_v.accepted);
        CHECK_THAT(rec_v.reason, ContainsSubstring("introduced new DRC violation"));

        // Break connected pair P1-P2 while routing P3-P4 and P5-P6 (unrouted drops 2 -> 1, MUST reject!).
        BoardGrade b_c;
        b_c.unrouted_connections = 2;
        b_c.objective_score = 100.0;
        b_c.connected_pair_ids = {"P1-P2"};
        BoardGrade a_c;
        a_c.unrouted_connections = 1;
        a_c.objective_score = 80.0;
        a_c.connected_pair_ids = {"P3-P4", "P5-P6"};
        const auto rec_c = gate.evaluate("swap_conn", b_c, a_c);
        CHECK_FALSE(rec_c.accepted);
        CHECK_THAT(rec_c.reason, ContainsSubstring("broke previously connected pair"));

        // Monotonic improvement (keeps P1-P2 and fixes clear:N3:N4 without adding new violations) -> Accept!
        BoardGrade a_ok = b_v;
        a_ok.drc_violations = 1;
        a_ok.violation_ids = {"clear:N1:N2"};
        const auto rec_ok = gate.evaluate("clean_fix", b_v, a_ok);
        CHECK(rec_ok.accepted);
    }

    SECTION("14. Spatial reference-polygon index matches crossing & void queries on dense multi-pour planes") {
        MiniPcbBuilder bb;
        bb.num_layers = 4;
        // Tile 30 GND strips with a 0.5 mm split gap at x = [15.0 .. 15.5] mm across In1.Cu.
        for (int i = 0; i < 15; ++i) {
            bb.add_rect_zone("In1.Cu", "GND", static_cast<double>(i), 0.0, static_cast<double>(i) + 1.0, 20.0);
        }
        for (int i = 0; i < 15; ++i) {
            bb.add_rect_zone("In1.Cu", "GND", 15.5 + static_cast<double>(i), 0.0, 16.5 + static_cast<double>(i), 20.0);
        }
        bb.add_seg(2.0, 10.0, 28.0, 10.0, 0.36, "F.Cu", "SPATIAL_SIG");

        SiAuditOptions opts;
        opts.targets.push_back({"SPATIAL_SIG", "", false, "", 50.0, 5.0, std::nullopt});
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.check_reference_planes == CheckStatus::Fail);
        REQUIRE(rep.reference_splits.size() == 1);
        CHECK(rep.reference_splits[0].kind == ReferenceSplitKind::PlaneVoid);
        CHECK(rep.reference_splits[0].gap_length_um == Approx(500.0).margin(2.0));
    }

    SECTION("15 & 16. Stacked same-net return vias across intermediate layer stitch In1.Cu and In4.Cu") {
        MiniPcbBuilder bb;
        bb.num_layers = 6;
        // 6-layer board: F.Cu (ref In1.Cu GND) -> B.Cu (ref In4.Cu GND).
        bb.add_seg(10.0, 10.0, 20.0, 10.0, 0.36, "F.Cu", "STACK_RV_SIG");
        bb.add_via(20.0, 10.0, 0.6, 0.3, "F.Cu", "B.Cu", "STACK_RV_SIG");
        bb.add_seg(20.0, 10.0, 30.0, 10.0, 0.36, "B.Cu", "STACK_RV_SIG");
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 40.0, 20.0);
        bb.add_rect_zone("In4.Cu", "GND", 0.0, 0.0, 40.0, 20.0);
        // Farther through-via at (25.0, 10.0) (5 mm away -> fails 2.5 mm limit),
        // PLUS a stacked blind GND return via pair at (20.8, 10.0) meeting on In2.Cu:
        // F.Cu..In2.Cu contacts In1.Cu, In2.Cu..B.Cu contacts In4.Cu -> distance 0.8 mm -> Pass!
        bb.add_via(25.0, 10.0, 0.5, 0.25, "F.Cu", "B.Cu", "GND");
        bb.vias.push_back(
            "\t(via blind (at 20.8 10) (size 0.5) (drill 0.25) (layers \"F.Cu\" \"In2.Cu\") (net \"GND\"))\n");
        bb.vias.push_back(
            "\t(via blind (at 20.8 10) (size 0.5) (drill 0.25) (layers \"In2.Cu\" \"B.Cu\") (net \"GND\"))\n");

        SiAuditOptions opts;
        opts.targets.push_back({"STACK_RV_SIG", "", false, "", 50.0, 10.0, std::nullopt});
        opts.return_via_max_distance_um = 2500.0;
        const SiAuditReport rep = audit_board_signal_integrity(read_kicad_pcb(bb.build()), nullptr, opts);
        CHECK(rep.audited_transition_count == 1);
        CHECK(rep.check_return_vias == CheckStatus::Pass);
        CHECK(rep.return_via_findings.empty());
    }

    SECTION("17. Small NPTH connector locating peg does not trigger false mounting-hole clearance error") {
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        // 0.8 mm NPTH locating peg on connector J1 (below 2.0 mm mounting_hole_min_drill_um, not named MH*).
        bb.add_th_pad_fp("J1", 20.0, 20.0, 0.8, 0.8, "", "np_thru_hole", "Connector_USB:USB_C");
        // SMD pad 300 um from the peg edge (would falsely fail 500 um mounting-hole clearance if peg treated as MH!).
        bb.add_smd_pad_fp("J1_P", 20.9, 20.0, 0.4, 0.4, "F.Cu", "USB_D+");
        const HygieneAuditReport h = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(h.counts.mounting_hole_hazards == 0);
    }

    SECTION("18. Collinear chained segments sharing an endpoint do not trigger false SoftSliverJoint") {
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        // Pad at (0,0) -> (5,0) -> (5.05, 0) -> (10,0): the middle bridge segment shares endpoints
        // with both adjacent collinear segments and has length 50 um (>= 25 um micro_segment_um),
        // with its far vertex 50 um (<= 60 um sliver_gap_max_um) from the neighbor segment!
        bb.add_smd_pad_fp("P1", 0.0, 0.0, 0.6, 0.6, "F.Cu", "CHAIN_NET");
        bb.add_smd_pad_fp("P2", 10.0, 0.0, 0.6, 0.6, "F.Cu", "CHAIN_NET");
        bb.add_seg(0.0, 0.0, 5.0, 0.0, 0.25, "F.Cu", "CHAIN_NET");
        bb.add_seg(5.0, 0.0, 5.05, 0.0, 0.25, "F.Cu", "CHAIN_NET");
        bb.add_seg(5.05, 0.0, 10.0, 0.0, 0.25, "F.Cu", "CHAIN_NET");

        const HygieneAuditReport h = audit_board_hygiene(read_kicad_pcb(bb.build()));
        CHECK(h.counts.soft_sliver_joints == 0);
    }

    SECTION("19. format_board_audit_json imbues std::locale::classic() against grouping C++ global locales") {
        struct CommaGroupingPunct : std::numpunct<char> {
            char do_thousands_sep() const override { return ','; }
            std::string do_grouping() const override { return "\3"; }
        };
        struct GlobalLocaleGuard {
            std::locale prev;
            GlobalLocaleGuard() : prev(std::locale::global(std::locale(std::locale::classic(), new CommaGroupingPunct))) {}
            ~GlobalLocaleGuard() { std::locale::global(prev); }
        } guard;

        BoardAuditReport rep;
        rep.si.audited_segment_count = 12345;
        rep.hygiene.counts.orphan_stubs = 1234;
        const std::string json = format_board_audit_json(rep);
        CHECK_THAT(json, ContainsSubstring("\"audited_segment_count\": 12345"));
        CHECK_THAT(json, ContainsSubstring("\"orphan_stubs\":1234"));
        CHECK(json.find("12,345") == std::string::npos);
        CHECK(json.find("1,234") == std::string::npos);
    }
}

// Item 142 records what the checks can distinguish. When a check gains the
// missing measurement, replace the equality with the expected finding.
TEST_CASE("board_audit: limits of the electrical and manufacturing checks", "[board_audit][item142]") {
    SECTION("A routing plan accepts a preset tier but cannot carry a service revision in that field") {
        const auto preset = parse_routing_plan_json(R"({
            "schema_version": 1, "fab_tier": "advanced",
            "stages": [{"id": "check", "stage": "verify"}]})");
        REQUIRE(preset.ok);
        CHECK(preset.plan.fab_tier == FabTier::Advanced);
        const auto service = parse_routing_plan_json(R"({
            "schema_version": 1, "fab_tier": {"name": "advanced", "revision": 2},
            "stages": [{"id": "check", "stage": "verify"}]})");
        REQUIRE_FALSE(service.ok);
        REQUIRE(service.errors.size() == 1);
        CHECK(service.errors.front().path == "fab_tier");
    }

    SECTION("A physical stub limit needs a layer thickness") {
        Board b;
        b.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
        b.nets.resize(1);
        b.nets[0].name = "CLK";
        b.vias.push_back({"TH", 600, 300, 0, 3});
        b.fixed_vias.push_back({0, 0, {5000, 5000}});
        b.fixed_wires = {{0, 0, 200, {{1000, 5000}, {5000, 5000}}},
                         {0, 1, 200, {{5000, 5000}, {9000, 5000}}}};
        b.via_span_rules.max_stub_um = 350;
        // The two unused steps have no physical length until the rule specifies the thickness.
        const auto missing = validate_via_span_rules(b);
        REQUIRE(missing.size() == 1);
        CHECK(missing.front().code == "invalid_rule");
        b.via_span_rules.dielectric_thickness_um = 200;
        const auto issues = validate_via_span_rules(b);
        REQUIRE(issues.size() == 1);
        CHECK(issues.front().code == "stub_length");
        b.via_span_rules.dielectric_thickness_um = 175;
        CHECK(validate_via_span_rules(b).empty());
    }

    SECTION("The drill check does not distinguish two ring widths") {
        for (double ring_mm : {0.05, 0.15}) {
            MiniPcbBuilder bb;
            bb.add_via(5, 5, 0.3 + 2 * ring_mm, 0.3, "F.Cu", "B.Cu", "GND");
            const auto pcb = read_kicad_pcb(bb.build());
            REQUIRE(pcb.vias.size() == 1);
            const auto& via = pcb.vias.front();
            REQUIRE((via.size_um - via.drill_um) / 2 == Approx(1000 * ring_mm));
            const auto drills = audit_fab_drills(pcb);
            REQUIRE(drills.via_drills_checked == 1);
            CHECK(drills.passed());
            FabDrillAuditOptions limits;
            limits.min_drill_um = 350;
            CHECK_FALSE(audit_fab_drills(pcb, limits).passed());
        }
    }

    SECTION("The width of a rotated surface pad changes without an audit fault") {
        const auto report = [](double width_mm) {
            MiniPcbBuilder bb;
            // KiCad saves the pad angle in the board frame.
            bb.footprints.push_back(R"((footprint "Test:SMD" (layer "F.Cu") (at 10 10 30)
                (property "Reference" "U1")
                (pad "1" smd rect (at 0 0 30) (size )" + std::to_string(width_mm) +
                R"( 1) (layers "F.Cu") (net "CLK"))))");
            const auto pcb = read_kicad_pcb(bb.build());
            REQUIRE(pcb.footprints.size() == 1);
            REQUIRE(pcb.footprints[0].pads.size() == 1);
            const auto& pad = pcb.footprints[0].pads[0];
            REQUIRE(pad.size_um.x == Approx(1000 * width_mm));
            REQUIRE(pad.rotation_deg == Approx(30));
            const auto audit = audit_board(pcb);
            CHECK(audit.hygiene.findings.empty());
            CHECK(audit.fab_profile.hard_limits_passed());
            CHECK(audit.fab_profile.hard_limit_findings.empty());
            return audit.finding_witnesses.board_geometry_digest;
        };
        const auto narrow = report(0.2);
        CHECK_FALSE(narrow.empty());
        CHECK(narrow != report(0.4));
    }

    SECTION("Changes in parallel length or surface gap change geometry without an audit fault") {
        const auto report = [](double gap_mm, double overlap_mm) {
            MiniPcbBuilder bb;
            bb.add_rect_zone("In1.Cu", "GND", 0, 0, 50, 30);
            const auto trace = [&](const std::string& net, double x, double y) {
                bb.add_smd_pad_fp(net + "1", x, y, 0.2, 0.2, "F.Cu", net);
                bb.add_smd_pad_fp(net + "2", x + 20, y, 0.2, 0.2, "F.Cu", net);
                bb.add_seg(x, y, x + 20, y, 0.2, "F.Cu", net);
            };
            trace("CLK", 5, 10);
            trace("HV", 25 - overlap_mm, 10.2 + gap_mm);
            const auto pcb = read_kicad_pcb(bb.build());
            REQUIRE(pcb.segments.size() == 2);
            const auto& a = pcb.segments[0];
            const auto& b = pcb.segments[1];
            REQUIRE(b.start_um.y - a.start_um.y - (a.width_um + b.width_um) / 2 == Approx(1000 * gap_mm));
            REQUIRE(a.end_um.x - b.start_um.x == Approx(1000 * overlap_mm));
            BoardAuditOptions opt;
            opt.si.audit_all_signal_nets_for_ref_and_return = true;
            const auto audit = audit_board(pcb, nullptr, opt);
            REQUIRE(audit.si.audited_net_count == 2);
            REQUIRE(audit.si.check_reference_planes == CheckStatus::Pass);
            REQUIRE(audit.hygiene.findings.empty());
            REQUIRE(audit.fab_profile.hard_limits_passed());
            REQUIRE(audit.si.reference_splits.empty());
            return audit.finding_witnesses.board_geometry_digest;
        };
        const auto close = report(0.3, 20);
        CHECK_FALSE(close.empty());
        CHECK(close != report(3, 20));
        CHECK(close != report(0.3, 2));
    }

    SECTION("The supply distance does not include the return path") {
        for (double return_y : {8.0, 18.0}) {
            MiniPcbBuilder bb;
            bb.num_layers = 2;
            bb.footprints.push_back(R"(
                (footprint "Test:IC" (layer "F.Cu") (at 5 5) (property "Reference" "U1")
                    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "+3V3"))
                    (pad "2" smd rect (at 0 2) (size 1 1) (layers "F.Cu") (net "GND")))
                (footprint "Test:Cap" (layer "F.Cu") (at 11 5) (property "Reference" "C1")
                    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "+3V3"))
                    (pad "2" smd rect (at 0 2) (size 1 1) (layers "F.Cu") (net "GND")))
            )");
            bb.add_seg(5, 5, 11, 5, 0.2, "F.Cu", "+3V3");
            bb.add_seg(5, 7, 5, return_y, 0.2, "F.Cu", "GND");
            bb.add_seg(5, return_y, 11, return_y, 0.2, "F.Cu", "GND");
            bb.add_seg(11, return_y, 11, 7, 0.2, "F.Cu", "GND");
            const auto pcb = read_kicad_pcb(bb.build());
            double ground_um = 0;
            for (const auto* seg : pcb.segments_on_net("GND")) ground_um += seg->length_um();
            REQUIRE(ground_um == Approx(return_y == 8 ? 8000 : 28000));
            DecouplingAuditOptions opt;
            opt.min_ic_pins = 2;
            opt.max_routed_distance_mm = 5;
            const auto audit = audit_decoupling_proximity(pcb, opt);
            REQUIRE(audit.findings.size() == 1);
            const auto& finding = audit.findings.front();
            REQUIRE(finding.distance_basis == "routed_copper");
            REQUIRE(finding.routed_distance_um.has_value());
            CHECK(*finding.routed_distance_um == Approx(6000));
            opt.max_routed_distance_mm = 7;
            CHECK(audit_decoupling_proximity(pcb, opt).coupled_ic_supply_pins == 1);
        }
    }

    SECTION("Zone signatures record fill changes without a balance or fence warning") {
        const auto report = [](double bottom_width, double middle_x) {
            MiniPcbBuilder bb;
            bb.num_layers = 2;
            bb.graphics.push_back("(gr_rect (start 0 0) (end 24 14) (layer \"Edge.Cuts\"))\n");
            bb.add_rect_zone("F.Cu", "GND", 2, 2, 22, 12);
            bb.add_rect_zone("B.Cu", "GND", 2, 2, 2 + bottom_width, 12);
            for (double x : {3.0, middle_x, 11.0})
                bb.add_via(x, 3, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
            const auto pcb = read_kicad_pcb(bb.build());
            REQUIRE(pcb.zones.size() == 2);
            REQUIRE(pcb.zones[1].filled_polygons.size() == 1);
            const auto& points = pcb.zones[1].filled_polygons[0].pts_um;
            REQUIRE(points.size() >= 4);
            REQUIRE(points[1].x - points[0].x == Approx(bottom_width * 1000));
            REQUIRE(pcb.vias.size() == 3);
            REQUIRE(pcb.vias[2].position_um.x - pcb.vias[1].position_um.x == Approx((11 - middle_x) * 1000));
            const auto audit = audit_board(pcb);
            REQUIRE(audit.hygiene.counts.dangling_vias == 0);
            REQUIRE(audit.hygiene.findings.empty());
            REQUIRE(audit.fab_profile.hard_limits_passed());
            REQUIRE(audit.antipad_sliver.total_findings() == 0);
            REQUIRE(audit.zone_signature.zones.size() == 2);
            return audit.zone_signature.to_json();
        };
        const auto balanced = report(20, 7);
        CHECK(balanced != report(10, 7));
        CHECK(balanced == report(20, 4));
    }
}

TEST_CASE("A matched trace over a solid reference has no SI or hygiene faults", "[board_audit][item142]") {
    MiniPcbBuilder bb;
    bb.add_smd_pad_fp("U1", 5, 10, 1, 1, "F.Cu", "CLK");
    bb.add_smd_pad_fp("U2", 25, 10, 1, 1, "F.Cu", "CLK");
    bb.add_seg(5, 10, 25, 10, 0.35, "F.Cu", "CLK");
    bb.add_rect_zone("In1.Cu", "GND", 0, 0, 30, 20);
    UnifiedAuditOptions opt;
    opt.board_audit.si.targets.push_back({"CLK", "", false, "", 50, 10, std::nullopt});
    const auto result = run_unified_board_audit(read_kicad_pcb(bb.build()), nullptr, opt);
    const auto& board = result.board_audit;
    CHECK(board.si.audited_net_count == 1);
    CHECK(board.si.check_impedance == CheckStatus::Pass);
    CHECK(board.si.check_reference_planes == CheckStatus::Pass);
    CHECK(board.si.impedance_deviations.empty());
    CHECK(board.si.reference_splits.empty());
    CHECK(board.hygiene.counts.total() == 0);
    CHECK(board.hygiene.findings.empty());
    const auto html = render_unified_audit_html(result);
    CHECK_THAT(html, ContainsSubstring("No signal-integrity findings."));
    CHECK_THAT(html, ContainsSubstring("No hygiene hazards detected."));
    const auto json = format_unified_audit_json(result);
    CHECK_THAT(json, ContainsSubstring(R"("impedance_deviations": [])"));
    CHECK_THAT(json, ContainsSubstring(R"("reference_splits": [])"));
}

TEST_CASE("A filled bridge meets its terminal and transfer limits", "[board_audit][item142]") {
    MiniPcbBuilder bb;
    bb.add_smd_pad_fp("L1", 5, 5, 1, 1, "F.Cu", "OUT");
    bb.add_smd_pad_fp("C1", 15, 5, 1, 1, "F.Cu", "OUT");
    bb.add_rect_zone("F.Cu", "OUT", 3, 3, 17, 7);
    bb.add_rect_zone("B.Cu", "OUT", 3, 3, 17, 7);
    bb.add_via(7, 5, 0.6, 0.3, "F.Cu", "B.Cu", "OUT");
    auto pcb = read_kicad_pcb(bb.build());
    ZoneFamilyMemberSpec bus;
    bus.name = "output";
    bus.net = "OUT";
    bus.layers = {"F.Cu"};
    bus.required_pads = {"L1-1", "C1-1"};
    bus.max_load_vias = 1;
    auto& transfer = bus.parallel_transfer.emplace();
    transfer.target_zone_name = "parallel";
    transfer.target_layers = {"B.Cu"};
    transfer.anchor_pad = "L1-1";
    transfer.min_vias = 1;
    BoardAuditOptions options;
    options.zone_families.push_back({"rail", true, 250, {bus}});
    const auto good = audit_board(pcb, nullptr, options);
    const auto& report = good.power_stage_pours;
    REQUIRE(report.enabled);
    REQUIRE(report.members.size() == 1);
    CHECK(report.members.front().all_terminals_connected);
    CHECK(report.members.front().measured_neck_um >= 250);
    CHECK(report.members.front().transfer_vias_found == 1);
    CHECK(report.passed);
    CHECK(report.findings.empty());
    CHECK_THAT(format_board_audit_json(good), ContainsSubstring("\"power_stage_pours\""));

    pcb.vias.clear();
    const auto bad = audit_board(pcb, nullptr, options);
    CHECK_FALSE(bad.power_stage_pours.passed);
    REQUIRE(bad.power_stage_pours.findings.size() == 1);
    CHECK(bad.power_stage_pours.findings.front().code == PowerStageAuditCode::TransferViaShortfall);
    CHECK_THAT(format_board_audit_json(bad), ContainsSubstring("power_stage.transfer_via_shortfall"));
}

TEST_CASE("IMU spacing and power width each use their own limit", "[board_audit][item142]") {
    MiniPcbBuilder bb;
    bb.add_smd_pad_fp("U1", 5, 5, 1, 1, "F.Cu", "GND");
    bb.add_smd_pad_fp("L1", 35, 5, 1, 1, "F.Cu", "+5V");
    bb.add_smd_pad_fp("C1", 45, 5, 1, 1, "F.Cu", "+5V");
    bb.add_seg(35, 5, 45, 5, 0.4, "F.Cu", "+5V");
    const auto pcb = read_kicad_pcb(bb.build());
    ImuSpacingOptions imu;
    imu.imu_refs = {"U1"};
    imu.inductor_refs = {"L1"};
    imu.high_current_nets = {"+5V"};
    const auto safe = audit_imu_spacing(pcb, {}, imu);
    CHECK(safe.checked_imus == 1);
    CHECK(safe.checked_inductors == 1);
    CHECK(safe.checked_high_current_nets == 1);
    CHECK(safe.findings.empty());
    imu.min_inductor_distance_um = 31000;
    imu.min_high_current_distance_um = 31000;
    CHECK(audit_imu_spacing(pcb, {}, imu).findings.size() == 2);
    PowerThinRunOptions power;
    power.power_nets = {"+5V"};
    CHECK(list_power_net_thin_runs(pcb, power).runs.size() == 1);
    power.thin_width_threshold_um = 350;
    CHECK(list_power_net_thin_runs(pcb, power).runs.empty());
}

TEST_CASE("Silk text on the height limit and outside the body passes", "[board_audit][item142]") {
    for (bool fault : {true, false}) {
        MiniPcbBuilder bb;
        bb.add_smd_pad_fp("U1", 10, 10, 1, 1, "F.Cu", "GND", "rect", 0,
                          R"((fp_rect (start -3 -3) (end 3 3) (layer "F.Fab")))");
        const std::string x = fault ? "12" : "20";
        const std::string height = fault ? "0.7" : "0.8";
        bb.graphics.push_back("(gr_text \"X\" (at " + x + " 10) (layer \"F.SilkS\")"
                              " (effects (font (size 1 " + height + ") (thickness 0.15))))\n");
        const auto result = run_unified_board_audit(read_kicad_pcb(bb.build()));
        CHECK(result.board_audit.hygiene.counts.silkscreen_hazards == (fault ? 2 : 0));
        const auto html = render_unified_audit_html(result);
        const auto json = format_unified_audit_json(result);
        for (const auto* reason : {"gr_text:X height", "lies under part body U1"}) {
            CHECK((json.find(reason) != std::string::npos) == fault);
            CHECK((html.find(reason) != std::string::npos) == fault);
        }
    }
}

TEST_CASE("Return current below the warning limit still has a measurement", "[board_audit][item142]") {
    MiniPcbBuilder bb;
    bb.num_layers = 2;
    bb.graphics.push_back("(gr_rect (start 0 0) (end 20 10) (layer \"Edge.Cuts\"))\n");
    bb.add_smd_pad_fp("J1", 2, 5, 1, 1, "B.Cu", "GND");
    bb.add_smd_pad_fp("J2", 18, 5, 1, 1, "B.Cu", "GND");
    bb.add_smd_pad_fp("U1", 10, 5, 1, 1, "F.Cu", "S");
    bb.add_seg(2, 5, 18, 5, 2, "B.Cu", "GND");
    const auto pcb = read_kicad_pcb(bb.build());
    auto board = ThermalDcBoard::from_kicad_pcb(pcb);
    board.pad_currents = {{"GND", "J1", "1", 0.1, std::nullopt}, {"GND", "J2", "1", -0.1, 0.0}};
    ThermalDcOptions dc;
    dc.cell_size_um = 250;
    const auto result = solve_dc_net(board, "GND", dc);
    REQUIRE(result.ok);
    SensitivePartReturnCurrentOptions limits;
    limits.explicit_part_refs = {"U1"};
    const auto report = analyze_return_current_under_sensitive_parts(pcb, board, {result}, limits);
    REQUIRE(report.entries.size() == 1);
    CHECK(report.entries.front().ref == "U1");
    CHECK(report.entries.front().peak_linear_a_mm > 0);
    CHECK_FALSE(report.entries.front().exceeds_threshold);
}

TEST_CASE("A module over a screw and nearby vias give distinct report rows", "[board_audit][item142]") {
    for (bool crowded : {true, false}) {
        MiniPcbBuilder bb;
        bb.add_th_pad_fp("MH1", 10, 10, 3.2, 3.2, "", "np_thru_hole", "MountingHole:M3");
        bb.add_smd_pad_fp("MOD1", crowded ? 10 : 30, 10, 1, 1, "F.Cu", "S", "rect", 0,
                          R"((fp_rect (start -6 -6) (end 6 6) (layer "F.CrtYd")))");
        const double x = crowded ? 13 : 18;
        bb.add_via(x, 10, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
        bb.add_via(x, crowded ? 10.45 : 12, 0.6, 0.3, "F.Cu", "B.Cu", "GND");
        const auto result = run_unified_board_audit(read_kicad_pcb(bb.build()));
        const auto& counts = result.board_audit.assembly_placement.counts;
        CHECK((counts.hole_covered > 0) == crowded);
        CHECK((counts.hole_head_clear > 0) == crowded);
        const auto json = format_unified_audit_json(result);
        const auto html = render_unified_audit_html(result);
        for (const std::string rule : {"hole-covered", "hole-head-clear", "via_to_via"}) {
            CAPTURE(rule);
            const std::string key = rule == "via_to_via" ? "code" : "class";
            CHECK((json.find("\"" + key + "\":\"" + rule + "\"") != std::string::npos) == crowded);
            CHECK((html.find("<td><code>" + rule + "</code></td>") != std::string::npos) == crowded);
        }
    }
}

static std::vector<FindingWitness> pour_witnesses(const KiCadPcb& pcb, const BoardAuditReport& board) {
    auto witnesses = build_finding_witness_bundle(pcb, board).witnesses;
    std::erase_if(witnesses, [](const auto& w) { return w.rule_id != "pour_intrusion"; });
    return witnesses;
}

TEST_CASE("board_audit: a track crosses the pour but its clearance band does not count",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("F.Cu", "GND", 1, 1, 9, 9);
    bb.add_seg(0, 5, 10, 5, 0.2, "F.Cu", "CLK");
    bb.add_seg(0, 0.8, 10, 0.8, 0.2, "F.Cu", "NEAR");
    bb.add_seg(0, 6, 10, 6, 0.2, "F.Cu", "GND");
    bb.add_seg(0, 7, 10, 7, 0.2, "B.Cu", "OTHER");
    const auto report = audit_board_hygiene(read_kicad_pcb(bb.build()));
    REQUIRE(report.counts.pour_intrusions == 1);
    REQUIRE(report.pours.size() == 1);
    const auto& row = report.pours.front();
    CHECK(row.cut);
    CHECK(row.intrusions == 1);
    CHECK(row.length_inside_um == Approx(8000));
    CHECK(row.offending_nets == std::vector<std::string>{"CLK"});
}

TEST_CASE("board_audit: count foreign vias only on the zone layers they span",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("In1.Cu", "VCC", 1, 1, 9, 9);
    bb.add_via(3, 3, 0.6, 0.3, "F.Cu", "B.Cu", "DATA");
    bb.add_via(4, 4, 0.6, 0.3, "F.Cu", "In1.Cu", "CLK");
    auto pcb = read_kicad_pcb(bb.build());
    pcb.zones.front().layers.push_back("In2.Cu");
    const auto report = audit_board_hygiene(pcb);
    REQUIRE(report.pours.size() == 2);
    CHECK(report.counts.pour_intrusions == 3);
    CHECK(report.pours[0].intrusions == 2);
    CHECK(report.pours[1].intrusions == 1);
    CHECK(report.pours[1].offending_nets == std::vector<std::string>{"DATA"});
    CHECK_FALSE(report.pours[0].cut);
    CHECK(report.pours[0].length_inside_um == 0);
    BoardAuditReport board;
    board.hygiene = audit_pour_intrusions(pcb);
    const auto witnesses = pour_witnesses(pcb, board);
    REQUIRE(witnesses.size() == 3);
    for (const auto& w : witnesses) {
        CHECK(w.object_id.starts_with("via|"));
        CHECK(w.highlight_allowed);
        CHECK(w.layer != "F.Cu");
        CHECK(w.layer != "B.Cu");
    }
}

TEST_CASE("board_audit: clip concave pours, cutouts, tangencies and edge overlap",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("F.Cu", "GND", 0, 0, 10, 10);
    bb.add_seg(-2, 6, 12, 6, 0.1, "F.Cu", "SIG");
    auto pcb = read_kicad_pcb(bb.build());
    auto& z = pcb.zones.front();
    z.filled_polygons.clear();
    z.outline_um = {{0, 0}, {10000, 0}, {10000, 10000}, {7000, 10000},
                    {7000, 3000}, {3000, 3000}, {3000, 10000}, {0, 10000}};
    const auto report = audit_pour_intrusions(pcb);
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings.front().kind == HygieneKind::PourIntrusion);
    CHECK(report.pours.at(0).length_inside_um == Approx(6000));
    CHECK(report.pours.at(0).cut);
    std::swap(pcb.segments.front().start_um, pcb.segments.front().end_um);
    CHECK(audit_pour_intrusions(pcb).pours.at(0).length_inside_um == Approx(6000));

    bb.zones.front().insert(bb.zones.front().find("(filled_polygon"),
        "(polygon (pts (xy 2 2) (xy 8 2) (xy 8 8) (xy 2 8))) ");
    bb.add_via(5, 5, 0.6, 0.3, "F.Cu", "B.Cu", "IN_HOLE");
    bb.add_seg(3, 5, 6, 5, 0.1, "F.Cu", "IN_HOLE");
    bb.add_seg(-1, -0.1, 11, -0.1, 0.2, "F.Cu", "TANGENT");
    bb.add_seg(-1, -0.09, 11, -0.09, 0.2, "F.Cu", "EDGE");
    auto unfilled = read_kicad_pcb(bb.build());
    unfilled.zones.front().filled_polygons.clear();
    const auto cutout = audit_pour_intrusions(unfilled);
    REQUIRE(cutout.pours.size() == 1);
    CHECK(cutout.pours[0].length_inside_um == Approx(4000));
    CHECK(cutout.pours[0].offending_nets == std::vector<std::string>{"EDGE", "SIG"});
    CHECK(cutout.pours[0].intrusions == 2);
    CHECK(cutout.findings.at(1).pos_um.x >= 0);
    CHECK(cutout.findings.at(1).pos_um.x <= 10000);
}

TEST_CASE("board_audit: one arc has one finding and its circular length",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("F.Cu", "/power/VIN", -1, -3, 1, 0);
    bb.add_rect_zone("B.Cu", "GND", -1, -3, 1, 0);
    bb.add_rect_zone("F.Cu", "SIG", -1, -3, 1, 0);
    bb.add_rect_zone("F.Cu", "GND", -1, -3, 1, 0);
    auto pcb = read_kicad_pcb(bb.build());
    pcb.zones.back().is_keepout = true;
    KiCadArc arc;
    arc.layer = "F.Cu";
    arc.net_name = "CLK";
    arc.width_um = 100;
    arc.start_um = {-2000, 0};
    arc.mid_um = {0, -2000};
    arc.end_um = {2000, 0};
    pcb.arcs.push_back(arc);
    const auto r = audit_pour_intrusions(pcb);
    REQUIRE(r.pours.size() == 2);
    REQUIRE(r.findings.size() == 1);
    CHECK(r.pours[0].length_inside_um == Approx(2000 * std::acos(-1.0) / 3));
    CHECK(r.pours[0].cut);
    CHECK(r.pours[1].intrusions == 0);
}

TEST_CASE("board_audit: compare min-cut on the same outline with and without foreign copper",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("F.Cu", "BUS", 0, 0, 10, 4);
    bb.add_smd_pad_fp("J1", 1, 2, 1, 2, "F.Cu", "BUS");
    bb.add_smd_pad_fp("J2", 9, 2, 1, 2, "F.Cu", "BUS");
    bb.add_seg(5, -1, 5, 5, 1, "F.Cu", "A&B");
    const auto pcb = read_kicad_pcb(bb.build());
    HygieneAuditOptions options;
    auto& c = options.net_currents.emplace_back();
    c.net = "BUS";
    c.current_a = 2;
    const auto r = audit_pour_intrusions(pcb, options);
    REQUIRE(r.pours.size() == 1);
    REQUIRE(r.pours[0].cross_sections.size() == 1);
    const auto& section = r.pours[0].cross_sections[0];
    INFO(section.error);
    REQUIRE(section.error.empty());
    REQUIRE(section.without_foreign_mm2.has_value());
    CHECK(*section.without_foreign_mm2 > 0);
    CHECK(section.with_foreign_mm2 == 0);
    CHECK(section.from_pin == "J1-1");
    CHECK(section.to_pin == "J2-1");
    auto clean = pcb;
    clean.segments.clear();
    const auto before = audit_pour_intrusions(clean, options);
    const auto& uncut = before.pours.at(0).cross_sections.at(0);
    CHECK(uncut.with_foreign_mm2 == uncut.without_foreign_mm2);
    UnifiedAuditResult result;
    result.board_audit.hygiene = r;
    const auto json = format_unified_audit_json(result);
    CHECK_THAT(json, ContainsSubstring("\"pour_intrusions\":1"));
    CHECK_THAT(json, ContainsSubstring("\"with_foreign_mm2\":0"));
    CHECK_THAT(json, ContainsSubstring("\"cut\":true"));
    CHECK_THAT(format_board_audit_json(result.board_audit), ContainsSubstring("\"pours\": [{"));
    CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("A&amp;B"));
    CHECK_THAT(json, ContainsSubstring("simulation, not validated against a measurement"));
    CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("simulation, not validated against a measurement"));
    CHECK(json == format_unified_audit_json(result));

    // Same-net copper must still provide a parallel path around the cut.
    auto bridged = pcb;
    KiCadArc bridge;
    bridge.net_name = "BUS";
    bridge.layer = "F.Cu";
    bridge.width_um = 500;
    bridge.start_um = {1000, 2000};
    bridge.mid_um = {5000, -2500};
    bridge.end_um = {9000, 2000};
    bridged.arcs.push_back(bridge);
    const auto bypass = audit_pour_intrusions(bridged, options);
    CHECK(bypass.pours.at(0).cross_sections.at(0).with_foreign_mm2.value_or(0) > 0);

    bb.add_smd_pad_fp("J3", 9, 3.5, 1, 0.5, "F.Cu", "BUS");
    const auto multi = read_kicad_pcb(bb.build());
    const auto unknown = audit_pour_intrusions(multi, options);
    const auto& error = unknown.pours.at(0).cross_sections.at(0);
    CHECK_FALSE(error.error.empty());
    CHECK_FALSE(error.with_foreign_mm2);
    c.from_pin = "J1-1";
    c.to_pin = "J2-1";
    const auto specified = audit_pour_intrusions(multi, options);
    CHECK(specified.pours.at(0).cross_sections.at(0).with_foreign_mm2 == 0);
}

TEST_CASE("board_audit: narrow crossings, partial entries and pad rims use copper geometry",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("F.Cu", "VCC", 1, 1, 1.01, 7);
    bb.add_seg(-20, -20, 10, 10, 0.05, "F.Cu", "DIAG");
    bb.add_seg(1.005, 3, 5, 3, 0.05, "F.Cu", "PART");
    bb.add_via(1.30, 5, 0.6, 0.3, "F.Cu", "B.Cu", "RIM");
    bb.add_via(1.31, 5, 0.6, 0.3, "F.Cu", "B.Cu", "TANGENT");
    auto pcb = read_kicad_pcb(bb.build());
    const auto report = audit_pour_intrusions(pcb);
    REQUIRE(report.pours.size() == 1);
    const auto& row = report.pours.front();
    CHECK(row.intrusions == 3);
    CHECK(row.offending_nets == std::vector<std::string>{"DIAG", "PART", "RIM"});
    CHECK(row.length_inside_um == Approx(10 * std::sqrt(2.0) + 5));
    CHECK(row.cut);
    pcb.segments.erase(pcb.segments.begin());
    const auto partial = audit_pour_intrusions(pcb);
    CHECK_FALSE(partial.pours.front().cut);
    CHECK(partial.pours.front().length_inside_um == Approx(5));
}

TEST_CASE("board_audit: a via can reduce the section without a centre line cut",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("F.Cu", "VCC", 0, 0, 10, 2);
    bb.add_smd_pad_fp("J1", 1, 1, 1, 2, "F.Cu", "VCC");
    bb.add_smd_pad_fp("J2", 9, 1, 1, 2, "F.Cu", "VCC");
    bb.add_via(5, 1, 1.5, 0.3, "F.Cu", "B.Cu", "SIG");
    HygieneAuditOptions opt;
    auto& current = opt.net_currents.emplace_back();
    current.net = "VCC";
    current.current_a = 1;
    const auto result = audit_pour_intrusions(read_kicad_pcb(bb.build()), opt);
    const auto& row = result.pours.at(0);
    CHECK_FALSE(row.cut);
    CHECK(row.intrusions == 1);
    const auto& section = row.cross_sections.at(0);
    REQUIRE(section.with_foreign_mm2.has_value());
    REQUIRE(section.without_foreign_mm2.has_value());
    CHECK(*section.with_foreign_mm2 > 0);
    CHECK(*section.with_foreign_mm2 < *section.without_foreign_mm2);
}

TEST_CASE("board_audit: a narrow cut between grid columns must not leave a DC path",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("F.Cu", "GND", 0, 0, 10, 4);
    bb.add_smd_pad_fp("J1", 1, 2, 1, 2, "F.Cu", "GND");
    bb.add_smd_pad_fp("J2", 9, 2, 1, 2, "F.Cu", "GND");
    bool exceeds_limit = false;
    SECTION("vertical") { bb.add_seg(5, -1, 5, 5, 0.2, "F.Cu", "SIG"); }
    SECTION("diagonal") { bb.add_seg(2, -1, 8, 5, 0.2, "F.Cu", "SIG"); }
    SECTION("too fine for the solver") {
        exceeds_limit = true;
        bb.add_seg(5, -1, 5, 5, 0.01, "F.Cu", "SIG");
    }
    HygieneAuditOptions options;
    auto& current = options.net_currents.emplace_back();
    current.net = "GND";
    current.current_a = 1;
    const auto pcb = read_kicad_pcb(bb.build());
    const auto result = audit_pour_intrusions(pcb, options);
    const auto& row = result.pours.at(0);
    REQUIRE(row.cut);
    const auto& section = row.cross_sections.at(0);
    if (exceeds_limit) {
        CHECK_THAT(section.error, ContainsSubstring("max_cells_per_layer"));
        CHECK_FALSE(section.without_foreign_mm2.has_value());
        CHECK_FALSE(section.with_foreign_mm2.has_value());
        return;
    }
    REQUIRE(section.error.empty());
    REQUIRE(section.with_foreign_mm2.has_value());
    REQUIRE(section.without_foreign_mm2.has_value());
    CHECK(*section.without_foreign_mm2 > 0);
    CHECK(section.with_foreign_mm2 == 0);
}

TEST_CASE("board_audit: foreign arc DC mask, zero-length segments, collinear edge, and straight arc",
          "[board_audit][pour_intrusion]") {
    // 1. Foreign circular arc cutting a power pour with DC current comparison.
    {
        MiniPcbBuilder bb;
        bb.add_rect_zone("F.Cu", "GND", 0, 0, 10, 4);
        bb.add_smd_pad_fp("J1", 1, 2, 1, 2, "F.Cu", "GND");
        bb.add_smd_pad_fp("J2", 9, 2, 1, 2, "F.Cu", "GND");
        auto pcb = read_kicad_pcb(bb.build());
        KiCadArc arc;
        arc.net_name = "CLK";
        arc.layer = "F.Cu";
        arc.width_um = 400;
        arc.start_um = {4000, -1000};
        arc.mid_um = {5500, 2000};
        arc.end_um = {4000, 5000};
        pcb.arcs.push_back(arc);
        HygieneAuditOptions opt;
        auto& cur = opt.net_currents.emplace_back();
        cur.net = "GND";
        cur.current_a = 1.0;
        const auto res = audit_pour_intrusions(pcb, opt);
        REQUIRE(res.pours.size() == 1);
        const auto& row = res.pours.front();
        CHECK(row.intrusions == 1);
        CHECK(row.cut);
        REQUIRE(row.cross_sections.size() == 1);
        REQUIRE(row.cross_sections[0].without_foreign_mm2.has_value());
        REQUIRE(row.cross_sections[0].with_foreign_mm2.has_value());
        CHECK(*row.cross_sections[0].without_foreign_mm2 > 0);
        CHECK(*row.cross_sections[0].with_foreign_mm2 == 0);
    }

    // 2. Zero-length foreign segments (inside vs tangent outside) and collinear boundary track.
    {
        MiniPcbBuilder bb;
        bb.add_rect_zone("F.Cu", "VCC", 1, 1, 9, 9);
        bb.add_seg(5, 5, 5, 5, 0.4, "F.Cu", "DOT_IN");
        bb.add_seg(0.9, 5, 0.9, 5, 0.2, "F.Cu", "DOT_OUT");
        bb.add_seg(0, 1, 10, 1, 0.4, "F.Cu", "EDGE_COL");
        const auto res = audit_pour_intrusions(read_kicad_pcb(bb.build()));
        REQUIRE(res.pours.size() == 1);
        const auto& row = res.pours.front();
        CHECK(row.intrusions == 2);
        CHECK_FALSE(row.cut);
        CHECK(row.offending_nets == std::vector<std::string>{"DOT_IN", "EDGE_COL"});
    }

    // 3. Degenerate collinear KiCadArc::edge_intersections (g.radius == 0).
    {
        KiCadArc straight;
        straight.start_um = {0, 5000};
        straight.mid_um = {5000, 5000};
        straight.end_um = {10000, 5000};
        std::vector<double> ts;
        const double gap = straight.edge_intersections({5000, 0}, {5000, 10000}, ts);
        CHECK(gap == Approx(0.0).margin(1e-6));
        REQUIRE(ts.size() == 1);
        CHECK(ts[0] == Approx(0.5));
        ts.clear();
        Vec2 nearest;
        CHECK(straight.edge_intersections({4000, 5500}, {4000, 6000}, ts, &nearest) == Approx(500));
        CHECK(ts.empty());
        CHECK(nearest.x == Approx(4000));
        CHECK(nearest.y == Approx(5000));
    }
}

TEST_CASE("board_audit: saved fill islands and a bridged hole take precedence over the outline",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.zones.push_back(R"((zone (net "GND") (layers "F.Cu" "B.Cu")
        (polygon (pts (xy 0 0) (xy 12 0) (xy 12 10) (xy 0 10)))
        (filled_polygon (layer "F.Cu") (pts (xy 0 0) (xy 8 0) (xy 8 10) (xy 0 10)
          (xy 0 5) (xy 2 5) (xy 2 8) (xy 6 8) (xy 6 2) (xy 2 2) (xy 2 5) (xy 0 5)))
        (filled_polygon (layer "F.Cu") (island) (pts (xy 10 0) (xy 12 0) (xy 12 10) (xy 10 10)))
        (filled_polygon (layer "B.Cu") (pts (xy 1 1) (xy 7 1) (xy 7 9) (xy 1 9)))))");
    bb.add_seg(-1, 5, 13, 5, 0.1, "F.Cu", "CROSS");
    bb.add_seg(3, 5, 5, 5, 0.1, "F.Cu", "HOLE");
    bb.add_seg(9, 0, 9, 10, 0.1, "F.Cu", "GAP");
    bb.add_via(4, 5, 0.6, 0.3, "F.Cu", "B.Cu", "DATA");
    const auto pcb = read_kicad_pcb(bb.build());
    BoardAuditReport board;
    board.hygiene = audit_pour_intrusions(pcb);
    const auto& rows = board.hygiene.pours;
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].intrusions == 1);
    CHECK(rows[0].offending_nets == std::vector<std::string>{"CROSS"});
    CHECK(rows[0].length_inside_um == Approx(6000));
    CHECK(rows[0].cut);
    CHECK(rows[1].offending_nets == std::vector<std::string>{"DATA"});
    const auto witnesses = pour_witnesses(pcb, board);
    REQUIRE(witnesses.size() == 2);
    for (const auto& w : witnesses) {
        CHECK(w.rule_id == "pour_intrusion");
        CHECK(w.highlight_allowed);
        CHECK(w.location_um.y == Approx(5000));
        CHECK(w.location_um.x == Approx(w.layer == "F.Cu" ? 1000 : 4000));
        CHECK(w.net_name == (w.layer == "F.Cu" ? "CROSS" : "DATA"));
    }
}

TEST_CASE("board_audit: unfilled multilayer pours respect priority and copper rule areas",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.zones.push_back(R"((zone (net "GND") (layers "F.Cu" "B.Cu") (priority 1)
        (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))))");
    bb.zones.push_back(R"((zone (net "BUS") (layer "F.Cu") (priority 2)
        (polygon (pts (xy 1 1) (xy 5 1) (xy 5 9) (xy 1 9)))
        (polygon (pts (xy 2 2) (xy 4 2) (xy 4 8) (xy 2 8)))))");
    bb.zones.push_back(R"((zone (layer "F.Cu") (keepout (copperpour not_allowed))
        (polygon (pts (xy 6 0) (xy 11 0) (xy 11 10) (xy 6 10)))))");
    bb.zones.push_back(R"((zone (layer "B.Cu") (keepout (tracks not_allowed) (copperpour allowed))
        (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))))");
    bb.add_seg(-1, 5, 12, 5, 0.1, "F.Cu", "CLK");
    bb.add_seg(8, 0, 9, 0, 0.2, "F.Cu", "MASKED_EDGE");
    bb.add_via(1.5, 4, 0.3, 0.1, "F.Cu", "B.Cu", "NESTED");
    bb.add_via(9.9, 4, 0.6, 0.3, "F.Cu", "B.Cu", "BLOCKED");
    const auto r = audit_pour_intrusions(read_kicad_pcb(bb.build()));
    REQUIRE(r.pours.size() == 2);
    CHECK(r.pours[0].offending_nets == std::vector<std::string>{"CLK"});
    CHECK(r.pours[0].length_inside_um == Approx(4000));
    CHECK(r.pours[1].offending_nets == std::vector<std::string>{"BLOCKED", "NESTED"});
}

TEST_CASE("board_audit: blind, buried and micro vias stop at their inclusive endpoints",
          "[board_audit][pour_intrusion]") {
    MiniPcbBuilder bb;
    bb.zones.push_back(R"((zone (net "GND") (layers "*.Cu")
        (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))))");
    bb.add_via(1, 1, 0.4, 0.2, "F.Cu", "In1.Cu", "A");
    bb.add_via(2, 2, 0.4, 0.2, "In2.Cu", "In1.Cu", "B");
    bb.add_via(3, 3, 0.4, 0.2, "In2.Cu", "B.Cu", "C");
    bb.vias[0].insert(bb.vias[0].find("(at"), "blind ");
    bb.vias[1].insert(bb.vias[1].find("(at"), "buried ");
    bb.vias[2].insert(bb.vias[2].find("(at"), "micro ");
    const auto rows = audit_pour_intrusions(read_kicad_pcb(bb.build())).pours;
    REQUIRE(rows.size() == 4);
    CHECK(rows[0].offending_nets == std::vector<std::string>{"A"});
    CHECK(rows[1].offending_nets == std::vector<std::string>{"A", "B"});
    CHECK(rows[2].offending_nets == std::vector<std::string>{"B", "C"});
    CHECK(rows[3].offending_nets == std::vector<std::string>{"C"});
}

TEST_CASE("board_audit: arc rim marker and escaped pour summaries in the HTML report",
          "[board_audit][pour_intrusion][audit_report]") {
    MiniPcbBuilder bb;
    bb.add_rect_zone("F.Cu", "GND", -1, -3, 1, -2.05);
    auto pcb = read_kicad_pcb(bb.build());
    UnifiedAuditResult result;
    result.board_audit.hygiene = audit_pour_intrusions(pcb);
    CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("No hygiene hazards detected."));
    auto& arc = pcb.arcs.emplace_back();
    arc.layer = "F.Cu";
    arc.net_name = "CLK<&>";
    arc.width_um = 200;
    arc.start_um = {-2000, 0};
    arc.mid_um = {0, -2000};
    arc.end_um = {2000, 0};
    auto& hygiene = result.board_audit.hygiene;
    hygiene = audit_pour_intrusions(pcb);
    REQUIRE(hygiene.findings.size() == 1);
    CHECK(hygiene.findings[0].pos_um.y == Approx(-2000));
    CHECK(hygiene.pours.at(0).length_inside_um == 0);
    const auto witnesses = pour_witnesses(pcb, result.board_audit);
    REQUIRE(witnesses.size() == 1);
    CHECK(witnesses[0].highlight_allowed);
    CHECK(witnesses[0].location_um.y == Approx(-2000));
    auto& row = hygiene.pours.front();
    row.net = "<GND>";
    row.layer = "<F.Cu>";
    auto& section = row.cross_sections.emplace_back();
    section.error = "<error>";
    section.from_pin = "A&B";
    section.to_pin = "<pin>";
    hygiene.findings.clear();
    hygiene.counts = {};
    const auto html = render_unified_audit_html(result);
    CHECK(html.find("No hygiene hazards detected.") == std::string::npos);
    for (const auto* escaped : {"CLK&lt;&amp;&gt;", "&lt;GND&gt;", "&lt;F.Cu&gt;",
                                "&lt;error&gt;", "A&amp;B", "&lt;pin&gt;"})
        CHECK_THAT(html, ContainsSubstring(escaped));
}

TEST_CASE("board_audit: a KiCad 7 text position can contain the word unlocked", "[board_audit][unlocked_text]") {
    // The text is 5.25 mm long and 1.15 mm high. Without an angle it covers P_H, and at 90 degrees it covers P_V.
    const auto board = [](const std::string& kind, const std::string& tail) {
        MiniPcbBuilder bb;
        bb.num_layers = 2;
        const std::string at = kind == "gr_text" ? "10 10" : "0 0";
        const std::string text = "(" + kind + " \"ABCDEF\" (at " + at + tail +
                                 ") (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n";
        bb.add_smd_pad_fp("U1", 10, 10, 0.4, 0.4, "B.Cu", "N_A", "rect", 0, kind == "gr_text" ? "" : text);
        bb.add_smd_pad_fp("P_H", 12, 10, 0.5, 0.5, "F.Cu", "N_H");
        bb.add_smd_pad_fp("P_V", 10, 12, 0.5, 0.5, "F.Cu", "N_V");
        if (kind == "gr_text") bb.graphics.push_back(text);
        return bb.build();
    };
    const auto findings = [](const std::string& text) {
        std::vector<std::string> out;
        for (const auto& f : audit_board_hygiene(read_kicad_pcb(text)).findings)
            out.push_back(f.net_name + "|" + f.reference + "|" + f.reason);
        return out;
    };
    const auto nets = [](const std::string& text) {
        std::string out;
        for (const auto& f : audit_board_hygiene(read_kicad_pcb(text)).findings)
            if (f.kind == HygieneKind::SilkscreenHazard) out += f.net_name + " ";
        return out;
    };

    for (const std::string kind : {"fp_text user", "property \"Note\"", "gr_text"}) {
        CAPTURE(kind);
        CHECK(nets(board(kind, " unlocked")) == "N_H ");
        CHECK(nets(board(kind, " 90 unlocked")) == "N_V ");
        CHECK(findings(board(kind, " unlocked")) == findings(board(kind, "")));
        CHECK(findings(board(kind, " 90 unlocked")) == findings(board(kind, " 90")));

        // A different word, and the word in quotation marks, stay an error with the line number.
        for (const std::string word : {"locked", "\"unlocked\""}) {
            CAPTURE(word);
            const std::string bad = board(kind, " " + word);
            const auto line = 1 + std::count(bad.begin(), bad.begin() + static_cast<std::ptrdiff_t>(
                                                                 bad.find("ABCDEF")), '\n');
            CHECK_THROWS_WITH(audit_board_hygiene(read_kicad_pcb(bad)),
                              ContainsSubstring("line " + std::to_string(line) + ": 'at' expected a number"));
        }
    }
}

TEST_CASE("board_audit: item1107 detects custom fiducial copper and solder-mask clearance violations",
          "[board_audit][fiducials][item1107]") {
    auto build_fid_board = [](double track_y_mm, double cu_clr_mm, double mask_margin_mm) {
        std::ostringstream os;
        os << "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n"
              "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (38 \"F.Mask\" user) (44 \"Edge.Cuts\" user))\n"
              "  (setup (pad_to_mask_clearance 0))\n"
              "  (net 0 \"\") (net 1 \"SIG\")\n"
              "  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\"))\n"
              "  (footprint \"Fiducial:Fiducial_1mm_Mask2mm\" (layer \"F.Cu\") (at 20 15)\n"
              "    (uuid \"1107a000-0000-4000-8000-000000000001\")\n"
              "    (property \"Reference\" \"FID1\" (at 0 -2) (layer \"F.SilkS\"))\n"
              "    (pad \"\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\" \"F.Mask\") (property pad_prop_fiducial_glob)";
        if (cu_clr_mm > 0.0) os << " (clearance " << cu_clr_mm << ")";
        if (mask_margin_mm > 0.0) os << " (solder_mask_margin " << mask_margin_mm << ")";
        os << " (uuid \"1107a000-0000-4000-8000-000000000002\"))\n"
              "  )\n"
              "  (segment (start 10 " << track_y_mm << ") (end 30 " << track_y_mm
           << ") (width 0.2) (layer \"F.Cu\") (net 1) (uuid \"1107a000-0000-4000-8000-000000000003\"))\n"
              ")\n";
        return os.str();
    };

    SECTION("Detects copper clearance violation on unnetted fiducial with custom 1.2 mm clearance") {
        // Track at y=16.2 mm -> center dist 1.2 mm, pad r=0.5 mm, track hw=0.1 mm -> edge gap 0.6 mm < 1.2 mm.
        const KiCadPcb pcb = read_kicad_pcb(build_fid_board(16.2, 1.2, 0.0));
        const HygieneAuditReport rep = audit_board_hygiene(pcb);
        REQUIRE(rep.counts.fiducial_clearance_hazards == 1);
        const auto it = std::find_if(rep.findings.begin(), rep.findings.end(), [](const HygieneFinding& f) {
            return f.kind == HygieneKind::FiducialClearance;
        });
        REQUIRE(it != rep.findings.end());
        CHECK(it->severity == "error");
        CHECK(it->measured_value.value_or(0.0) == Approx(600.0).margin(1.0));
        CHECK(it->threshold_value.value_or(0.0) == Approx(1200.0).margin(1.0));
        CHECK_THAT(it->reason, ContainsSubstring("copper clearance to fiducial FID1"));
    }

    SECTION("Detects solder-mask clearance violation on unnetted fiducial with custom 1.0 mm mask margin") {
        // Track at y=16.3 mm -> edge gap 0.7 mm < 1.0 mm solder-mask margin.
        const KiCadPcb pcb = read_kicad_pcb(build_fid_board(16.3, 0.0, 1.0));
        const HygieneAuditReport rep = audit_board_hygiene(pcb);
        REQUIRE(rep.counts.fiducial_clearance_hazards == 1);
        const auto it = std::find_if(rep.findings.begin(), rep.findings.end(), [](const HygieneFinding& f) {
            return f.kind == HygieneKind::FiducialClearance;
        });
        REQUIRE(it != rep.findings.end());
        CHECK(it->measured_value.value_or(0.0) == Approx(700.0).margin(1.0));
        CHECK(it->threshold_value.value_or(0.0) == Approx(1000.0).margin(1.0));
        CHECK_THAT(it->reason, ContainsSubstring("solder-mask clearance to fiducial FID1"));
    }

    SECTION("Passes cleanly when track respects both copper and solder-mask fiducial clearances") {
        // Track at y=17.5 mm -> edge gap 1.9 mm >= 1.2 mm and >= 1.0 mm.
        const KiCadPcb pcb = read_kicad_pcb(build_fid_board(17.5, 1.2, 1.0));
        const BoardAuditReport full = audit_board(pcb);
        CHECK(full.hygiene.counts.fiducial_clearance_hazards == 0);
        CHECK_THAT(format_board_audit_json(full), ContainsSubstring("\"fiducial_clearance_hazards\":0"));
    }
}
