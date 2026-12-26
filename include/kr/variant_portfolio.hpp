// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Item 135. Run the normal route at full budget before the five variants from item 134.
// A variant must pass verification and keep the pad connections of the normal route.

#include <array>
#include <cstddef>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr {

// Fixed measured routing arms from Plan item 134.
enum class VariantArmKind {
    Default = 0,
    Portfolio8 = 1,
    PassRollback = 2,
    PruneUnroutable = 3,
    ParallelAstar = 4,
    GlobalRoute = 5,
};

inline constexpr std::size_t kMeasuredVariantArmCount = 6;
inline constexpr std::size_t kMeasuredNonDefaultVariantCount = 5;

// Reason a non-default variant arm did not pass the conservative selector.
enum class VariantRejection {
    None = 0,
    Unverified = 1,
    VerifierViolation = 2,
    LostPadConnection = 3,
    FewerRoutedConnections = 4,
};

// Return the canonical report label for one measured arm.
const char* variant_arm_label(VariantArmKind kind) noexcept;

// Return the exact CLI flags for one measured arm from Plan item 134.
std::vector<std::string> variant_arm_flags(VariantArmKind kind);

// Return the deterministic report string for a conservative rejection.
const char* variant_rejection_text(VariantRejection rejection) noexcept;

// Deterministic static features read from the board before routing.
struct BoardStaticFeatures {
    int copper_layers = 0;
    double min_pad_pitch_um = 0.0;
    int routable_nets = 0;
    int on_board_pads = 0;
    double board_area_mm2 = 0.0;
    double pad_density_per_cm2 = 0.0;
    double net_density_per_cm2 = 0.0;
    double pads_per_net = 0.0;
};

// Fixed compile-time selector row (no learned weights).
struct StaticSelectorRule {
    const char* profile_id = "standard_fallback";
    int min_copper_layers = 0;
    int max_copper_layers = 0;      // 0 means no upper bound
    double max_pad_pitch_um = 0.0;  // 0 means any pitch
    double min_pad_density_per_cm2 = 0.0;
    double min_net_density_per_cm2 = 0.0;
    bool require_all_thresholds = true;
    std::array<VariantArmKind, kMeasuredNonDefaultVariantCount> variant_order{};
};

// Selection output from the fixed compile-time feature table.
struct StaticSelectorChoice {
    std::string profile_id = "standard_fallback";
    BoardStaticFeatures features;
    int max_arms = 0;  // 0 means all measured arms
    std::vector<VariantArmKind> selected_arms;
    std::vector<VariantArmKind> omitted_arms;
};

// Options for route_variant_portfolio().
struct VariantPortfolioOptions {
    // The limit includes attempt 0. Zero permits all six attempts.
    int max_arms = 0;
    // Tests can specify the order. Attempt 0 stays first. Ignore duplicate entries.
    std::vector<VariantArmKind> explicit_arms;
};

// Per-arm metrics and verification outcome.
struct VariantArmReport {
    int index = 0;
    VariantArmKind kind = VariantArmKind::Default;
    std::string label;
    std::vector<std::string> flags;
    bool verified = false;
    bool eligible = false;
    bool selected = false;
    VariantRejection rejection = VariantRejection::None;
    std::string rejection_reason;
    int connections = 0;
    int routed = 0;
    int open_connections = 0;
    int violations = 0;
    int lost_pad_connections = 0;
    int vias = 0;
    double track_mm = 0.0;
    long long track_um_quantized = 0;
    long long expansions = 0;
    double seconds = 0.0;
    bool stopped_early = false;
};

// Summary of one rejected variant arm.
struct RejectedVariantSummary {
    int index = 0;
    std::string label;
    std::string rejection_reason;
    int violations = 0;
    int lost_pad_connections = 0;
    int routed = 0;
    int connections = 0;
};

// Deterministic summary of a verified variant portfolio run.
struct VariantPortfolioReport {
    std::string selector_profile = "standard_fallback";
    BoardStaticFeatures board_features;
    int max_arms = 0;
    int evaluated_arms = 0;
    int total_measured_arms = static_cast<int>(kMeasuredVariantArmCount);
    std::vector<std::string> omitted_arms;
    int winner_index = -1;  // No attempt passed all checks.
    std::string winner_label;
    int default_routed = 0;
    int default_connections = 0;
    int winner_routed = 0;
    int gain_over_default_connections = 0;
    int oracle_index = -1;  // No attempt passed verification.
    std::string oracle_label;
    int oracle_routed = 0;
    int oracle_gain_over_default_connections = 0;
    int oracle_gap_connections = 0;
    int oracle_gap_vias = 0;
    double oracle_gap_track_mm = 0.0;
    std::vector<RejectedVariantSummary> rejected_arms;
    std::vector<VariantArmReport> arms;
};

// The selected route and its report.
struct VariantPortfolioRun {
    RouteResult result;
    VariantPortfolioReport report;
};

// Convert millimeters to integer micrometers. Return LLONG_MAX for an invalid length.
long long quantize_track_um(double track_mm) noexcept;

// Extract deterministic static board features (layers, minimum pad pitch, net and pad density).
BoardStaticFeatures extract_board_static_features(const Board& board);

// Select and order measured arms from the fixed compile-time feature table.
StaticSelectorChoice select_variant_arms(const BoardStaticFeatures& features, int max_arms = 0);

// Set only the option for this variant.
RouterOptions make_variant_arm_options(const RouterOptions& base_opt, VariantArmKind kind);

// Count the connections necessary to reconnect each group of pads from the baseline.
int count_lost_pad_connections(const Board& board, const RouteResult& baseline, const RouteResult& candidate);

// Compare the open count, routed count, via count, length in micrometers, and attempt index.
bool variant_arm_better(const VariantArmReport& a, const VariantArmReport& b) noexcept;

// Reject regressions. Compare the selected route with the best clean attempt.
VariantPortfolioReport evaluate_variant_candidates(std::vector<VariantArmReport> arms,
                                                   const StaticSelectorChoice& choice);

// The CLI supplies the normal route after it checks for a better checkpoint.
VariantPortfolioRun select_route_variants(const Board& board, const RouterOptions& base_opt, RouteResult incumbent,
                                          const VariantPortfolioOptions& vp_opt = {});

// Run the normal route and the selected variants with one deadline.
VariantPortfolioRun route_variant_portfolio(const Board& board, const RouterOptions& base_opt,
                                            const VariantPortfolioOptions& vp_opt = {});

// Write the report as JSON. Each attempt includes its elapsed time.
std::string variant_portfolio_report_json(const VariantPortfolioReport& report);

}  // namespace kr
