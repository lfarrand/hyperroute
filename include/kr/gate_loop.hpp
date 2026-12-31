// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Gate-drive and switching-return loop specification, topological recognition,
// bounded corridor helper, and geometric loop-area / return-via audit
// (plan item 193).
//
// Conventions:
//  * High-side gate drive (HG/HO) returns through the switching node (SW), not
//    GND. Low-side gate drive (LG/LO) returns through PGND/GND and requires
//    paired return vias at the driver and FET ends when the drive trace changes
//    layers.
//  * This module does not apply differential-pair impedance widths or delay
//    meanders.
//  * All lengths use micrometres (um) internally; audit summaries report loop
//    area in mm^2 and distances in mm with deterministic ordering.

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/bootstrap_zvs_audit.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

struct InferBoard;
struct BootstrapRelation;

// Reference to one component pad in a gate-drive loop.
struct GateLoopPinRef {
    std::string ref;  // Footprint reference designator, e.g. "U1" or "Q1".
    std::string pin;  // Pad number, e.g. "3" or "G".

    bool empty() const { return ref.empty() && pin.empty(); }
    bool operator==(const GateLoopPinRef&) const = default;
};

// Specification for one asymmetric gate-drive and switching-return loop.
struct GateLoopSpec {
    std::string name;                  // Optional unique loop name.
    std::string drive_net;             // Drive net from driver to FET gate or series R_g.
    std::string gate_net;              // Optional net from series R_g to FET gate.
    std::string series_resistor_ref;   // Optional series gate resistor reference, e.g. "R1".
    std::string return_net;            // Dynamic return net (e.g. "SW" or "GND").

    GateLoopPinRef driver_pad;         // Driver gate-output pin (optional).
    GateLoopPinRef gate_pad;           // FET gate pin (optional).
    GateLoopPinRef source_pad;         // FET source pin on return_net (optional).
    GateLoopPinRef driver_return_pad;  // Driver return pin on return_net (optional).

    double max_separation_um = 1500.0;              // Maximum drive-to-return separation (um).
    bool same_layer_only = false;                   // True to keep drive_net on return_net layer.
    double endpoint_return_via_radius_um = 2500.0;  // Maximum return-via distance at each end (um).
    double max_loop_area_mm2 = 0.0;                 // Optional area limit (mm^2); 0 = no limit.

    bool operator==(const GateLoopSpec&) const = default;
};

// Options for topological gate-loop recognition.
struct GateLoopInferOptions {
    double default_max_separation_um = 1500.0;
    double default_endpoint_return_via_radius_um = 2500.0;
    bool high_side_same_layer_only = true;
    bool low_side_same_layer_only = false;
};

// Exact geometric audit summary for one gate-drive loop.
struct GateLoopAuditSummary {
    std::string loop_name;
    std::string drive_net;
    std::string gate_net;
    std::string series_resistor_ref;
    std::string return_net;
    std::vector<std::string> drive_layers;
    std::vector<std::string> return_layers;

    double loop_area_mm2 = 0.0;
    double max_separation_mm = 0.0;
    double max_allowed_separation_mm = 0.0;
    double max_allowed_loop_area_mm2 = 0.0;

    bool drive_changes_layer = false;
    bool same_layer_only = false;
    bool same_layer_violation = false;

    std::optional<double> driver_return_via_mm;
    std::optional<double> fet_return_via_mm;
    double endpoint_return_via_radius_mm = 0.0;

    Vec2 driver_transition_pos_um;
    Vec2 fet_transition_pos_um;
    Vec2 max_separation_pos_um;

    CheckStatus status = CheckStatus::Unavailable;
    std::string reason;
    std::vector<std::string> reasons;
};

// Hazard record emitted when one or more gate-loop obligations fail.
struct GateLoopHazard {
    std::string finding_code = "GateLoopHazard";
    std::string loop_name;
    std::string drive_net;
    std::string gate_net;
    std::string series_resistor_ref;
    std::string return_net;
    std::vector<std::string> drive_layers;
    std::vector<std::string> return_layers;

    double loop_area_mm2 = 0.0;
    double max_separation_mm = 0.0;
    double max_allowed_separation_mm = 0.0;
    double max_allowed_loop_area_mm2 = 0.0;

    bool drive_changes_layer = false;
    bool same_layer_only = false;
    bool same_layer_violation = false;

    std::optional<double> driver_return_via_mm;
    std::optional<double> fet_return_via_mm;
    double endpoint_return_via_radius_mm = 0.0;

    Vec2 driver_transition_pos_um;
    Vec2 fet_transition_pos_um;
    Vec2 pos_um;

    std::string reason;
    std::vector<std::string> reasons;
};

struct BootstrapGateAudit {
    gate_drive::BootstrapResult balance;
    std::optional<GateLoopHazard> hazard;
    // At maximum gate charge, use times strictly above these UVLO limits.
    // Omit an unreachable limit. Continuous drive has no refill interval.
    std::optional<double> startup_limit_s, refresh_limit_s;
};

// Select one fitted capacitor from RegionInferReport::bootstrap.
// Supply its qualified curve and the total resistance of the refill path.
// A shared supply needs a separate model for the combined gate load.
BootstrapGateAudit audit_bootstrap_gate_loop(const GateLoopSpec& loop,
    std::span<const BootstrapRelation> links, std::string_view cap_ref,
    const gate_drive::Bootstrap& drive, const MlccCharge* capacitor);

struct GateLoopAuditResult {
    CheckStatus status = CheckStatus::Unavailable;
    std::vector<GateLoopAuditSummary> loops;
    std::vector<GateLoopHazard> hazards;
};

// Recognize half-bridge and discrete gate-drive loops from driver-to-FET pins,
// including series gate resistors (R_g).
std::vector<GateLoopSpec> infer_gate_loops(const InferBoard& board,
                                           const GateLoopInferOptions& opt = {});

// Convenience overload that adapts a parsed KiCadPcb first.
std::vector<GateLoopSpec> infer_gate_loops(const KiCadPcb& pcb,
                                           const KiCadDesignRules* rules = nullptr,
                                           const GateLoopInferOptions& opt = {});

// Audit routed and refilled copper on `pcb` against `specs`.
GateLoopAuditResult audit_gate_loops(const KiCadPcb& pcb,
                                     const std::vector<GateLoopSpec>& specs);

// Deterministic JSON array serializers for audit reports.
std::string format_gate_loop_summaries_json(const std::vector<GateLoopAuditSummary>& loops);
std::string format_gate_loop_hazards_json(const std::vector<GateLoopHazard>& hazards);

// ---------------------------------------------------------------------------
// Router corridor helpers (Board Y-up coordinate frame, um)
// ---------------------------------------------------------------------------

struct GateLoopNetTarget {
    int spec_index = -1;
    int drive_net_index = -1;
    int return_net_index = -1;
    bool is_gate_side = false;
};

struct GateLoopRoutingPlan {
    std::vector<GateLoopNetTarget> targets;  // Canonical deterministic drive routing order.
    std::vector<int> drive_net_indices;      // Unique drive and gate net indices.
    std::vector<int> return_net_indices;     // Unique return net indices routed before drive nets.

    bool active() const { return !targets.empty(); }
};

struct GateLoopDriveCorridor {
    GuidePolyline guide;
    std::vector<Keepout> hard_keepouts;   // Outside-corridor blocks plus optional layer locks.
    std::vector<Keepout> layer_keepouts;  // Optional same_layer_only locks without tight wall.
    int target_layer = -1;
    bool has_return_copper = false;
};

// Resolve active gate-loop drive and return nets on `board`.
GateLoopRoutingPlan plan_gate_loop_routing(const Board& board,
                                           const std::vector<GateLoopSpec>& specs,
                                           const std::vector<std::string>& only_nets = {},
                                           const std::vector<std::string>& only_parts = {});

// Build a bounded return corridor around existing/routed/poured return_net copper on `work_board`.
GateLoopDriveCorridor build_gate_loop_drive_corridor(const Board& work_board,
                                                     const GateLoopSpec& spec,
                                                     int drive_net_index,
                                                     int return_net_index,
                                                     double clearance_margin_um);

}  // namespace kr
