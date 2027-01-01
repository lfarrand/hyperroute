// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Per-pin loaded power-rail V_min sign-off, split-pour series-neck detection,
// parallel stitching-via cluster ampacity, and high-impedance sense-branch
// separation (Plan Item 188). A case can also hold input pin voltage checks (Plan Item 204).
//
// Conventions:
//  * Coordinates and widths are in micrometres (um), currents in Amperes (A),
//    voltages in Volts (V), resistances in milliohms (mOhm), temperatures in C.
//  * Every report carries kThermalDcDisclaimer (Decision 39) together with
//    copper layer weights and sources, via wall thickness, temperature, and
//    solver grid pitch.
//  * All sorting, clustering, linear solves, and JSON/HTML formatting execute
//    in strict deterministic order (1t == Nt byte-identical).

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/current_sizing.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"
#include "kr/pin_voltage_limits.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/via_current.hpp"

namespace kr {

inline constexpr int kVminSignoffSchemaVersion = 1;
inline constexpr double kDefaultViaWallUm = 25.0;
inline constexpr double kDefaultSenseCurrentThresholdA = 1e-3;
inline constexpr double kDefaultViaClusterPitchUm = 2500.0;

enum class BranchKind {
    Power,
    Sense,
};

const char* branch_kind_name(BranchKind kind);

enum class VminSource {
    None,
    Terminal,
    Device,
    Case,
    PartCache,
};

const char* vmin_source_name(VminSource source);

enum class NeckKind {
    SplitPourBridge,
    SeriesTrackNeck,
    PourConstriction,
};

const char* neck_kind_name(NeckKind kind);

struct VminPinSpec {
    std::string ref;
    std::string pin;
    double current_a = 0.0;                  // negative leaves copper into load
    std::optional<double> v_min_v;           // per-pin minimum supply voltage (V)
    bool is_sense = false;                   // explicit high-impedance sense/feedback/bias pin
    std::optional<double> max_sense_mohm;    // optional Kelvin-sense leg resistance ceiling (mOhm)
    std::optional<PadRef> kelvin_reference;  // optional Kelvin tap pad (default: case.reference)
    std::optional<std::string> return_pin;   // optional ground-return pin on return_net
};

struct VminReturnTerminalSpec {
    std::string ref;
    std::string pin;
    double current_a = 0.0;  // positive enters return-net copper
};

struct VminCaseSpec {
    std::string name;
    std::string net;
    PadRef reference;
    std::vector<VminPinSpec> terminals;

    std::optional<double> v_source_nom_v;
    std::optional<double> v_source_min_v;
    std::optional<double> case_v_min_v;
    std::map<std::string, double> device_v_min_v;  // keyed by "REF" or "REF-PIN"
    std::optional<double> default_max_sense_mohm;

    bool include_return_drop = false;
    std::string return_net;
    std::optional<PadRef> return_reference;
    std::vector<VminReturnTerminalSpec> return_terminals;

    std::optional<double> via_wall_um;  // plated via barrel wall thickness (um)
    std::optional<double> ambient_c;    // reference temperature (C)
    double grid_pitch_um = 250.0;
    double sense_current_threshold_a = kDefaultSenseCurrentThresholdA;
    double via_cluster_pitch_um = kDefaultViaClusterPitchUm;
    double delta_t_c = kDefaultDeltaTC;
    double parallel_via_sharing_factor = 1.0;
    bool coupled_thermal = true;
    std::map<std::string, double> power_w;
    std::vector<PinVoltageCheckSpec> pin_voltage_checks;
    bool audit_pth = false;
    bool strict_via_current = false;
};

struct PinVminResult {
    std::string ref;
    std::string pin;
    int layer = 0;
    Vec2 center_um;
    BranchKind branch_kind = BranchKind::Power;
    double current_a = 0.0;
    double dv_supply_v = 0.0;
    double dv_return_v = 0.0;
    double v_pin_v = 0.0;
    std::optional<double> v_min_v;
    VminSource v_min_source = VminSource::None;
    std::optional<double> margin_v;
    bool vmin_checked = false;
    bool vmin_passed = true;
    std::string return_pin_used;

    // Populated for sense/Kelvin pins.
    std::optional<double> sense_leg_mohm;
    std::optional<double> max_sense_mohm;
    double loaded_sense_offset_mv = 0.0;
    bool sense_resistance_checked = false;
    bool sense_resistance_passed = true;

    // Populated when a terminal joins several fitted pads with one number (Plan Item 324).
    int pad_count = 1;
    std::vector<DcPadShare> pad_shares{};
};

struct TrackBranchAudit {
    std::string track_id;
    std::string net;
    int layer = 0;
    std::string layer_name;
    Vec2 start_um;
    Vec2 end_um;
    double width_um = 0.0;
    double length_um = 0.0;
    BranchKind branch_kind = BranchKind::Power;
    double carried_current_a = 0.0;
    double ampacity_a = 0.0;
    double voltage_drop_mv = 0.0;
    double linear_density_a_mm = 0.0;
    bool inside_pour = false;
    bool ampacity_passed = true;
    std::string reason;
};

struct ViaClusterAudit {
    int cluster_id = 0;
    std::string net;
    int top_layer = 0;
    int bot_layer = 0;
    std::string top_layer_name;
    std::string bot_layer_name;
    Vec2 centroid_um;
    int via_count = 0;
    std::vector<std::string> via_ids;
    BranchKind branch_kind = BranchKind::Power;
    double total_current_a = 0.0;
    double max_via_current_a = 0.0;
    double single_via_ampacity_a = 0.0;
    double cluster_ampacity_a = 0.0;
    bool ampacity_passed = true;
    std::string reason;
};

struct SeriesNeckFinding {
    NeckKind kind = NeckKind::SeriesTrackNeck;
    std::string net;
    int layer = 0;
    std::string layer_name;
    std::string element_id;
    std::string pour_a_id;
    std::string pour_b_id;
    Vec2 start_um;
    Vec2 end_um;
    double width_um = 0.0;
    double length_um = 0.0;
    double current_a = 0.0;
    double voltage_drop_mv = 0.0;
    double linear_density_a_mm = 0.0;
    std::string reason;
};

enum class VminFindingCode {
    KelvinSenseResistance,
    PinUndervoltage,
    PowerTrackAmpacity,
    SeriesPourNeck,
    ViaClusterAmpacity,
};

const char* vmin_finding_code_name(VminFindingCode code);

struct VminSignoffFinding {
    std::string code;
    std::string severity;  // "error" or "warning"
    std::string element;
    std::string message;
};

struct VminSignoffAssumptions {
    std::string disclaimer = kThermalDcDisclaimer;
    double ambient_c = 25.0;
    double max_solved_temp_c = 25.0;
    double via_wall_um = kDefaultViaWallUm;
    double grid_pitch_um = 250.0;
    double dx_um = 0.0;
    double dy_um = 0.0;
    double delta_t_c = kDefaultDeltaTC;
    double sense_current_threshold_a = kDefaultSenseCurrentThresholdA;
    double via_cluster_pitch_um = kDefaultViaClusterPitchUm;
    bool include_return_drop = false;
    std::string return_net;
    bool coupled_thermal = true;
    std::vector<std::string> layer_names;
    std::vector<double> layer_thickness_um;
    std::vector<std::string> layer_thickness_source;
    std::string multi_pad_terminal_assumption{};
};

struct VminCaseSignoffResult {
    bool ok = false;
    bool passed = false;
    std::string error;
    std::string name;
    std::string net;
    std::string disclaimer = kThermalDcDisclaimer;
    VminSignoffAssumptions assumptions;

    std::optional<double> v_source_nom_v;
    std::optional<double> v_source_min_v;
    double total_load_current_a = 0.0;
    double supply_drop_mv = 0.0;
    double return_drop_mv = 0.0;
    double worst_pin_v = 0.0;
    std::string worst_pin_id;

    std::vector<PinVminResult> pins;
    std::optional<DcPadResult> reference_terminal{};
    std::vector<DcPadResult> return_terminals{};
    std::vector<TrackBranchAudit> track_audits;
    std::vector<ViaClusterAudit> via_clusters;
    std::vector<ViaCurrentReport> via_currents;  // Supply net, then the optional return net.
    std::vector<SeriesNeckFinding> series_necks;
    std::vector<PinVoltageCheckResult> pin_voltage_checks;
    std::vector<VminSignoffFinding> findings;
    std::vector<ZeroOhmJumperResult> jumpers{};

    int power_track_failures = 0;
    int sense_tracks_exempt = 0;
    int via_cluster_failures = 0;
    int sense_via_clusters_exempt = 0;
    int vmin_failures = 0;
    int kelvin_sense_failures = 0;
    int series_neck_count = 0;
};

// Resolve per-reference minimum operating voltage (V) from cached part data for `pcb`.
std::map<std::string, double> resolve_part_vmin_map(
    const KiCadPcb& pcb,
    const PartDataCache& cache);

// Solve and audit one loaded power-rail V_min sign-off case.
// When `precomputed_supply_report` is provided (e.g. from `--dc-cases`), reuses its
// supply DC+thermal solution without re-solving the supply net.
VminCaseSignoffResult evaluate_vmin_signoff_case(
    const ThermalDcBoard& board,
    const VminCaseSpec& spec,
    const std::map<std::string, double>* part_vmin_by_ref = nullptr,
    const ThermalDcReport* precomputed_supply_report = nullptr);

// Deterministic locale-independent JSON serialization (schema_version = 1).
std::string format_vmin_signoff_json(const VminCaseSignoffResult& res);
std::string format_vmin_signoff_list_json(const std::vector<VminCaseSignoffResult>& results);

// Deterministic HTML fragment for one V_min sign-off case (strictly escaped).
std::string render_vmin_signoff_html(const VminCaseSignoffResult& res);

}  // namespace kr
