// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace kr {
struct KiCadPcb;

// Assembly screening values only. They do not set fabrication limits.
struct PassiveEntryProfile {
    double max_body_mm = 1.6;
    double max_ratio = 1.5;
};

struct PassivePadEntry {
    std::string pad;
    std::vector<double> widths_um;  // One width for each track that leaves the pad.
    double min_width_um = 0;       // Include changes in the first 0.25 mm.
    double max_width_um = 0;
    bool solid = false;
    bool thermal = false;
};

struct PassiveEntryFinding {
    std::string reference;
    double body_mm = 0;
    std::array<PassivePadEntry, 2> pads;
    double width_ratio = 1;
    bool count_mismatch = false;
    bool pour_mismatch = false;
};

struct PassiveEntryReport {
    PassiveEntryProfile profile;
    std::size_t checked = 0;
    std::size_t missing_body = 0;
    std::size_t unsupported_pads = 0;
    std::vector<PassiveEntryFinding> findings;
};

PassiveEntryReport audit_passive_entries(const KiCadPcb& pcb, PassiveEntryProfile profile = {});
std::string format_passive_entry_json(const PassiveEntryReport& report);
}  // namespace kr
