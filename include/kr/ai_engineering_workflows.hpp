// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_repair_ranker.hpp"
#include "kr/swap_contract.hpp"

#include <compare>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_workflows {

// Use the same immutable board bytes throughout a run. All callbacks are local.
// The host owns the solver and catalogue evidence. Advice cannot change a verdict.
enum class Discipline {
    PowerTree, DecouplingPlacement, ResetAndBootStraps, CrystalStartupMargin,
    ConnectorAmpacity, HotPlugOvershoot, ReturnPathContinuity, BomAndObsolescence
};
enum class Provenance { VerifiedBySolver, CitedDatasheet, Unassessed };
enum class Severity { Blocker, Critical, Warning, Unassessed, Pass };
enum class Verdict { ReadyForHumanReview, HoldBlockers, IncompleteUnassessed };

struct Location {
    std::string ref, net;
    int x_um = 0, y_um = 0;
    auto operator<=>(const Location&) const = default;
};

// In discipline order: rail drop (mV), bypass loop length (um), strap noise
// margin (mV), startup ratio (milli-units), load vs thermally derated rating
// (mA), peak voltage (mV), plane splits and obsolete parts (counts, limit 0).
// Leave the reading or limit unset when required inputs are unavailable.
struct Measurement {
    Location at;
    std::optional<int> measured, limit;
    Provenance provenance = Provenance::Unassessed;
    std::string board_sha256, source;
    int datasheet_page = 0;
    auto operator<=>(const Measurement&) const = default;
};
// A PowerTree assessor can budget individual copper segments. This models
// only the selected trace, with the host supplying actual current and thermal
// inputs. Return one measurement per budget, including missing inputs.
struct TraceBudget {
    Location at;
    std::size_t segment = 0;
    int current_ma = 0, thickness_um = 0, max_drop_mv = 0;
    std::optional<int> ambient_c, rise_c;
};
Measurement assess_trace_drop(const KiCadPcb& pcb, const TraceBudget& budget);

struct Finding {
    Severity severity;
    Discipline discipline;
    Measurement evidence;
    std::string action, local_suggestion;
    auto operator<=>(const Finding&) const = default;
};
struct Review {
    std::string board_sha256;
    std::vector<Finding> findings;
    std::size_t critical_count = 0, warning_count = 0, unassessed_count = 0, pass_count = 0;
    Verdict signoff_verdict = Verdict::IncompleteUnassessed;
};
using Assess = std::function<std::vector<Measurement>(Discipline, const KiCadPcb&, std::string_view sha)>;
using Advise = std::function<std::string(const Finding&)>;
Review run_red_team_review(std::string_view board, const Location& review_anchor,
                           const Assess& assess, const Advise& advise = {});

enum class RepairKind {
    SwapFpgaBankPins, SwapDiffPairAssignment, WidenRoutingCorridor,
    AddMicroviaOrLayerChange, RelocateBlockingPassive
};
struct OpenNet {
    int conflict_ppm = 0, corridor_deficit_um = 0;
    std::string blocking_passive;
    bool allow_layer_change = false;
    std::vector<std::vector<SwapMove>> swaps;
};
struct RoutingState {
    std::string board_sha256;  // Base revision checked by the trial.
    std::set<std::string> open_nets;
    ai_repair::Evidence drc;
};
struct Repair {
    RepairKind kind;
    std::string net;
    int conflict_ppm;
    std::vector<SwapMove> moves;
    std::vector<std::string> steps;
    auto operator<=>(const Repair&) const = default;
};
struct Trial {
    Repair repair;
    Provenance provenance = Provenance::Unassessed;
    std::vector<std::string> recovered_nets;
    std::optional<std::size_t> drc_after, new_drc;
    std::optional<std::ptrdiff_t> drc_delta;
    std::string rejection;
};
struct RepairReport {
    std::string board_sha256;
    std::size_t drc_before = 0;
    std::vector<Trial> ranked, rejected;
};
// Report the complete post-trial open set and independently checked refill
// on a copy. Without a verified trial, every proposal stays out of ranked.
using TrialVerifier = std::function<std::optional<RoutingState>(const Repair&)>;
RepairReport plan_unblock_repairs(std::string_view board, const RoutingState& before,
                                  const std::map<std::string, OpenNet>& diagnostics,
                                  const SwapContract& contract = {}, const TrialVerifier& verify = {});

enum class Intent {
    AddUsbCEsdAndReversePolarity, AddDecoupledLdoRail, AddCanTransceiverProtection,
    AddResetSupervisor, Custom
};
using Connections = std::map<std::string, std::string>;
using Domains = std::map<std::string, int>;  // Worst-case operating mV relative to ground.
struct BlockPart {
    std::string role, ref;
    Connections terminals;  // Logical terminal -> net.
};
// The local catalogue must attest the exact MPN, value, pinout and package.
struct Part {
    std::string mpn, value, symbol, footprint, datasheet;
    int page = 0, rated_mv = 0;
    Connections pins;  // Logical terminal -> physical pin/pad.
    // Required for a fixed-output regulator. Its output must match the requested rail.
    int regulated_mv = 0;
    bool operator==(const Part&) const = default;
};
using Catalogue = std::function<std::optional<Part>(std::string_view role)>;
struct Insertion {
    Intent intent = Intent::Custom;
    std::string anchor, input, output, ground;
    int output_mv = 0;
    // Roles: vbus_tvs + series_diode, ldo + input_cap + output_cap,
    // can_tvs (input H, output L), or supervisor. Custom parts carry their own refs.
    std::map<std::string, std::string> references;
    std::vector<BlockPart> custom;
    Domains custom_nets;
    std::string zone, keepout;
    int width_um = 0, clearance_um = 0;
};
struct Symbol {
    std::string ref, role;
    Part part;
    Connections nets;  // Physical pin -> net.
    bool operator==(const Symbol&) const = default;
};
struct Footprint {
    std::string ref, package;
    Connections pads;
    bool operator==(const Footprint&) const = default;
};
struct SchematicPatch {
    std::vector<Symbol> symbols;
    Domains new_nets;
    std::vector<std::string> erc;
    bool operator==(const SchematicPatch&) const = default;
};
struct PcbPatch {
    std::vector<Footprint> footprints;
    std::string zone, keepout;
    int width_um = 0, clearance_um = 0;
    std::vector<std::string> verification;
    bool operator==(const PcbPatch&) const = default;
};
struct InsertionPlan {
    std::string board_sha256, anchor, refusal;
    Intent intent = Intent::Custom;
    bool human_approval_required = true;
    Domains domains;
    SchematicPatch schematic;
    PcbPatch pcb;
    bool operator==(const InsertionPlan&) const = default;
};
// The editor's pending changes are a single stack of paired patches. The
// host supplies the current board and schematic inventory on every call.
struct Design {
    std::string board;
    Domains domains;
    std::set<std::string> schematic_refs;
    std::vector<InsertionPlan> pending;
    bool undo();
};
InsertionPlan plan_codesign_insertion(const Design& design, const Insertion& request,
                                      const Catalogue& catalogue);
// Re-plan against live state and require approval of that exact pair.
bool stage_insertion(Design& design, const Insertion& request, const Catalogue& catalogue,
                     const InsertionPlan& reviewed, bool approved);

std::string to_json(const Review&);
std::string to_json(const RepairReport&);
std::string to_json(const InsertionPlan&);
std::string to_html(const Review&);
std::string to_html(const RepairReport&);
std::string to_html(const InsertionPlan&);

}  // namespace kr::ai_workflows
