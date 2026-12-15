// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_audit.hpp"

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
        CHECK(fwd.z0_ohm == Approx(49.56).margin(1.0));
        CHECK(fwd.epsilon_eff == Approx(3.32).margin(0.15));
        CHECK(fwd.delay_ps_per_mm == Approx(6.08).margin(0.25));
        CHECK_FALSE(fwd.solder_mask_applied);

        // Inverse solver round-trip for 50 ohm within < 0.5 ohm.
        const auto inv = solve_width_for_z0(ms, 50.0);
        REQUIRE(inv.ok);
        CHECK(std::abs(inv.error_ohm) < 0.01);
        CHECK(inv.solved_width_um == Approx(374.0).margin(10.0));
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
        CHECK(inv50.solved_width_um == Approx(158.0).margin(15.0));
        CHECK(std::abs(inv50.error_ohm) < 0.01);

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
}

// ===========================================================================
// 3. Manufacturing & Hygiene Audit (all 10 classes) + Safe Repairs
// ===========================================================================

TEST_CASE("board_audit: hygiene audit detects all 10 hazard classes with exact coordinates",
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
    const auto v_esc_flag_only = classify_board_verdict(in);
    CHECK(v_esc_flag_only.verdict == BoardVerdict::CompleteEscalated);
    CHECK(v_esc_flag_only.exit_code == 0);

    in.escalated_nets = {"DDR_D0", "DDR_D1"};
    const auto v_esc_default = classify_board_verdict(in);
    CHECK(v_esc_default.verdict == BoardVerdict::CompleteEscalated);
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
    opts.verdict_input = BoardVerdictInput{1, 1, 0, 0, 0, false, {}, false};

    BoardAuditReport rep1 = audit_board(pcb, nullptr, opts);
    BoardAuditReport rep2 = audit_board(pcb, nullptr, opts);
    CHECK(compute_board_objective(pcb, &rep1.si, &rep1.hygiene) > 0.0);

    // Attach a gate record to exercise gate_history serialization.
    ImprovementGate gate;
    gate.evaluate("hygiene_cleanup", BoardGrade{0, 0, 100.0}, BoardGrade{0, 0, 80.0});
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
        // In1.Cu has GND everywhere EXCEPT a void around (20.6, 10.0) [20.4..21.0, 9.5..10.5]
        // split into left/right GND polygons so a GND via at (20.7, 10.0) sits in an antipad!
        bb.add_rect_zone("In1.Cu", "GND", 0.0, 0.0, 20.4, 20.0);
        bb.add_rect_zone("In1.Cu", "GND", 21.0, 0.0, 40.0, 20.0);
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
        CHECK(rep.audited_transition_count == 2);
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
