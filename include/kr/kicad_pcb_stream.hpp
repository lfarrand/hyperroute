// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>
#include <variant>

#include "kr/kicad11_schema_preserve.hpp"

namespace kr {

// Each record owns its data. The byte range [byte_start, byte_end) refers to the
// original file. Use these records only for display. They omit edit and rule data.
struct KiCadDisplayRecord {
    std::string kind;
    std::size_t top_level_index = 0;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;
    int line = 0;
    // Other records have a name and a range but no geometry.
    std::variant<std::monostate, KiCadFootprint, KiCadSegment, KiCadArc, KiCadVia, KiCadZone> geometry;
    KiCad11Audit preview;  // Populated only in Preview mode.
};

struct KiCadStreamStats {
    std::size_t input_bytes = 0;
    std::size_t peak_node_capacity = 0;
    std::size_t peak_node_bytes = 0;
    // Total size of the geometry records and their elements and text.
    // This excludes spare capacity, the visitor and the net and layer tables.
    std::size_t geometry_bytes = 0;
};

using KiCadRecordVisitor = std::function<void(KiCadDisplayRecord)>;

// Check the complete board before the first call. Visit each direct child in file
// order. Keep the input unchanged until this function returns.
KiCadStreamStats visit_kicad_pcb(std::string_view text, const KiCadRecordVisitor& visitor,
                                 UnknownBoardToken policy = UnknownBoardToken::Reject);

}  // namespace kr
