// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Private checker for the two saved scratch copies in local_certification.py.
#include "kr/cross_format.hpp"
#include "kr/drc_defect_check.hpp"
#include "kr/input_referee.hpp"
#include "kr/native_board_model.hpp"

#include <iostream>
#include <set>
#include <stdexcept>
#include <string_view>

namespace {
// Compare the saved setup and locked objects, including locked children.
bool locked(const kr::KiCadSExpr& item) {
    if (!item.is_list) return false;
    if (item.head() == "locked") return item.size() < 2 || item.atom_at(1) != "no";
    for (const auto& child : item.items)
        if (locked(child)) return true;
    return false;
}

std::multiset<std::string> protected_items(const kr::KiCadPcb& pcb) {
    std::multiset<std::string> items;
    for (const auto& item : pcb.root.items)
        if (item.is_list && (item.head() == "setup" || locked(item)))
            items.insert(pcb.raw_text.substr(item.byte_start, item.byte_end - item.byte_start));
    return items;
}

void check(kr::NativeBoardModel& model) {
    auto& board = model.board;
    if (!board.warnings.empty()) throw std::runtime_error(board.warnings.front());
    if (!model.pcb.arcs.empty()) throw std::runtime_error("Cannot certify arcs from chords");
    // Fixed against fixed is outside verify_routes. Submit every trace and via
    // as routed copper, leaving the native pad, zone and rule model in place.
    kr::RouteResult route;
    route.nets.resize(board.nets.size());
    for (const auto& w : board.fixed_wires)
        route.nets.at(w.net).wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : board.fixed_vias)
        route.nets.at(v.net).vias.push_back({v.padstack, v.pos});
    board.fixed_wires.clear();
    board.fixed_vias.clear();
    const auto errors = kr::verify_routes(board, route, model.options());
    std::size_t opens = 0;
    for (std::size_t i = 0; i < board.nets.size(); ++i)
        if (board.nets[i].pads.size() > 1 &&
            !kr::check_copper_connected(board, route, static_cast<int>(i), false))
            ++opens;
    std::cout << "{\"violations\":" << errors.size() << ",\"opens\":" << opens << "}";
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc == 3 && std::string_view(argv[1]) == "--physical-drc") {
        std::cout << kr::physical_drc_report_to_json(kr::check_board_physical_drc_file(argv[2])) << '\n';
        return 0;
    }
    if (argc != 3) throw std::invalid_argument("Expected input and candidate board files");
    auto before = kr::load_native_board_for_routing(argv[1]);
    auto after = kr::load_native_board_for_routing(argv[2]);
    const auto referee = kr::verify_board_against_input(before.pcb, after.pcb);
    std::cout << std::boolalpha << "{\"preserved\":" << referee.passed
              << ",\"locks_and_setup\":" << (protected_items(before.pcb) == protected_items(after.pcb))
              << ",\"before\":";
    check(before);
    std::cout << ",\"after\":";
    check(after);
    std::cout << "}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
