// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/audit_report.hpp"

#include <algorithm>
#include <stdexcept>

namespace kr {

// The CLI uses ImprovementGate. Check the same board rules and pad connections
// before the desktop or a saved plan can accept a change to the board.
inline TeardropParityPreview checked_teardrop_preview(std::string_view board, const TeardropParityOptions& options,
                                                       const KiCadDesignRules& rules, const std::string& dru) {
    auto preview = preview_teardrops(board, options, &rules);
    if (preview.before == preview.after) return preview;
    const auto before = read_kicad_pcb(preview.before, UnknownBoardToken::Preserve);
    const auto after = read_kicad_pcb(preview.after, UnknownBoardToken::Preserve);
    UnifiedAuditOptions audit;
    audit.apply_teardrops = true;
    audit.raw_dru_text = dru;
    const auto old_grade = grade_kicad_pcb(before, &rules, audit);
    const auto new_grade = grade_kicad_pcb(after, &rules, audit);
    const auto& old_ids = old_grade.violation_ids;
    const auto& new_ids = new_grade.violation_ids;
    if (!new_grade.dru_reader_errors.empty() || new_grade.drc_violations > old_grade.drc_violations ||
        !std::includes(old_ids.begin(), old_ids.end(), new_ids.begin(), new_ids.end()))
        throw std::invalid_argument("Cannot verify the teardrop edit against the board rules.");
    if (auto pair = find_broken_connectivity_pair(extract_connectivity_partition(before),
                                                   extract_connectivity_partition(after)))
        throw std::invalid_argument("The teardrop edit disconnects " + *pair);
    return preview;
}

}  // namespace kr
