// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan item 139: Transactional post-route tidy passes with a protected-intent guard.
// The CLI runs straight_pad_entry. The two removal passes did not meet the 29-board threshold.
// The tests select each pass separately to check its guard and rollback behavior.
// Every candidate is guarded against protected copper (tuned lengths/meanders, coupled diff pairs,
// locked/kept copper, teardrop junctions), quantized to Specctra SES resolution, and verified with
// exact continuous clearance (verify_routes) and physical pad-component connectivity before commit.

#include <functional>
#include <set>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/board_audit.hpp"
#include "kr/router.hpp"

namespace kr {

struct KiCadPcb;

// Segment marked as protected copper (tuned meander, coupled differential pair, or locked track).
struct ProtectedSegment {
    int net = -1;     // -1 matches any net
    int layer = -1;   // -1 matches any layer
    Vec2 a;
    Vec2 b;
    double tol_um = 1.0;
};

// Junction marked as protected (locked copper/via or teardrop-annotated pad/via junction).
struct ProtectedJunction {
    int net = -1;     // -1 matches any net
    int layer = -1;   // -1 matches every layer
    Vec2 pos;
    double radius_um = 10.0;
    bool teardrop = false;
    bool locked = false;
};

// Explicit and auto-detected intent that post-route tidy passes must leave untouched.
struct ProtectedIntent {
    std::set<int> tuned_nets;
    std::set<std::string> tuned_net_names;
    std::set<int> diff_pair_nets;
    std::set<std::string> diff_pair_net_names;
    std::set<int> locked_nets;
    std::set<std::string> locked_net_names;
    std::vector<ProtectedSegment> tuned_segments;
    std::vector<ProtectedSegment> coupled_pair_segments;
    std::vector<ProtectedSegment> locked_segments;
    std::vector<ProtectedJunction> teardrop_junctions;
    std::vector<ProtectedJunction> locked_junctions;

    bool auto_detect_diff_pairs = true;
    bool auto_protect_existing_copper = true;
    bool auto_protect_policy_nets = true;
};

enum class TidyPassId {
    JogRemoval = 0,
    ViaPairRemoval = 1,
    StraightPadEntry = 2,
};

const char* tidy_pass_label(TidyPassId id);

struct RouteTidyOptions {
    bool run_jog_removal = false;
    bool run_via_pair_removal = false;
    bool run_straight_pad_entry = true;
    bool quantize_ses = true;
    bool verify_each_edit = true;
    int max_rounds_per_pass = 4;
    ProtectedIntent intent{};
    std::function<bool()> should_stop;
};

struct PadEntryMetrics {
    int total_entries = 0;
    int straight_entries = 0;
    int non_straight_entries = 0;
    int acute_entries = 0;
    int off_center_entries = 0;
};

struct TidyMetricSnapshot {
    int jogs = 0;
    int bends = 0;
    int right_angles = 0;
    int acute_corners = 0;
    int segments = 0;
    int vias = 0;
    double length_um = 0.0;
    PadEntryMetrics pad_entry{};
};

struct ProtectedGuardCounts {
    int refused_tuned = 0;
    int refused_diff_pair = 0;
    int refused_locked_or_kept = 0;
    int refused_teardrop = 0;

    int total() const {
        return refused_tuned + refused_diff_pair + refused_locked_or_kept + refused_teardrop;
    }
};

struct TidyPassSummary {
    TidyPassId id = TidyPassId::JogRemoval;
    std::string name;
    bool enabled = true;
    int candidates_tried = 0;
    int edits_committed = 0;
    int edits_rolled_back_clearance = 0;
    int edits_rolled_back_connectivity = 0;
    int edits_rolled_back_metric = 0;
    ProtectedGuardCounts guard{};
    TidyMetricSnapshot before{};
    TidyMetricSnapshot after{};
    GateDecisionRecord gate{};
};

struct RouteTidyReport {
    TidyMetricSnapshot before{};
    TidyMetricSnapshot after{};
    std::vector<TidyPassSummary> passes;
    ProtectedGuardCounts total_guard{};
    int total_edits_committed = 0;
    int total_edits_rolled_back = 0;
};

// Build the full protected-intent table from explicit caller rules, board fixed copper,
// differential-pair coupling, policy Kelvin/keep-away rules, and optional native KiCad PCB data.
ProtectedIntent collect_protected_intent(const Board& board,
                                         const RouteResult& result,
                                         const RouterOptions& router_opt,
                                         const ProtectedIntent& user_intent = {},
                                         const KiCadPcb* pcb = nullptr);

// Each pad must stay connected to the same pads and planes on its net.
// Each plane that touches copper on its net must keep a contact.
// No track can have a new open end.
bool route_tidy_connectivity_preserved(const Board& board,
                                       const RouteResult& before,
                                       const RouteResult& after,
                                       int net_index);

// Measure Item 138 quality metrics together with pad-entry alignment counts.
TidyMetricSnapshot measure_tidy_metrics(const Board& board, const RouteResult& result);

// Run the selected passes in fixed order. The report also identifies disabled passes.
RouteTidyReport run_route_tidy(const Board& board,
                               RouteResult& result,
                               const RouterOptions& router_opt,
                               const RouteTidyOptions& tidy_opt = {},
                               const KiCadPcb* pcb = nullptr);

std::string route_tidy_report_json(const RouteTidyReport& report);

// Plan item 242: rule-aware taut-path shortening inside each routed connection's free corridor.
struct TautCorridorStats {
    int nets_considered = 0;
    int nets_skipped_protected = 0;
    int nets_shortened = 0;
    int nets_rejected_verifier = 0;
    int nets_rejected_connectivity = 0;
    int wires_shortened = 0;
    double length_before_um = 0.0;
    double length_after_um = 0.0;
    int segments_before = 0;
    int segments_after = 0;
    int bends_before = 0;
    int bends_after = 0;
    int vias_before = 0;
    int vias_after = 0;
};

using TautVerifierFn = std::function<std::vector<Violation>(const Board&, const RouteResult&, const RouterOptions&)>;

TautCorridorStats taut_corridor_shorten(const Board& board,
                                        RouteResult& result,
                                        const RouterOptions& router_opt,
                                        const ProtectedIntent& user_intent = {},
                                        const KiCadPcb* pcb = nullptr,
                                        const TautVerifierFn& verifier_override = {});

std::string taut_corridor_report_json(const TautCorridorStats& stats);

// Plan item 243: opt-in checked tangent arc fillets on eligible routed corners.
struct ArcFilletStats {
    int nets_considered = 0;
    int nets_skipped_protected = 0;
    int nets_filleted = 0;
    int nets_rejected_verifier = 0;
    int nets_rejected_connectivity = 0;
    int nets_rejected_ses = 0;
    int corners_considered = 0;
    int corners_filleted = 0;
    int corners_rejected = 0;
    int tangent_paths = 0;
    int arcs_created = 0;
    int ses_chords_total = 0;
    double max_chord_error_um = 0.0;
    double length_before_um = 0.0;
    double length_after_um = 0.0;
    int vias_before = 0;
    int vias_after = 0;
};

using ArcFilletVerifierFn = TautVerifierFn;

ArcFilletStats apply_arc_fillets(const Board& board,
                                 RouteResult& result,
                                 const RouterOptions& router_opt,
                                 const ProtectedIntent& user_intent = {},
                                 const KiCadPcb* pcb = nullptr,
                                 const ArcFilletVerifierFn& verifier_override = {});

std::string arc_fillets_report_json(const ArcFilletStats& stats);

}  // namespace kr
