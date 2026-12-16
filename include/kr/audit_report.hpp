// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Unified post-route & standalone whole-board audit pipeline, step-level
// ImprovementGate driver for safe hygiene repairs and native KiCad 8/9/10
// teardrops, deterministic schema_version=1 JSON report serializer, and
// self-contained single-file HTML5 report renderer (plan item 71, PR 3 of 3).
//
// Conventions:
//  * Read-only by default (`!apply_hygiene_repairs && !apply_teardrops`):
//    never mutates the input KiCadPcb or files on disk.
//  * When mutations are enabled, each mutating pass executes on a cloned/
//    re-parsed KiCadPcb inside `ImprovementGate::run_step(...)` and rolls
//    back automatically on any violation increase, lost connection, or
//    worsened `compute_board_objective(...)`.
//  * Final read-only audits always run on the winning PCB so every number
//    in JSON and HTML matches the exact written copper.
//  * All JSON keys/lists and HTML tables are deterministically ordered,
//    locale-independent, NaN/Inf-safe, and strictly escaped.

#include <optional>
#include <string>
#include <vector>

#include "kr/board_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/teardrops.hpp"

namespace kr {

constexpr int kUnifiedAuditReportSchemaVersion = 1;

struct UnifiedAuditOptions {
    BoardAuditOptions board_audit;
    FabDrillAuditOptions fab_drills;
    DecouplingAuditOptions decoupling;
    TeardropOptions teardrops;
    HygieneRepairOptions hygiene_repair;
    GatePolicy gate_policy;

    bool apply_hygiene_repairs = false;
    bool apply_teardrops = false;

    // Optional strict escalations: when true, findings in those audits
    // escalate the final verdict to DrcFailed (exit code 2).
    bool strict_fab_drills = false;
    bool strict_decoupling = false;

    // Optional raw .kicad_dru text (preserves full priority/disallow/via_span
    // constraints for DruRuleEngine candidate verification inside ImprovementGate).
    std::string raw_dru_text;

    std::string board_name;
};

struct UnifiedAuditResult {
    int schema_version = kUnifiedAuditReportSchemaVersion;
    std::string board_name;
    bool read_only = true;

    BoardAuditReport board_audit;
    FabDrillAuditReport fab_drills;
    DecouplingAuditReport decoupling;
    std::optional<TeardropPlanResult> teardrops;
    std::optional<HygieneRepairResult> hygiene_repair;
    std::vector<GateDecisionRecord> gate_history;
    BoardVerdictReport verdict;

    // Populated only when apply_hygiene_repairs or apply_teardrops mutates
    // the PCB and passes ImprovementGate.
    std::string updated_pcb_text;
    bool pcb_modified = false;
};

// Compute a deterministic BoardGrade (pad-to-pad connectivity, copper metrics,
// hygiene/SI counts, strict violation counts, and scalar objective) for `pcb`.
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

}  // namespace kr
