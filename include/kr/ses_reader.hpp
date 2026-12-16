// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room Specctra session (.ses) reader for --initial-session resume (plan item 86).
// Parses wires, vias, and via padstack definitions from a Specctra .ses file back into
// micrometres, validates them against the current board and design rules, reconciles
// retained fixed copper, and injects surviving wires/vias into Board::fixed_wires /
// Board::fixed_vias so incremental routing can resume cleanly.

#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr {

struct SesPadstack {
    std::string name;
    double diameter_um = 0;
    double drill_um = 0;
    std::vector<std::string> layers;
    std::string unsupported_reason;  // non-empty if shapes cannot be faithfully represented by ViaPadstack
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
    int wires_invalid = 0;
    int vias_invalid = 0;
    int wires_replaced = 0;
    int vias_replaced = 0;
    std::vector<std::string> warnings;
};

// Parse Specctra session text into SesData (lengths and coordinates in micrometres).
// Throws ParseError on malformed or unsupported session syntax.
SesData read_ses(std::string_view text);

// Read and parse a Specctra session (.ses) file from disk.
// Throws std::runtime_error if the file cannot be opened, or ParseError on malformed syntax.
SesData read_ses_file(const std::string& path);

// Reconcile net-owned Board::fixed_wires / Board::fixed_vias with `ses`, validating every
// imported wire and via against the current board's pads, keepouts, outline, holes, and
// clearances (`opt` rules with zero extra margin), rejecting unsupported or drill-less
// session-only padstacks, classifying partial-span padstacks (Through/Blind/Buried), and
// deduplicating in O(N) time. Netless fixed copper (net < 0) on `board` is preserved.
InitialSessionStats apply_initial_session(Board& board, const SesData& ses, const RouterOptions& opt);

// Convenience overload using default RouterOptions.
InitialSessionStats apply_initial_session(Board& board, const SesData& ses);

}  // namespace kr
