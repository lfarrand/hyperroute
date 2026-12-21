// SPDX-License-Identifier: AGPL-3.0-or-later
// Read one unmodified board. The scorer runs separately and supplies no labels.
#include "kr/current_infer.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/region_infer.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <iostream>
#include <map>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        const auto pcb = kr::read_kicad_pcb_file(argv[1]);
        const auto rules = kr::load_kicad_design_rules(argv[1]);
        auto board = kr::build_infer_board_from_kicad_pcb(pcb, &rules);

        // Use the default placement inputs. No overrides, cache or floorplan.
        const auto estimates = kr::infer_circuit_currents(kr::build_infer_circuit_from_kicad_pcb(pcb));
        std::map<std::string, double> power, current;
        for (const auto& part : estimates.part_powers) {
            const double w = part.power_max_w.value_or(0.0);
            if (std::isfinite(w) && w > 0.0)
                power[part.part_ref] = std::max(power[part.part_ref], w);
        }
        for (const auto& spec : estimates.to_net_current_specs()) {
            if (std::isfinite(spec.current_a) && spec.current_a > 0.0)
                current[spec.net] = std::max(current[spec.net], spec.current_a);
        }
        for (auto& part : board.parts)
            if (power.contains(part.refdes)) part.power_diss_w = power.at(part.refdes);
        for (auto& net : board.nets)
            if (current.contains(net.name)) net.current_a = current.at(net.name);

        std::cout << kr::discover_functional_regions(board).to_json();
        return std::cout ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << argv[1] << ": " << e.what() << '\n';
        return 1;
    }
}
