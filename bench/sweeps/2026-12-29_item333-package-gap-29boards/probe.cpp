// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Run just the assembly placement portion of the board audit. The classifier
// sample includes unfitted footprints. The audit itself excludes them.
#include <iostream>

#include "kr/assembly_placement_audit.hpp"

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    const auto pcb = kr::read_kicad_pcb_file(argv[1]);
    const auto board = kr::extract_placement_board(pcb);
    kr::AssemblyPlacementAuditOptions options;
    options.assembler_profile = kr::lookup_assembler_profile("jlcpcb-smd");
    const auto report = kr::audit_assembly_placement(pcb, board, options);
    std::cout << kr::format_assembly_placement_audit_json(report) << '\n';
    for (const auto& part : board.parts) {
        std::cout << part.reference << '\t' << part.footprint << '\t' << part.pads.size()
                  << '\t' << kr::assembler_package_type(part) << '\n';
    }
}
