// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/kicad_pcb.hpp"
#include <filesystem>

namespace kr::detail {
// Check the size before allocating a desktop preview for either format.
std::string read_native_bytes(const std::filesystem::path& path);
// Both readers supply the source spans and tree. Decode the board entities once.
KiCadPcb board_from_records(KiCadPcb pcb, UnknownBoardToken policy);
KiCadSExpr native_atom(std::string_view spelling, int& line);
}  // namespace kr::detail
