// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/dru_rules.hpp"
#include "kr/stackup_dispersion.hpp"

namespace kr {

struct ProfileDelay {
    double length_mm, nominal_ps;
    std::optional<std::pair<double, double>> weave_range_ps;
};

struct ProfileRoute {
    std::string board_text;
    SignalTraceProfiles profiles;
    std::map<std::string, ProfileDelay> delays;
};

// Check the actual copper again after loading or editing the board.
// Throws invalid_argument if a binding or its physical cross section changed.
std::map<std::string, ProfileDelay> measure_profile_copper(
    const KiCadPcb& board, const SignalTraceProfiles& profiles, const KiCadDesignRules* rules = nullptr);

namespace detail {
std::string profile_error(const KiCadPcb& board, const SignalTraceProfiles& profiles,
                          const KiCadDesignRules* rules = nullptr);
void check_profile_stack(const KiCadPcb& board, const RoutingProfile& profile);
double round_profile_dimension(double value, double grid_um, double lo, double hi);
void bind_reference_layers(DiffPairIntent& intent, const RoutingProfile& profile);
void check_pair_clearance(const DruRuleEngine& engine, const DiffPairIntent& pair,
                          const std::string& layer, double gap_um);
void protect_profile_rates(SignalTraceProfiles& profiles, const RoutingProfile& profile,
                           const KiCadDesignRules& rules, bool native_stack,
                           const std::shared_ptr<const int>& revision);
}  // namespace detail
}  // namespace kr
