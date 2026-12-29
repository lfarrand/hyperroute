// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <compare>
#include <string_view>
#include <variant>

#include <filesystem>
#include <map>

#include "kr/altium_reader.hpp"
#include "kr/board.hpp"
#include "kr/easyeda_pro_records.hpp"
#include "kr/input_sha256.hpp"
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
    std::variant<SNode, KiCadPcb, AltiumBoard, EasyEdaProBoard> records;
    std::vector<InputPad> reference_pads() const;
};

enum class BoardFormatKind {
    Unknown,
    SpecctraDsn,
    KiCadPcb,
    AltiumPcbDoc,
    AltiumProject,
    AllegroBrd,
    GerberJob,
    EagleXml,
    EasyEdaStandard,
    EasyEdaPro,
    HyperRouteHr,
};

const char* board_format_name(BoardFormatKind kind);
BoardFormatKind detect_board_format(const std::filesystem::path& path, std::string_view content_prefix = {});

BoardInput read_dsn_input(std::string_view text, std::string source);
BoardInput read_hr_input(std::string_view bytes, std::string source);
BoardInput read_kicad_input(std::string_view text, std::string source);
BoardInput read_altium_input(std::string_view pcbdoc_bytes, std::string source, InputBudget budget = {});
BoardInput read_altium_project_input(std::string_view prjpcb_text, std::string prjpcb_source,
                                     const std::map<std::string, std::string>& project_files,
                                     AltiumProjectOptions options = {});
BoardInput read_altium_project_file(const std::filesystem::path& prjpcb_path,
                                    AltiumProjectOptions options = {});

// A reader must check all links before it expands a container's object table.
void check_input_references(const std::vector<std::vector<std::size_t>>& references, InputBudget budget = {});
void require_routing_input(const Board& board);

}  // namespace kr
