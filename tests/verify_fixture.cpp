// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Check the two-net segment fixture in test_tools.py. No search or session import.
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const auto pcb = kr::read_kicad_pcb_file(argv[1]);
    kr::Board board;
    board.layers = {{"F.Cu"}, {"B.Cu"}};
    board.nets.resize(2);
    board.nets[0].name = "A";
    board.nets[1].name = "B";
    for (auto& net : board.nets) net.clearance = 200;
    kr::RouteResult result;
    result.nets.resize(board.nets.size());
    for (const auto& s : pcb.segments) {
        const int net = board.net_index(s.net_name);
        const int layer = board.layer_index(s.layer);
        if (net < 0 || layer < 0) return 3;
        result.nets[net].wires.push_back({layer, s.width_um, {{s.start_um.x, -s.start_um.y},
                                                            {s.end_um.x, -s.end_um.y}}});
    }
    const auto findings = kr::verify_routes(board, result, {});
    std::cout << "{\"verifier_violations\":" << kr::detail::violations_json(board, findings) << "}\n";
}
