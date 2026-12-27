// SPDX-License-Identifier: AGPL-3.0-or-later
#include "motor_trial.hpp"
#include "kr/current_infer.hpp"
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <map>

int main(int argc, char** argv) {
    const bool fixture = argc == 3 && std::string(argv[2]) == "--fixture-inputs";
    if (argc != 2 && !fixture) return 2;
    const auto rules = kr::load_kicad_design_rules(argv[1]);
    const auto pcb = kr::read_kicad_pcb_file(argv[1]);
    auto board = kr::build_infer_board_from_kicad_pcb(pcb, &rules);

    // Match the default preview inputs in item 175. No cache or manual overrides.
    const auto circuit = kr::infer_circuit_currents(kr::build_infer_circuit_from_kicad_pcb(pcb));
    std::map<std::string, double> powers, currents;
    for (const auto& part : circuit.part_powers) {
        const double watts = part.power_max_w.value_or(0.0);
        if (watts > 0 && std::isfinite(watts)) powers[part.part_ref] = std::max(powers[part.part_ref], watts);
    }
    for (const auto& spec : circuit.to_net_current_specs()) {
        if (spec.current_a > 0 && std::isfinite(spec.current_a)) {
            currents[spec.net] = std::max(currents[spec.net], spec.current_a);
        }
    }
    for (auto& part : board.parts) {
        if (powers.contains(part.refdes)) part.power_diss_w = powers.at(part.refdes);
    }
    for (auto& net : board.nets) {
        if (currents.contains(net.name)) net.current_a = currents.at(net.name);
    }

    const auto paths = motor_trial::trace(board);
    std::cout << "{\"baseline\":" << kr::discover_functional_regions(board).to_json();
    std::cout << ",\"controls\":" << motor_trial::with_controls(board, paths).to_json();
    if (fixture) {
        const auto inputs = motor_trial::fixture_inputs(board);
        std::cout << ",\"fixture\":" << motor_trial::with_inputs(board, inputs).to_json();
    }
    if (!paths.empty()) {
        std::cout << ",\"paths\":[";
        const char* comma = "";
        for (const auto& path : paths) {
            std::cout << comma << '[' << std::quoted(path.connector) << ',' << path.phase << ','
                      << std::quoted(path.driver) << ',' << std::quoted(path.control) << ','
                      << std::quoted(path.output) << ']';
            comma = ",";
        }
        std::cout << ']';
        motor_trial::group_loads(board, paths);
        std::cout << ",\"groups\":" << kr::discover_functional_regions(board).to_json()
                  << ",\"both\":" << motor_trial::with_controls(board, paths).to_json();
    }
    std::cout << "}\n";
    return std::cout ? 0 : 1;
}
