// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/length_match.hpp"

namespace kr {

// One byte lane per call. Set exactly one reference and one signed offset.
// Use data.tolerance_um with offset_mm or data.tolerance_ps with offset_ps.
// A fixed data target must agree with the calculated center of the window.
struct StrobeOffsetGroup {
    LengthMatchGroupSpec data;
    std::string reference_net;
    std::string reference_pair;
    std::optional<double> offset_mm, offset_ps;
    std::optional<double> max_skew_mm, max_skew_ps;  // Defaults to the data tolerance.
    bool allow_reference_increase = false;
};

struct StrobePathMeasurement {
    std::string name;
    double value = 0;  // Mean for a pair.
    std::optional<double> skew;  // Absolute difference between the legs.
    double error = 0;  // Data minus reference minus offset. Zero for the reference.
};

struct StrobeMeasurements {
    StrobePathMeasurement reference;
    std::vector<StrobePathMeasurement> data;
};

// All report values use mm or ps. On refusal final describes the restored
// board. A missing measurement means that the paths could not be resolved.
struct StrobeOffsetResult {
    std::string name, unit, delay_model_status;
    bool accepted = false;
    bool modified = false;
    std::string reason;
    double offset = 0, tolerance = 0, max_skew = 0;
    std::optional<double> reference_target, data_target;
    std::optional<StrobeMeasurements> initial, final;
    std::string tuned_pcb_text;
};

// The group supplies the mode and paths. The options supply the native
// geometry, protection, project defaults and delay calibration.
StrobeOffsetResult match_strobe_offset(const KiCadPcb& pcb, const StrobeOffsetGroup& group,
                                       const KiCadDesignRules* rules = nullptr,
                                       LengthMatchOptions options = {});
std::string format_strobe_offset_report_json(const StrobeOffsetResult& result);

}  // namespace kr
