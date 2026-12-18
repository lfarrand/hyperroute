// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <vector>

namespace kr {
struct Board;
struct KiCadPcb;

namespace detail {
// One fraction per copper layer. An empty result means that the board has no measurable area.
std::vector<double> pour_cover(const Board& board, const KiCadPcb* pcb = nullptr);
}  // namespace detail
}  // namespace kr
