// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <string>
#include <string_view>

#include "kr/board.hpp"

namespace kr {

// Build a Board from DSN text. Throws ParseError on syntax or structural errors.
// Recoverable oddities (unknown shapes, unresolved pins, partial-span vias...) are
// recorded in Board::warnings.
Board read_dsn(std::string_view text);

// Drill diameter (um) encoded in a KiCad via padstack name such as
// "Via[0-1]_600:300_um". Returns 0 for unknown drills and NaN for malformed numbers.
// Call valid_length_um on the result before using it.
double via_drill_from_name(const std::string& name);

// Read a whole file into a string. Throws std::runtime_error on I/O failure.
std::string read_file(const std::string& path);

}  // namespace kr
