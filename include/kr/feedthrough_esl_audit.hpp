// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"
#include <array>

namespace kr {
enum class FeedthroughWiring { ThroughCut, NonThroughShunt };
struct FeedthroughPart {
    double arm_h, arm_ohm, ground_h, esr_ohm, capacitance_f;
    double rated_a, max_drop_v;
    double baseline_esl_h, baseline_esr_ohm; // same C, single ordinary part before mounting
};
struct FeedthroughStack {
    // Extracted for the declared stack and via span, including any common neck.
    std::string return_layer;
    double via_h, stub_h_per_mm, shared_h;
};
struct FeedthroughLoss {
    double hz, loss_db, baseline_db, shared_penalty_db;
};
struct FeedthroughAudit {
    bool assessed = false;
    FeedthroughWiring wiring = FeedthroughWiring::ThroughCut;
    std::array<std::vector<double>, 2> stubs_mm;
    double side_h = 0, drop_v = 0;
    std::vector<std::string_view> findings;
    std::vector<FeedthroughLoss> sweep;
};
// NFM/X2Y four-pad candidate selected by reference and qualified part model. Coordinates
// come from read_kicad_pcb. Unresolved returns leave the sweep unassessed.
FeedthroughAudit audit_feedthrough(const KiCadPcb&, std::string_view ref, std::string_view ground,
                                   const FeedthroughPart&, const FeedthroughStack&, double dc_a);
} // namespace kr
