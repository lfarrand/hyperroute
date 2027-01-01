// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>

#include "kr/routing_plan.hpp"
#include "kr/teardrops.hpp"

namespace kr {

// The tracks and vias of the input board. No stage changes them, and the DSN already has them.
class InputCopper {
public:
    explicit InputCopper(const KiCadPcb& pcb) {
        for (const auto& s : pcb.segments) tracks_.insert(key(s));
        for (const auto& v : pcb.vias) vias_.insert(key(v));
        for (const auto& a : pcb.arcs) ++arcs_[a.net_name];
    }
    bool has(const KiCadSegment& s) const { return tracks_.count(key(s)) > 0; }
    bool has(const KiCadVia& v) const { return vias_.count(key(v)) > 0; }
    std::size_t arcs(const std::string& net) const {
        const auto it = arcs_.find(net);
        return it == arcs_.end() ? 0 : it->second;
    }
    // Give the net of an input track or via that the edits remove. Empty if there is none.
    std::string removed_by(const KiCadEditSet& edits, const KiCadPcb& pcb) const {
        const std::set<std::size_t> out(edits.remove_top_level_indices.begin(), edits.remove_top_level_indices.end());
        for (const auto& s : pcb.segments)
            if (out.count(s.top_level_index) && has(s)) return s.net_name;
        for (const auto& v : pcb.vias)
            if (out.count(v.top_level_index) && has(v)) return v.net_name;
        return {};
    }

private:
    using Track = std::tuple<std::string, std::string, double, double, double, double, double>;
    using Drill = std::tuple<std::string, std::string, double>;
    using Via = std::tuple<std::string, std::string, std::string, double, double, double, double, Drill, Drill>;
    static Track key(const KiCadSegment& s) {
        return {s.net_name, s.layer, s.start_um.x, s.start_um.y, s.end_um.x, s.end_um.y, s.width_um};
    }
    static Via key(const KiCadVia& v) {
        return {v.net_name, v.start_layer, v.end_layer, v.position_um.x, v.position_um.y, v.size_um, v.drill_um,
                {v.backdrill_start_layer, v.backdrill_end_layer, v.backdrill_size_um},
                {v.tertiary_drill_start_layer, v.tertiary_drill_end_layer, v.tertiary_drill_size_um}};
    }
    std::set<Track> tracks_;
    std::set<Via> vias_;
    std::map<std::string, std::size_t> arcs_;
};

void import_tracks(PlanStageContext& ctx, const KiCadPcb& pcb, const InputCopper& input,
                   const std::set<std::string>& nets, bool import_vias);

struct NativePlanInputs {
    const KiCadPcb& pcb;
    KiCadDesignRules rules;
    TeardropOptions teardrops;
    std::string project;
    std::string dru_text = {};
    bool diff_staggered_crossover = false;
};

// Resolve saved limits against board intent before the pair search.
std::vector<DiffPairIntent> native_pair_requests(const DiffPairsStageParams& params, const Board& board,
                                                const KiCadPcb& pcb, const std::set<std::string>& keep,
                                                const std::vector<std::string>& skipped = {});
bool needs_native_board(const RoutingPlan& plan);
// Match native power layers and rule areas to the DSN before routing or verification.
void match_rule_areas(Board& board, const KiCadPcb& pcb);
bool needs_zone_refill(const RoutingPlan& plan);
// KiCad writes a track arc as one straight line in the DSN. Put the chords of the arc in its place.
// The result has a note for each arc that the board cannot hold.
std::vector<std::string> restore_track_arcs(Board& board, const KiCadPcb& pcb);
void validate_native_plan(const Board& board, const RoutingPlan& plan, const NativePlanInputs& inputs,
                          double clearance_margin_um, std::vector<PlanValidationError>& errors);
// The pours (net and layer) that a rule area without copper fill covers in part. The estimate of the
// fill does not know these areas.
std::set<std::pair<std::string, std::string>> pours_with_rule_areas(const KiCadPcb& pcb);
void apply_native_stage(const RoutingPlan& plan, const PlanStage& stage, PlanStageContext& ctx,
                        const NativePlanInputs& inputs, std::set<std::string>& keep, std::string& text,
                        PlanStageOutcome& out);
inline void apply_native_stage(const PlanStage& stage, PlanStageContext& ctx, const NativePlanInputs& inputs,
                               std::set<std::string>& keep, std::string& text, PlanStageOutcome& out) {
    const RoutingPlan empty_plan;
    apply_native_stage(empty_plan, stage, ctx, inputs, keep, text, out);
}
// Require an empty KiCad report for the exact proposed bytes.
bool clean_swap_drc(const NativePlanInputs&, const std::string&, const std::function<bool()>&);
// Check both placements with the same project and rule files. Count errors and warnings.
struct PlacementConnectivity {
    const Board& board;
    std::map<std::string, int> opens{};
};
std::size_t new_placement_violations(const NativePlanInputs& reference, const std::string& candidate,
                                     PlacementConnectivity* connectivity = nullptr);
// Check a copy without repair or changes to the output board.
detail::PourCheck check_pour_connections(const Board& board, const NativePlanInputs& inputs,
                                         const std::string& command, const std::string& text,
                                         const std::function<bool()>& cancel);
struct LayerDrc {
    std::string version;
    int violations, opens;
};

// Count all findings, including warnings and pre-existing errors. Do not repair.
LayerDrc check_layer_copy(const NativePlanInputs& inputs, const std::string& command, const std::string& text);

void verify_native_refill(const VerifyStageParams& params, PlanStageContext& ctx, const NativePlanInputs& inputs,
                          const std::string& kicad_cli_command, const std::set<std::string>& keep,
                          std::string& text, PlanStageOutcome& out, bool allow_repair = true);

}  // namespace kr
