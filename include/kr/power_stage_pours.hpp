// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Terminal-aware power-stage polygon bridges, priority-nested multilayer zone
// families, deterministic multi-via load transfer clusters, and post-refill
// surviving-neck verification with rollback (Plan Item 192, Phase Z).
//
// Coordinates inside synthesis structs use the Board/DSN frame (um, y up).
// Audit functions operate on parsed KiCadPcb data in KiCad's native frame
// (um, y down). All placement, ordering, tie-breaking, and audits are
// deterministic and independent of thread count.

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/current_sizing.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

struct RouterOptions;
struct PlannedPlaneZone;

enum class PowerStageRole {
    Custom = 0,
    SwitchNode = 1,
    InputBus = 2,
    OutputBus = 3,
    GroundPlane = 4
};

const char* power_stage_role_name(PowerStageRole role);
std::optional<PowerStageRole> parse_power_stage_role(std::string_view name);

// Linked parallel load-sharing pour specification across layers, fed by a
// deterministic multi-via transfer cluster at the designated anchor pad.
struct ParallelTransferSpec {
    std::string target_zone_name;
    std::vector<std::string> target_layers;
    std::string anchor_pad;
    double declared_current_a = 0.0;
    double temp_rise_c = kDefaultDeltaTC;
    double via_diameter_um = 600.0;
    double via_drill_um = 300.0;
    double via_plating_um = kDefaultViaPlatingUm;
    double via_pitch_um = 900.0;
    int min_vias = 0;
    double parallel_sharing_factor = 0.75;

    bool operator==(const ParallelTransferSpec&) const = default;
};

// One priority-nested copper zone member inside a declarative zone family.
struct ZoneFamilyMemberSpec {
    std::string name;
    std::string net;
    PowerStageRole role = PowerStageRole::Custom;
    std::vector<std::string> layers;
    std::vector<std::string> required_pads;
    std::string connect_pads_mode = "yes";  // "yes", "thermal", or "thru_hole_only"
    int priority = 0;
    double clearance_um = 240.0;
    double min_thickness_um = 180.0;
    double min_neck_um = 250.0;
    double pad_margin_um = 500.0;
    bool whole_board = false;
    std::optional<int> max_load_vias;
    std::optional<ParallelTransferSpec> parallel_transfer;

    bool operator==(const ZoneFamilyMemberSpec&) const = default;
};

// Declarative priority-nested power-stage zone family contract.
struct ZoneFamilySpec {
    std::string id;
    bool emit_multilayer = true;
    double default_min_neck_um = 250.0;
    std::vector<ZoneFamilyMemberSpec> members;

    bool operator==(const ZoneFamilySpec&) const = default;
};

// Planned or placed deterministic multi-via transfer cluster linking parallel pours.
struct PowerStageTransferCluster {
    std::string family_id;
    std::string net_name;
    int net = -1;
    std::string source_zone_name;
    std::string target_zone_name;
    std::string anchor_pad;
    std::vector<std::string> target_layers;
    double declared_current_a = 0.0;
    double ipc_per_via_ampacity_a = 0.0;
    int required_vias = 0;
    int placed_vias = 0;
    double via_diameter_um = 600.0;
    double via_drill_um = 300.0;
    std::vector<Vec2> via_positions_dsn;
    std::vector<std::string> notes;
};

struct PowerStageSynthesisReport {
    bool enabled = false;
    std::vector<ZoneFamilySpec> families;
    std::vector<PlannedPlaneZone> zones;
    std::vector<PowerStageTransferCluster> transfer_clusters;
    std::vector<std::string> notes;
    std::vector<std::string> refusals;
};

// Infer priority-nested power-stage zone families (SW, VIN, VOUT, GND, plus
// parallel In2.Cu/B.Cu output bus on 4+ layer boards) from board topology.
std::vector<ZoneFamilySpec> infer_power_stage_zone_families(
    const Board& board,
    const RouterOptions& opt);

// Synthesize terminal-aware local copper bridges, priority-nested multilayer
// zones, and deterministic multi-via load transfer clusters.
PowerStageSynthesisReport synthesize_power_stage_pours(
    const Board& board,
    const RouterOptions& opt,
    const std::vector<ZoneFamilySpec>& explicit_families = {});

// Post-refill verification finding codes (all registered in docs/USER_GUIDE.md).
enum class PowerStageAuditCode {
    MissingZone = 0,
    UnfilledZone = 1,
    TerminalUnconnected = 2,
    TerminalDisconnected = 3,
    NeckTooNarrow = 4,
    PriorityOrder = 5,
    LoadViaExceeded = 6,
    TransferViaShortfall = 7
};

const char* power_stage_audit_code_name(PowerStageAuditCode code);

struct PowerStageAuditFinding {
    PowerStageAuditCode code = PowerStageAuditCode::MissingZone;
    std::string family_id;
    std::string zone_name;
    std::string net_name;
    std::string layer;
    std::string terminal;
    double measured_value = 0.0;
    double required_value = 0.0;
    Vec2 position_um{};
    std::string detail;
};

struct PowerStageMemberAudit {
    std::string family_id;
    std::string zone_name;
    std::string net_name;
    std::vector<std::string> layers;
    int declared_priority = 0;
    int actual_priority = -1;
    std::string connect_pads_mode;
    int required_terminals = 0;
    int contacted_terminals = 0;
    bool all_terminals_connected = false;
    double min_neck_um = 0.0;
    double measured_neck_um = 0.0;
    int load_vias_found = 0;
    std::optional<int> max_load_vias;
    int transfer_vias_required = 0;
    int transfer_vias_found = 0;
    bool passed = false;
};

struct PowerStageAuditReport {
    bool enabled = false;
    bool passed = true;
    int families_audited = 0;
    int members_audited = 0;
    std::vector<PowerStageMemberAudit> members;
    std::vector<PowerStageAuditFinding> findings;
};

struct NeckMeasurement {
    bool connected = false;
    double min_neck_um = 0.0;
    Vec2 bottleneck_um{};
};

// Measure exact surviving copper neck width between two pad locations inside a
// KiCad refilled polygon (handling keyhole slits and cutouts deterministically).
NeckMeasurement measure_polygon_terminal_neck_um(
    const KiCadFilledPolygon& filled_poly,
    const Box& pad_a_um,
    const Box& pad_b_um);

// Verify refilled KiCadPcb zones, priority nesting, terminal contact, surviving
// neck widths, load-via limits, and parallel transfer via clusters.
PowerStageAuditReport audit_power_stage_pours(
    const KiCadPcb& pcb,
    const std::vector<ZoneFamilySpec>& families,
    const KiCadDesignRules* rules = nullptr);

// Canonical deterministic JSON serialization of PowerStageAuditReport.
std::string format_power_stage_audit_json(const PowerStageAuditReport& report);

// Result of applying synthesized power-stage zones/vias with post-refill check
// and automatic rollback on failure.
struct PowerStageApplyResult {
    bool applied = false;
    bool rolled_back = false;
    std::string rollback_reason;
    KiCadPcb resulting_pcb;
    PowerStageSynthesisReport synthesis;
    PowerStageAuditReport audit;
};

// Apply synthesized power-stage pours and transfer vias to `base_pcb`, invoke
// `refill_fn` to populate refilled polygons (e.g. via KiCad zone filler), audit
// terminal contact and surviving neck widths, and roll back cleanly to
// `base_pcb` if refill or verification fails.
PowerStageApplyResult apply_power_stage_pours_with_rollback(
    const KiCadPcb& base_pcb,
    const Board& board,
    const RouterOptions& opt,
    const std::vector<ZoneFamilySpec>& explicit_families,
    const std::function<bool(const KiCadPcb&, KiCadPcb&, std::string&)>& refill_fn,
    const KiCadDesignRules* rules = nullptr);

}  // namespace kr
