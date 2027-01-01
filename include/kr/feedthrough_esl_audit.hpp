// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"
#include <array>
#include <limits>

namespace kr {
enum class FeedthroughWiring { ThroughCut, NonThroughShunt, Unknown };
struct FeedthroughPart {
    // Use the resistance and inductance of one arm.
    double arm_h = 0, arm_ohm = 0, ground_h = 0, esr_ohm = 0, capacitance_f = 0;
    double rated_a = 0, max_drop_v = 0;
    // Use the same capacitance for the ordinary part.
    double baseline_esl_h = 0, baseline_esr_ohm = 0;
};
struct FeedthroughStack {
    // Extracted for the declared stack and via span, including any common neck.
    std::string return_layer;
    double via_h = 0, stub_h_per_mm = 0, shared_h = 0;
    // Specify the trace width for the inductance per mm.
    double reference_width_mm = 0.2;
};
struct FeedthroughSpec {
    std::string ground;
    FeedthroughPart part;
    FeedthroughStack stack;
    double dc_a = std::numeric_limits<double>::quiet_NaN();
};
struct FeedthroughLoss {
    double hz, loss_db, baseline_db, shared_penalty_db;
};
struct FeedthroughAudit {
    bool assessed = false;
    FeedthroughWiring wiring = FeedthroughWiring::Unknown;
    std::string refusal;
    std::array<std::vector<double>, 2> stubs_mm;
    // Each entry includes one via and its trace to the pad.
    std::array<std::vector<double>, 2> branch_h;
    double side_h = 0, drop_v = 0;
    std::vector<std::string_view> findings;
    std::vector<FeedthroughLoss> sweep;
};
// NFM/X2Y four-pad candidate selected by reference and qualified part model. Coordinates
// come from read_kicad_pcb. Unresolved returns leave the sweep unassessed.
FeedthroughAudit audit_feedthrough(const KiCadPcb&, std::string_view ref, std::string_view ground,
                                   const FeedthroughPart&, const FeedthroughStack&, double dc_a);
} // namespace kr
