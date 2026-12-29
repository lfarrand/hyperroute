// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/board.hpp"

namespace kr {

enum class ProGeneration { ArchiveV2, LogV3 };
enum class ProFidelity { Exact, Approximated, PreservedUneditable, Unsupported };

struct ProAuditEntry {
    std::string document, type, id;
    ProFidelity fidelity;
    std::string detail, raw;
};

struct ProComponent {
    std::string id, designator, footprint;
    Transform placement;
    bool locked, resolved;
};

// Parallel to Board::pads. Component and primitive IDs distinguish physical
// pads even if the footprint repeats the same displayed pin number.
struct ProPad {
    std::string id;
    double drill_um;
    bool plated, mirrored;
};

struct ProPour {
    std::string id, net;
    int layer;
    std::vector<std::vector<Vec2>> rings_um;
};

struct EasyEdaProBoard {
    ProGeneration generation;
    std::string pcb_id;
    std::vector<ProComponent> components;
    std::vector<ProPad> pads;
    std::vector<ProPour> pours;
    std::vector<ProAuditEntry> audit;
};

}  // namespace kr
