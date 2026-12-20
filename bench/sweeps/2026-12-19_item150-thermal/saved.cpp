// SPDX-License-Identifier: AGPL-3.0-or-later
// Read the saved KiCad 10.0.9 ecc83-pp board. The pad currents are synthetic.
#include "kr/kicad_pcb.hpp"
#include "kr/thermal_dc.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Supply the path to ecc83-pp.kicad_pcb.\n";
        return 2;
    }
    const auto pcb = kr::read_kicad_pcb_file(argv[1]);
    auto board = kr::ThermalDcBoard::from_kicad_pcb(pcb);
    board.pad_currents = {{"Net-(P4-P1)", "P4", "1", 0.1, std::nullopt},
                          {"Net-(P4-P1)", "U1", "9", -0.1, std::nullopt}};
    kr::ThermalDcOptions options;
    options.cell_size_um = 250;
    options.geometric_multigrid = true;
    options.compute_bottlenecks = false;
    const auto r = kr::solve_coupled_thermal_dc(board, options);
    std::cerr << "Synthetic 0.1 A. Simulated only. Tracks " << board.tracks.size()
              << ", vias " << board.vias.size() << ", pads " << board.pads.size()
              << ", pours " << board.pours.size() << '\n';
    if (!r.ok || !r.converged || r.nets.size() != 1 || !(r.q_joule_w > 0) ||
        !(r.energy_balance_rel_err < 0.001)) {
        std::cerr << "Check the solve and the energy balance. " << r.error << '\n';
        return 1;
    }
    std::cout << r.to_json();
}
