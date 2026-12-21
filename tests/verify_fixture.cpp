// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Check the clearance fixtures in test_tools.py. Do not run routing search or session import.
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"

#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view path(argv[1]);
    kr::Board board;
    kr::RouteResult result;
    if (path.size() >= 4 && path.substr(path.size() - 4) == ".dsn") {
        board = kr::read_dsn(kr::read_file(argv[1]));
        result.nets.resize(board.nets.size());
        for (const auto& w : board.fixed_wires) {
            if (w.net < 0 || w.layer < 0 || static_cast<std::size_t>(w.net) >= result.nets.size()) return 3;
            result.nets[static_cast<std::size_t>(w.net)].wires.push_back({w.layer, w.width, w.pts});
        }
        board.fixed_wires.clear();
    } else {
        const auto pcb = kr::read_kicad_pcb_file(argv[1]);
        board.layers = {{"F.Cu"}, {"B.Cu"}};
        board.nets.resize(2);
        board.nets[0].name = "A";
        board.nets[1].name = "B";
        for (auto& net : board.nets) net.clearance = 200;
        result.nets.resize(board.nets.size());
        for (const auto& s : pcb.segments) {
            const int net = board.net_index(s.net_name);
            const int layer = board.layer_index(s.layer);
            if (net < 0 || layer < 0) return 3;
            result.nets[static_cast<std::size_t>(net)].wires.push_back(
                {layer, s.width_um, {{s.start_um.x, -s.start_um.y}, {s.end_um.x, -s.end_um.y}}});
        }
    }
    const auto findings = kr::verify_routes(board, result, {});
    std::cout << "{\"verifier_violations\":" << kr::detail::violations_json(board, findings) << "}\n";
}
