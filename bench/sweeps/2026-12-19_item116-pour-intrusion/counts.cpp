// SPDX-License-Identifier: AGPL-3.0-or-later
// Link to kr_core. Read each saved board as supplied, without a route or refill.
#include "kr/board_audit.hpp"

#include <exception>
#include <iostream>

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        try {
            const auto pcb = kr::read_kicad_pcb_file(argv[i]);
            const auto result = kr::audit_pour_intrusions(pcb);
            std::cout << "{\"zones\":" << pcb.zones.size()
                      << ",\"segments\":" << pcb.segments.size()
                      << ",\"arcs\":" << pcb.arcs.size()
                      << ",\"vias\":" << pcb.vias.size()
                      << ",\"intrusions\":" << result.counts.pour_intrusions
                      << ",\"pours\":" << kr::format_pour_audit_json(result.pours) << "}" << std::endl;
        } catch (const std::exception& e) {
            std::cerr << argv[i] << ": " << e.what() << '\n';
            return 1;
        }
    }
    return argc > 1 ? 0 : 1;
}
