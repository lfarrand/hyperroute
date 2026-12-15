// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room Specctra session (.ses) reader for --initial-session resume (plan item 86).
// Parses wires, vias, and via padstack definitions from a Specctra .ses file back into
// micrometres and injects them into Board::fixed_wires / Board::fixed_vias so incremental
// routing can resume cleanly from a prior session or checkpoint.

#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"

namespace kr {

struct SesPadstack {
    std::string name;
    double diameter_um = 0;
    double drill_um = 0;
    std::vector<std::string> layers;
};

struct SesWire {
    std::string net;
    std::string layer;
    double width_um = 0;
    std::vector<Vec2> pts;
};

struct SesVia {
    std::string net;
    std::string padstack;
    Vec2 pos;
};

struct SesData {
    std::string session_name;
    std::string base_design;
    std::string resolution_unit = "um";
    double resolution_value = 10.0;
    std::vector<SesPadstack> padstacks;
    std::vector<SesWire> wires;
    std::vector<SesVia> vias;
};

struct InitialSessionStats {
    int wires_loaded = 0;
    int vias_loaded = 0;
    int wires_skipped = 0;
    int vias_skipped = 0;
    std::vector<std::string> warnings;
};

// Parse Specctra session text into SesData (lengths and coordinates in micrometres).
// Throws ParseError on malformed or unsupported session syntax.
SesData read_ses(std::string_view text);

// Read and parse a Specctra session (.ses) file from disk.
// Throws std::runtime_error if the file cannot be opened, or ParseError on malformed syntax.
SesData read_ses_file(const std::string& path);

// Inject wires and vias from `ses` into `board.fixed_wires` and `board.fixed_vias`,
// matching nets, layers, and via padstacks (adding padstacks from `ses.padstacks` when
// not already present on the board) and skipping exact duplicates of copper already on
// the board. Deterministic and DRC-preserving.
InitialSessionStats apply_initial_session(Board& board, const SesData& ses);

}  // namespace kr
