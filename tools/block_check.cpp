// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/design_block.hpp"
#include "kr/native_board_model.hpp"
#include "kr/schematic_writer.hpp"

#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        if (argc != 4) throw std::invalid_argument("Usage: kr_block_check BOARD ROOT_SCHEMATIC SHEET_PATH");
        kr::check_design_block(kr::extract_schematic_netlist_file(argv[2]),
                               kr::load_native_board_for_routing(argv[1]), argv[3]);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
