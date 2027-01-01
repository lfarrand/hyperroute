// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Unified post-route & standalone whole-board audit pipeline, step-level
// ImprovementGate driver for safe hygiene repairs and native KiCad 8/9/10
// teardrops, deterministic schema_version=1 JSON report serializer, and
// self-contained single-file HTML5 report renderer (plan item 71).
//
// Conventions:
//  * Read-only by default (`!apply_hygiene_repairs && !apply_teardrops`):
//    never mutates the input KiCadPcb or files on disk.
//  * When mutations are enabled, each mutating pass executes on a cloned/
//    re-parsed KiCadPcb inside `ImprovementGate::run_step(...)` and rolls
//    back automatically on any violation increase, lost connection (exact
//    partition-refinement guard for any net size), or worsened
//    `compute_board_objective(...)`.
//  * Final read-only audits always run on the winning PCB so every number
//    in JSON and HTML matches the exact written copper.
//  * All JSON keys/lists and HTML tables are deterministically ordered,
//    locale-independent, NaN/Inf-safe, and strictly escaped.

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "kr/board_audit.hpp"
#include "kr/finding_order.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/router.hpp"
#include "kr/teardrops_parity.hpp"

namespace kr {

constexpr int kUnifiedAuditReportSchemaVersion = 1;

struct UnifiedAuditOptions {
    BoardAuditOptions board_audit;
    FabDrillAuditOptions fab_drills;
    DecouplingAuditOptions decoupling;
    TeardropParityOptions teardrops;
    HygieneRepairOptions hygiene_repair;
    GatePolicy gate_policy;

    bool apply_hygiene_repairs = false;
    bool apply_teardrops = false;
    // Get the checked copy for the final audit. Supply the board text only if the audit changed copper.
    std::function<std::string(const std::string*, BoardVerdictInput&)> check_pours;

    // Optional strict escalations: when true, findings in those audits
    // escalate the final verdict to DrcFailed.
    bool strict_fab_drills = false;
    bool strict_decoupling = false;
    bool strict_sense_taps = false;
    bool strict_semantic_silkscreen = false;

    // Optional raw .kicad_dru text (preserves full priority/disallow/via_span
    // constraints for DruRuleEngine candidate verification inside ImprovementGate).
    std::string raw_dru_text;

    std::string board_name;

    // Optional raw input board bytes and provenance labels (Plan item 115).
    std::string input_board_bytes;
    std::string benchmark_version;
    std::map<std::string, std::string> checker_versions;
    std::string budget;
};

// A review annotation cannot change the verdict, the DRC totals or the finding order.
struct RuleWaiver {
    std::string document, kind, target, code;
    std::string pad, uuid;  // target is the net name or the component reference (item 412)
    std::vector<std::string> object_ids;
    std::string geometry_digest, rule_digest, net_class_digest, fab_digest;
    std::string reviewer, rationale;
    std::string to_json() const;
};

struct RuleWaiverReport {
    std::vector<RuleWaiver> candidates, active_waived, stale_waiver;
    std::string source_digest;  // Detect an audit from an earlier project with the same board.
    std::string to_json() const;
};

RuleWaiverReport review_rule_waivers(const KiCadPcb& pcb, const KiCadDesignRules& rules,
                                     const FindingOrder& findings, const FabCapabilityProfile& profile,
                                     std::string_view document, std::string_view raw_dru_text);

struct UnifiedAuditResult {
    int schema_version = kUnifiedAuditReportSchemaVersion;
    std::string board_name;
    bool read_only = true;
    bool unverified_pad_shapes = false;

    // Board integrity digests and report provenance labels (Plan item 115).
    std::string input_board_sha256;
    std::string output_board_sha256;
    std::string benchmark_version;
    std::string fab_profile;
    std::map<std::string, std::string> checker_versions;
    std::string build_commit;
    std::string budget;
    int drc_raw_count = 0;
    int drc_unique_count = 0;
    int drc_critical_count = 0;
    int drc_advisory_count = 0;

    BoardAuditReport board_audit;
    FabDrillAuditReport fab_drills;
    DecouplingAuditReport decoupling;
    std::optional<TeardropPlanResult> teardrops;
    std::optional<HygieneRepairResult> hygiene_repair;
    std::vector<GateDecisionRecord> gate_history;
    BoardVerdictReport verdict;
    std::vector<PourConnections> pour_connections;
    FindingWitnessBundle finding_witnesses;
    std::optional<KiCadRuleReport> kicad_rules;  // set by the caller when the board has custom rules
    int drc_violations = 0;  // Board violations, excluding unread rules (plan item 383).
    std::vector<UnreadCustomRule> unread_custom_rules;
    std::optional<RuleWaiverReport> rule_waivers;
    FindingOrder finding_order;  // The findings of all the audits, with the worst ones first (plan item 382).

    // Populated only when apply_hygiene_repairs or apply_teardrops mutates
    // the PCB and passes ImprovementGate.
    std::string updated_pcb_text;
    bool pcb_modified = false;
};

// Exact per-net pad connectivity partition (canonical sorted pad IDs + DSU component IDs).
struct NetConnectivityPartition {
    std::vector<std::string> pad_ids;
    std::vector<int> component_ids;
};

using ConnectivityPartition = std::map<std::string, NetConnectivityPartition>;

// Extract exact pad connectivity partitions across all multi-pad nets in `pcb` in O(N)
// component IDs (independent of net size).
ConnectivityPartition extract_connectivity_partition(const KiCadPcb& pcb,
                                                     bool* out_unverified_pad_shapes = nullptr);

// O(N) exact partition-refinement check: returns std::nullopt iff every pair of pads
// sharing a component in `before` still shares a component in `after`; otherwise returns
// a canonical description of the first broken pair (`net:padA<->padB`).
std::optional<std::string> find_broken_connectivity_pair(const ConnectivityPartition& before,
                                                         const ConnectivityPartition& after);

// Map a BoardVerdictReport to HyperRoute's non-overlapping CLI exit codes:
//   0 = complete-clean (or non-strict complete-escalated)
//   2 = incomplete (outputs written, unrouted connections or missing pins)
//   3 = drc-failed (outputs written, DRC/audit check failed or strict escalation)
// (Exit code 1 is strictly reserved for hard errors where nothing was written.)
int cli_exit_code_for_verdict(const BoardVerdictReport& verdict);

// Compute a deterministic BoardGrade (pad-to-pad connectivity, copper metrics,
// hygiene/SI counts, candidate DRU/clearance violations, and scalar objective) for `pcb`.
BoardGrade grade_kicad_pcb(const KiCadPcb& pcb,
                           const KiCadDesignRules* rules = nullptr,
                           const UnifiedAuditOptions& opt = {});

// Run the unified audit (and optional gated hygiene-repair / teardrop passes)
// on `pcb`. Never mutates the caller's `pcb` instance.
UnifiedAuditResult run_unified_board_audit(const KiCadPcb& pcb,
                                           const KiCadDesignRules* rules = nullptr,
                                           const UnifiedAuditOptions& opt = {});

// Deterministic schema_version=1 JSON report with sorted keys/lists, explicit
// units (mm, um, ohm, ps_per_mm), RFC 8259 control-char escaping, and
// NaN/Inf-safe numeric formatting.
std::string format_unified_audit_json(const UnifiedAuditResult& res);

// Clean, self-contained single-file HTML5 audit report (dark/light CSS,
// zero external fetches, zero external JS, strict HTML entity escaping).
std::string render_unified_audit_html(const UnifiedAuditResult& res);

namespace detail {
// Return the copper primitives of a custom pad without its anchor. The caller checks the primitive kinds.
std::vector<Shape> custom_pad_primitives(const KiCadPad& pad, const KiCadSExpr& node);
}  // namespace detail

}  // namespace kr
