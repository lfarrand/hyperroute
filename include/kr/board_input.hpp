// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <compare>
#include <string_view>
#include <variant>

#include "kr/board.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/sexpr.hpp"

namespace kr {

// Physical pads in the source frame, in micrometres. Empty IDs are legal
// in DSN. Never collapse equal keys or use the displayed number as an ID.
struct InputPad {
    std::string component, number, net, source_id;
    double x_um, y_um;
    std::vector<std::string> layers;
    auto operator<=>(const InputPad&) const = default;
};

// Keep the source records separate from the routing projection. A native PCB
// supplies analysis geometry in its own frame. It is not a DSN routing board.
struct BoardInput {
    Board board;
    std::variant<SNode, KiCadPcb> records;
    std::vector<InputPad> reference_pads() const;
};

BoardInput read_dsn_input(std::string_view text, std::string source);
BoardInput read_kicad_input(std::string_view text, std::string source);

// A reader must check all links before it expands a container's object table.
void check_input_references(const std::vector<std::vector<std::size_t>>& references, InputBudget budget = {});
std::string input_sha256(std::string_view bytes);
void require_routing_input(const Board& board);

}  // namespace kr
