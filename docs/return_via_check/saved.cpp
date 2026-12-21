// SPDX-License-Identifier: AGPL-3.0-or-later
// Read only the saved board. Do not load project rules or run the router.
#include <iostream>

#include "kr/board_audit.hpp"

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        kr::SiAuditOptions options;
        options.audit_all_signal_nets_for_ref_and_return = true;
        const auto pcb = kr::read_kicad_pcb_file(argv[1]);
        const auto report = kr::audit_board_signal_integrity(pcb, nullptr, options);
        std::cout << kr::format_reference_transitions_json(report) << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
