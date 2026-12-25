// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Fast-signal plane-edge and board-edge proximity audit, and foreign-region
// crossing audit (plan item 341).
//
// Conventions:
//  * Read-only: never mutates the input KiCadPcb or files on disk.
//  * All internal coordinates and lengths are in micrometres (um) in KiCad's
//    native board frame (+X right, +Y down); serialized JSON carries explicit
//    units (mm, h_multiples, w_multiples).
//  * Every finding records its limit and cited source. Region crossings are
//    explicitly reported as review points, not errors, and do not change the
//    board verdict or exit code.
//  * Missing stackup dielectric height H is reported as unavailable rather
//    than guessed.

#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/region_infer.hpp"

namespace kr {

enum class SignalEdgeKind {
    PlaneEdge,
    BoardEdge,
};

const char* signal_edge_code_name(SignalEdgeKind kind);
const char* foreign_region_code_name();

struct SignalEdgeFinding {
    SignalEdgeKind kind = SignalEdgeKind::PlaneEdge;
    std::string net_name;
    std::string net_role_evidence;
    std::string signal_layer;
    std::string reference_layer;
    std::string reference_net;
    double length_below_limit_um = 0.0;
    double total_checked_length_um = 0.0;
    double min_distance_um = 0.0;
    double reference_height_um = 0.0;
    double min_distance_h = 0.0;
    double length_below_limit_h = 0.0;
    double limit_h = 3.0;
    double limit_um = 0.0;
    double track_width_um = 0.0;
    double min_distance_w = 0.0;
    double sierra_3w_limit_um = 0.0;
    Vec2 worst_pos_um;
    Vec2 worst_edge_pos_um;
    std::string limit_source;
    std::string reason;
};

struct ForeignRegionFinding {
    std::string net_name;
    std::string net_kind;
    std::string net_role;
    std::string region_name;
    std::string region_kind;
    std::string region_source;
    std::vector<std::string> layers;
    double length_inside_um = 0.0;
    double total_net_length_um = 0.0;
    Vec2 sample_pos_um;
    Vec2 sample_end_um;
    std::string limit_source;
    std::string reason;
};

struct SignalBoundaryAuditOptions {
    // Limit in multiples of dielectric height H above the reference plane.
    // Zero or negative disables the check.
    double plane_edge_limit_h = 3.0;
    double board_edge_limit_h = 3.0;
    bool check_foreign_regions = true;
    // Per item 341 kill criterion, Tier-4 netlist-clustered regions are excluded by default
    // until item 301 improves region agreement; explicit floorplan, KiCad group and sheet
    // regions remain checked by default.
    bool include_inferred_regions = false;
    double min_length_um = 50.0;
    std::vector<std::string> reference_nets;
    std::vector<std::string> extra_fast_nets;
    bool plane_edge_limit_user_set = false;
    bool board_edge_limit_user_set = false;
    RegionInferOptions region_options{};
};

struct SignalBoundaryAuditReport {
    std::string plane_edge_status = "not_run";      // complete, partial, not_run, disabled
    std::string board_edge_status = "not_run";      // complete, partial, not_run, disabled
    std::string foreign_region_status = "not_run";  // complete, not_run, disabled
    double plane_edge_limit_h = 3.0;
    double board_edge_limit_h = 3.0;
    int fast_nets_checked = 0;
    int nets_checked_for_regions = 0;
    int regions_with_geometry = 0;
    std::vector<std::string> unavailable_reasons;
    std::vector<SignalEdgeFinding> edge_findings;
    std::vector<ForeignRegionFinding> foreign_region_findings;
};

SignalBoundaryAuditReport audit_signal_boundaries(const KiCadPcb& pcb,
                                                  const KiCadDesignRules* rules = nullptr,
                                                  const SignalBoundaryAuditOptions& options = {});

std::string format_signal_boundary_audit_json(const SignalBoundaryAuditReport& report);

}  // namespace kr
