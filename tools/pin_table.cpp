// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dsn_reader.hpp"
#include "kr/schematic_writer.hpp"

#include <charconv>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        if (argc != 5) {
            throw std::invalid_argument("Usage: kr_pin_table NAME PINS.csv PACKAGE.kicad_mod COUNT");
        }
        std::size_t count = 0;
        const std::string_view text(argv[4]);
        const auto end = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, count);
        if (result.ec != std::errc{} || result.ptr != end) {
            throw std::invalid_argument("Invalid datasheet pin count");
        }
        std::cout << kr::import_pin_table(argv[1], kr::read_file(argv[2]), kr::read_file(argv[3]), count);
        return std::cout.flush() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
