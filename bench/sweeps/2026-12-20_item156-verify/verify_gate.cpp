// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Deterministic replay verification for Item 156:
//   1. Item 44/49 known-current +5V_PWR power fixture through place_route_loop (1t vs 4t).
//   2. KiCad 10.0.9 pic_programmer.kicad_pcb saved copper with test loads.
//   3. KiCad 10.0.9 multichannel_mixer-unrouted.kicad_pcb in missing mode (1t vs 4t)
//      and multichannel_mixer.kicad_pcb saved copper with synthetic test loads.

#include "kr/current_infer.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/thermal_dc.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace kr;

namespace {

void check(bool ok, const std::string& msg) {
    if (!ok) throw std::runtime_error("CHECK FAILED: " + msg);
}

std::string make_power_fixture_pcb() {
    return R"KICAD((kicad_pcb
  (version 20240108)
  (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
    (46 "B.CrtYd" user)
    (47 "F.CrtYd" user)
  )
  (setup
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 1" (type "core") (thickness 1.51) (material "FR4"))
      (layer "B.Cu" (type "copper") (thickness 0.035))
    )
  )
  (net 0 "")
  (net 1 "+5V_PWR")
  (net 2 "GND")
  (gr_rect (start 0 0) (end 40 24) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
  (footprint "Test:J1" (layer "F.Cu") (locked yes) (at 8 12) (uuid "00000000-0000-0000-0000-000000000010")
    (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))
    (property "Value" "PWR_IN" (at 0 1 0) (layer "F.SilkS"))
    (fp_rect (start -3.5 -2) (end 3.5 2) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
    (pad "1" smd rect (at -2 0) (size 2 2.4) (layers "F.Cu") (net 1 "+5V_PWR"))
    (pad "2" smd rect (at 2 0) (size 2 2.4) (layers "F.Cu") (net 2 "GND"))
  )
  (footprint "Test:R1" (layer "F.Cu") (locked yes) (at 30 12) (uuid "00000000-0000-0000-0000-000000000020")
    (property "Reference" "R1" (at 0 0 0) (layer "F.SilkS"))
    (property "Value" "LOAD" (at 0 1 0) (layer "F.SilkS"))
    (fp_rect (start -3.5 -2) (end 3.5 2) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
    (pad "1" smd rect (at -2 0) (size 2 2.4) (layers "F.Cu") (net 1 "+5V_PWR"))
    (pad "2" smd rect (at 2 0) (size 2 2.4) (layers "F.Cu") (net 2 "GND"))
  )
)
)KICAD";
}

double check_paths_balance(const ThermalDcReport& rep, const ThermalDcOptions& opt) {
    check(rep.ok && rep.converged, "thermal solve failed: " + rep.error);
    check(rep.disclaimer == kThermalDcDisclaimer, "missing decision 39 disclaimer");
    check(std::abs(rep.q_in_w - rep.q_out_w) <= 1e-12 + 1e-6 * std::abs(rep.q_in_w),
          "board heat balance failed");
    check(rep.analysis.has_value(), "missing thermal analysis");
    check(rep.analysis->error.empty(), "analysis error: " + rep.analysis->error);
    check(!rep.parts.empty() && rep.analysis->paths.size() == rep.parts.size(), "incomplete heat paths");
    check(rep.analysis->scenarios.size() == 4, "expected four edits");
    for (std::size_t i = 0; i < rep.analysis->scenarios.size(); ++i) {
        const auto& row = rep.analysis->scenarios[i];
        check(row.name == opt.thermal_edits.at(i).name && row.parts.size() == rep.parts.size(),
              "missing edit or part in " + row.name);
        for (std::size_t j = 0; j < row.parts.size(); ++j) {
            check(row.parts[j].ref == rep.parts[j].ref && rep.analysis->paths[j].ref == rep.parts[j].ref &&
                  rep.analysis->paths[j].power_w == rep.parts[j].power_w &&
                  std::isfinite(row.parts[j].avg_delta_c) && std::isfinite(row.parts[j].max_delta_c),
                  "invalid part result in " + row.name);
        }
    }
    double max_err = 0.0;
    for (const auto& p : rep.analysis->paths) {
        const double sum = p.lateral_w + p.laminate_w + p.barrel_w + p.face_w + p.fixed_w;
        const double err = std::abs(sum - p.power_w);
        const double tol = 1e-12 + opt.pcg_rtol * p.power_w +
                           opt.pcg_atol * std::sqrt(static_cast<double>(
                               std::max(1, rep.assumptions.nx * rep.assumptions.ny)));
        check(err <= tol, "part path balance failed for " + p.ref);
        max_err = std::max(max_err, err);
        if (p.power_w == 0.0) {
            check(p.lateral_w == 0.0 && p.laminate_w == 0.0 && p.barrel_w == 0.0 &&
                  p.face_w == 0.0 && p.fixed_w == 0.0, "zero-power source had nonzero path");
        }
    }
    return max_err;
}

void add_pad_sources(ThermalDcBoard& b, const KiCadPcb& pcb,
                     const std::map<std::string, double>& loads) {
    for (const auto& [ref, watts] : loads) {
        Box bounds;
        for (const auto& pad : b.pads) {
            if (pad.ref == ref) bounds.add(pad.shape_um.bbox());
        }
        check(!bounds.empty(), "no pads for " + ref);
        const auto it = std::find_if(pcb.footprints.begin(), pcb.footprints.end(),
                                     [&](const auto& fp) { return fp.reference == ref; });
        check(it != pcb.footprints.end(), "missing footprint " + ref);
        const int side = (it->layer == "B.Cu") ? (b.stackup.num_layers() - 1) : 0;
        b.heat_sources.push_back({ref, side, bounds, watts});
    }
}

void run_power_fixture(std::ostream& out) {
    const std::string pcb_text = make_power_fixture_pcb();
    PlaceRouteLoopOptions base_opt;
    base_opt.placement_mode = PlacementMode::Off;
    base_opt.max_rounds = 4;
    base_opt.threads = 1;
    base_opt.initial_current_sizing = false;
    base_opt.net_currents.push_back({"+5V_PWR", 2.5, 10.0, 25.0, "", ""});
    base_opt.part_thermal_specs = {
        {"J1", 0.10, 25.0, 105.0, 5.0, std::nullopt, std::nullopt},
        {"R1", 0.50, 25.0, 125.0, 5.0, std::nullopt, std::nullopt},
    };
    base_opt.thermal_dc_options.cell_size_um = 500.0;

    const auto base_res = run_place_route_verify_loop_from_text(pcb_text, base_opt);
    check(base_res.verdict == LoopVerdict::Converged, "power fixture base did not converge");
    check(!base_res.final_thermal_dc.analysis.has_value(), "base must have no analysis");
    const std::string base_json = format_place_route_loop_json(base_res);
    check(base_json.find("thermal_analysis") == std::string::npos, "base JSON contains thermal_analysis");
    check(base_json.find("\"temperatures_are_simulated\":true") != std::string::npos, "missing simulated flag");

    PlaceRouteLoopOptions opt1 = base_opt;
    opt1.thermal_dc_options.thermal_edits = {
        {"four_vias_R1", ThermalViaArray{"R1", 2, 2, 300.0, 600.0}},
        {"front_fill", ThermalCopperFill{"F.Cu", base_res.final_thermal_dc.assumptions.domain_um}},
        {"copper_2oz", ThermalCopperWeight{"F.Cu", 2.0}},
        {"half_load_R1", ThermalPartLoad{"R1", 0.25}},
    };
    PlaceRouteLoopOptions opt4 = opt1;
    opt4.threads = 4;

    const auto res1 = run_place_route_verify_loop_from_text(pcb_text, opt1);
    const auto res4 = run_place_route_verify_loop_from_text(pcb_text, opt4);
    check(res1.verdict == LoopVerdict::Converged, "power fixture 1t did not converge");
    check(res4.verdict == LoopVerdict::Converged, "power fixture 4t did not converge");
    const std::string json1 = format_place_route_loop_json(res1);
    const std::string json4 = format_place_route_loop_json(res4);
    check(json1 == json4, "power fixture 1t != 4t JSON");
    check(!res1.final_pcb_text.empty() && res1.final_pcb_text == res4.final_pcb_text &&
          res1.final_pcb_text == base_res.final_pcb_text, "power fixture PCB text changed");
    check(res1.rounds.back().verifier_violations == 0 && res1.rounds.back().copper_checks.all_passed,
          "power fixture copper checks failed");
    check(res1.final_thermal_dc.q_joule_w > 0.0, "expected positive Joule heating on +5V_PWR");
    const double max_path_err = check_paths_balance(res1.final_thermal_dc, opt1.thermal_dc_options);

    check(json1.find(res1.final_thermal_dc.analysis->to_json()) != std::string::npos &&
          json1.find(kThermalDcDisclaimer) != std::string::npos, "power fixture JSON lacks analysis or warning");

    // Strip analysis and check exact baseline JSON byte-identity.
    auto stripped = res1;
    stripped.final_thermal_dc.analysis.reset();
    check(format_place_route_loop_json(stripped) == base_json, "default JSON changed when analysis stripped");

    // Check every edit cooled R1.
    for (const auto& sc : res1.final_thermal_dc.analysis->scenarios) {
        const auto it = std::find_if(sc.parts.begin(), sc.parts.end(),
                                     [](const PartRiseChange& p) { return p.ref == "R1"; });
        check(it != sc.parts.end(), "missing R1 in scenario " + sc.name);
        check(it->avg_delta_c < 0.0 && it->max_delta_c < 0.0,
              "edit " + sc.name + " did not cool R1");
    }

    out << "{\"name\":\"power_fixture_5v_pwr\",\"verdict\":\"converged\",\"rounds\":" << res1.rounds_run
        << ",\"grid\":[" << res1.final_thermal_dc.assumptions.nx << "," << res1.final_thermal_dc.assumptions.ny << "]"
        << ",\"q_parts_w\":" << res1.final_thermal_dc.q_parts_w
        << ",\"q_joule_w\":" << res1.final_thermal_dc.q_joule_w
        << ",\"q_in_w\":" << res1.final_thermal_dc.q_in_w
        << ",\"q_out_w\":" << res1.final_thermal_dc.q_out_w
        << ",\"max_path_error_w\":" << max_path_err
        << ",\"one_eq_four_threads\":true,\"default_json_identical\":true,\"temperatures_simulated\":true"
        << ",\"thermal_analysis\":" << res1.final_thermal_dc.analysis->to_json() << "}";
}

void run_saved_demo(const std::string& label, const std::string& path, double cell_um,
                    const std::map<std::string, double>& loads, const std::string& target_ref,
                    double reduced_w, std::ostream& out) {
    const auto pcb = read_kicad_pcb_file(path);
    const auto placement = extract_placement_board(pcb);
    auto b = ThermalDcBoard::from_kicad_pcb(pcb);
    b.domain_um = placement.outline_bbox();
    add_pad_sources(b, pcb, loads);

    ThermalDcOptions base_opt;
    base_opt.cell_size_um = cell_um;
    const auto base = solve_coupled_thermal_dc(b, base_opt);
    check(base.ok && base.converged, label + " base solve failed");
    check(!base.analysis.has_value(), label + " base must omit analysis");
    const std::string base_json = base.to_json();
    check(base_json.find("thermal_analysis") == std::string::npos, label + " base JSON has analysis");
    check(base_json.find(kThermalDcDisclaimer) != std::string::npos, label + " missing disclaimer");

    ThermalDcOptions opt = base_opt;
    opt.thermal_edits = {
        {"via_" + target_ref, ThermalViaArray{target_ref, 1, 1, 300.0, 600.0}},
        {"front_fill", ThermalCopperFill{"F.Cu", b.domain_um}},
        {"copper_2oz", ThermalCopperWeight{"F.Cu", 2.0}},
        {"reduced_" + target_ref, ThermalPartLoad{target_ref, reduced_w}},
    };
    const auto r1 = solve_coupled_thermal_dc(b, opt);
    const auto r2 = solve_coupled_thermal_dc(b, opt);
    check(r1.to_json() == r2.to_json(), label + " repeat solve not byte-identical");
    const double max_path_err = check_paths_balance(r1, opt);

    auto stripped = r1;
    stripped.analysis.reset();
    check(stripped.to_json() == base_json, label + " stripped JSON differs from default");

    // Verify independent cold-copy deltas match exactly.
    ThermalDcOptions cold_opt = base_opt;
    const auto tgt_it = std::find_if(b.heat_sources.begin(), b.heat_sources.end(),
                                     [&](const PartHeatSource& hs) { return hs.ref == target_ref; });
    check(tgt_it != b.heat_sources.end(), "missing target " + target_ref);
    for (const auto& sc : r1.analysis->scenarios) {
        auto copy = b;
        if (sc.name == "via_" + target_ref) {
            const auto& box = tgt_it->footprint_um;
            copy.vias.push_back({"", {(box.x0 + box.x1) * 0.5, (box.y0 + box.y1) * 0.5},
                                 300.0, 600.0, 0, b.stackup.num_layers() - 1, -1.0, "ref"});
        } else if (sc.name == "front_fill") {
            const auto& d = b.domain_um;
            copy.pours.push_back({"", 0, {{d.x0, d.y0}, {d.x1, d.y0}, {d.x1, d.y1}, {d.x0, d.y1}}, {}, "ref"});
        } else if (sc.name == "copper_2oz") {
            copy.stackup.layer_thickness_um[0] = 70.0;
        } else if (sc.name == "reduced_" + target_ref) {
            for (auto& hs : copy.heat_sources)
                if (hs.ref == target_ref) hs.power_w = reduced_w;
        }
        const auto ref = solve_coupled_thermal_dc(copy, cold_opt);
        check(ref.ok && ref.converged, label + " cold copy failed for " + sc.name);
        for (std::size_t i = 0; i < sc.parts.size(); ++i) {
            check(sc.parts[i].avg_delta_c == ref.parts[i].avg_rise_c - base.parts[i].avg_rise_c &&
                  sc.parts[i].max_delta_c == ref.parts[i].max_rise_c - base.parts[i].max_rise_c,
                  label + " scenario delta mismatch on " + sc.name + "/" + sc.parts[i].ref);
        }
    }

    out << "{\"name\":\"" << label << "\",\"footprints\":" << pcb.footprints.size()
        << ",\"tracks\":" << b.tracks.size() << ",\"vias\":" << b.vias.size()
        << ",\"grid\":[" << r1.assumptions.nx << "," << r1.assumptions.ny << "]"
        << ",\"q_in_w\":" << r1.q_in_w << ",\"q_out_w\":" << r1.q_out_w
        << ",\"max_path_error_w\":" << max_path_err
        << ",\"cold_copy_exact\":true,\"default_json_identical\":true,\"temperatures_simulated\":true"
        << ",\"thermal_analysis\":" << r1.analysis->to_json() << "}";
}

void run_mixer_missing_loop(const std::string& path, std::ostream& out) {
    const auto pcb = read_kicad_pcb_file(path);
    const auto placement = extract_placement_board(pcb);
    const auto cls = classify_placement_parts(placement, PlacementMode::Missing);
    check(cls.ok && cls.movable_count == 19,
          "expected 19 off-board parts in multichannel_mixer-unrouted, got " +
          std::to_string(cls.movable_count));

    PlaceRouteLoopOptions base_opt;
    base_opt.placement_mode = PlacementMode::Missing;
    base_opt.max_rounds = 1;
    base_opt.threads = 1;
    base_opt.write_back_pcb = false;
    base_opt.part_thermal_specs = {
        {"IC1", 0.125, 25.0, 105.0, 5.0, std::nullopt, std::nullopt},
        {"IC5", 0.0, 25.0, 105.0, 5.0, std::nullopt, std::nullopt},
        {"R1", 0.0625, 25.0, 105.0, 5.0, std::nullopt, std::nullopt},
    };
    base_opt.thermal_dc_options.cell_size_um = 2500.0;
    base_opt.thermal_dc_options.compute_bottlenecks = false;

    const auto base = run_place_route_verify_loop(pcb, base_opt);
    check(base.final_thermal_dc.ok && base.final_thermal_dc.converged,
          "mixer missing base thermal failed: " + base.final_thermal_dc.error);
    check(!base.final_thermal_dc.analysis.has_value(), "mixer missing base must have no analysis");
    const std::string base_json = format_place_route_loop_json(base);
    check(base_json.find("thermal_analysis") == std::string::npos, "mixer base JSON contains analysis");

    const Box dom = base.final_thermal_dc.assumptions.domain_um;
    PlaceRouteLoopOptions opt1 = base_opt;
    opt1.thermal_dc_options.thermal_edits = {
        {"via_IC1", ThermalViaArray{"IC1", 1, 1, 300.0, 600.0}},
        {"front_fill", ThermalCopperFill{"F.Cu", dom}},
        {"copper_2oz", ThermalCopperWeight{"F.Cu", 2.0}},
        {"half_load_IC1", ThermalPartLoad{"IC1", 0.0625}},
    };
    PlaceRouteLoopOptions opt4 = opt1;
    opt4.threads = 4;

    const auto r1 = run_place_route_verify_loop(pcb, opt1);
    const auto r4 = run_place_route_verify_loop(pcb, opt4);
    const std::string json1 = format_place_route_loop_json(r1);
    const std::string json4 = format_place_route_loop_json(r4);
    check(json1 == json4, "mixer missing 1t != 4t JSON");
    const double max_path_err = check_paths_balance(r1.final_thermal_dc, opt1.thermal_dc_options);

    check(json1.find(r1.final_thermal_dc.analysis->to_json()) != std::string::npos &&
          json1.find(kThermalDcDisclaimer) != std::string::npos, "mixer JSON lacks analysis or warning");
    check(!r1.rounds.empty() && r1.rounds.back().verifier_violations == 0, "mixer verifier failed");
    auto stripped = r1;
    stripped.final_thermal_dc.analysis.reset();
    check(format_place_route_loop_json(stripped) == base_json, "mixer missing stripped JSON differs");

    out << "{\"name\":\"multichannel_mixer_unrouted_missing_mode\""
        << ",\"movable_off_board_parts\":" << cls.movable_count
        << ",\"verdict\":\"" << loop_verdict_name(r1.verdict) << "\""
        << ",\"connections_routed\":" << r1.rounds.back().connections_routed
        << ",\"connections_total\":" << r1.rounds.back().connections
        << ",\"verifier_violations\":" << r1.rounds.back().verifier_violations
        << ",\"grid\":[" << r1.final_thermal_dc.assumptions.nx << "," << r1.final_thermal_dc.assumptions.ny << "]"
        << ",\"q_in_w\":" << r1.final_thermal_dc.q_in_w
        << ",\"q_out_w\":" << r1.final_thermal_dc.q_out_w
        << ",\"max_path_error_w\":" << max_path_err
        << ",\"one_eq_four_threads\":true,\"default_json_identical\":true,\"temperatures_simulated\":true"
        << ",\"thermal_analysis\":" << r1.final_thermal_dc.analysis->to_json() << "}";
}

}  // namespace

int main(int argc, char** argv) try {
    check(argc == 4, "usage: verify_gate <pic_programmer.kicad_pcb> <multichannel_mixer.kicad_pcb> <multichannel_mixer-unrouted.kicad_pcb>");
    std::cout << std::setprecision(17) << "{\"disclaimer\":\"" << kThermalDcDisclaimer << "\",\"cases\":[";
    std::cerr << "[1] power_fixture...\n" << std::flush; run_power_fixture(std::cout); std::cerr << "[1] done\n" << std::flush;
    std::cout << ",";
    std::cerr << "[2] pic_programmer...\n" << std::flush; run_saved_demo("pic_programmer_saved_copper", argv[1], 2500.0,
                   {{"U4", 0.25}, {"U5", 0.10}, {"U1", 0.0}}, "U4", 0.125, std::cout);
    std::cout << ",";
    std::cerr << "[3] mixer_saved...\n" << std::flush; run_saved_demo("multichannel_mixer_saved_copper", argv[2], 2500.0,
                   {{"IC1", 0.125}, {"IC5", 0.0}, {"R1", 0.0625}}, "IC1", 0.0625, std::cout);
    std::cout << ",";
    std::cerr << "[4] mixer_missing...\n" << std::flush; run_mixer_missing_loop(argv[3], std::cout); std::cerr << "[4] done\n" << std::flush;
    std::cout << "]}\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
