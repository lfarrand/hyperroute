// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/place_route_loop.hpp"
#include "route_checks.hpp"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

using namespace kr;

static std::string read(const char* file) {
    std::ifstream input(file);
    if (!input) throw std::runtime_error(file);
    return {std::istreambuf_iterator<char>(input), {}};
}

static void rank(const KiCadPcb& pcb, const PlacementBoard& initial, PlaceRouteLoopOptions opt) {
    auto board = build_placer_board_from_placement(initial, pcb, opt.design_rules ? &*opt.design_rules : nullptr);
    if (opt.design_rules) {
        // The fixed mixer courtyards overlap. Start the ranking study from
        // a legal full placement, then vary just the original missing group.
        const auto cls = classify_placement_parts(initial, PlacementMode::Missing);
        auto placed = place_board(board, {}, opt.placer_options);
        if (!placed.ok) throw std::runtime_error("full placement: " + placed.report.error);
        board = std::move(placed.board);
        for (auto& p : board.parts) {
            p.locked = !cls.parts.at(p.source_order.value()).movable;
            if (!p.locked) {
                ThermalPartSpec spec;
                spec.ref = p.ref;
                spec.power_w = 0.1;
                opt.part_thermal_specs.push_back(spec);
            }
        }
        if (opt.part_thermal_specs.size() != 19) throw std::runtime_error("missing group changed");
    }
    ThermalPlacementCopperModel model;
    model.stackup = ThermalDcStackup::from_kicad_stackup(pcb.stackup, pcb.copper_layer_names());
    auto result = evaluate_kernel_ranking_correlation(board, opt.part_thermal_specs, {},
        opt.placer_options, model, opt.thermal_placement_options, 20, 179);
    if (!result.ok) throw std::runtime_error(result.error);
    std::cout << std::setprecision(17) << "{\"rho\":" << result.spearman_rho << ",\"samples\":[";
    for (const auto& c : result.candidates) {
        if (!c.legal) throw std::runtime_error("illegal sample");
        if (c.candidate_index) std::cout << ',';
        std::cout << "{\"index\":" << c.candidate_index << ",\"hpwl_um\":" << c.hpwl_um
                  << ",\"kernel_rise_c\":" << c.kernel_score_c << ",\"full_rise_c\":" << c.full_solver_score_c
                  << ",\"max_error_c\":" << c.max_part_abs_err_c << '}';
    }
    std::cout << "]}\n";
}

int main(int argc, char** argv) try {
    if (argc != 5) throw std::runtime_error("study INPUT PROJECT|- MODE OUTPUT");
    const auto pcb = read_kicad_pcb(read(argv[1]));
    const auto initial = extract_placement_board(pcb);
    const std::string mode = argv[3];
    PlaceRouteLoopOptions opt;
    if (std::string(argv[2]) != "-") {
        opt.design_rules = parse_kicad_project_rules(read(argv[2]));
    } else {
        opt.placement_mode = PlacementMode::All;
        opt.initial_current_sizing = false;
        opt.enable_current_inference = false;
        for (const auto& [net, amps] : std::map<std::string, double>{{"A", 2.0}, {"B", 0.75}}) {
            opt.net_currents.push_back({net, amps, 10, 25, "", ""});
            opt.net_currents.push_back({net + "_RET", amps, 10, 25, "", ""});
        }
        opt.part_thermal_specs = {{"R1", 0.20, 25, 100, 5, {}, {}}, {"R2", 0.10, 25, 100, 5, {}, {}}};
    }
    if (mode == "rank") {
        rank(pcb, initial, opt);
        return 0;
    }
    if (mode == "designer") opt.placement_mode = PlacementMode::Off;
    else if (mode == "non_thermal") opt.thermal_placement_options.thermal_weight = 0;
    else if (mode == "thermal" && !opt.design_rules) opt.thermal_placement_options.thermal_weight = 50;
    else if (mode != "thermal" && mode != "thermal_default") throw std::runtime_error(mode);
    auto res = run_place_route_verify_loop(pcb, opt);
    if (res.rounds.empty() || res.final_pcb_text.empty()) throw std::runtime_error(res.error);
    std::ofstream output(argv[4]);
    output << res.final_pcb_text;
    output.close();
    if (!output) throw std::runtime_error("write failed");

    const auto& b = res.final_router_board;
    const auto& r = res.final_route_result;
    int checked = 0, disconnected = 0, moved = 0, fixed_moved = 0;
    for (size_t i = 0; i < b.nets.size(); ++i) {
        if (b.nets[i].pads.size() < 2) continue;
        ++checked;
        if (!krtest::copper_connected(b, r, static_cast<int>(i))) ++disconnected;
    }
    const auto cls = classify_placement_parts(initial, opt.placement_mode);
    for (size_t i = 0; i < initial.parts.size(); ++i) {
        const auto& p = initial.parts[i];
        const auto* q = res.final_placement.find_part_by_uuid(p.uuid);
        if (!q) throw std::runtime_error("missing " + p.reference);
        if (p.x_um != q->x_um || p.y_um != q->y_um || p.angle_deg != q->angle_deg || p.side != q->side) {
            ++moved;
            if (!cls.parts[i].movable) ++fixed_moved;
        }
    }
    // The public loop JSON only carries the final shortfalls. Use its
    // serializer on each round too, so the intermediate deficits survive.
    std::cout << "{\"round_reports\":[";
    for (size_t i = 0; i < res.rounds.size(); ++i) {
        PlaceRouteLoopResult snapshot;
        snapshot.unmet_requirements = res.rounds[i].unmet;
        if (i) std::cout << ',';
        std::cout << format_place_route_loop_json(snapshot);
    }
    std::cout << "],\"initial_thermal_weight\":" << opt.thermal_placement_options.thermal_weight
              << ",\"moved\":" << moved << ",\"fixed_moved\":" << fixed_moved
              << ",\"checked_nets\":" << checked << ",\"disconnected_nets\":" << disconnected
              << ",\"verify_routes\":" << verify_routes(b, r, opt.router_options).size()
              << ",\"solver_ok\":" << std::boolalpha << res.final_thermal_dc.ok
              << ",\"solver_converged\":" << res.final_thermal_dc.converged
              << ",\"loop\":" << format_place_route_loop_json(res) << "}\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
