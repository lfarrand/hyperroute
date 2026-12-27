// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct FeedbackInterval {
    long long min, max;
};

struct RegulatorFeedback {
    std::string ref, mpn, equation;
    std::string status = "unknown";
    std::vector<std::string> findings, evidence;
    std::optional<FeedbackInterval> output_uv;
};

// Check the selected assembly's pad nets. Never use an inferred voltage as proof of a link.
using FeedbackReport = std::vector<RegulatorFeedback>;
FeedbackReport audit_regulator_feedback(const KiCadPcb& pcb, const AssemblyVariantReport& assembly,
                                        std::string_view config_json);
std::string format_regulator_feedback_json(const FeedbackReport& report);

}  // namespace kr
