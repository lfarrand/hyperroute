// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Verified incumbent-plus-variant portfolio and conservative static selector (Plan item 135).
#include "kr/variant_portfolio.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "existing.hpp"
#include "kr/live_view.hpp"

namespace kr {

namespace {

inline constexpr std::array<VariantArmKind, kMeasuredNonDefaultVariantCount> kAllMeasuredVariants = {
    VariantArmKind::Portfolio8,
    VariantArmKind::PassRollback,
    VariantArmKind::PruneUnroutable,
    VariantArmKind::ParallelAstar,
    VariantArmKind::GlobalRoute,
};

// Use the first rule that matches. The last rule accepts all boards.
inline constexpr std::array<StaticSelectorRule, 4> kStaticSelectorTable = {{
    {"multilayer_fine_pitch_dense",
     4,
     0,
     650.0,
     15.0,
     0.0,
     true,
     {VariantArmKind::PruneUnroutable, VariantArmKind::PassRollback, VariantArmKind::Portfolio8,
      VariantArmKind::GlobalRoute, VariantArmKind::ParallelAstar}},
    {"multilayer_standard",
     4,
     0,
     0.0,
     0.0,
     0.0,
     true,
     {VariantArmKind::Portfolio8, VariantArmKind::PruneUnroutable, VariantArmKind::PassRollback,
      VariantArmKind::GlobalRoute, VariantArmKind::ParallelAstar}},
    {"two_layer_dense_or_fine",
     1,
     3,
     800.0,
     12.0,
     5.0,
     false,
     {VariantArmKind::PassRollback, VariantArmKind::Portfolio8, VariantArmKind::PruneUnroutable,
      VariantArmKind::GlobalRoute, VariantArmKind::ParallelAstar}},
    {"standard_fallback",
     0,
     0,
     0.0,
     0.0,
     0.0,
     true,
     {VariantArmKind::PassRollback, VariantArmKind::PruneUnroutable, VariantArmKind::Portfolio8,
      VariantArmKind::GlobalRoute, VariantArmKind::ParallelAstar}},
}};

bool rule_matches(const StaticSelectorRule& rule, const BoardStaticFeatures& features) noexcept {
    if (rule.min_copper_layers > 0 && features.copper_layers < rule.min_copper_layers) return false;
    if (rule.max_copper_layers > 0 && features.copper_layers > rule.max_copper_layers) return false;

    const bool has_pitch = rule.max_pad_pitch_um > 0.0;
    const bool has_pad_density = rule.min_pad_density_per_cm2 > 0.0;
    const bool has_net_density = rule.min_net_density_per_cm2 > 0.0;
    if (!has_pitch && !has_pad_density && !has_net_density) return true;

    const bool pitch_ok = features.min_pad_pitch_um > 0.0 && features.min_pad_pitch_um <= rule.max_pad_pitch_um;
    const bool pad_density_ok = features.pad_density_per_cm2 >= rule.min_pad_density_per_cm2;
    const bool net_density_ok = features.net_density_per_cm2 >= rule.min_net_density_per_cm2;

    if (rule.require_all_thresholds) {
        return (!has_pitch || pitch_ok) && (!has_pad_density || pad_density_ok) && (!has_net_density || net_density_ok);
    }
    return (has_pitch && pitch_ok) || (has_pad_density && pad_density_ok) || (has_net_density && net_density_ok);
}

std::vector<int> pad_groups_for_result(const Board& board, const RouteResult& result) {
    Board combined = detail::board_as_written(board, result);
    const std::size_t net_count = std::min(board.nets.size(), result.nets.size());
    for (std::size_t ni = 0; ni < net_count; ++ni) {
        const NetRoute& nr = result.nets[ni];
        for (const RoutedWire& wire : nr.wires) {
            if (wire.pts.size() < 2) continue;
            FixedWire fw;
            fw.net = static_cast<int>(ni);
            fw.layer = wire.layer;
            fw.width = wire.width;
            fw.pts = wire.pts;
            combined.fixed_wires.push_back(std::move(fw));
        }
        for (const RoutedVia& via : nr.vias) {
            if (via.padstack < 0 || static_cast<std::size_t>(via.padstack) >= board.vias.size()) continue;
            FixedVia fv;
            fv.net = static_cast<int>(ni);
            fv.padstack = via.padstack;
            fv.pos = via.pos;
            combined.fixed_vias.push_back(fv);
        }
    }
    return detail::analyse_existing(combined, {}, {}).pad_group;
}

std::string json_escape(const std::string& input) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : input) {
        switch (c) {
            case '"':
                out << "\\\"";
                break;
            case '\\':
                out << "\\\\";
                break;
            case '\b':
                out << "\\b";
                break;
            case '\f':
                out << "\\f";
                break;
            case '\n':
                out << "\\n";
                break;
            case '\r':
                out << "\\r";
                break;
            case '\t':
                out << "\\t";
                break;
            default:
                if (c < 0x20) {
                    out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c)
                        << std::dec;
                } else {
                    out << static_cast<char>(c);
                }
                break;
        }
    }
    out << '"';
    return out.str();
}

double finite_or_zero(double value) noexcept { return std::isfinite(value) ? value : 0.0; }

VariantArmReport build_arm_report(int index, VariantArmKind kind, const Board& board, const RouteResult& res,
                                  int violations, int lost_pad_connections, bool execution_ok) {
    VariantArmReport rep;
    rep.index = index;
    rep.kind = kind;
    rep.label = variant_arm_label(kind);
    rep.flags = variant_arm_flags(kind);
    rep.connections = std::max(0, res.connections);
    rep.routed = std::max(0, res.connections_routed);
    rep.open_connections = std::max(0, rep.connections - rep.routed);
    rep.violations = std::max(0, violations);
    rep.lost_pad_connections = std::max(0, lost_pad_connections);
    rep.vias = std::max(0, res.audit.vias);
    rep.track_mm = res.audit.track_mm;
    rep.track_um_quantized = quantize_track_um(rep.track_mm);
    rep.expansions = res.expansions;
    rep.seconds = finite_or_zero(res.seconds);
    rep.stopped_early = res.stopped_early;
    const bool nets_match = res.nets.size() == board.nets.size();
    rep.verified = execution_ok && !res.stopped_early && nets_match;
    return rep;
}

VariantRejection verification_rejection(const VariantArmReport& arm) noexcept {
    if (!arm.verified || arm.stopped_early) return VariantRejection::Unverified;
    if (arm.violations != 0) return VariantRejection::VerifierViolation;
    return VariantRejection::None;
}

VariantRejection arm_rejection(const VariantArmReport& arm, const VariantArmReport& base) noexcept {
    const auto rejection = verification_rejection(arm);
    if (rejection != VariantRejection::None) return rejection;
    if (arm.lost_pad_connections > 0) return VariantRejection::LostPadConnection;
    if (arm.routed < base.routed || arm.open_connections > base.open_connections)
        return VariantRejection::FewerRoutedConnections;
    return VariantRejection::None;
}

}  // namespace

const char* variant_arm_label(VariantArmKind kind) noexcept {
    switch (kind) {
        case VariantArmKind::Default:
            return "default";
        case VariantArmKind::Portfolio8:
            return "portfolio";
        case VariantArmKind::PassRollback:
            return "pass_rollback";
        case VariantArmKind::PruneUnroutable:
            return "prune_unroutable";
        case VariantArmKind::ParallelAstar:
            return "parallel_astar";
        case VariantArmKind::GlobalRoute:
            return "global_route";
    }
    return "default";
}

std::vector<std::string> variant_arm_flags(VariantArmKind kind) {
    switch (kind) {
        case VariantArmKind::Default:
            return {};
        case VariantArmKind::Portfolio8:
            return {"--portfolio", "8"};
        case VariantArmKind::PassRollback:
            return {"--pass-rollback"};
        case VariantArmKind::PruneUnroutable:
            return {"--prune-unroutable"};
        case VariantArmKind::ParallelAstar:
            return {"--parallel-astar"};
        case VariantArmKind::GlobalRoute:
            return {"--global-route"};
    }
    return {};
}

const char* variant_rejection_text(VariantRejection rejection) noexcept {
    switch (rejection) {
        case VariantRejection::None:
            return "";
        case VariantRejection::Unverified:
            return "unverified";
        case VariantRejection::VerifierViolation:
            return "verifier_violation";
        case VariantRejection::LostPadConnection:
            return "lost_pad_connection";
        case VariantRejection::FewerRoutedConnections:
            return "fewer_routed_connections";
    }
    return "unverified";
}

long long quantize_track_um(double track_mm) noexcept {
    if (!std::isfinite(track_mm) || track_mm < 0.0 || track_mm > 1e12) {
        return std::numeric_limits<long long>::max();
    }
    return std::llround(track_mm * 1000.0);
}

BoardStaticFeatures extract_board_static_features(const Board& board) {
    BoardStaticFeatures features;
    features.copper_layers = static_cast<int>(board.layers.size());

    std::vector<std::uint8_t> on_board(board.pads.size(), 0);
    std::vector<Vec2> positions;
    positions.reserve(board.pads.size());
    Box pad_bbox;

    for (std::size_t i = 0; i < board.pads.size(); ++i) {
        const Pad& pad = board.pads[i];
        if (board.pad_place(pad) != PadPlace::OnBoard) continue;
        on_board[i] = 1;
        ++features.on_board_pads;
        positions.push_back(pad.pos);
        if (pad.copper.empty()) {
            pad_bbox.add(pad.pos);
        } else {
            for (const LayerShape& ls : pad.copper) pad_bbox.add(ls.shape.bbox());
        }
    }

    for (const Net& net : board.nets) {
        std::set<int> unique_on_board_pads;
        for (int pad_idx : net.pads) {
            if (pad_idx < 0 || static_cast<std::size_t>(pad_idx) >= on_board.size()) continue;
            if (on_board[static_cast<std::size_t>(pad_idx)]) unique_on_board_pads.insert(pad_idx);
        }
        if (unique_on_board_pads.size() >= 2) ++features.routable_nets;
    }

    // Stop the scan when the horizontal distance reaches the smallest pitch.
    std::sort(positions.begin(), positions.end(), [](Vec2 lhs, Vec2 rhs) {
        if (lhs.x != rhs.x) return lhs.x < rhs.x;
        return lhs.y < rhs.y;
    });
    double best_pitch_um = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < positions.size(); ++i) {
        for (std::size_t j = i + 1; j < positions.size(); ++j) {
            const double dx = positions[j].x - positions[i].x;
            if (dx >= best_pitch_um) break;
            const double dist = norm(positions[j] - positions[i]);
            if (dist > 1e-6 && dist < best_pitch_um) best_pitch_um = dist;
        }
    }
    if (std::isfinite(best_pitch_um)) features.min_pad_pitch_um = best_pitch_um;

    Box board_box = board.outline_bbox();
    if (board_box.empty()) board_box = pad_bbox;
    if (!board_box.empty()) {
        const double width_um = board_box.x1 - board_box.x0;
        const double height_um = board_box.y1 - board_box.y0;
        if (width_um > 0.0 && height_um > 0.0) {
            features.board_area_mm2 = (width_um * height_um) / 1e6;
        }
    }

    if (features.board_area_mm2 > 1e-6) {
        const double area_cm2 = features.board_area_mm2 / 100.0;
        features.pad_density_per_cm2 = static_cast<double>(features.on_board_pads) / area_cm2;
        features.net_density_per_cm2 = static_cast<double>(features.routable_nets) / area_cm2;
    }
    if (features.routable_nets > 0) {
        features.pads_per_net =
            static_cast<double>(features.on_board_pads) / static_cast<double>(features.routable_nets);
    }
    return features;
}

StaticSelectorChoice select_variant_arms(const BoardStaticFeatures& features, int max_arms) {
    const StaticSelectorRule* matched = &kStaticSelectorTable.back();
    for (const StaticSelectorRule& rule : kStaticSelectorTable) {
        if (rule_matches(rule, features)) {
            matched = &rule;
            break;
        }
    }

    const int cap = (max_arms <= 0)
                        ? static_cast<int>(kMeasuredVariantArmCount)
                        : std::clamp(max_arms, 1, static_cast<int>(kMeasuredVariantArmCount));

    StaticSelectorChoice choice;
    choice.profile_id = matched->profile_id;
    choice.features = features;
    choice.max_arms = max_arms;
    choice.selected_arms.reserve(static_cast<std::size_t>(cap));
    choice.selected_arms.push_back(VariantArmKind::Default);

    for (std::size_t i = 0; i < matched->variant_order.size(); ++i) {
        if (static_cast<int>(choice.selected_arms.size()) < cap) {
            choice.selected_arms.push_back(matched->variant_order[i]);
        } else {
            choice.omitted_arms.push_back(matched->variant_order[i]);
        }
    }
    return choice;
}

RouterOptions make_variant_arm_options(const RouterOptions& base_opt, VariantArmKind kind) {
    RouterOptions opt = base_opt;
    opt.portfolio = kind == VariantArmKind::Portfolio8 ? 8 : 1;
    opt.pass_rollback = kind == VariantArmKind::PassRollback;
    opt.prune_unroutable = kind == VariantArmKind::PruneUnroutable;
    opt.parallel_astar = kind == VariantArmKind::ParallelAstar;
    opt.global_route = kind == VariantArmKind::GlobalRoute;
    if (kind == VariantArmKind::Default) return opt;

    // Only attempt 0 sends progress and writes checkpoints.
    opt.verbose = false;
    opt.log = nullptr;
    opt.progress = nullptr;
    opt.checkpoint = false;
    opt.on_checkpoint = nullptr;
    opt.watchdog_log = nullptr;
    opt.watchdog_s = 0.0;
    opt.live = false;
    opt.live_view = nullptr;
    opt.live_stop_source = base_opt.live_stop_source ? base_opt.live_stop_source : base_opt.live_view;
    opt.wave_capture = nullptr;
    return opt;
}

static int count_group_splits(const Board& board, const std::vector<int>& base_groups,
                              const std::vector<int>& cand_groups) {
    if (base_groups.size() != board.pads.size() || cand_groups.size() != board.pads.size())
        throw std::logic_error("The pad group count differs from the pad count.");

    std::vector<std::uint8_t> on_board(board.pads.size(), 0);
    for (std::size_t p = 0; p < board.pads.size(); ++p) {
        if (board.pad_place(board.pads[p]) == PadPlace::OnBoard) on_board[p] = 1;
    }

    int lost_connections = 0;
    for (const Net& net : board.nets) {
        std::map<int, std::vector<int>> baseline_components;
        std::set<int> seen_pads;
        for (int pad_idx : net.pads) {
            if (pad_idx < 0 || static_cast<std::size_t>(pad_idx) >= board.pads.size()) continue;
            if (!on_board[static_cast<std::size_t>(pad_idx)]) continue;
            if (!seen_pads.insert(pad_idx).second) continue;
            const int g0 = base_groups[static_cast<std::size_t>(pad_idx)];
            if (g0 >= 0) baseline_components[g0].push_back(pad_idx);
        }

        for (const auto& [group_id, pads] : baseline_components) {
            (void)group_id;
            if (pads.size() < 2) continue;
            int isolated_count = 0;
            std::set<int> cand_positive_groups;
            for (int pad_idx : pads) {
                const int gc = cand_groups[static_cast<std::size_t>(pad_idx)];
                if (gc < 0) {
                    ++isolated_count;
                } else {
                    cand_positive_groups.insert(gc);
                }
            }
            const int split_components = isolated_count + static_cast<int>(cand_positive_groups.size());
            if (split_components > 1) lost_connections += (split_components - 1);
        }
    }
    return lost_connections;
}

int count_lost_pad_connections(const Board& board, const RouteResult& baseline, const RouteResult& candidate) {
    if (board.pads.empty() || board.nets.empty()) return 0;
    return count_group_splits(board, pad_groups_for_result(board, baseline), pad_groups_for_result(board, candidate));
}

bool variant_arm_better(const VariantArmReport& a, const VariantArmReport& b) noexcept {
    const bool a_verified = verification_rejection(a) == VariantRejection::None;
    const bool b_verified = verification_rejection(b) == VariantRejection::None;
    if (a_verified != b_verified) return a_verified;

    // 1. Fewest open connections.
    if (a.open_connections != b.open_connections) return a.open_connections < b.open_connections;
    // 2. Most routed connections (guards mismatched totals).
    if (a.routed != b.routed) return a.routed > b.routed;
    // 3. Fewest vias.
    if (a.vias != b.vias) return a.vias < b.vias;
    // 4. Shortest quantized track length (1 um).
    const long long a_um = quantize_track_um(a.track_mm);
    const long long b_um = quantize_track_um(b.track_mm);
    if (a_um != b_um) return a_um < b_um;
    // Keep the first attempt on a tie.
    return a.index < b.index;
}

VariantPortfolioReport evaluate_variant_candidates(std::vector<VariantArmReport> arms,
                                                   const StaticSelectorChoice& choice) {
    VariantPortfolioReport report;
    report.selector_profile = choice.profile_id;
    report.board_features = choice.features;
    report.max_arms = choice.max_arms;
    report.total_measured_arms = static_cast<int>(kMeasuredVariantArmCount);
    for (VariantArmKind omitted : choice.omitted_arms) {
        report.omitted_arms.emplace_back(variant_arm_label(omitted));
    }

    if (arms.empty()) return report;

    for (std::size_t i = 0; i < arms.size(); ++i) {
        VariantArmReport& arm = arms[i];
        arm.index = static_cast<int>(i);
        if (arm.label.empty()) arm.label = variant_arm_label(arm.kind);
        if (arm.flags.empty() && arm.kind != VariantArmKind::Default) arm.flags = variant_arm_flags(arm.kind);
        arm.connections = std::max(0, arm.connections);
        arm.routed = std::max(0, arm.routed);
        arm.open_connections = std::max(0, arm.connections - arm.routed);
        arm.violations = std::max(0, arm.violations);
        arm.lost_pad_connections = std::max(0, arm.lost_pad_connections);
        arm.vias = std::max(0, arm.vias);
        arm.track_um_quantized = quantize_track_um(arm.track_mm);
        arm.selected = false;
        arm.rejection_reason.clear();
    }

    VariantArmReport& base = arms[0];
    base.lost_pad_connections = 0;
    for (VariantArmReport& arm : arms) {
        arm.rejection = arm_rejection(arm, base);
        arm.eligible = arm.rejection == VariantRejection::None;
        if (!arm.eligible) {
            arm.rejection_reason = variant_rejection_text(arm.rejection);
            RejectedVariantSummary rej;
            rej.index = arm.index;
            rej.label = arm.label;
            rej.rejection_reason = arm.rejection_reason;
            rej.violations = arm.violations;
            rej.lost_pad_connections = arm.lost_pad_connections;
            rej.routed = arm.routed;
            rej.connections = arm.connections;
            report.rejected_arms.push_back(std::move(rej));
        }
    }

    // The oracle includes clean attempts that lost pad connections.
    const VariantArmReport* winner = nullptr;
    const VariantArmReport* oracle = nullptr;
    for (const auto& arm : arms) {
        if (verification_rejection(arm) != VariantRejection::None) continue;
        if (!oracle || variant_arm_better(arm, *oracle)) oracle = &arm;
        if (arm.eligible && (!winner || variant_arm_better(arm, *winner))) winner = &arm;
    }

    report.evaluated_arms = static_cast<int>(arms.size());
    report.default_routed = base.routed;
    report.default_connections = base.connections;
    if (oracle) {
        report.oracle_index = oracle->index;
        report.oracle_label = oracle->label;
        report.oracle_routed = oracle->routed;
        report.oracle_gain_over_default_connections = oracle->routed - base.routed;
    }
    if (winner) {
        arms[static_cast<std::size_t>(winner->index)].selected = true;
        report.winner_index = winner->index;
        report.winner_label = winner->label;
        report.winner_routed = winner->routed;
        report.gain_over_default_connections = winner->routed - base.routed;
        report.oracle_gap_connections = std::max(0, oracle->routed - winner->routed);
        if (oracle->routed == winner->routed) {
            report.oracle_gap_vias = std::max(0, winner->vias - oracle->vias);
            if (oracle->vias == winner->vias && std::isfinite(winner->track_mm) && std::isfinite(oracle->track_mm))
                report.oracle_gap_track_mm = std::max(0.0, winner->track_mm - oracle->track_mm);
        }
    }
    report.arms = std::move(arms);
    return report;
}

VariantPortfolioRun route_variant_portfolio(const Board& board, const RouterOptions& base_opt,
                                            const VariantPortfolioOptions& vp_opt) {
    RouterOptions job = make_variant_arm_options(base_opt, VariantArmKind::Default);
    if (job.time_limit_s > 0.0 && !job.time_limit_start) job.time_limit_start = detail::router_clock_now(job);
    return select_route_variants(board, job, route_board(board, job), vp_opt);
}

VariantPortfolioRun select_route_variants(const Board& board, const RouterOptions& base_opt, RouteResult incumbent,
                                          const VariantPortfolioOptions& vp_opt) {
    const auto t0 = detail::router_clock_now(base_opt);
    const double initial_seconds = incumbent.seconds;
    const BoardStaticFeatures features = extract_board_static_features(board);
    StaticSelectorChoice choice = select_variant_arms(features, vp_opt.max_arms);

    if (!vp_opt.explicit_arms.empty()) {
        std::vector<VariantArmKind> ordered;
        ordered.push_back(VariantArmKind::Default);
        for (VariantArmKind kind : vp_opt.explicit_arms) {
            if (kind == VariantArmKind::Default) continue;
            if (std::find(kAllMeasuredVariants.begin(), kAllMeasuredVariants.end(), kind) == kAllMeasuredVariants.end())
                throw std::invalid_argument("Unknown route variant.");
            if (std::find(ordered.begin(), ordered.end(), kind) == ordered.end()) {
                ordered.push_back(kind);
            }
        }
        const int cap = (vp_opt.max_arms <= 0)
                            ? static_cast<int>(ordered.size())
                            : std::clamp(vp_opt.max_arms, 1, static_cast<int>(ordered.size()));
        choice.selected_arms.assign(ordered.begin(), ordered.begin() + cap);
        choice.omitted_arms.clear();
        for (VariantArmKind kind : kAllMeasuredVariants) {
            if (std::find(choice.selected_arms.begin(), choice.selected_arms.end(), kind) ==
                choice.selected_arms.end()) {
                choice.omitted_arms.push_back(kind);
            }
        }
    }

    const int initial_violations = static_cast<int>(verify_routes(board, incumbent, base_opt).size());
    std::vector<VariantArmReport> reports;
    reports.reserve(choice.selected_arms.size());
    reports.push_back(build_arm_report(0, VariantArmKind::Default, board, incumbent, initial_violations, 0, true));

    // Keep the original pad groups even after a better route replaces the incumbent.
    std::vector<int> initial_groups;
    std::size_t best = 0;
    const auto* stop = base_opt.live_stop_source ? base_opt.live_stop_source : base_opt.live_view;
    bool interrupted = incumbent.stopped_early;
    std::string limit_phase = incumbent.time_limit_phase;
    for (std::size_t i = 1; i < choice.selected_arms.size(); ++i) {
        const bool expired = detail::router_time_expired(base_opt);
        if (interrupted || expired || (stop && stop->stop_requested()) || (base_opt.cancel && base_opt.cancel())) {
            interrupted = true;
            if (limit_phase.empty() && expired) limit_phase = "variant portfolio";
            choice.omitted_arms.insert(choice.omitted_arms.begin(), choice.selected_arms.begin() + i,
                                       choice.selected_arms.end());
            break;
        }

        const VariantArmKind kind = choice.selected_arms[i];
        const RouterOptions arm_opt = make_variant_arm_options(base_opt, kind);
        // The parallel portfolio cannot enforce a single-thread expansion limit.
        if (arm_opt.max_expansions > 0 && arm_opt.portfolio > 1) {
            reports.push_back(build_arm_report(static_cast<int>(i), kind, board, {}, 0, 0, false));
            continue;
        }
        if (initial_groups.empty()) initial_groups = pad_groups_for_result(board, incumbent);
        RouteResult candidate = route_board(board, arm_opt);
        interrupted = candidate.stopped_early;
        limit_phase = candidate.time_limit_phase;
        const int violations = static_cast<int>(verify_routes(board, candidate, arm_opt).size());
        const int lost = count_group_splits(board, initial_groups, pad_groups_for_result(board, candidate));
        auto arm = build_arm_report(static_cast<int>(i), kind, board, candidate, violations, lost,
                                    candidate.work.self_check.failures() == 0);
        if (arm_rejection(arm, reports.front()) == VariantRejection::None && variant_arm_better(arm, reports[best])) {
            best = i;
            incumbent = std::move(candidate);
        }
        reports.push_back(std::move(arm));
    }

    VariantPortfolioReport final_report = evaluate_variant_candidates(std::move(reports), choice);
    // Only an interrupted job can return a partial session without a verified winner.
    if (final_report.winner_index < 0 && !interrupted)
        throw std::runtime_error("No route passed the portfolio checks.");
    incumbent.stopped_early = interrupted;
    incumbent.time_limit_phase = std::move(limit_phase);
    incumbent.seconds = initial_seconds + std::chrono::duration<double>(detail::router_clock_now(base_opt) - t0).count();

    std::ostringstream note;
    note.imbue(std::locale::classic());
    note << "variant_portfolio: profile=" << final_report.selector_profile;
    if (final_report.winner_index < 0) note << ", no verified winner";
    else note << ", picked #" << final_report.winner_index << " (" << final_report.winner_label << ")";
    note << ", attempts=" << final_report.evaluated_arms << ", routed=" << incumbent.connections_routed << "/"
         << final_report.default_connections << " (default=" << final_report.default_routed
         << ", gain=" << final_report.gain_over_default_connections
         << ", oracle_gap=" << final_report.oracle_gap_connections
         << ", rejected=" << final_report.rejected_arms.size() << ")";
    incumbent.notes.push_back(note.str());

    if (base_opt.log) base_opt.log(note.str());

    return VariantPortfolioRun{std::move(incumbent), std::move(final_report)};
}

std::string variant_portfolio_report_json(const VariantPortfolioReport& report) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(3)
        << "{\"selector_profile\": " << json_escape(report.selector_profile)
        << ", \"board_features\": {\"copper_layers\": " << report.board_features.copper_layers
        << ", \"min_pad_pitch_um\": " << finite_or_zero(report.board_features.min_pad_pitch_um)
        << ", \"routable_nets\": " << report.board_features.routable_nets
        << ", \"on_board_pads\": " << report.board_features.on_board_pads
        << ", \"board_area_mm2\": " << finite_or_zero(report.board_features.board_area_mm2)
        << ", \"pad_density_per_cm2\": " << finite_or_zero(report.board_features.pad_density_per_cm2)
        << ", \"net_density_per_cm2\": " << finite_or_zero(report.board_features.net_density_per_cm2)
        << ", \"pads_per_net\": " << finite_or_zero(report.board_features.pads_per_net) << "}"
        << ", \"max_arms\": " << report.max_arms
        << ", \"evaluated_arms\": " << report.evaluated_arms
        << ", \"total_measured_arms\": " << report.total_measured_arms
        << ", \"omitted_arms\": [";
    for (std::size_t i = 0; i < report.omitted_arms.size(); ++i) {
        if (i) out << ", ";
        out << json_escape(report.omitted_arms[i]);
    }
    out << "], \"winner_index\": " << report.winner_index
        << ", \"winner_label\": " << json_escape(report.winner_label)
        << ", \"default_routed\": " << report.default_routed
        << ", \"default_connections\": " << report.default_connections
        << ", \"winner_routed\": " << report.winner_routed
        << ", \"gain_over_default_connections\": " << report.gain_over_default_connections
        << ", \"oracle_index\": " << report.oracle_index
        << ", \"oracle_label\": " << json_escape(report.oracle_label)
        << ", \"oracle_routed\": " << report.oracle_routed
        << ", \"oracle_gain_over_default_connections\": " << report.oracle_gain_over_default_connections
        << ", \"oracle_gap_connections\": " << report.oracle_gap_connections
        << ", \"oracle_gap_vias\": " << report.oracle_gap_vias
        << ", \"oracle_gap_track_mm\": " << finite_or_zero(report.oracle_gap_track_mm)
        << ", \"rejected_arms\": [";
    for (std::size_t i = 0; i < report.rejected_arms.size(); ++i) {
        const RejectedVariantSummary& rej = report.rejected_arms[i];
        out << (i ? ", " : "")
            << "{\"index\": " << rej.index
            << ", \"label\": " << json_escape(rej.label)
            << ", \"rejection_reason\": " << json_escape(rej.rejection_reason)
            << ", \"violations\": " << rej.violations
            << ", \"lost_pad_connections\": " << rej.lost_pad_connections
            << ", \"routed\": " << rej.routed
            << ", \"connections\": " << rej.connections << "}";
    }
    out << "], \"arms\": [";
    for (std::size_t i = 0; i < report.arms.size(); ++i) {
        const VariantArmReport& arm = report.arms[i];
        out << (i ? ", " : "")
            << "{\"index\": " << arm.index
            << ", \"label\": " << json_escape(arm.label)
            << ", \"flags\": [";
        for (std::size_t f = 0; f < arm.flags.size(); ++f) {
            if (f) out << ", ";
            out << json_escape(arm.flags[f]);
        }
        out << "], \"verified\": " << (arm.verified ? "true" : "false")
            << ", \"eligible\": " << (arm.eligible ? "true" : "false")
            << ", \"selected\": " << (arm.selected ? "true" : "false")
            << ", \"rejection_reason\": " << json_escape(arm.rejection_reason)
            << ", \"routed\": " << arm.routed
            << ", \"connections\": " << arm.connections
            << ", \"open_connections\": " << arm.open_connections
            << ", \"violations\": " << arm.violations
            << ", \"lost_pad_connections\": " << arm.lost_pad_connections
            << ", \"vias\": " << arm.vias
            << ", \"track_mm\": " << finite_or_zero(arm.track_mm)
            << ", \"track_um_quantized\": " << arm.track_um_quantized
            << ", \"expansions\": " << arm.expansions
            << ", \"seconds\": " << finite_or_zero(arm.seconds)
            << ", \"stopped_early\": " << (arm.stopped_early ? "true" : "false") << "}";
    }
    out << "]}";
    return out.str();
}

}  // namespace kr
