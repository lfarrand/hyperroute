// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/pex_extract.hpp"
#include "kr/spice_sim.hpp"

namespace fs = std::filesystem;

namespace {

double rel_err_pct(double got, double ref) {
    return 100.0 * (got - ref) / ref;
}

fs::path make_temp_dir(const std::string& tag) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path dir = fs::temp_directory_path() / ("kr_pex_test_" + tag + "_" + std::to_string(stamp));
    fs::create_directories(dir);
    return dir;
}

std::string read_text_file(const fs::path& p) {
    std::string out;
    {
        std::ifstream in(p, std::ios::binary);
        REQUIRE(in.good());
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
    }
    return out;
}

void write_text_file(const fs::path& p, const std::string& content) {
    std::ofstream out(p, std::ios::binary);
    REQUIRE(out.good());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    REQUIRE(out.good());
}

std::string make_4layer_microstrip_pcb(bool coupled, bool bend, bool reversed_order = false) {
    std::ostringstream o;
    o << "(kicad_pcb (version 20240108) (generator \"test_pex\")\n"
      << "  (general (thickness 1.5400))\n"
      << "  (layers\n"
      << "    (0 \"F.Cu\" signal)\n"
      << "    (4 \"In1.Cu\" power)\n"
      << "    (6 \"In2.Cu\" power)\n"
      << "    (31 \"B.Cu\" signal)\n"
      << "    (44 \"Edge.Cuts\" user)\n"
      << "  )\n"
      << "  (setup\n"
      << "    (stackup\n"
      << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "      (layer \"dielectric 1\" (type \"prepreg\") (thickness 0.200) (material \"FR4\") (epsilon_r 4.5) (loss_tangent 0.02))\n"
      << "      (layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "      (layer \"dielectric 2\" (type \"core\") (thickness 1.000) (material \"FR4\") (epsilon_r 4.5) (loss_tangent 0.02))\n"
      << "      (layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "      (layer \"dielectric 3\" (type \"prepreg\") (thickness 0.200) (material \"FR4\") (epsilon_r 4.5) (loss_tangent 0.02))\n"
      << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "    )\n"
      << "  )\n"
      << "  (net 0 \"\")\n"
      << "  (net 1 \"SIG1\")\n"
      << "  (net 2 \"SIG2\")\n"
      << "  (net 3 \"GND\")\n"
      << "  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n"
      << "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 10 10)\n"
      << "    (property \"Reference\" \"J1\")\n"
      << "    (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 1 \"SIG1\"))\n";
    if (coupled) {
        o << "    (pad \"2\" smd rect (at 0 0.4) (size 0.4 0.4) (layers \"F.Cu\") (net 2 \"SIG2\"))\n";
    }
    o << "  )\n";
    if (bend) {
        o << "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 15 15)\n"
          << "    (property \"Reference\" \"J2\")\n"
          << "    (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 1 \"SIG1\"))\n"
          << "  )\n";
        if (!reversed_order) {
            o << "  (segment (start 10 10) (end 15 10) (width 0.200) (layer \"F.Cu\") (net 1))\n"
              << "  (segment (start 15 10) (end 15 15) (width 0.200) (layer \"F.Cu\") (net 1))\n";
        } else {
            o << "  (segment (start 15 15) (end 15 10) (width 0.200) (layer \"F.Cu\") (net 1))\n"
              << "  (segment (start 15 10) (end 10 10) (width 0.200) (layer \"F.Cu\") (net 1))\n";
        }
    } else {
        o << "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 20 10)\n"
          << "    (property \"Reference\" \"J2\")\n"
          << "    (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 1 \"SIG1\"))\n";
        if (coupled) {
            o << "    (pad \"2\" smd rect (at 0 0.4) (size 0.4 0.4) (layers \"F.Cu\") (net 2 \"SIG2\"))\n";
        }
        o << "  )\n";
        if (!reversed_order) {
            o << "  (segment (start 10 10) (end 20 10) (width 0.200) (layer \"F.Cu\") (net 1))\n";
            if (coupled) {
                o << "  (segment (start 10 10.4) (end 20 10.4) (width 0.200) (layer \"F.Cu\") (net 2))\n";
            }
        } else {
            if (coupled) {
                o << "  (segment (start 20 10.4) (end 10 10.4) (width 0.200) (layer \"F.Cu\") (net 2))\n";
            }
            o << "  (segment (start 20 10) (end 10 10) (width 0.200) (layer \"F.Cu\") (net 1))\n";
        }
    }
    o << "  (zone (net 3) (net_name \"GND\") (layer \"In1.Cu\") (min_thickness 0.2)\n"
      << "    (connect_pads yes (clearance 0.2))\n"
      << "    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))\n"
      << "    (filled_polygon (layer \"In1.Cu\") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))\n"
      << "  )\n"
      << "  (zone (net 3) (net_name \"GND\") (layer \"In2.Cu\") (min_thickness 0.2)\n"
      << "    (connect_pads yes (clearance 0.2))\n"
      << "    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))\n"
      << "    (filled_polygon (layer \"In2.Cu\") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))\n"
      << "  )\n"
      << ")\n";
    return o.str();
}

std::string make_stripline_pcb() {
    return R"PCB((kicad_pcb (version 20240108) (generator "test_pex")
  (general (thickness 0.5050))
  (layers
    (0 "F.Cu" power)
    (4 "In1.Cu" signal)
    (6 "In2.Cu" power)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 1" (type "prepreg") (thickness 0.200) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "In1.Cu" (type "copper") (thickness 0.0175))
      (layer "dielectric 2" (type "core") (thickness 0.200) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "In2.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 3" (type "prepreg") (thickness 0.200) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "B.Cu" (type "copper") (thickness 0.035))
    )
  )
  (net 0 "")
  (net 1 "SL1")
  (net 2 "GND")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
  (footprint "Test:Pad" (layer "In1.Cu") (at 10 10)
    (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "In1.Cu") (net 1 "SL1"))
  )
  (footprint "Test:Pad" (layer "In1.Cu") (at 20 10)
    (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "In1.Cu") (net 1 "SL1"))
  )
  (segment (start 10 10) (end 20 10) (width 0.150) (layer "In1.Cu") (net 1))
  (zone (net 2) (net_name "GND") (layer "F.Cu") (min_thickness 0.2)
    (connect_pads yes (clearance 0.2))
    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
    (filled_polygon (layer "F.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
  )
  (zone (net 2) (net_name "GND") (layer "In2.Cu") (min_thickness 0.2)
    (connect_pads yes (clearance 0.2))
    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
    (filled_polygon (layer "In2.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
  )
)
)PCB";
}

std::string make_via_pair_pcb() {
    return R"PCB((kicad_pcb (version 20240108) (generator "test_pex")
  (general (thickness 1.5400))
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" power)
    (6 "In2.Cu" power)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 1" (type "prepreg") (thickness 0.200) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "In1.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 2" (type "core") (thickness 1.000) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "In2.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 3" (type "prepreg") (thickness 0.200) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
      (layer "B.Cu" (type "copper") (thickness 0.035))
    )
  )
  (net 0 "")
  (net 1 "V1")
  (net 2 "V2")
  (net 3 "GND")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
  (footprint "Test:Pad" (layer "F.Cu") (at 10 10)
    (property "Reference" "P1")
    (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "V1"))
  )
  (footprint "Test:Pad" (layer "B.Cu") (at 10 10)
    (property "Reference" "P2")
    (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "B.Cu") (net 1 "V1"))
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 11.5 10)
    (property "Reference" "P3")
    (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "V2"))
  )
  (footprint "Test:Pad" (layer "B.Cu") (at 11.5 10)
    (property "Reference" "P4")
    (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "B.Cu") (net 2 "V2"))
  )
  (via (at 10 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 11.5 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))
  (zone (net 3) (net_name "GND") (layer "In1.Cu") (min_thickness 0.2)
    (connect_pads yes (clearance 0.2))
    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
    (filled_polygon (layer "In1.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
  )
  (zone (net 3) (net_name "GND") (layer "In2.Cu") (min_thickness 0.2)
    (connect_pads yes (clearance 0.2))
    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
    (filled_polygon (layer "In2.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
  )
)
)PCB";
}

}  // namespace

TEST_CASE("PEX canonical 4 geometries match independent 2D/3D field solvers", "[pex_extract]") {
    // 1. Canonical microstrip: w=200um, t=35um, h=200um, er=4.5, L=10mm
    //    2D Laplace FVM reference: C=89.814 pF/m, L=378.863 nH/m, Z0=64.948 ohm, er_eff=3.0582
    //    Analytical DC R=0.02463 ohm/10mm; FastHenry 100 MHz R=0.08163 ohm/10mm.
    {
        kr::PexLineCrossSection xs;
        xs.topology = kr::PexLineTopology::Microstrip;
        xs.conductors = {{0.0, 200.0}};
        xs.copper_thickness_um = 35.0;
        xs.h1_um = 200.0;
        xs.er1 = 4.5;

        const auto pul = kr::solve_pex_line_2d_mom(xs, 100e6, 5.8e7, true);
        REQUIRE(pul.valid);
        const double c_pf_m = pul.c_matrix_f_per_m[0] * 1e12;
        const double l_nh_m = pul.l_matrix_h_per_m[0] * 1e9;
        const double r_dc_10mm = pul.r_dc_ohm_per_m[0] * 0.01;
        const double r_ac_10mm = pul.r_ac_ohm_per_m[0] * 0.01;

        INFO("Microstrip: C=" << c_pf_m << " pF/m (" << rel_err_pct(c_pf_m, 89.814) << "%), "
                              << "L=" << l_nh_m << " nH/m (" << rel_err_pct(l_nh_m, 378.863) << "%), "
                              << "Z0=" << pul.z0_ohm[0] << " ohm (" << rel_err_pct(pul.z0_ohm[0], 64.948) << "%), "
                              << "er_eff=" << pul.er_eff[0] << ", R_dc=" << r_dc_10mm << ", R_ac=" << r_ac_10mm);
        CHECK(std::abs(rel_err_pct(c_pf_m, 89.814)) <= 5.0);
        CHECK(std::abs(rel_err_pct(l_nh_m, 378.863)) <= 5.0);
        CHECK(std::abs(rel_err_pct(pul.z0_ohm[0], 64.948)) <= 5.0);
        CHECK(std::abs(rel_err_pct(pul.er_eff[0], 3.0582)) <= 5.0);
        CHECK(std::abs(rel_err_pct(r_dc_10mm, 0.02463)) <= 1.0);
        CHECK(std::abs(rel_err_pct(r_ac_10mm, 0.08163)) <= 8.0);
    }

    // 2. Canonical symmetric stripline: w=150um, t=17.5um, h1=h2=200um, er=4.5, L=10mm
    //    2D Laplace FVM reference: C=140.474 pF/m, L=356.432 nH/m, Z0=50.372 ohm, er_eff=4.5000
    //    Analytical DC R=0.06568 ohm/10mm.
    {
        kr::PexLineCrossSection xs;
        xs.topology = kr::PexLineTopology::Stripline;
        xs.conductors = {{0.0, 150.0}};
        xs.copper_thickness_um = 17.5;
        xs.h1_um = 200.0;
        xs.er1 = 4.5;
        xs.h2_um = 200.0;
        xs.er2 = 4.5;

        const auto pul = kr::solve_pex_line_2d_mom(xs, 100e6, 5.8e7, true);
        REQUIRE(pul.valid);
        const double c_pf_m = pul.c_matrix_f_per_m[0] * 1e12;
        const double l_nh_m = pul.l_matrix_h_per_m[0] * 1e9;
        const double r_dc_10mm = pul.r_dc_ohm_per_m[0] * 0.01;

        INFO("Stripline: C=" << c_pf_m << " pF/m (" << rel_err_pct(c_pf_m, 140.474) << "%), "
                             << "L=" << l_nh_m << " nH/m (" << rel_err_pct(l_nh_m, 356.432) << "%), "
                             << "Z0=" << pul.z0_ohm[0] << " ohm (" << rel_err_pct(pul.z0_ohm[0], 50.372) << "%)");
        CHECK(std::abs(rel_err_pct(c_pf_m, 140.474)) <= 5.0);
        CHECK(std::abs(rel_err_pct(l_nh_m, 356.432)) <= 5.0);
        CHECK(std::abs(rel_err_pct(pul.z0_ohm[0], 50.372)) <= 5.0);
        CHECK(pul.er_eff[0] == Catch::Approx(4.5).margin(1e-3));
        CHECK(std::abs(rel_err_pct(r_dc_10mm, 0.06568)) <= 1.0);
    }

    // 3. Canonical coupled edge-coupled microstrip pair: w=200um, s=200um, t=35um, h=200um, er=4.5
    //    2D Laplace FVM reference:
    //      Cg=80.799 pF/m, Cm=10.723 pF/m, L11=375.113 nH/m, M=82.137 nH/m,
    //      kL=0.2190, Ze=75.227 ohm, Zo=53.529 ohm, Zdiff=107.059 ohm.
    {
        kr::PexLineCrossSection xs;
        xs.topology = kr::PexLineTopology::Microstrip;
        xs.conductors = {{-200.0, 200.0}, {200.0, 200.0}};
        xs.copper_thickness_um = 35.0;
        xs.h1_um = 200.0;
        xs.er1 = 4.5;

        const auto pul = kr::solve_pex_line_2d_mom(xs, 100e6, 5.8e7, true);
        REQUIRE(pul.valid);
        const double cg = (pul.c_matrix_f_per_m[0] + pul.c_matrix_f_per_m[1]) * 1e12;
        const double cm = (-pul.c_matrix_f_per_m[1]) * 1e12;
        const double l11 = pul.l_matrix_h_per_m[0] * 1e9;
        const double lm = pul.l_matrix_h_per_m[1] * 1e9;
        const double kl = lm / l11;

        INFO("Coupled MS: Cg=" << cg << " pF/m (" << rel_err_pct(cg, 80.799) << "%), "
                               << "Cm=" << cm << " pF/m (" << rel_err_pct(cm, 10.723) << "%), "
                               << "L11=" << l11 << " nH/m (" << rel_err_pct(l11, 375.113) << "%), "
                               << "M=" << lm << " nH/m (" << rel_err_pct(lm, 82.137) << "%), "
                               << "Zdiff=" << pul.z_diff_ohm << " ohm (" << rel_err_pct(pul.z_diff_ohm, 107.059) << "%)");
        CHECK(std::abs(rel_err_pct(cg, 80.799)) <= 5.0);
        CHECK(std::abs(rel_err_pct(cm, 10.723)) <= 5.0);
        CHECK(std::abs(rel_err_pct(l11, 375.113)) <= 5.0);
        CHECK(std::abs(rel_err_pct(lm, 82.137)) <= 5.0);
        CHECK(std::abs(rel_err_pct(kl, 0.2190)) <= 5.0);
        CHECK(std::abs(rel_err_pct(pul.z_even_ohm, 75.227)) <= 5.0);
        CHECK(std::abs(rel_err_pct(pul.z_odd_ohm, 53.529)) <= 5.0);
        CHECK(std::abs(rel_err_pct(pul.z_diff_ohm, 107.059)) <= 5.0);
    }

    // 4. Canonical plated via through 2 plane antipads:
    //    d_drill=300um, t_p=25um, d_pad=600um, d_anti=1000um, h=1470um, er=4.5, pitch=1.5mm
    //    2D Axisymmetric FVM reference: C_via=0.3569 pF.
    //    FastHenry 3.0.1 reference: R_dc=0.9929 mOhm, R_ac(100MHz)=2.4402 mOhm,
    //      L_self=0.5774 nH, M12=0.1356 nH, L_loop=0.8837 nH.
    {
        kr::PexViaGeometry vg;
        vg.drill_um = 300.0;
        vg.plating_um = 25.0;
        vg.pad_diameter_um = 600.0;
        vg.barrel_height_um = 1470.0;
        vg.outer_pad_thickness_um = 35.0;
        vg.er = 4.5;
        vg.planes = {
            {235.0, 35.0, 1000.0},
            {1270.0, 35.0, 1000.0},
        };
        const auto vr = kr::solve_pex_via_axisymmetric(vg, 100e6, 5.8e7, true);
        REQUIRE(vr.valid);
        const double m12 = kr::pex_via_mutual_inductance_nh(1470.0, 1500.0);
        const double l_loop = 2.0 * (vr.l_self_nh - m12);

        INFO("Plated Via: C=" << vr.c_total_pf << " pF (" << rel_err_pct(vr.c_total_pf, 0.3569) << "%), "
                              << "R_dc=" << vr.r_dc_ohm * 1e3 << " mOhm, R_ac=" << vr.r_ac_ohm * 1e3 << " mOhm, "
                              << "L_self=" << vr.l_self_nh << " nH (" << rel_err_pct(vr.l_self_nh, 0.5774) << "%), "
                              << "M12=" << m12 << " nH (" << rel_err_pct(m12, 0.1356) << "%), "
                              << "L_loop=" << l_loop << " nH (" << rel_err_pct(l_loop, 0.8837) << "%)");
        CHECK(std::abs(rel_err_pct(vr.c_total_pf, 0.3569)) <= 10.0);
        CHECK(std::abs(rel_err_pct(vr.r_dc_ohm * 1e3, 0.9929)) <= 1.0);
        CHECK(std::abs(rel_err_pct(vr.r_ac_ohm * 1e3, 2.4402)) <= 10.0);
        CHECK(std::abs(rel_err_pct(vr.l_self_nh, 0.5774)) <= 10.0);
        CHECK(std::abs(rel_err_pct(m12, 0.1356)) <= 10.0);
        CHECK(std::abs(rel_err_pct(l_loop, 0.8837)) <= 10.0);
    }
}

TEST_CASE("PEX end-to-end KiCad PCB extraction for microstrip, stripline, coupled pair, via, bend", "[pex_extract]") {
    kr::PexOptions opt;
    opt.f_max_hz = 100e6;

    // Microstrip board
    {
        const auto pcb = kr::read_kicad_pcb(make_4layer_microstrip_pcb(false, false));
        const auto res = kr::extract_pex(pcb, opt);
        REQUIRE(res.ok);
        REQUIRE(res.stackup_complete);
        REQUIRE(res.nets.size() == 1);
        CHECK(res.nets[0].net_name == "SIG1");
        CHECK(res.nets[0].total_length_mm == Catch::Approx(10.0).margin(0.01));
        CHECK(std::abs(rel_err_pct(res.nets[0].total_r_dc_ohm, 0.02463)) <= 1.0);
        CHECK(std::abs(rel_err_pct(res.nets[0].total_l_nh, 3.7886)) <= 5.0);
        CHECK(std::abs(rel_err_pct(res.nets[0].total_c_gnd_pf, 0.8981)) <= 5.0);

        const std::string sp = kr::format_pex_spice_subckt(res);
        CHECK(sp.find(".subckt hyperroute_pex J1.1 J2.1") != std::string::npos);
        CHECK(sp.find(".ends hyperroute_pex") != std::string::npos);
    }

    // 90-degree bend board (5mm + 5mm = 10mm) vs FastHenry 4.0621 nH (<= 10%)
    {
        const auto pcb = kr::read_kicad_pcb(make_4layer_microstrip_pcb(false, true));
        const auto res = kr::extract_pex(pcb, opt);
        REQUIRE(res.ok);
        REQUIRE(res.nets.size() == 1);
        CHECK(res.nets[0].total_length_mm == Catch::Approx(10.0).margin(0.01));
        CHECK(std::abs(rel_err_pct(res.nets[0].total_l_nh, 4.0621)) <= 10.0);
    }

    // Stripline board
    {
        const auto pcb = kr::read_kicad_pcb(make_stripline_pcb());
        const auto res = kr::extract_pex(pcb, opt);
        REQUIRE(res.ok);
        REQUIRE(res.nets.size() == 1);
        CHECK(std::abs(rel_err_pct(res.nets[0].total_c_gnd_pf, 1.4047)) <= 5.0);
        CHECK(std::abs(rel_err_pct(res.nets[0].total_l_nh, 3.5643)) <= 5.0);
    }

    // Coupled microstrip board + declaration-order determinism
    {
        const auto pcb_a = kr::read_kicad_pcb(make_4layer_microstrip_pcb(true, false, false));
        const auto pcb_b = kr::read_kicad_pcb(make_4layer_microstrip_pcb(true, false, true));
        const auto res_a = kr::extract_pex(pcb_a, opt);
        const auto res_b = kr::extract_pex(pcb_b, opt);
        REQUIRE(res_a.ok);
        REQUIRE(res_b.ok);
        REQUIRE(res_a.nets.size() == 2);
        CHECK(!res_a.mutual_inductances.empty());
        CHECK(std::abs(rel_err_pct(res_a.nets[0].total_c_gnd_pf, 0.8080)) <= 5.0);
        CHECK(std::abs(rel_err_pct(res_a.nets[0].total_c_coupling_pf, 0.1072)) <= 5.0);
        CHECK(std::abs(rel_err_pct(res_a.nets[0].total_l_nh, 3.7511)) <= 5.0);

        // Byte-identical SPICE and JSON across reversed copper declaration order!
        CHECK(kr::format_pex_spice_subckt(res_a) == kr::format_pex_spice_subckt(res_b));
        CHECK(kr::format_pex_manifest_json(res_a) == kr::format_pex_manifest_json(res_b));
    }

    // Plated via pair board with mutual K
    {
        const auto pcb = kr::read_kicad_pcb(make_via_pair_pcb());
        const auto res = kr::extract_pex(pcb, opt);
        REQUIRE(res.ok);
        REQUIRE(res.nets.size() == 2);
        CHECK(res.nets[0].via_count == 1);
        CHECK(!res.mutual_inductances.empty());
        CHECK(std::abs(rel_err_pct(res.nets[0].total_c_gnd_pf, 0.3569)) <= 10.0);
        CHECK(std::abs(rel_err_pct(res.nets[0].total_l_nh, 0.5774)) <= 10.0);
    }
}

TEST_CASE("PEX lambda/20 partitioning, opt-in RC reduction conservation, pours, arcs, pruning", "[pex_extract]") {
    // 1. Frequency-bounded mesh partitioning scales with f_max while preserving total R, L, C.
    {
        const auto pcb = kr::read_kicad_pcb(make_4layer_microstrip_pcb(false, false));
        kr::PexOptions low_f;
        low_f.f_max_hz = 100e6;
        low_f.skin_effect = false;
        kr::PexOptions high_f;
        high_f.f_max_hz = 5e9;
        high_f.skin_effect = false;

        const auto r_lo = kr::extract_pex(pcb, low_f);
        const auto r_hi = kr::extract_pex(pcb, high_f);
        REQUIRE(r_lo.ok);
        REQUIRE(r_hi.ok);
        CHECK(r_hi.nets[0].segment_count > r_lo.nets[0].segment_count);
        CHECK(r_hi.nets[0].segment_count >= 5);
        CHECK(r_hi.nets[0].total_r_dc_ohm == Catch::Approx(r_lo.nets[0].total_r_dc_ohm).epsilon(1e-4));
        CHECK(r_hi.nets[0].total_l_nh == Catch::Approx(r_lo.nets[0].total_l_nh).epsilon(1e-4));
        CHECK(r_hi.nets[0].total_c_gnd_pf == Catch::Approx(r_lo.nets[0].total_c_gnd_pf).epsilon(1e-4));

        // Opt-in passive RC reduction (tau collapse & R shorting) conserves total capacitance exactly.
        CHECK(!r_hi.reduction.enabled);
        CHECK(r_hi.reduction.nodes_collapsed == 0);

        kr::PexOptions red_tau = high_f;
        red_tau.reduce_tau_ps = 100.0;
        const auto r_tau = kr::extract_pex(pcb, red_tau);
        REQUIRE(r_tau.ok);
        CHECK(r_tau.reduction.enabled);
        CHECK(r_tau.reduction.nodes_collapsed > 0);
        CHECK(r_tau.reduction.r_after < r_tau.reduction.r_before);
        CHECK(r_tau.reduction.total_c_after_pf == Catch::Approx(r_tau.reduction.total_c_before_pf).margin(1e-9));
        CHECK(r_tau.ports.size() == r_hi.ports.size());

        kr::PexOptions red_r = high_f;
        red_r.extract_inductance = false;
        red_r.reduce_r_ohm = 1.0;
        red_r.reduce_r_path_max_ohm = 0.02;
        const auto r_short = kr::extract_pex(pcb, red_r);
        REQUIRE(r_short.ok);
        CHECK(r_short.reduction.enabled);
        CHECK(r_short.reduction.nodes_collapsed > 0);
        CHECK(r_short.reduction.total_c_after_pf == Catch::Approx(r_short.reduction.total_c_before_pf).margin(1e-9));
    }

    // 2. Arc, power pour, through-hole pad, disconnected floating segment pruning, no stackup fallback.
    {
        const std::string mixed_pcb = R"PCB((kicad_pcb (version 20240108) (generator "test_pex")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "ARC_NET")
  (net 2 "PWR_NET")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (layer "Edge.Cuts"))
  (footprint "Test:TH" (layer "F.Cu") (at 5 5)
    (property "Reference" "J1")
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net 1 "ARC_NET"))
    (pad "2" smd rect (at 0 5) (size 1.0 1.0) (layers "F.Cu") (net 2 "PWR_NET"))
  )
  (footprint "Test:SMD" (layer "F.Cu") (at 15 5)
    (property "Reference" "J2")
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "ARC_NET"))
    (pad "2" smd rect (at 0 5) (size 1.0 1.0) (layers "F.Cu") (net 2 "PWR_NET"))
  )
  (arc (start 5 5) (mid 10 3) (end 15 5) (width 0.25) (layer "F.Cu") (net 1))
  (segment (start 30 20) (end 35 20) (width 0.25) (layer "F.Cu") (net 1))
  (zone (net 2) (net_name "PWR_NET") (layer "F.Cu") (min_thickness 0.2)
    (connect_pads yes (clearance 0.2))
    (polygon (pts (xy 3 8) (xy 17 8) (xy 17 12) (xy 3 12)))
    (filled_polygon (layer "F.Cu") (pts (xy 3 8) (xy 17 8) (xy 17 12) (xy 3 12)))
  )
)
)PCB";
        const auto pcb = kr::read_kicad_pcb(mixed_pcb);
        const auto res = kr::extract_pex(pcb);
        REQUIRE(res.ok);
        CHECK(!res.stackup_complete);
        CHECK(!res.warnings.empty());
        REQUIRE(res.nets.size() == 2);
        CHECK(res.nets[0].net_name == "ARC_NET");
        CHECK(res.nets[0].pruned_isolated_segments >= 1);
        CHECK(res.nets[0].segment_count >= 1);
        CHECK(res.nets[0].via_count >= 1);
        CHECK(res.nets[1].net_name == "PWR_NET");
        CHECK(res.nets[1].segment_count >= 1);

        const std::string json = kr::format_pex_manifest_json(res);
        CHECK(json.find("\"schema_version\": 1") != std::string::npos);
        CHECK(json.find("\"model_assumptions\"") != std::string::npos);
    }
}

TEST_CASE("PEX error handling and CLI --extract-pex end-to-end", "[pex_extract]") {
    // Solver validation errors
    {
        kr::PexLineCrossSection bad_xs;
        CHECK(!kr::solve_pex_line_2d_mom(bad_xs, 1e8).valid);
        bad_xs.conductors = {{0.0, -10.0}};
        CHECK(!kr::solve_pex_line_2d_mom(bad_xs, 1e8).valid);
        bad_xs.conductors = {{0.0, 200.0}, {100.0, 200.0}};
        CHECK(!kr::solve_pex_line_2d_mom(bad_xs, 1e8).valid);

        kr::PexViaGeometry bad_via;
        bad_via.drill_um = 0.0;
        CHECK(!kr::solve_pex_via_axisymmetric(bad_via, 1e8).valid);
        CHECK(kr::pex_via_mutual_inductance_nh(-1.0, 100.0) == 0.0);

        const auto pcb = kr::read_kicad_pcb(make_4layer_microstrip_pcb(false, false));
        kr::PexOptions bad_opt;
        bad_opt.f_max_hz = 0.0;
        CHECK(!kr::extract_pex(pcb, bad_opt).ok);
        bad_opt.f_max_hz = 1e9;
        bad_opt.reduce_r_ohm = -1.0;
        CHECK(!kr::extract_pex(pcb, bad_opt).ok);
    }

    // CLI end-to-end tests
    const fs::path tmp = make_temp_dir("cli");
    const fs::path pcb_path = tmp / "board.kicad_pcb";
    const fs::path spice_path = tmp / "board.spice";
    const fs::path manifest_path = tmp / "board.json";
    write_text_file(pcb_path, make_4layer_microstrip_pcb(true, false));

    {
        std::ostringstream out, err;
        const int rc = kr::run_cli(
            {"--pcb-in", pcb_path.string(), "--extract-pex", spice_path.string(),
             "--pex-fmax-mhz", "100", "--pex-nets", "SIG*", "--report", manifest_path.string()},
            out, err);
        INFO("stderr: " << err.str());
        REQUIRE(rc == 0);
        const std::string sp = read_text_file(spice_path);
        const std::string js = read_text_file(manifest_path);
        CHECK(sp.find(".subckt board") != std::string::npos);
        CHECK(sp.find("CC1 ") != std::string::npos);
        CHECK(sp.find("K1 ") != std::string::npos);
        CHECK(js.find("\"schema_version\": 1") != std::string::npos);
        CHECK(js.find("\"SIG1\"") != std::string::npos);
    }

    // CLI --pex-no-coupling and --pex-reduce-tau-ps to stdout
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli(
            {"--input", pcb_path.string(), "--extract-pex", spice_path.string(),
             "--pex-fmax-mhz", "5000", "--pex-no-coupling", "--pex-reduce-tau-ps", "50",
             "--pex-reduce-r-ohm", "0.001"},
            out, err);
        REQUIRE(rc == 0);
        CHECK(out.str().find("\"extract_coupling\": false") != std::string::npos);
        CHECK(out.str().find("\"enabled\": true") != std::string::npos);
    }

    // CLI usage refusals
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--pex-fmax-mhz", "100"}, out, err) == 64);
        CHECK(kr::run_cli({"--extract-pex", spice_path.string()}, out, err) == 64);
        CHECK(kr::run_cli({"--pcb-in", pcb_path.string(), "--input", pcb_path.string(),
                           "--extract-pex", spice_path.string()}, out, err) == 64);
        CHECK(kr::run_cli({"--pcb-in", pcb_path.string(), "--extract-pex", pcb_path.string()}, out, err) == 64);
        CHECK(kr::run_cli({"--pcb-in", pcb_path.string(), "--extract-pex", spice_path.string(),
                           "--output", "x.ses"}, out, err) == 64);
        CHECK(kr::run_cli({"--pcb-in", pcb_path.string(), "--extract-pex", spice_path.string(),
                           "--pex-fmax-mhz", "0"}, out, err) == 64);
        CHECK(kr::run_cli({"--pcb-in", pcb_path.string(), "--extract-pex", spice_path.string(),
                           "--pex-reduce-r-ohm", "-1"}, out, err) == 64);
        CHECK(kr::run_cli({"--pcb-in", pcb_path.string(), "--extract-pex", spice_path.string(),
                           "--pex-reduce-tau-ps", "-1"}, out, err) == 64);
    }

    std::error_code ec;
    fs::remove_all(tmp, ec);
}

namespace {

using Point = std::pair<int, int>;
using Link = std::pair<Point, Point>;

// Each axial edge is 1 mm long. Use a 200 um by 35 um cross section.
kr::KiCadPcb rc_board(const std::vector<Point>& pins, const std::vector<Link>& links) {
    std::ostringstream out;
    out << R"((kicad_pcb (version 20240108) (generator "rc_test")
        (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
        (net 0 "") (net 1 "SIG")
        (gr_rect (start -5 -5) (end 205 10) (stroke (width 0.1)) (layer "Edge.Cuts"))
    )";
    std::size_t ref = 0;
    for (const auto& [x, y] : pins) {
        out << "(footprint \"Test:Pad\" (layer \"F.Cu\") (at " << x << ' ' << y << ")\n"
            << "(property \"Reference\" \"J" << ++ref << "\")\n"
            << "(pad \"1\" smd rect (at 0 0) (size 0.2 0.2) (layers \"F.Cu\") (net 1 \"SIG\")))\n";
    }
    for (const auto& [a, b] : links) {
        out << "(segment (start " << a.first << ' ' << a.second << ") (end "
            << b.first << ' ' << b.second << ") (width 0.2) (layer \"F.Cu\") (net 1))\n";
    }
    return kr::read_kicad_pcb(out.str() + ")");
}

kr::PexOptions rc_options() {
    kr::PexOptions opt;
    opt.skin_effect = false;
    opt.extract_inductance = false;
    opt.extract_coupling = false;
    opt.copper_conductivity_s_m = 1e-3 / (0.04 * 200e-6 * 35e-6);
    return opt;
}

kr::KiCadPcb ladder(int count) {
    std::vector<Link> links;
    for (int i = 0; i < count; ++i) links.push_back({{i, 0}, {i + 1, 0}});
    return rc_board({{0, 0}, {count, 0}}, links);
}

std::string pulse_deck() {
    return "V1 src 0 pulse(0 1 100p 200p 200p 500p 2n)\n"
           "Rdrive src J1.1 10\nRload J2.1 0 50\nCload J2.1 0 2p\n"
           // Use a final half step so the solver emits the exact stop time.
           ".tran 2p 1501p\n.probe J1.1 J2.1\n";
}

// A one ampere test source gives the port resistance directly in volts.
double port_resistance(const kr::PexResult& result, const std::string& a, const std::string& b) {
    kr::SpiceOptions opt;
    opt.pex = kr::format_pex_spice_subckt(result);
    const auto op = kr::simulate_spice("Itest " + b + " " + a + " 1\nRg " + b +
                                       " 0 1\n.op\n.probe " + a + " " + b + "\n", opt);
    REQUIRE(op.passed);
    return op.probes.at(0).samples.at(0).real() - op.probes.at(1).samples.at(0).real();
}

}  // namespace

TEST_CASE("PEX bounds all shorts across 200 series resistors", "[pex_extract][item638]") {
    const auto pcb = ladder(200);
    auto opt = rc_options();
    const auto exact = kr::extract_pex(pcb, opt);
    REQUIRE(exact.ok);
    REQUIRE(exact.resistors.size() == 200);
    for (const auto& r : exact.resistors) CHECK(r.r_ohm == Catch::Approx(0.04));
    CHECK(port_resistance(exact, "J1.1", "J2.1") == Catch::Approx(8.0));

    opt.reduce_r_ohm = 0.05;
    const auto no_budget = kr::extract_pex(pcb, opt);
    REQUIRE(no_budget.ok);
    CHECK(no_budget.reduction.nodes_merged == 0);
    CHECK(no_budget.resistors.size() == 200);

    opt.reduce_r_path_max_ohm = 0.101;
    const auto reduced = kr::extract_pex(pcb, opt);
    INFO(reduced.error);
    REQUIRE(reduced.ok);
    const auto& stats = reduced.reduction;
    CHECK(stats.nodes_merged == 2);
    CHECK(stats.nodes_eliminated == 0);
    CHECK(stats.worst_shorted_path_ohm == Catch::Approx(0.08));
    CHECK(stats.dc_loss_bound_ohm == Catch::Approx(0.08));
    CHECK(stats.dc_bound_before_ohm == Catch::Approx(8));
    CHECK(stats.dc_bound_after_ohm == Catch::Approx(7.92));
    CHECK(stats.total_c_after_pf == Catch::Approx(stats.total_c_before_pf).epsilon(1e-12));
    const auto r = port_resistance(reduced, "J1.1", "J2.1");
    CHECK(r == Catch::Approx(7.92));
    CHECK(8.0 - r <= opt.reduce_r_path_max_ohm);
    const auto manifest = kr::format_pex_manifest_json(reduced);
    CHECK(manifest.find("\"nodes_merged\": 2") != std::string::npos);
    CHECK(manifest.find("\"dc_loss_bound_ohm\"") != std::string::npos);
    CHECK(manifest.find("\"transient_checked\": false") != std::string::npos);

    opt.reduce_r_path_max_ohm = -1;
    CHECK_FALSE(kr::extract_pex(pcb, opt).ok);
    opt.reduce_r_path_max_ohm = std::numeric_limits<double>::infinity();
    CHECK_FALSE(kr::extract_pex(pcb, opt).ok);
}

TEST_CASE("PEX TICER checks every DC port pair and both transient edges", "[pex_extract][item638]") {
    auto verify = [](const kr::KiCadPcb& pcb, std::size_t degree) {
        auto opt = rc_options();
        const auto exact = kr::extract_pex(pcb, opt);
        REQUIRE(exact.ok);
        opt.reduce_tau_ps = 1.0;
        opt.reduce_transient_deck = pulse_deck();
        const auto reduced = kr::extract_pex(pcb, opt);
        INFO(reduced.error);
        REQUIRE(reduced.ok);
        const auto& stats = reduced.reduction;
        CHECK(stats.nodes_merged == 0);
        CHECK(stats.nodes_eliminated > 0);
        CHECK(stats.max_eliminated_degree == degree);
        CHECK(stats.dc_loss_bound_ohm == 0);
        CHECK(stats.total_c_before_pf > 0);
        CHECK(stats.total_c_after_pf == Catch::Approx(stats.total_c_before_pf).epsilon(1e-12));
        CHECK(stats.transient_checked);
        CHECK(stats.transient_limit_v == Catch::Approx(0.0005));
        CHECK(stats.transient_peak_v <= stats.transient_limit_v);
        REQUIRE(reduced.ports.size() == exact.ports.size());
        for (std::size_t i = 0; i < exact.ports.size(); ++i) {
            const auto& a = exact.ports[i].port_name;
            CHECK(reduced.ports[i].port_name == a);
            for (std::size_t j = i + 1; j < exact.ports.size(); ++j) {
                const auto& b = exact.ports[j].port_name;
                CHECK(port_resistance(reduced, a, b) ==
                      Catch::Approx(port_resistance(exact, a, b)).epsilon(1e-11));
            }
        }
        for (const auto& r : reduced.resistors) CHECK(r.r_ohm > 0);
        for (const auto& c : reduced.capacitors) CHECK(c.c_f >= 0);
        const auto again = kr::extract_pex(pcb, opt);
        REQUIRE(again.ok);
        CHECK(kr::format_pex_spice_subckt(again) == kr::format_pex_spice_subckt(reduced));
        CHECK(kr::format_pex_manifest_json(again) == kr::format_pex_manifest_json(reduced));
        return reduced;
    };
    SECTION("Series ladder preserves its first moment") {
        const auto pcb = ladder(8);
        const auto reduced = verify(pcb, 2);
        REQUIRE(reduced.resistors.size() == 1);
        CHECK(reduced.resistors.front().r_ohm == Catch::Approx(0.32));
        // In a uniform line the centre of charge is halfway along the line.
        // The far-end Elmore delay is R_total * C_total / 2.
        REQUIRE(reduced.capacitors.size() == 2);
        for (const auto& c : reduced.capacitors)
            CHECK(c.c_f == Catch::Approx(reduced.reduction.total_c_before_pf * 0.5e-12).epsilon(1e-12));
    }
    SECTION("Asymmetric three arm tree") {
        const auto tree = rc_board({{0, 0}, {3, 0}, {1, 3}},
                                   {{{0, 0}, {1, 0}}, {{1, 0}, {3, 0}}, {{1, 0}, {1, 3}}});
        const auto reduced = verify(tree, 3);
        CHECK(reduced.resistors.size() == 3);
    }
    SECTION("A mesh changes the next star from three arms to four") {
        const auto mesh = rc_board({{0, 0}, {2, 1}, {0, 1}, {2, 0}},
                                   {{{0, 0}, {1, 0}}, {{1, 0}, {2, 0}},
                                    {{0, 1}, {1, 1}}, {{1, 1}, {2, 1}},
                                    {{0, 0}, {0, 1}}, {{1, 0}, {1, 1}}, {{2, 0}, {2, 1}}});
        const auto reduced = verify(mesh, 4);
        CHECK(reduced.reduction.nodes_eliminated == 2);
    }
    SECTION("Two dimensional copper grid with four arm centre") {
        std::vector<Link> grid;
        std::vector<Point> pins{{0, 0}, {2, 2}};
        for (int x = 0; x <= 2; ++x) {
            for (int y = 0; y <= 2; ++y) {
                if (x < 2) grid.push_back({{x, y}, {x + 1, y}});
                if (y < 2) grid.push_back({{x, y}, {x, y + 1}});
                if (x != y) pins.emplace_back(x, y);
            }
        }
        const auto pcb = rc_board(pins, grid);
        auto opt = rc_options();
        opt.reduce_tau_ps = 1;
        opt.reduce_max_degree = 3;
        const auto limited = kr::extract_pex(pcb, opt);
        REQUIRE(limited.ok);
        CHECK(limited.reduction.nodes_eliminated == 0);
        const auto reduced = verify(pcb, 4);
        CHECK(reduced.reduction.nodes_eliminated == 1);
        CHECK(reduced.resistors.size() == 12 - 4 + 6);
    }
}

TEST_CASE("PEX refuses excessive fill and protects sources and probes", "[pex_extract][item638]") {
    const std::vector<Point> ends{{0, 1}, {2, 1}, {1, 0}, {1, 2}, {2, 2}};
    std::vector<Link> arms;
    for (const auto& p : ends) arms.push_back({{1, 1}, p});
    auto opt = rc_options();
    opt.reduce_tau_ps = 100;
    const auto star = rc_board(ends, arms);
    const auto refused = kr::extract_pex(star, opt);
    REQUIRE(refused.ok);
    CHECK(refused.resistors.size() == 5);
    CHECK(refused.reduction.nodes_collapsed == 0);
    opt.reduce_max_degree = 5;
    CHECK_FALSE(kr::extract_pex(star, opt).ok);
    opt.reduce_max_degree = 0;
    CHECK_FALSE(kr::extract_pex(star, opt).ok);

    const auto pcb = ladder(3);
    opt.reduce_max_degree = 4;
    opt.reduce_r_ohm = 1;
    opt.reduce_r_path_max_ohm = 1;
    opt.reduce_protected_nodes = {"n_SIG_1", "N_sig_2"};
    const auto kept = kr::extract_pex(pcb, opt);
    INFO(kept.error);
    REQUIRE(kept.ok);
    CHECK(kept.reduction.nodes_collapsed == 0);
    CHECK(kept.resistors.size() == 3);
    opt.reduce_protected_nodes = {"missing"};
    CHECK_FALSE(kr::extract_pex(pcb, opt).ok);

    opt = rc_options();
    opt.reduce_tau_ps = 1e-9;
    CHECK(kr::extract_pex(pcb, opt).reduction.nodes_eliminated == 0);
}

TEST_CASE("PEX rejects a transient mismatch and invalid experiment", "[pex_extract][item638]") {
    const auto pcb = ladder(20);
    auto opt = rc_options();
    opt.reduce_r_ohm = 1;
    opt.reduce_r_path_max_ohm = 1;
    opt.reduce_transient_deck = pulse_deck();
    const auto bad = kr::extract_pex(pcb, opt);
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("PEX transient fail:") != std::string::npos);
    CHECK(bad.resistors.empty());
    opt.reduce_transient_deck = ".op\n";
    CHECK_FALSE(kr::extract_pex(pcb, opt).ok);
    opt.reduce_full_scale_v = 0;
    CHECK_FALSE(kr::extract_pex(pcb, opt).ok);
}

TEST_CASE("PEX keeps coupled branches and the default network intact", "[pex_extract][item638]") {
    const auto pcb = kr::read_kicad_pcb(make_4layer_microstrip_pcb(true, false));
    const auto original = kr::extract_pex(pcb);
    REQUIRE(original.ok);
    auto opt = kr::PexOptions{};
    opt.reduce_r_path_max_ohm = 0.25;
    const auto dormant = kr::extract_pex(pcb, opt);
    CHECK(kr::format_pex_spice_subckt(dormant) == kr::format_pex_spice_subckt(original));
    CHECK(kr::format_pex_manifest_json(dormant) == kr::format_pex_manifest_json(original));
    CHECK(kr::format_pex_manifest_json(original).find("nodes_merged") == std::string::npos);

    opt.f_max_hz = 5e9;
    const auto exact = kr::extract_pex(pcb, opt);
    REQUIRE(exact.ok);
    REQUIRE(exact.mutual_inductances.size() > 1);
    opt.reduce_r_ohm = 10;
    opt.reduce_tau_ps = 100;
    const auto checked = kr::extract_pex(pcb, opt);
    REQUIRE(checked.ok);
    CHECK(checked.reduction.nodes_collapsed == 0);
    CHECK(checked.mutual_inductances.size() == exact.mutual_inductances.size());
    CHECK(checked.reduction.cc_before == checked.reduction.cc_after);
    CHECK(checked.inductors.size() == exact.inductors.size());
}

TEST_CASE("PEX shares the DC loss limit across separate shorted paths", "[pex_extract][item638]") {
    // Keep the centre pin. Each side has two 40 milliohm arms.
    const auto pcb = rc_board({{0, 0}, {2, 0}, {4, 0}},
                              {{{0, 0}, {1, 0}}, {{1, 0}, {2, 0}}, {{2, 0}, {3, 0}}, {{3, 0}, {4, 0}}});
    auto opt = rc_options();
    opt.reduce_r_ohm = 0.05;
    opt.reduce_r_path_max_ohm = 0.06;
    const auto reduced = kr::extract_pex(pcb, opt);
    REQUIRE(reduced.ok);
    CHECK(reduced.reduction.nodes_merged == 1);
    CHECK(reduced.reduction.dc_loss_bound_ohm == Catch::Approx(0.04));
    CHECK(port_resistance(reduced, "J1.1", "J3.1") == Catch::Approx(0.12));
}

TEST_CASE("PEX retains the inductance of a series pair and refuses an RL star", "[pex_extract][item638]") {
    auto opt = rc_options();
    opt.extract_inductance = true;
    const auto pcb = ladder(2);
    const auto exact = kr::extract_pex(pcb, opt);
    REQUIRE(exact.ok);
    REQUIRE(exact.inductors.size() == 2);
    opt.reduce_tau_ps = 1;
    const auto series = kr::extract_pex(pcb, opt);
    REQUIRE(series.ok);
    REQUIRE(series.inductors.size() == 1);
    CHECK(series.inductors[0].l_h == Catch::Approx(exact.inductors[0].l_h + exact.inductors[1].l_h));
    const auto star = rc_board({{0, 0}, {2, 0}, {1, 1}},
                               {{{0, 0}, {1, 0}}, {{1, 0}, {2, 0}}, {{1, 0}, {1, 1}}});
    const auto kept = kr::extract_pex(star, opt);
    REQUIRE(kept.ok);
    CHECK(kept.inductors.size() == 3);
    CHECK(kept.reduction.nodes_collapsed == 0);
}
