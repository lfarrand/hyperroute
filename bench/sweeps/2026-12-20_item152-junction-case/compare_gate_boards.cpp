// SPDX-License-Identifier: AGPL-3.0-or-later
// Deterministic before-vs-after comparison for Plan Item 152 on Item 49 gate boards
// and real KiCad footprints. All temperatures are simulation results.

#include "kr/place_route_loop.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/thermal_placement.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/placement_io.hpp"
#include "kr/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace kr;

namespace {

std::string fmt_mm(double mm) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(4) << mm;
    std::string s = os.str();
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0" || s.empty()) s = "0";
    return s;
}

std::string make_uuid(int id) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "20000000-0000-4000-8000-%012d", id);
    return buf;
}

struct PadDecl {
    std::string num;
    double lx_mm = 0.0;
    double ly_mm = 0.0;
    double w_mm = 1.0;
    double h_mm = 1.0;
    int net_id = 0;
    std::string net_name;
    bool thru_hole = false;
    std::string pinfunction;
};

struct PartDecl {
    std::string ref;
    std::string value;
    std::string footprint = "Resistor_SMD:R_1206_3216Metric";
    int uuid_num = 1;
    double x_mm = 10.0;
    double y_mm = 10.0;
    double angle_deg = 0.0;
    std::string layer = "F.Cu";
    bool locked = false;
    double crtyd_hx_mm = 2.6;
    double crtyd_hy_mm = 1.4;
    std::string mpn;
    std::vector<PadDecl> pads;
};

struct NetDecl {
    int id = 0;
    std::string name;
};

std::string make_pcb(double w_mm, double h_mm,
                     const std::vector<NetDecl>& nets,
                     const std::vector<PartDecl>& parts,
                     double cu_mm = 0.035) {
    std::string s;
    s += "(kicad_pcb\n"
         "\t(version 20241229)\n"
         "\t(generator \"pcbnew\")\n"
         "\t(generator_version \"10.0\")\n"
         "\t(general (thickness 1.6) (legacy_teardrops no))\n"
         "\t(paper \"A4\")\n"
         "\t(layers\n"
         "\t\t(0 \"F.Cu\" signal)\n"
         "\t\t(31 \"B.Cu\" signal)\n"
         "\t\t(36 \"B.Paste\" user)\n"
         "\t\t(37 \"F.Paste\" user)\n"
         "\t\t(38 \"B.Mask\" user)\n"
         "\t\t(39 \"F.Mask\" user)\n"
         "\t\t(44 \"Edge.Cuts\" user)\n"
         "\t\t(46 \"B.CrtYd\" user)\n"
         "\t\t(47 \"F.CrtYd\" user)\n"
         "\t\t(48 \"B.Fab\" user)\n"
         "\t\t(49 \"F.Fab\" user)\n"
         "\t)\n"
         "\t(setup\n"
         "\t\t(stackup\n"
         "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness " + fmt_mm(cu_mm) + "))\n"
         "\t\t\t(layer \"dielectric 1\" (type \"core\") (thickness 1.53) (material \"FR4\") (epsilon_r 4.5))\n"
         "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness " + fmt_mm(cu_mm) + "))\n"
         "\t\t)\n"
         "\t\t(pad_to_mask_clearance 0)\n"
         "\t)\n"
         "\t(net 0 \"\")\n";
    for (const auto& n : nets) {
        s += "\t(net " + std::to_string(n.id) + " \"" + n.name + "\")\n";
    }
    s += "\t(gr_rect (start 0 0) (end " + fmt_mm(w_mm) + " " + fmt_mm(h_mm) +
         ") (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\") (uuid \"" +
         make_uuid(9000) + "\"))\n";

    for (const auto& p : parts) {
        const bool back = (p.layer == "B.Cu");
        const std::string cy = back ? "B.CrtYd" : "F.CrtYd";
        const std::string fab = back ? "B.Fab" : "F.Fab";
        const std::string mask = back ? "B.Mask" : "F.Mask";
        const std::string paste = back ? "B.Paste" : "F.Paste";
        s += "\t(footprint \"" + p.footprint + "\"\n";
        if (p.locked) s += "\t\t(locked yes)\n";
        s += "\t\t(layer \"" + p.layer + "\")\n";
        s += "\t\t(uuid \"" + make_uuid(p.uuid_num) + "\")\n";
        s += "\t\t(at " + fmt_mm(p.x_mm) + " " + fmt_mm(p.y_mm) + " " + fmt_mm(p.angle_deg) + ")\n";
        s += "\t\t(property \"Reference\" \"" + p.ref + "\" (at 0 -2.2 " + fmt_mm(p.angle_deg) +
             ") (layer \"" + fab + "\") (uuid \"" + make_uuid(p.uuid_num * 100 + 1) +
             "\") (effects (font (size 1 1) (thickness 0.15))))\n";
        s += "\t\t(property \"Value\" \"" + p.value + "\" (at 0 2.2 " + fmt_mm(p.angle_deg) +
             ") (layer \"" + fab + "\") (uuid \"" + make_uuid(p.uuid_num * 100 + 2) +
             "\") (effects (font (size 1 1) (thickness 0.15))))\n";
        if (!p.mpn.empty()) {
            s += "\t\t(property \"MPN\" \"" + p.mpn + "\" (at 0 0 " + fmt_mm(p.angle_deg) +
                 ") (layer \"" + fab + "\") (hide yes) (uuid \"" + make_uuid(p.uuid_num * 100 + 3) +
                 "\") (effects (font (size 1 1) (thickness 0.15))))\n";
        }
        s += "\t\t(fp_rect (start " + fmt_mm(-p.crtyd_hx_mm) + " " + fmt_mm(-p.crtyd_hy_mm) +
             ") (end " + fmt_mm(p.crtyd_hx_mm) + " " + fmt_mm(p.crtyd_hy_mm) +
             ") (stroke (width 0.05) (type solid)) (fill none) (layer \"" + cy +
             "\") (uuid \"" + make_uuid(p.uuid_num * 100 + 4) + "\"))\n";
        for (std::size_t pi = 0; pi < p.pads.size(); ++pi) {
            const auto& pad = p.pads[pi];
            int uid = p.uuid_num * 100 + 10 + static_cast<int>(pi);
            if (pad.thru_hole) {
                s += "\t\t(pad \"" + pad.num + "\" thru_hole circle (at " + fmt_mm(pad.lx_mm) + " " +
                     fmt_mm(pad.ly_mm) + " " + fmt_mm(p.angle_deg) + ") (size " + fmt_mm(pad.w_mm) +
                     " " + fmt_mm(pad.h_mm) + ") (drill 0.6) (layers \"*.Cu\" \"*.Mask\")";
            } else {
                s += "\t\t(pad \"" + pad.num + "\" smd rect (at " + fmt_mm(pad.lx_mm) + " " +
                     fmt_mm(pad.ly_mm) + " " + fmt_mm(p.angle_deg) + ") (size " + fmt_mm(pad.w_mm) +
                     " " + fmt_mm(pad.h_mm) + ") (layers \"" + p.layer + "\" \"" + paste + "\" \"" +
                     mask + "\")";
            }
            if (pad.net_id > 0) {
                s += " (net " + std::to_string(pad.net_id) + " \"" + pad.net_name + "\")";
            }
            if (!pad.pinfunction.empty()) {
                s += " (pinfunction \"" + pad.pinfunction + "\")";
            }
            s += " (uuid \"" + make_uuid(uid) + "\"))\n";
        }
        s += "\t)\n";
    }
    s += ")\n";
    return s;
}

PartDecl make_two_pad(const std::string& ref, const std::string& val, int uid,
                      double x, double y, bool locked,
                      double dx, double pw, double ph, double chx, double chy,
                      int n1, const std::string& nn1, int n2, const std::string& nn2,
                      const std::string& layer = "F.Cu", const std::string& mpn = "") {
    PartDecl p;
    p.ref = ref; p.value = val; p.uuid_num = uid;
    p.x_mm = x; p.y_mm = y; p.locked = locked; p.layer = layer; p.mpn = mpn;
    p.crtyd_hx_mm = chx; p.crtyd_hy_mm = chy;
    p.pads.push_back({"1", -dx, 0.0, pw, ph, n1, nn1, false, ""});
    p.pads.push_back({"2",  dx, 0.0, pw, ph, n2, nn2, false, ""});
    return p;
}

void print_loop_result(const std::string& tag, const PlaceRouteLoopResult& res,
                       const std::string& export_dir) {
    const auto& last = res.rounds.back();
    std::cout << std::fixed << std::setprecision(4);
    std::cout << "BOARD " << tag
              << " verdict=" << static_cast<int>(res.verdict)
              << " rounds=" << res.rounds_run
              << " legal=" << (last.placement_legal ? 1 : 0)
              << " drc_ver=" << last.verifier_violations
              << " routed=" << last.connections_routed << "/" << last.connections
              << " vias=" << last.vias
              << " len_mm=" << last.total_length_mm
              << " hpwl_mm=" << last.hpwl_mm << "\n";
    for (const auto& u : res.unmet_requirements) {
        std::cout << "  UNMET " << tag << " " << u.kind << " " << u.target << ": " << u.detail << "\n";
    }
    for (const auto& pp : res.final_placement.parts) {
        std::cout << "  POSE " << tag << " " << pp.reference
                  << " x_um=" << pp.x_um << " y_um=" << pp.y_um
                  << " ang=" << pp.angle_deg
                  << " side=" << (pp.side == PlacementSide::Back ? "B" : "F") << "\n";
    }
    for (const auto& pt : last.part_thermals) {
        std::cout << "  THERM " << tag << " " << pt.ref
                  << " power_w=" << pt.power_w
                  << " pred_rise_c=" << pt.predicted_rise_c
                  << " solved_board_rise_c=" << pt.solved_rise_c
                  << " resid_c=" << pt.residual_c
                  << " passed=" << (pt.passed ? 1 : 0);
#ifndef BEFORE
        if (pt.package) {
            const auto& pk = *pt.package;
            std::cout << " model=" << (pk.junction_rise_c ? "junction_pads" : "footprint_flux")
                      << " exposed=" << (pk.exposed ? 1 : 0);
            if (pk.junction_rise_c) std::cout << " tj_rise_c=" << *pk.junction_rise_c;
            else std::cout << " tj_rise_c=null";
            if (pk.case_rise_c) std::cout << " tc_rise_c=" << *pk.case_rise_c;
            else std::cout << " tc_rise_c=null";
            if (pk.margin_used) std::cout << " margin_used=" << *pk.margin_used;
            else std::cout << " margin_used=null";
            std::cout << " to_board_w=" << pk.to_board_w
                      << " to_air_w=" << pk.to_air_w;
        }
#endif
        std::cout << "\n";
    }
    if (!export_dir.empty() && !res.final_pcb_text.empty()) {
        std::filesystem::create_directories(export_dir);
        std::ofstream ofs(export_dir + "/" + tag + ".kicad_pcb", std::ios::binary);
        ofs << res.final_pcb_text;
    }
}

void run_gate_boards(const std::string& export_dir) {
    // 1. Item 49 Gate Board 1: thermal_replace (L1 locked 2.0W + C1 off-board movable)
    {
        const std::vector<NetDecl> nets = {{1, "SW"}, {2, "GND"}};
        const std::vector<PartDecl> parts = {
            make_two_pad("L1", "4.7uH", 10, 10.0, 14.0, true, 1.6, 1.4, 1.6, 2.8, 1.8, 1, "SW", 2, "GND"),
            make_two_pad("C1", "10uF", 20, 60.0, 14.0, false, 1.2, 1.0, 1.2, 2.2, 1.4, 1, "SW", 2, "GND"),
        };
        const std::string pcb = make_pcb(50.0, 28.0, nets, parts, 0.035);
        const double c1_limit_c = 50.0;

        // 1a. Control without package data (exact footprint_flux)
        PlaceRouteLoopOptions opt_ctrl;
        opt_ctrl.placement_mode = PlacementMode::Missing;
        opt_ctrl.max_rounds = 4;
        opt_ctrl.thermal_placement_options.thermal_weight = 0.0;
        opt_ctrl.thermal_dc_options.cell_size_um = 1000.0;
        ThermalPartSpec s_l1;
        s_l1.ref = "L1"; s_l1.power_w = 2.0; s_l1.ambient_temp_c = 25.0; s_l1.margin_c = 5.0;
        ThermalPartSpec s_c1;
        s_c1.ref = "C1"; s_c1.power_w = 0.0; s_c1.ambient_temp_c = 25.0; s_c1.temp_limit_c = c1_limit_c; s_c1.margin_c = 5.0;
        opt_ctrl.part_thermal_specs = {s_l1, s_c1};
        const auto r_ctrl = run_place_route_verify_loop_from_text(pcb, opt_ctrl);
        print_loop_result("gate1_thermal_replace_ctrl", r_ctrl, export_dir);

        // 1b. With package data on L1 (theta_jb=12, theta_jc=10, theta_ja=45, t_j_max=125)
        PlaceRouteLoopOptions opt_pkg = opt_ctrl;
        opt_pkg.thermal_placement_options.thermal_weight = 2.0;
        ThermalPartSpec s_l1p = s_l1;
        s_l1p.theta_ja_c_per_w = 45.0;
#ifndef BEFORE
        s_l1p.package.theta_jb_c_per_w = 12.0;
        s_l1p.package.theta_jc_c_per_w = 10.0;
        s_l1p.package.t_j_max_c = 125.0;
#endif
        opt_pkg.part_thermal_specs = {s_l1p, s_c1};
        const auto r_pkg = run_place_route_verify_loop_from_text(pcb, opt_pkg);
        print_loop_result("gate1_thermal_replace_pkg", r_pkg, export_dir);
#ifndef BEFORE
        opt_pkg.threads = 4;
        const auto r_pkg4 = run_place_route_verify_loop_from_text(pcb, opt_pkg);
        if (format_place_route_loop_json(r_pkg) != format_place_route_loop_json(r_pkg4) ||
            r_pkg.final_pcb_text != r_pkg4.final_pcb_text) {
            throw std::runtime_error("1t != 4t mismatch on gate1_thermal_replace_pkg");
        }
        std::cout << "  DET1T4T gate1_thermal_replace_pkg OK\n";
#endif
    }

    // 2. Item 49 Gate Board 2: Cache + Missing (U1 MCU + R1 + off-board C1)
    {
        const std::vector<NetDecl> nets = {{1, "+3V3"}, {2, "SIG"}, {3, "GND"}};
        PartDecl u1 = make_two_pad("U1", "MCU", 10, 10.0, 12.0, false, 1.6, 1.2, 1.6, 2.6, 1.8, 1, "+3V3", 2, "SIG", "F.Cu", "TEST-MCU-152");
        u1.pads.push_back({"EP", 0.0, 0.0, 1.4, 1.4, 3, "GND", false, "Exposed_Pad"});
        PartDecl r1 = make_two_pad("R1", "10k", 20, 26.0, 12.0, false, 1.6, 1.2, 1.6, 2.6, 1.4, 2, "SIG", 3, "GND");
        PartDecl c1 = make_two_pad("C1", "100nF", 30, 65.0, 12.0, false, 1.6, 1.2, 1.6, 2.6, 1.4, 1, "+3V3", 3, "GND");
        const std::string pcb_text = make_pcb(44.0, 26.0, nets, {u1, r1, c1}, 0.035);
        const KiCadPcb pcb = read_kicad_pcb(pcb_text);

        // 2a. Control cache without theta_jb/theta_jc
        PartDataCache cache_ctrl;
        for (const auto& q : extract_board_part_queries(pcb)) {
            if (q.mpn == "TEST-MCU-152") {
                PartThermalElectricalRecord rec;
                rec.key = q;
                rec.role = PartRole::Microcontroller;
                rec.provenance.provider = "item152_gate_fixture";
                rec.provenance.read_method = "structured_field";
                rec.provenance.fetched_utc = "2026-12-20T00:00:00Z";
                rec.max_power_w = {0.15, PartValueQualification::ExactMax, "fixture", "W"};
                rec.t_case_max_c = {105.0, PartValueQualification::ExactMax, "fixture", "C"};
                cache_ctrl.put(rec);
            }
        }
        PlaceRouteLoopOptions opt_ctrl;
        opt_ctrl.placement_mode = PlacementMode::Missing;
        opt_ctrl.part_data_cache = &cache_ctrl;
        opt_ctrl.thermal_dc_options.cell_size_um = 1000.0;
        const auto r_ctrl = run_place_route_verify_loop(pcb, opt_ctrl);
        print_loop_result("gate2_cache_missing_ctrl", r_ctrl, export_dir);

        // 2b. Package cache WITH theta_jb=18, theta_jc=12, theta_ja=60, t_j_max=125, max_power=0.5W
        PartDataCache cache_pkg;
        for (const auto& q : extract_board_part_queries(pcb)) {
            if (q.mpn == "TEST-MCU-152") {
                PartThermalElectricalRecord rec;
                rec.key = q;
                rec.role = PartRole::Microcontroller;
                rec.provenance.provider = "item152_gate_fixture";
                rec.provenance.read_method = "structured_field";
                rec.provenance.fetched_utc = "2026-12-20T00:00:00Z";
                rec.max_power_w = {0.50, PartValueQualification::ExactMax, "fixture", "W"};
                rec.theta_ja_c_per_w = {60.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.theta_jb_c_per_w = {18.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.theta_jc_c_per_w = {12.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.t_j_max_c = {125.0, PartValueQualification::ExactMax, "fixture", "C"};
                cache_pkg.put(rec);
            }
        }
        PlaceRouteLoopOptions opt_pkg;
        opt_pkg.placement_mode = PlacementMode::Missing;
        opt_pkg.part_data_cache = &cache_pkg;
        opt_pkg.thermal_dc_options.cell_size_um = 1000.0;
        ThermalPartSpec s_r1; s_r1.ref = "R1"; s_r1.power_w = 0.0; s_r1.ambient_temp_c = 25.0; s_r1.temp_limit_c = 105.0;
        ThermalPartSpec s_c1; s_c1.ref = "C1"; s_c1.power_w = 0.0; s_c1.ambient_temp_c = 25.0; s_c1.temp_limit_c = 85.0;
        opt_pkg.part_thermal_specs = {s_r1, s_c1};
        const auto r_pkg = run_place_route_verify_loop(pcb, opt_pkg);
        print_loop_result("gate2_cache_missing_pkg", r_pkg, export_dir);
#ifndef BEFORE
        opt_pkg.threads = 4;
        const auto r_pkg4 = run_place_route_verify_loop(pcb, opt_pkg);
        if (format_place_route_loop_json(r_pkg) != format_place_route_loop_json(r_pkg4) ||
            r_pkg.final_pcb_text != r_pkg4.final_pcb_text) {
            throw std::runtime_error("1t != 4t mismatch on gate2_cache_missing_pkg");
        }
        std::cout << "  DET1T4T gate2_cache_missing_pkg OK\n";
#endif
    }

    // 3. Item 49 Gate Board 3: Back-side + through-via live KiCad DRC board (Item 49 Test 10)
    {
        const std::vector<NetDecl> nets = {{1, "+5V_PWR"}, {2, "SIG_OUT"}, {3, "GND"}};
        const std::vector<PartDecl> parts = {
            make_two_pad("J1", "PWR_IN", 10, 10.0, 14.0, true, 2.0, 2.0, 2.2, 3.5, 2.0, 1, "+5V_PWR", 3, "GND", "F.Cu"),
            make_two_pad("R1", "10k", 20, 36.0, 14.0, true, 2.0, 2.0, 2.2, 3.5, 2.0, 1, "+5V_PWR", 2, "SIG_OUT", "F.Cu"),
            make_two_pad("C1", "100nF", 30, 60.0, 14.0, false, 1.6, 1.2, 1.6, 2.8, 1.6, 2, "SIG_OUT", 3, "GND", "B.Cu"),
        };
        const std::string pcb = make_pcb(46.0, 28.0, nets, parts, 0.035);

        PlaceRouteLoopOptions opt_ctrl;
        opt_ctrl.placement_mode = PlacementMode::Missing;
        opt_ctrl.max_rounds = 4;
        opt_ctrl.net_currents.push_back({"+5V_PWR", 1.8, 10.0, 25.0, "", ""});
        ThermalPartSpec s_j1; s_j1.ref = "J1"; s_j1.power_w = 0.1; s_j1.ambient_temp_c = 25.0; s_j1.temp_limit_c = 100.0;
        opt_ctrl.part_thermal_specs = {s_j1};
        opt_ctrl.thermal_dc_options.cell_size_um = 500.0;
        const auto r_ctrl = run_place_route_verify_loop_from_text(pcb, opt_ctrl);
        print_loop_result("gate3_live_drc_ctrl", r_ctrl, export_dir);

        PlaceRouteLoopOptions opt_pkg = opt_ctrl;
        ThermalPartSpec s_j1p; s_j1p.ref = "J1"; s_j1p.power_w = 0.4; s_j1p.ambient_temp_c = 25.0; s_j1p.theta_ja_c_per_w = 55.0;
        ThermalPartSpec s_c1p; s_c1p.ref = "C1"; s_c1p.power_w = 0.3; s_c1p.ambient_temp_c = 25.0; s_c1p.theta_ja_c_per_w = 70.0;
        ThermalPartSpec s_r1p; s_r1p.ref = "R1"; s_r1p.power_w = 0.05; s_r1p.ambient_temp_c = 25.0; s_r1p.temp_limit_c = 105.0;
#ifndef BEFORE
        s_j1p.package.theta_jb_c_per_w = 15.0;
        s_j1p.package.theta_jc_c_per_w = 12.0;
        s_j1p.package.t_j_max_c = 125.0;
        s_c1p.package.theta_jb_c_per_w = 22.0;
        s_c1p.package.theta_jc_c_per_w = 14.0;
        s_c1p.package.t_j_max_c = 105.0;
#endif
        opt_pkg.part_thermal_specs = {s_j1p, s_c1p, s_r1p};
        const auto r_pkg = run_place_route_verify_loop_from_text(pcb, opt_pkg);
        print_loop_result("gate3_live_drc_pkg", r_pkg, export_dir);
#ifndef BEFORE
        opt_pkg.threads = 4;
        const auto r_pkg4 = run_place_route_verify_loop_from_text(pcb, opt_pkg);
        if (format_place_route_loop_json(r_pkg) != format_place_route_loop_json(r_pkg4) ||
            r_pkg.final_pcb_text != r_pkg4.final_pcb_text) {
            throw std::runtime_error("1t != 4t mismatch on gate3_live_drc_pkg");
        }
        std::cout << "  DET1T4T gate3_live_drc_pkg OK\n";
#endif
    }

    // 4. Power gate board with QFN exposed pad (U1), multi-pad SOIC (U2), and fallback capacitor (C1) under PlacementMode::All
    {
        const std::vector<NetDecl> nets = {{1, "+12V"}, {2, "+5V_PWR"}, {3, "DRV"}, {4, "GND"}};
        PartDecl j1 = make_two_pad("J1", "IN", 10, 8.0, 16.0, true, 2.0, 1.8, 2.0, 3.2, 1.8, 1, "+12V", 4, "GND");
        PartDecl u1;
        u1.ref = "U1"; u1.value = "BUCK_QFN"; u1.footprint = "Package_DFN_QFN:QFN-4-1EP_5x5mm";
        u1.uuid_num = 20; u1.x_mm = 22.0; u1.y_mm = 16.0; u1.locked = false; u1.mpn = "GATE-BUCK-QFN";
        u1.crtyd_hx_mm = 3.2; u1.crtyd_hy_mm = 3.2;
        u1.pads = {
            {"1", -2.2, -1.2, 0.8, 0.5, 1, "+12V", false, "VIN"},
            {"2",  2.2, -1.2, 0.8, 0.5, 2, "+5V_PWR", false, "SW"},
            {"3",  2.2,  1.2, 0.8, 0.5, 3, "DRV", false, "FB"},
            {"4", -2.2,  1.2, 0.8, 0.5, 4, "GND", false, "GND"},
            {"5",  0.0,  0.0, 2.6, 2.6, 4, "GND", false, "Exposed_Pad"},
        };
        PartDecl u2;
        u2.ref = "U2"; u2.value = "DRV_SOIC"; u2.footprint = "Package_SO:SOIC-4_4x4mm";
        u2.uuid_num = 30; u2.x_mm = 38.0; u2.y_mm = 16.0; u2.locked = false; u2.mpn = "GATE-DRV-SOIC";
        u2.crtyd_hx_mm = 2.8; u2.crtyd_hy_mm = 2.4;
        u2.pads = {
            {"1", -1.8, -1.0, 1.0, 0.6, 2, "+5V_PWR", false, "VDD"},
            {"2",  1.8, -1.0, 1.0, 0.6, 3, "DRV", false, "IN"},
            {"3", -1.8,  1.0, 1.4, 0.8, 4, "GND", false, "GND"},
            {"4",  1.8,  1.0, 1.4, 0.8, 4, "GND", false, "GND"},
        };
        PartDecl c1 = make_two_pad("C1", "47uF", 40, 48.0, 16.0, false, 1.4, 1.2, 1.4, 2.4, 1.6, 2, "+5V_PWR", 4, "GND");
        const std::string pcb_text = make_pcb(56.0, 32.0, nets, {j1, u1, u2, c1}, 0.035);
        const KiCadPcb pcb = read_kicad_pcb(pcb_text);

        PartDataCache cache;
        for (const auto& q : extract_board_part_queries(pcb)) {
            if (q.mpn == "GATE-BUCK-QFN") {
                PartThermalElectricalRecord rec;
                rec.key = q; rec.role = PartRole::SwitchingRegulator;
                rec.provenance.provider = "item152_gate_fixture";
                rec.provenance.read_method = "structured_field";
                rec.provenance.fetched_utc = "2026-12-20T00:00:00Z";
                rec.max_power_w = {0.60, PartValueQualification::ExactMax, "fixture", "W"};
                rec.theta_ja_c_per_w = {42.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.theta_jb_c_per_w = {8.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.theta_jc_c_per_w = {4.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.t_j_max_c = {125.0, PartValueQualification::ExactMax, "fixture", "C"};
                cache.put(rec);
            } else if (q.mpn == "GATE-DRV-SOIC") {
                PartThermalElectricalRecord rec;
                rec.key = q; rec.role = PartRole::Unknown;
                rec.provenance.provider = "item152_gate_fixture";
                rec.provenance.read_method = "structured_field";
                rec.provenance.fetched_utc = "2026-12-20T00:00:00Z";
                rec.max_power_w = {0.35, PartValueQualification::ExactMax, "fixture", "W"};
                rec.theta_ja_c_per_w = {75.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.theta_jb_c_per_w = {28.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.theta_jc_c_per_w = {20.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                rec.t_j_max_c = {125.0, PartValueQualification::ExactMax, "fixture", "C"};
                cache.put(rec);
            }
        }
        PlaceRouteLoopOptions opt;
        opt.placement_mode = PlacementMode::All;
        opt.max_rounds = 4;
        opt.part_data_cache = &cache;
        opt.net_currents.push_back({"+5V_PWR", 1.0, 10.0, 25.0, "", ""});
        ThermalPartSpec s_c1; s_c1.ref = "C1"; s_c1.power_w = 0.0; s_c1.ambient_temp_c = 25.0; s_c1.temp_limit_c = 85.0; s_c1.margin_c = 5.0;
        opt.part_thermal_specs = {s_c1};
        opt.thermal_placement_options.thermal_weight = 3.0;
        opt.thermal_dc_options.cell_size_um = 1000.0;
        const auto res = run_place_route_verify_loop(pcb, opt);
        print_loop_result("gate4_power_qfn_all", res, export_dir);
#ifndef BEFORE
        opt.threads = 4;
        const auto res4 = run_place_route_verify_loop(pcb, opt);
        if (format_place_route_loop_json(res) != format_place_route_loop_json(res4) ||
            res.final_pcb_text != res4.final_pcb_text) {
            throw std::runtime_error("1t != 4t mismatch on gate4_power_qfn_all");
        }
        std::cout << "  DET1T4T gate4_power_qfn_all OK\n";
#endif
    }
}

void run_real_footprint_checks() {
    // A. glasgow_revC: U1 (real QFN-56-1EP with pinfunction "EP" + 25 thermal vias + excluded B.Cu pad),
    //    U8 (DFN-6-1EP without EP pinfunction -> multi-pad sharing), U14 (no theta_jb -> fallback).
    {
        const auto pcb = read_kicad_pcb_file("bench/corpus/krt/glasgow_revC.kicad_pcb");
        const auto placement = extract_placement_board(pcb);
        const auto pb = build_placer_board_from_placement(placement, pcb);
        auto tdc = ThermalDcBoard::from_kicad_pcb(pcb);
        const auto flip_box = [](const Box& b) { return Box{b.x0, -b.y1, b.x1, -b.y0}; };
        const auto flip_poly = [](const std::vector<Vec2>& p) {
            std::vector<Vec2> r = p; for (auto& v : r) v.y = -v.y; return r;
        };
        tdc.domain_um = flip_box(pb.outline_bbox());
        tdc.thermal_outline_um = flip_poly(pb.outline_um);
        for (const auto& c : pb.cutouts_um) tdc.thermal_cutouts_um.push_back(flip_poly(c));

        auto inspect_fp = [&](const std::string& ref, double power_w,
                              std::optional<double> jb, std::optional<double> jc,
                              std::optional<double> tjmax) {
            const auto* pp = placement.find_part(ref);
            if (!pp) throw std::runtime_error("missing " + ref);
            const int layer = (pp->side == PlacementSide::Back) ? (tdc.stackup.num_layers() - 1) : 0;
            int total_pads = 0, face_pads = 0, ep_face_pads = 0, other_face_pads = 0;
            double face_area_mm2 = 0.0, ep_area_mm2 = 0.0;
            for (const auto& pad : tdc.pads) {
                if (pad.ref != ref) continue;
                ++total_pads;
                const bool on_face = (pad.layer == layer) ||
                    (pad.top_layer >= 0 && pad.top_layer <= layer && layer <= pad.bot_layer);
                if (!on_face) { ++other_face_pads; continue; }
                const double a = solid_union_area({pad.shape_um}) * 1e-6;
                ++face_pads;
                face_area_mm2 += a;
#ifndef BEFORE
                if (pad.exposed) { ++ep_face_pads; ep_area_mm2 += a; }
#endif
            }
            Box cy = pp->active_courtyard().bbox_um;
            double cy_area_mm2 = cy.empty() ? 0.0 : (cy.x1 - cy.x0) * (cy.y1 - cy.y0) * 1e-6;
            std::cout << "REALFP glasgow_revC " << ref
                      << " fp=" << pp->footprint
                      << " total_pads=" << total_pads
                      << " face_pads=" << face_pads
                      << " other_face_pads=" << other_face_pads
                      << " ep_face_pads=" << ep_face_pads
                      << " face_area_mm2=" << face_area_mm2
                      << " ep_area_mm2=" << ep_area_mm2
                      << " cy_case_area_mm2=" << cy_area_mm2 << "\n";
            PartHeatSource hs;
            hs.ref = ref;
            hs.layer = layer;
            hs.footprint_um = cy;
            hs.power_w = power_w;
#ifndef BEFORE
            hs.package.theta_jb_c_per_w = jb;
            hs.package.theta_jc_c_per_w = jc;
            hs.package.t_j_max_c = tjmax;
#endif
            return hs;
        };

        auto hs_u1 = inspect_fp("U1", 1.0, 12.0, 6.0, 125.0);
        auto hs_u8 = inspect_fp("U8", 0.25, 64.3, 108.5, 125.0);
        auto hs_u14 = inspect_fp("U14", 0.20, std::nullopt, std::nullopt, std::nullopt);
        tdc.heat_sources = {hs_u1, hs_u8, hs_u14};
        ThermalDcOptions opt;
        opt.cell_size_um = 1000.0;
        const auto sol = solve_thermal_steady(tdc, opt);
        if (!sol.ok) throw std::runtime_error("glasgow solve failed: " + sol.error);
        std::cout << "REALFP_SOLVE glasgow_revC max_board_rise_c=" << sol.max_rise_c
                  << " q_in_w=" << sol.q_in_w << " q_out_w=" << sol.q_out_w;
#ifndef BEFORE
        std::cout << " q_case_w=" << sol.q_case_w << "\n";
        for (std::size_t i = 0; i < sol.packages.size(); ++i) {
            const auto& pk = sol.packages[i];
            std::cout << "  REALFP_PKG glasgow_revC " << tdc.heat_sources[i].ref
                      << " model=" << (pk.junction_rise_c ? "junction_pads" : "footprint_flux")
                      << " exposed=" << (pk.exposed ? 1 : 0);
            if (pk.junction_rise_c) std::cout << " tj_rise_c=" << *pk.junction_rise_c;
            else std::cout << " tj_rise_c=null";
            if (pk.case_rise_c) std::cout << " tc_rise_c=" << *pk.case_rise_c;
            else std::cout << " tc_rise_c=null";
            if (pk.margin_used) std::cout << " margin_used=" << *pk.margin_used;
            else std::cout << " margin_used=null";
            std::cout << " to_board_w=" << pk.to_board_w << " to_air_w=" << pk.to_air_w << "\n";
        }
        // Control: clear exposed flag on U1 pads so all 82 mounting-face pads share by area
        auto tdc_no_ep = tdc;
        for (auto& p : tdc_no_ep.pads) {
            if (p.ref == "U1") p.exposed = false;
        }
        const auto sol_no_ep = solve_thermal_steady(tdc_no_ep, opt);
        if (!sol_no_ep.ok) throw std::runtime_error("glasgow no_ep failed");
        const auto& pk_no_ep = sol_no_ep.packages[0];
        std::cout << "  REALFP_PKG glasgow_revC U1_all_pads_ctrl"
                  << " model=" << (pk_no_ep.junction_rise_c ? "junction_pads" : "footprint_flux")
                  << " exposed=" << (pk_no_ep.exposed ? 1 : 0)
                  << " tj_rise_c=" << pk_no_ep.junction_rise_c.value_or(0.0)
                  << " tc_rise_c=" << pk_no_ep.case_rise_c.value_or(0.0)
                  << " to_board_w=" << pk_no_ep.to_board_w
                  << " to_air_w=" << pk_no_ep.to_air_w << "\n";
#else
        std::cout << "\n";
#endif
    }

    // B. multichannel_mixer-unrouted (Item 49 named demo board): placement-only (NO routing!)
    //    Synthetic 0.1 W on each of the five TL072CD ICs (IC1-IC5) using datasheet theta_jb=91.4,
    //    theta_jc=88.2, theta_ja=112.6, t_j_max=150 from item 176 checked.json.
    const std::string mixer_path = "/usr/share/kicad/demos/multichannel/multichannel_mixer-unrouted.kicad_pcb";
    if (std::filesystem::exists(mixer_path)) {
        const auto pcb = read_kicad_pcb_file(mixer_path);
        const auto placement = extract_placement_board(pcb);
        auto board = build_placer_board_from_placement(placement, pcb);
        const auto cls = classify_placement_parts(placement, PlacementMode::Missing);
        const std::set<std::string> movable(cls.movable_refs.begin(), cls.movable_refs.end());
        for (auto& part : board.parts) {
            if (!movable.count(part.ref)) part.locked = true;
        }
        PlacerOptions popt;
        popt.mode = PlacerMode::All;
        popt.outline_margin_um = 600.0;
        ThermalPlacementCopperModel copper;
        const auto layers = pcb.copper_layer_names();
        copper.stackup = ThermalDcStackup::from_kicad_stackup(pcb.stackup, layers);
        copper.layer_copper_fill_fraction.assign(layers.size(), 0.5);

        std::vector<ThermalPartSpec> specs;
        for (const std::string ref : {"IC1", "IC2", "IC3", "IC4", "IC5"}) {
            ThermalPartSpec sp;
            sp.ref = ref;
            sp.power_w = 0.10;  // Synthetic 0.1 W load per TL072CD (no measured load).
            sp.ambient_temp_c = 25.0;
            sp.theta_ja_c_per_w = 112.6;
#ifndef BEFORE
            sp.package.theta_jb_c_per_w = 91.4;
            sp.package.theta_jc_c_per_w = 88.2;
            sp.package.t_j_max_c = 150.0;
#endif
            specs.push_back(sp);
        }
        ThermalPlacementOptions topt;
        topt.thermal_weight = 2.0;
        topt.thermal_cell_size_um = 1500.0;
        topt.threads = 1;

        const auto kernel = build_thermal_placement_kernel(board, copper, topt);
        const auto saved_corr = compute_full_solver_correction(board, specs, kernel, copper, topt);
        const auto saved_eval = evaluate_thermal_superposition(board, specs, kernel, topt, &saved_corr);

        const auto placed = place_board_with_thermals(board, specs, {}, popt, copper, topt);
        const auto placed_corr = compute_full_solver_correction(placed.board, specs, kernel, copper, topt);
        const auto placed_eval = evaluate_thermal_superposition(placed.board, specs, kernel, topt, &placed_corr);

        // Also report real KiCad footprint pad & courtyard case areas for TL072CD (IC1..IC5)
        {
            const auto tdc_m = ThermalDcBoard::from_kicad_pcb(pcb);
            const auto* pp = placement.find_part("IC1");
            if (pp) {
                int fpads = 0; double farea = 0.0;
                const int ic1_l = (pp->side == PlacementSide::Back)
                    ? (tdc_m.stackup.num_layers() - 1) : 0;
                for (const auto& pad : tdc_m.pads) {
                    if (pad.ref == "IC1" && pad.layer == ic1_l) {
                        ++fpads;
                        farea += solid_union_area({pad.shape_um}) * 1e-6;
                    }
                }
                const Box cy = pp->active_courtyard().bbox_um;
                const double cy_a = cy.empty() ? 0.0 : (cy.x1 - cy.x0) * (cy.y1 - cy.y0) * 1e-6;
                std::cout << "REALFP multichannel_mixer IC1 fp=" << pp->footprint
                          << " face_pads=" << fpads << " face_area_mm2=" << farea
                          << " cy_case_area_mm2=" << cy_a << "\n";
            }
        }
        std::cout << "MIXER_PLACE movable=" << movable.size()
                  << " saved_hpwl_um=" << compute_weighted_hpwl(board)
                  << " placed_hpwl_um=" << placed.report.hpwl_um
                  << " saved_peak_rise_c=" << saved_eval.peak_rise_c
                  << " placed_peak_rise_c=" << placed_eval.peak_rise_c
                  << " saved_pen=" << saved_eval.thermal_penalty
                  << " placed_pen=" << placed_eval.thermal_penalty
                  << " placed_hash=" << placed.report.deterministic_hash << "\n";
        for (const auto& p : saved_eval.parts) {
            if (p.ref.rfind("IC", 0) != 0) continue;
            std::cout << "  MIXER_SAVED " << p.ref << " pred_rise_c=" << p.predicted_rise_c;
#ifndef BEFORE
            if (p.package) {
                std::cout << " model=" << (p.package->junction_rise_c ? "junction_pads" : "footprint_flux");
                if (p.package->junction_rise_c) std::cout << " tj_rise_c=" << *p.package->junction_rise_c;
                if (p.package->case_rise_c) std::cout << " tc_rise_c=" << *p.package->case_rise_c;
                if (p.package->margin_used) std::cout << " margin_used=" << *p.package->margin_used;
            }
#endif
            std::cout << "\n";
        }
        for (const auto& p : placed_eval.parts) {
            if (p.ref.rfind("IC", 0) != 0) continue;
            std::cout << "  MIXER_PLACED " << p.ref
                      << " x_um=" << p.pos_um.x << " y_um=" << p.pos_um.y
                      << " pred_rise_c=" << p.predicted_rise_c;
#ifndef BEFORE
            if (p.package) {
                std::cout << " model=" << (p.package->junction_rise_c ? "junction_pads" : "footprint_flux");
                if (p.package->junction_rise_c) std::cout << " tj_rise_c=" << *p.package->junction_rise_c;
                if (p.package->case_rise_c) std::cout << " tc_rise_c=" << *p.package->case_rise_c;
                if (p.package->margin_used) std::cout << " margin_used=" << *p.package->margin_used;
            }
#endif
            std::cout << "\n";
        }
        // C. lvds_converter_dualclk: real SOIC/TSSOP footprints (IC2, IC3, IC4)
        {
            const auto lpcb = read_kicad_pcb_file("bench/corpus/krt/lvds_converter_dualclk.kicad_pcb");
            const auto lpl = extract_placement_board(lpcb);
            const auto ltdc = ThermalDcBoard::from_kicad_pcb(lpcb);
            for (const std::string ref : {"IC2", "IC3", "IC4"}) {
                const auto* pp = lpl.find_part(ref);
                if (!pp) continue;
                const int layer = (pp->side == PlacementSide::Back) ? (ltdc.stackup.num_layers() - 1) : 0;
                int fpads = 0; double farea = 0.0;
                for (const auto& pad : ltdc.pads) {
                    if (pad.ref != ref) continue;
                    const bool on_face = (pad.layer == layer) ||
                        (pad.top_layer >= 0 && pad.top_layer <= layer && layer <= pad.bot_layer);
                    if (on_face) { ++fpads; farea += solid_union_area({pad.shape_um}) * 1e-6; }
                }
                const Box cy = pp->active_courtyard().bbox_um;
                const double cy_a = cy.empty() ? 0.0 : (cy.x1 - cy.x0) * (cy.y1 - cy.y0) * 1e-6;
                std::cout << "REALFP lvds_converter_dualclk " << ref
                          << " fp=" << pp->footprint
                          << " face_pads=" << fpads
                          << " face_area_mm2=" << farea
                          << " cy_case_area_mm2=" << cy_a << "\n";
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) try {
    std::string export_dir = (argc >= 2) ? argv[1] : "";
    run_gate_boards(export_dir);
    run_real_footprint_checks();
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ERROR: " << e.what() << "\n";
    return 1;
}
