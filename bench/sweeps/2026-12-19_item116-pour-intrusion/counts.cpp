// SPDX-License-Identifier: AGPL-3.0-or-later
// Link to kr_core. Read each saved board as supplied, without a route or refill.
#include "kr/board_audit.hpp"

#include <exception>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    kr::HygieneAuditOptions options;
    int first = 1;
    if (argc > 1 && std::string_view(argv[1]) == "--section") {
        if (argc < 6) {
            std::cerr << "Use --section NET FROM TO BOARD... for a model current of 1 A.\n";
            return 1;
        }
        auto& path = options.net_currents.emplace_back();
        path.net = argv[2];
        path.from_pin = argv[3];
        path.to_pin = argv[4];
        path.current_a = 1;
        first = 5;
    }
    for (int i = first; i < argc; ++i) {
        try {
            const auto pcb = kr::read_kicad_pcb_file(argv[i]);
            const auto result = kr::audit_pour_intrusions(pcb, options);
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
