// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Coupled steady-state DC IR-drop & multi-layer thermal copper solver plus
// exact max-flow / min-cut copper cross-section bottleneck analyzer
// (Plan Item 45, PR 1 of 2).
//
// Conventions:
//  * All spatial coordinates and thicknesses are in micrometres (um) unless
//    explicitly suffixed with _mm, _mm2, _m, or _m2.
//  * Currents are in Amperes (A), voltages in Volts (V), powers in Watts (W),
//    temperatures in degrees Celsius (C), and current densities in A/mm^2.
//  * Every report explicitly carries kThermalDcDisclaimer
//    ("simulation, not validated against a measurement") together with the
//    exact film coefficient, ambient temperature, layer copper thicknesses,
//    and via barrel plating thickness used.
//  * All linear solves (Jacobi or multigrid PCG) and flow
//    solves (Dinic's max-flow with fixed-point int64_t capacities) execute
//    in strict deterministic index order with no floating-point contraction
//    dependence, producing byte-identical outputs across runs and thread counts.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "kr/current_sizing.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/operating_power.hpp"
#include "kr/thermal_airflow.hpp"
#include "kr/thermal_contacts.hpp"

namespace kr {

// Mandatory non-validation disclaimer required on every report (Plan Item 45 / Decision 39).
inline constexpr const char* kThermalDcDisclaimer =
    "simulation, not validated against a measurement";

// Mandatory assumption statement when a DC terminal joins several pads with one number (Plan Item 324).
inline constexpr const char* kMultiPadIdealLinkAssumption =
    "An ideal zero-resistance link inside the part connects all fitted pads of a multi-pad terminal.";

// ---------------------------------------------------------------------------
// Cited primary-source material constants
// ---------------------------------------------------------------------------

struct MaterialConstantRef {
    std::string name;
    double value = 0.0;
    std::string unit;
    std::string source;
    std::string note;
};

struct ThermalDcMaterials {
    // Annealed copper electrical conductivity at 20 C:
    // IEC 60028 (1925) International Annealed Copper Standard (100% IACS = 5.80e7 S/m,
    // equivalently rho_20 = 1.7241379e-8 ohm*m).
    double copper_sigma_20c_s_m = 5.80e7;

    // Annealed copper temperature coefficient of electrical resistivity at 20 C:
    // IEC 60028 / NIST Handbook 100: alpha_20 = 0.00393 /C.
    double copper_alpha_per_c = 0.00393;

    // Copper thermal conductivity:
    // CRC Handbook / Incropera & DeWitt (pure Cu 401 W/(m*K) at 300 K;
    // electrodeposited PCB copper 385-401 W/(m*K)). Default 398.0 W/(m*K).
    double copper_k_w_mk = 398.0;

    // FR-4 epoxy-glass laminate through-plane thermal conductivity:
    // JEDEC JESD51-7 / IPC-2152 / Azar & Graebner (typical range 0.25-0.30 W/(m*K)).
    double fr4_k_through_w_mk = 0.29;

    // FR-4 epoxy-glass laminate in-plane thermal conductivity:
    // JEDEC JESD51-7 / Azar & Graebner (woven E-glass in-plane ~0.8 W/(m*K)).
    double fr4_k_inplane_w_mk = 0.80;

    // Via barrel copper plating wall thickness:
    // IPC-6012 Class 2/3 plated-through-hole copper barrel wall (default 25 um).
    double via_plating_um = 25.0;

    // Pessimistic natural-convection outer-face film coefficient in still air:
    // Incropera & DeWitt / JEDEC JESD51-2 horizontal natural convection in still air
    // (typical 5-15 W/(m^2*K); pessimistic configurable default 10.0 W/(m^2*K) per face).
    double film_coeff_w_m2k = 10.0;
    std::optional<double> film_coeff_top_w_m2k;
    std::optional<double> film_coeff_bot_w_m2k;

    // Nominal still-air ambient temperature (JEDEC JESD51-2 / IPC-2152).
    double ambient_c = 25.0;

    double effective_film_top() const {
        return film_coeff_top_w_m2k.value_or(film_coeff_w_m2k);
    }
    double effective_film_bot() const {
        return film_coeff_bot_w_m2k.value_or(film_coeff_w_m2k);
    }

    // Temperature-dependent copper electrical conductivity:
    // sigma(T) = sigma_20 / (1 + alpha * (T - 20)).
    double copper_sigma_at(double temp_c) const;
    double copper_resistivity_at(double temp_c) const;

    // Exact hollow cylindrical plated via barrel cross-section in mm^2:
    // pi * (d_drill - t_plate) * t_plate (clamped to solid cylinder pi/4 * d_drill^2 if 2*t_plate >= d_drill).
    static double via_barrel_area_mm2(double drill_um, double plating_um);
};

// Return the full cited primary-source material table for the active parameters.
std::vector<MaterialConstantRef> cited_material_table(const ThermalDcMaterials& mat = {});

// ---------------------------------------------------------------------------
// Stackup & board geometry model
// ---------------------------------------------------------------------------

struct ThermalDcStackup {
    std::vector<std::string> layer_names;
    std::vector<double> layer_thickness_um;
    std::vector<double> dielectric_um;  // size = max(0, L - 1): dielectric between layer l and l+1
    std::vector<ThicknessSource> layer_thickness_source;
    // Optional FR-4 substrate thickness (um) for a 1-layer board. Default 0.0 models a
    // standalone conducting copper sheet for exact closed-form single-layer verification.
    double single_layer_substrate_um = 0.0;

    int num_layers() const { return static_cast<int>(layer_thickness_um.size()); }

    static ThermalDcStackup make_uniform(
        int num_layers,
        double copper_um = 35.0,
        double dielectric_each_um = 1600.0);

    static ThermalDcStackup from_kicad_stackup(
        const KiCadStackup& stackup,
        const std::vector<std::string>& layer_order = {});
};

struct PadRef {
    std::string ref;
    std::string pin;
};

struct CopperTrack {
    std::string net;
    int layer = 0;
    Vec2 start_um;
    Vec2 end_um;
    double width_um = 0.0;
    std::string id;
};

struct CopperPour {
    std::string net;
    int layer = 0;
    std::vector<Vec2> outline_um;
    std::vector<std::vector<Vec2>> holes_um;
    std::string id;
    // Optional copper masks for a comparison of two pours on the same solver grid.
    std::vector<Shape> exclusions{};
};

// Match explicit KiCad pad numbers or pin functions. Never infer a pad from size.
bool is_exposed_thermal_pad(const KiCadPad& pad);

struct CopperPad {
    std::string net;
    std::string ref;
    std::string pin;
    int layer = 0;
    // Optional multi-layer span [top_layer, bot_layer] for through-hole / multi-layer pads.
    // When top_layer < 0 or bot_layer < top_layer, the pad lives only on `layer`.
    int top_layer = -1;
    int bot_layer = -1;
    Shape shape_um;
    Vec2 center_um;
    double drill_um = 0.0;
    double plating_um = -1.0;  // <= 0 uses materials.via_plating_um
    std::string id;
    bool soldered_lead = false;
    double soldered_lead_conductance_s = 50.0;
    double soldered_lead_thermal_k_w_mk = 50.0;
    bool exposed = false;
    bool fitted = true;
};

struct CopperVia {
    std::string net;
    Vec2 pos_um;
    double drill_um = 300.0;
    double diameter_um = 600.0;
    int top_layer = 0;
    int bot_layer = 1;
    double plating_um = -1.0;  // <= 0 uses materials.via_plating_um
    std::string id;
    std::string via_type = "through";  // "through", "blind", "buried", "micro"
    bool filled = false;
    bool capped = false;
    double bore_fill_k_w_mk = 0.0;
    double bore_fill_sigma_s_m = 0.0;
};

// Only a positive junction-to-board resistance enables the pad model.
// Without a junction-to-case resistance the case path is closed.
struct PackageThermalData {
    std::optional<double> theta_jb_c_per_w;
    std::optional<double> theta_jc_c_per_w;
    std::optional<double> t_j_max_c;
    std::vector<std::string> exposed_pins;

    bool valid() const;
};

struct PartHeatSource {
    std::string ref;
    int layer = 0;
    // For a direct heat load, use the overlap area on each active cell.
    Box footprint_um;
    double power_w = 0.0;
    PackageThermalData package{};
    std::string uuid{};
};

struct NetPadCurrent {
    std::string net;
    std::string ref;
    std::string pin;
    // Positive = current entering copper (source); negative = current leaving copper (sink).
    double current_a = 0.0;
    // Optional Dirichlet reference voltage (V) at this pad.
    std::optional<double> fixed_voltage_v;
};

struct FixedTempBoundary {
    // Copper layer index, or -1 to clamp all layers inside `region_um`.
    int layer = -1;
    Box region_um;
    double temp_c = 25.0;
};

// Put the two separate copper islands on the same analysis net.
// Supply the maximum resistance and the continuous current rating.
struct ZeroOhmJumper {
    std::string ref, pin_a, pin_b;
    double resistance_mohm{}, rated_a{};
};

struct ZeroOhmJumperResult {
    ZeroOhmJumper part;
    std::string net;
    double drop_v{}, current_a{}, loss_w{};
    bool over_current{};
};

std::string format_jumpers_json(const std::vector<ZeroOhmJumperResult>& rows);

struct ThermalDcBoard {
    Box domain_um;
    ThermalDcStackup stackup;
    ThermalDcMaterials materials;
    std::vector<CopperTrack> tracks;
    std::vector<CopperPour> pours;
    std::vector<CopperPad> pads;
    std::vector<CopperVia> vias;
    std::vector<PartHeatSource> heat_sources;
    std::vector<NetPadCurrent> pad_currents;
    std::vector<FixedTempBoundary> fixed_temps;

    // Optional thermal mask. No heat crosses the edges of the board or a cutout.
    std::vector<Vec2> thermal_outline_um;
    std::vector<std::vector<Vec2>> thermal_cutouts_um;

    // Preserve the inputs when a named case changes the operating point.
    std::map<std::string, PowerInputs> load_inputs;
    std::vector<ZeroOhmJumper> jumpers{};

    // Build copper geometry and physical stackup directly from a parsed KiCadPcb.
    static ThermalDcBoard from_kicad_pcb(const KiCadPcb& pcb);
};

// ---------------------------------------------------------------------------
// Solver options
// ---------------------------------------------------------------------------

enum class BoardOrientation { Vertical, TopUp, TopDown };

struct NaturalSurfaceLoss {
    BoardOrientation orientation = BoardOrientation::Vertical;
    double emissivity = 0.9;  // Both faces see surroundings at ambient temperature.
    double initial_rise_c = 0.0;  // Start the iteration here on both faces.
    double air_speed_m_s = 0.0;  // Zero reproduces still-air item 153 bit for bit.
    double air_angle_deg = 0.0;  // 0 deg = +X, 90 deg = +Y, arbitrary flow angle.
    double air_channel_height_m = kDefaultAirChannelHeightM;  // Capture height per face (m).
    ForcedAirConvectionMode convection_mode = ForcedAirConvectionMode::MixedWithNatural;
};

struct SurfaceFilm {
    double temperature_c = 0.0;
    double convection_w_m2k = 0.0;
    double radiation_w_m2k = 0.0;

    double total_w_m2k() const { return convection_w_m2k + radiation_w_m2k; }
};

struct SurfaceLossReport {
    NaturalSurfaceLoss model;
    double length_m = 0.0;
    SurfaceFilm top;
    SurfaceFilm bottom;
    int rounds = 0;
    double residual_c = 0.0;

    std::string to_json() const;
};

// Each edit starts from the original board. Vias and fill have no electrical net.
struct ThermalViaArray {
    std::string ref;
    int columns = 1;
    int rows = 1;
    double drill_um = 300.0;
    double diameter_um = 600.0;
};

struct ThermalCopperFill {
    std::string layer;
    Box region_um;
};

struct ThermalCopperWeight {
    std::string layer;
    double oz_per_ft2 = 1.0;
};

struct ThermalPartLoad {
    std::string ref;
    double power_w = 0.0;
};

struct ThermalEdit {
    std::string name;
    std::variant<ThermalViaArray, ThermalCopperFill, ThermalCopperWeight, ThermalPartLoad> change;
};

struct StillAirScopeExclusion {
    std::string code;
    std::string ref;
    std::string reason;
};

struct StillAirScopeCheck {
    bool in_scope = true;
    std::vector<StillAirScopeExclusion> exclusions;

    std::string refusal_message() const;
};

struct ThermalDcOptions {
    double cell_size_um = 250.0;
    int max_cells_per_layer = 250000;
    bool auto_coarsen = false;

    // Deterministic Jacobi-PCG settings.
    int max_pcg_iters = 20000;
    double pcg_rtol = 1e-10;
    double pcg_atol = 1e-15;

    // Electro-thermal coupling loop settings.
    int max_coupling_iters = 16;
    double coupling_tol_c = 1e-4;

    // Kirchhoff current balance tolerance (A) per net and per connected component.
    double current_imbalance_tol_a = 1e-6;

    // IPC-2152 temperature-rise target (C) for bottleneck/report required-width estimates.
    double ipc2152_delta_t_c = 10.0;

    // Whether solve_coupled_thermal_dc also runs find_current_bottleneck per active net.
    bool compute_bottlenecks = true;
    // Collect the lateral map and require one common reference for all terminals.
    bool named_dc_case = false;
    bool audit_pth = false;  // Append pad barrels after the vias in the DC result.

    // These options leave the grid limit and the default Jacobi method intact.
    bool geometric_multigrid = false;
    bool project_diagonal_tracks = false;

    // Conducting FR-4 sub-layers inserted into dielectric plies thicker than
    // `dielectric_sublayer_threshold_um` (Plan Item 151).
    // 0 disables internal sheets and preserves exact one-step coupling.
    int max_dielectric_sublayers = 3;
    double dielectric_sublayer_threshold_um = 400.0;

    // Item 126 opt-in thermal/DC workflow and via-plating additions:
    bool model_soldered_pth_leads = false;
    double pth_soldered_lead_conductance_s = 50.0;
    double pth_barrel_plating_um = 25.0;
    bool model_via_kind_and_fill = false;
    bool check_grid_refinement = false;
    double grid_refinement_threshold_c = 1.0;
    // The solver checks this function before assembly and at each PCG iteration.
    std::function<bool()> cancelled = {};
    bool report_heat_paths = false;
    std::vector<ThermalEdit> thermal_edits;  // Also request the heat paths.

    // Leave this empty to use the fixed film coefficients.
    std::optional<NaturalSurfaceLoss> surface_loss;
    // Leave this empty to omit heatsink and chassis contacts (Plan Item 169).
    std::optional<ThermalContactsConfig> thermal_contacts;
    // Group rows by conductance. Select only one multigrid method.
    bool aggregation_multigrid = false;
    // Refuse boards outside documented still-air model limits by default (Plan Item 303).
    // Set true only for diagnostic or regression runs on excluded board classes.
    bool allow_out_of_scope_still_air = false;
};

// ---------------------------------------------------------------------------
// Structured solver results & reports
// ---------------------------------------------------------------------------

struct DielectricSublayerRef {
    int sublayers = 0;
    double disc_error_pct = 0.0;
    double plate_top_peak_error_pct = 0.0;
    double plate_bot_peak_error_pct = 0.0;
};

struct ThermalDcAssumptions {
    std::string disclaimer = kThermalDcDisclaimer;
    double film_coeff_w_m2k = 10.0;
    double film_coeff_top_w_m2k = 10.0;
    double film_coeff_bot_w_m2k = 10.0;
    double ambient_c = 25.0;
    double via_plating_um = 25.0;
    std::vector<std::string> layer_names;
    std::vector<double> layer_thickness_um;
    std::vector<double> dielectric_um;
    double cell_size_um = 0.0;
    double dx_um = 0.0;
    double dy_um = 0.0;
    int nx = 0;
    int ny = 0;
    int num_layers = 0;
    Box domain_um;
    int max_dielectric_sublayers = 0;
    double dielectric_sublayer_threshold_um = 400.0;
    std::vector<int> dielectric_sublayers;
    int total_thermal_sheets = 0;
    std::vector<DielectricSublayerRef> dielectric_sublayer_reference;
    std::string grid_pitch_disclosure;
    std::vector<std::string> nonstandard_assumptions;
    std::string multi_pad_terminal_assumption{};
    std::optional<SurfaceLossReport> surface_loss;
    std::optional<ForcedAirReport> forced_air;
    std::vector<StillAirScopeExclusion> still_air_exclusions;
};

struct DcPadShare {
    std::string id{};
    int layer = 0;
    int top_layer = -1;
    int bot_layer = -1;
    Vec2 center_um{};
    double current_a = 0.0;
    double voltage_v = 0.0;
};

struct DcPadResult {
    std::string ref;
    std::string pin;
    int layer = 0;
    Vec2 center_um;
    double current_a = 0.0;
    double voltage_v = 0.0;
    int pad_count = 1;
    std::vector<DcPadShare> pad_shares{};
};

struct ResolvedTerminalPads {
    bool ok = false;
    std::string error{};
    std::vector<std::size_t> pad_indices{};
};

// Resolve all fitted pads sharing `(ref, pin)` on `net_name` in canonical geometric order.
// Refuses when matching pads span different nets (naming the nets) or when an unfitted
// multi-pad terminal has no fitted part to link its pads.
ResolvedTerminalPads resolve_dc_terminal_pads(
    const ThermalDcBoard& board,
    std::string_view net_name,
    std::string_view ref,
    std::string_view pin);

struct DcViaResult {
    std::string id;
    Vec2 pos_um;
    double drill_um = 0.0;
    double diameter_um = 0.0;
    double plating_um = 0.0;
    int top_layer = 0;
    int bot_layer = 0;
    double current_a = 0.0;
    double current_density_a_mm2 = 0.0;
    double voltage_drop_v = 0.0;
    // Sum of the barrel resistance between adjacent copper layers, at the solved temperature.
    double barrel_resistance_ohm = 0.0;
    // One value for each pair of adjacent layers from top_layer to bot_layer.
    // Positive current flows toward bot_layer. Empty if the solver has no barrel for this via.
    // `current_a` is the largest magnitude in this list.
    std::vector<double> interval_current_a{};
    bool pth = false;
    bool copper_filled = false;
};

struct DcNetSolveResult {
    bool ok = false;
    std::string error;
    std::string net;
    std::string disclaimer = kThermalDcDisclaimer;
    ThermalDcAssumptions assumptions;

    double total_current_a = 0.0;
    double current_imbalance_a = 0.0;
    double min_voltage_v = 0.0;
    double max_voltage_v = 0.0;
    double delta_v_v = 0.0;
    double effective_resistance_ohm = 0.0;
    double total_joule_w = 0.0;

    double max_current_density_a_mm2 = 0.0;
    double max_linear_current_density_a_mm = 0.0;
    Vec2 max_j_pos_um;
    int max_j_layer = 0;
    bool max_j_in_via = false;

    int pcg_iters = 0;
    double pcg_rel_residual = 0.0;  // True norm of b - Ax relative to b.
    int multigrid_levels = 0;
    int active_cells = 0;

    std::vector<DcPadResult> pads;
    std::vector<DcViaResult> vias;
    std::vector<ZeroOhmJumperResult> jumpers{};
    bool pth_audited = false;
    // Full L * nx * ny grids indexed as (layer * ny + iy) * nx + ix.
    std::vector<std::uint8_t> cell_active;
    std::vector<double> cell_voltage_v;
    std::vector<double> cell_joule_w;
    // Only for named DC cases. These exclude vertical barrel current.
    std::vector<double> cell_linear_a_mm;
    std::vector<double> cell_copper_mm2;
};

// Rises are relative to the board ambient. Positive heat flows out of the junction.
struct PackageThermalResult {
    std::optional<double> junction_rise_c;
    std::optional<double> case_rise_c;
    std::optional<double> margin_used;
    double to_board_w = 0.0;
    double to_air_w = 0.0;
    bool exposed = false;

    std::string to_json() const;
};

struct ThermalSolveResult {
    // One entry per heat source, in input order. Grid fields contain board cells only.
    std::vector<PackageThermalResult> packages;
    double q_case_w = 0.0;
    bool ok = false;
    std::string error;
    std::string disclaimer = kThermalDcDisclaimer;
    ThermalDcAssumptions assumptions;

    double min_temp_c = 0.0;
    double max_temp_c = 0.0;
    double max_rise_c = 0.0;
    Vec2 hottest_pos_um;
    int hottest_layer = 0;

    double q_in_w = 0.0;
    double q_out_w = 0.0;
    double q_conv_top_w = 0.0;
    double q_conv_bot_w = 0.0;
    double q_rad_top_w = 0.0;
    double q_rad_bot_w = 0.0;
    double q_dirichlet_w = 0.0;
    double q_sink_w = 0.0;
    double energy_balance_rel_err = 0.0;
    std::optional<ThermalContactsReport> contacts_report;

    int pcg_iters = 0;
    double pcg_rel_residual = 0.0;  // True norm of b - Ax relative to b.
    int multigrid_levels = 0;

    // Full L * nx * ny grid indexed as (layer * ny + iy) * nx + ix.
    std::vector<double> cell_temp_c;
    std::vector<std::uint8_t> in_board;  // One plane. Empty for a rectangular domain.

    double temp_at(int layer, int ix, int iy) const;
    double sample_temp_c(int layer, Vec2 pos_um) const;
};

enum class BottleneckPrimitiveKind {
    Track,
    PourNeck,
    ThermalSpoke,
    ViaBarrel,
    PadExit,
    Unknown,
};

const char* bottleneck_primitive_kind_name(BottleneckPrimitiveKind kind);

struct BottleneckContributor {
    BottleneckPrimitiveKind kind = BottleneckPrimitiveKind::Unknown;
    std::string id;
    int layer = 0;
    int bot_layer = 0;
    Vec2 pos_um;
    double cross_section_mm2 = 0.0;
    double equivalent_width_um = 0.0;
};

struct BottleneckResult {
    bool ok = false;
    bool connected = false;
    std::string error;
    std::string net;
    std::string disclaimer = kThermalDcDisclaimer;
    ThermalDcAssumptions assumptions;

    double min_cross_section_mm2 = 0.0;
    double equivalent_width_um = 0.0;
    int bottleneck_layer = 0;
    Vec2 bottleneck_pos_um;
    BottleneckPrimitiveKind primary_kind = BottleneckPrimitiveKind::Unknown;

    double design_current_a = 0.0;
    double current_density_a_mm2 = 0.0;
    double estimated_ampacity_a = 0.0;
    double required_width_um = 0.0;
    double required_cross_section_mm2 = 0.0;

    std::vector<BottleneckContributor> contributors;
};

struct PartThermalSummary {
    std::string ref;
    int layer = 0;
    double power_w = 0.0;
    double avg_temp_c = 0.0;
    double max_temp_c = 0.0;
    double avg_rise_c = 0.0;
    double max_rise_c = 0.0;
    PackageThermalResult package{};
    std::string uuid{};
};

struct NetThermalDcSummary {
    std::string net;
    double current_a = 0.0;
    double max_current_density_a_mm2 = 0.0;
    double max_linear_current_density_a_mm = 0.0;
    Vec2 max_j_pos_um;
    int max_j_layer = 0;
    double voltage_drop_v = 0.0;
    double effective_resistance_ohm = 0.0;
    double total_joule_w = 0.0;
    double hottest_point_c = 0.0;
    Vec2 hottest_pos_um;
    int hottest_layer = 0;

    double min_cross_section_mm2 = 0.0;
    double equivalent_width_um = 0.0;
    double required_width_um = 0.0;
    double required_cross_section_mm2 = 0.0;
    double estimated_ampacity_a = 0.0;
    int bottleneck_layer = 0;
    Vec2 bottleneck_pos_um;
    std::optional<BottleneckResult> bottleneck;
};

struct PartHeatPaths {
    std::string ref;
    double power_w = 0.0;
    double lateral_w = 0.0;
    double laminate_w = 0.0;
    double barrel_w = 0.0;
    double face_w = 0.0;
    double fixed_w = 0.0;
};

struct PartRiseChange {
    std::string ref;
    double avg_delta_c = 0.0;
    double max_delta_c = 0.0;
};

struct ThermalScenario {
    std::string name;
    std::vector<PartRiseChange> parts;
};

// An analysis error leaves both tables empty. It does not change the base solve.
struct ThermalAnalysis {
    std::string error;
    std::vector<PartHeatPaths> paths;
    std::vector<ThermalScenario> scenarios;
    std::string to_json() const;
};

struct PartGridRefinementDelta {
    std::string ref;
    double coarse_max_temp_c = 0.0;
    double fine_max_temp_c = 0.0;
    double delta_max_temp_c = 0.0;
    double coarse_avg_temp_c = 0.0;
    double fine_avg_temp_c = 0.0;
    double delta_avg_temp_c = 0.0;
};

struct ThermalGridRefinementReport {
    bool performed = false;
    double coarse_cell_um = 0.0;
    double fine_cell_um = 0.0;
    double max_part_temp_delta_c = 0.0;
    std::string worst_part_ref;
    double max_board_temp_delta_c = 0.0;
    double grid_dependence_threshold_c = 1.0;
    bool grid_dependent = false;
    std::vector<PartGridRefinementDelta> parts;
    std::string note;
};

struct ThermalDcReport {
    bool ok = false;
    bool converged = false;
    std::string error;
    std::string disclaimer = kThermalDcDisclaimer;
    ThermalDcAssumptions assumptions;

    int max_pcg_iters = 0;
    int max_coupling_iters = 0;
    bool geometric_multigrid = false;
    bool project_diagonal_tracks = false;
    int coupling_iters = 0;
    double final_coupling_delta_c = 0.0;

    double q_in_w = 0.0;
    double q_parts_w = 0.0;
    double q_joule_w = 0.0;
    double q_out_w = 0.0;
    double energy_balance_rel_err = 0.0;

    double min_temp_c = 0.0;
    double max_temp_c = 0.0;
    double max_rise_c = 0.0;
    Vec2 hottest_pos_um;
    int hottest_layer = 0;

    std::vector<PartThermalSummary> parts;
    std::vector<NetThermalDcSummary> nets;
    std::vector<DcNetSolveResult> dc_results;
    ThermalSolveResult thermal_result;
    std::vector<MaterialConstantRef> materials;
    std::optional<ThermalGridRefinementReport> grid_refinement;
    std::optional<ThermalContactsReport> contacts_report;
    std::optional<ThermalAnalysis> analysis;
    bool aggregation_multigrid = false;

    // Locale-independent deterministic JSON report (std::locale::classic()).
    std::string to_json() const;
};

// ---------------------------------------------------------------------------
// Solver entry points
// ---------------------------------------------------------------------------

// Check whether a still-air natural-convection board stays inside the
// documented thermal model limits (Plan Item 303).
StillAirScopeCheck check_still_air_model_scope(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt);

// Solve steady-state DC IR drop, peak current density, and per-cell Joule heating
// for one net on `board`. Optional `cell_temp_c` supplies a full L*nx*ny temperature
// grid (C) for temperature-dependent copper conductivity sigma(T); when null, uses
// board.materials.ambient_c everywhere.
DcNetSolveResult solve_dc_net(
    const ThermalDcBoard& board,
    std::string_view net_name,
    const ThermalDcOptions& opt = {},
    const std::vector<double>* cell_temp_c = nullptr);

// Solve steady-state 3D multi-layer thermal conduction and outer-face heat loss
// across all layers of `board`. Optional `extra_cell_power_w` adds per-cell heat
// (e.g. Joule heating from DC solves) on top of `board.heat_sources`.
ThermalSolveResult solve_thermal_steady(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt = {},
    const std::vector<double>* extra_cell_power_w = nullptr);

// Iteratively couple DC IR-drop solves and 3D multi-layer thermal solves using
// sigma(T) = sigma_20 / (1 + alpha * (T - 20)) until convergence or max_coupling_iters.
ThermalDcReport solve_coupled_thermal_dc(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt = {});

// Exact max-flow / min-cut copper cross-section bottleneck analyzer (Dinic's algorithm)
// between `source_pads` and `load_pads` on `net_name`. Accounts for pad exits, tracks,
// filled pours, thermal spokes, via barrels, and all parallel current paths.
BottleneckResult find_current_bottleneck(
    const ThermalDcBoard& board,
    std::string_view net_name,
    const std::vector<PadRef>& source_pads,
    const std::vector<PadRef>& load_pads,
    double design_current_a = 0.0,
    const ThermalDcOptions& opt = {});

// ---------------------------------------------------------------------------
// Paired boundary-condition bracket (Plan Item 1125)
// ---------------------------------------------------------------------------

struct ThermalBracketPartRange {
    std::string ref;
    int layer = 0;
    Vec2 pos_um;
    double power_w = 0.0;
    double cool_avg_temp_c = 0.0;
    double cool_max_temp_c = 0.0;
    double hot_avg_temp_c = 0.0;
    double hot_max_temp_c = 0.0;

    double delta_max_temp_c() const { return hot_max_temp_c - cool_max_temp_c; }
    double delta_avg_temp_c() const { return hot_avg_temp_c - cool_avg_temp_c; }
};

struct ThermalBracketAssumptions {
    std::string disclaimer = kThermalDcDisclaimer;
    std::string scenario_name;
    double ambient_c = 25.0;
    double load_current_a = 0.0;
    double film_coeff_top_w_m2k = 10.0;
    double cool_film_coeff_bot_w_m2k = 10.0;
    double hot_film_coeff_bot_w_m2k = 0.0;
    bool heatsink_attached = false;
    std::string heatsink_note = "no heatsink";
};

struct ThermalBracketReport {
    bool ok = false;
    std::string error;
    std::string disclaimer = kThermalDcDisclaimer;
    ThermalBracketAssumptions assumptions;

    // Free-air underside (h_bot = h_top) vs insulated/table-resting underside (h_bot = 0.0).
    ThermalDcReport cool_end;
    ThermalDcReport hot_end;

    // Deterministic per-part temperature brackets sorted by hot_max_temp_c descending, ref ascending.
    std::vector<ThermalBracketPartRange> parts;

    // Locale-independent deterministic JSON summary.
    std::string to_json() const;
};

// Evaluate both underside convection extremes (cool end: h_bot = h_top; hot end: h_bot = 0.0)
// without changing single-case solver defaults. Deterministic across runs and thread counts.
ThermalBracketReport solve_thermal_boundary_bracket(
    const ThermalDcBoard& board,
    const ThermalDcOptions& opt = {},
    double load_current_a = 0.0,
    std::string scenario_name = {});

}  // namespace kr
