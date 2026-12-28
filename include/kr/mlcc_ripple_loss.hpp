// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/mlcc_impedance.hpp"

#include <limits>

namespace kr {

struct ThermalDcBoard;

// Supply limits for this terminal table and this installation.
struct MlccRippleLimits {
    std::string part, cooling;
    static constexpr double missing = std::numeric_limits<double>::quiet_NaN();
    double min_data_c = missing, max_data_c = missing;
    double min_age_h = missing, max_age_h = missing;
    double max_body_c = missing, max_total_rms_v = missing;
    std::map<double, double> max_rms_v_by_hz;
};

struct MlccRipplePart {
    PdnCapacitorBranch branch;  // Use only the reference, mount and copper path.
    bool fitted = true;
    std::optional<MlccTable> table;
    std::optional<double> bias_v, age_h, theta_k_per_w;
    std::string cooling;
    std::optional<MlccRippleLimits> limits;
};

struct MlccRippleRequest {
    double fundamental_hz = 0;
    std::size_t last_harmonic = 0;
    // Entry n-1 gives all coherent RMS sources at harmonic n. Use {0} for a known zero.
    std::vector<std::vector<std::complex<double>>> sources_a;
    std::optional<double> ambient_c;
    double common_r_ohm = 0;
    std::vector<MlccRipplePart> parts;
};

enum class MlccRippleVerdict { Unknown, Pass, Fail };

struct MlccHarmonicLoss {
    std::complex<double> current_a;
    double terminal_rms_v, loss_w;
};

struct MlccRippleResult {
    std::map<double, MlccHarmonicLoss> harmonics;
    std::string cooling;
    double theta_k_per_w = 0, loss_w = 0, rise_k = 0, body_c = 0, margin_k = 0;
    double limiting_hz = 0;
};

struct MlccRippleReport {
    MlccRippleVerdict verdict = MlccRippleVerdict::Unknown;
    std::string reason, limiting_part;
    std::optional<double> ambient_c;
    double limiting_hz = 0, input_w = 0, board_w = 0;
    // Omit parts that are not fitted. An unknown result has no heat loads.
    std::map<std::string, MlccRippleResult> parts;
};

MlccRippleReport calculate_mlcc_ripple(const MlccRippleRequest& request);

// Set the power of one existing heat source per fitted part. Reject a second load.
void apply_mlcc_heat(ThermalDcBoard& board, const MlccRippleReport& report);

}  // namespace kr
