// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Deterministic parametric IPC-7351B/C footprint generator (Plan Item 401).
//
// Rules:
//  * Internal geometry uses exact 1 nm signed 64-bit integers (1 mm = 1,000,000 nm).
//  * Output KiCad 10 .kicad_mod files use deterministic element order and UUIDv5.
//  * Coordinates use the KiCad footprint frame (+X right, +Y down, origin at package center).

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

inline constexpr std::int64_t kNmPerUm = 1000LL;
inline constexpr std::int64_t kNmPerMm = 1000000LL;

enum class IpcDensity {
    Least,    // IPC-7351 Level C (high density, least material)
    Nominal,  // IPC-7351 Level B (medium density, nominal)
    Most,     // IPC-7351 Level A (low density, most material)
};

enum class PackageFamily {
    Chip,
    Sot,
    Soic,
    Tssop,
    Qfp,
    Qfn,
    Bga,
    ThtRadial,
    ThtAxial,
    PinHeader,
};

enum class PolarityStyle {
    None,
    Pin1Only,
    PlusMinus,
    CathodeAnode,
};

// Dimension with symmetric plus/minus tolerance in nanometres.
struct DimTolNm {
    std::int64_t nominal_nm = 0;
    std::int64_t tol_nm = 0;

    std::int64_t min_nm() const { return nominal_nm - tol_nm; }
    std::int64_t max_nm() const { return nominal_nm + tol_nm; }
    std::int64_t range_nm() const { return 2 * tol_nm; }
};

struct FootprintSpec {
    PackageFamily family = PackageFamily::Chip;
    IpcDensity density = IpcDensity::Nominal;
    std::string name;
    std::string description;
    std::string tags;
    std::string reference_prefix;
    PolarityStyle polarity = PolarityStyle::None;

    // Package body dimensions (1 nm integer units).
    DimTolNm body_x_nm;
    DimTolNm body_y_nm;
    std::int64_t body_diameter_nm = 0;  // Circular body diameter for ThtRadial.
    std::int64_t body_height_nm = 0;    // Seated package height above PCB.

    // Lead and terminal geometry (1 nm integer units).
    DimTolNm lead_span_x_nm;
    DimTolNm lead_span_y_nm;
    DimTolNm lead_length_nm;
    DimTolNm lead_width_nm;
    DimTolNm tab_width_nm;              // Optional heatsink tab width (SOT-223 pin 4).
    DimTolNm tab_length_nm;             // Optional heatsink tab length (SOT-223 pin 4).
    std::int64_t pitch_nm = 0;
    std::int64_t pitch_y_nm = 0;        // Optional vertical pitch (defaults to pitch_nm).

    int pin_count = 2;
    int pins_x = 0;                     // QFP/QFN top/bottom pins, or BGA/PinHeader columns.
    int pins_y = 0;                     // QFP/QFN left/right pins, or BGA/PinHeader rows.
    bool dual_row_dfn = false;          // True for 2-sided DFN packages.

    // Optional exposed thermal pad (QFN, DFN, or TSSOP).
    std::int64_t ep_width_nm = 0;
    std::int64_t ep_length_nm = 0;
    std::string ep_pad_name;            // Empty defaults to pin_count + 1.
    double target_paste_ratio = 0.62;   // Target segmented paste ratio in [0.50, 0.75].

    // BGA ball diameter (1 nm integer units).
    std::int64_t ball_diameter_nm = 0;

    // Through-hole lead diameter (or rectangular pin diagonal) and spacing.
    std::int64_t lead_diameter_nm = 0;
    std::int64_t lead_spacing_nm = 0;

    // Process tolerances and fabrication rules (1 nm integer units).
    std::int64_t fab_tol_nm = 50000;
    std::int64_t place_tol_nm = 50000;
    std::int64_t solder_mask_margin_nm = 50000;
    std::int64_t min_mask_bridge_nm = 100000;
    std::int64_t solder_paste_margin_nm = -25000;
    std::int64_t silk_clearance_nm = 200000;
    std::int64_t silk_stroke_nm = 120000;
    std::int64_t fab_stroke_nm = 100000;
    std::int64_t courtyard_stroke_nm = 50000;
    std::int64_t courtyard_grid_nm = 0;  // 0 keeps exact 1 nm IPC courtyard excess.
};

struct FootprintPad {
    std::string number;
    std::string type;   // "smd" or "thru_hole"
    std::string shape;  // "roundrect", "rect", "circle"
    std::int64_t x_nm = 0;
    std::int64_t y_nm = 0;
    std::int64_t width_nm = 0;
    std::int64_t height_nm = 0;
    std::int64_t drill_nm = 0;
    double roundrect_rratio = 0.0;
    std::int64_t solder_mask_margin_nm = 0;
    std::int64_t solder_paste_margin_nm = 0;
    bool has_mask_margin = false;
    bool has_paste_margin = false;
    std::vector<std::string> layers;
    bool is_thermal_pad = false;
    bool is_paste_window = false;
};

struct FootprintLine {
    std::string layer;
    std::int64_t x0_nm = 0;
    std::int64_t y0_nm = 0;
    std::int64_t x1_nm = 0;
    std::int64_t y1_nm = 0;
    std::int64_t stroke_nm = 120000;
};

struct FootprintRect {
    std::string layer;
    std::int64_t x0_nm = 0;
    std::int64_t y0_nm = 0;
    std::int64_t x1_nm = 0;
    std::int64_t y1_nm = 0;
    std::int64_t stroke_nm = 100000;
    bool filled = false;
};

struct FootprintCircle {
    std::string layer;
    std::int64_t cx_nm = 0;
    std::int64_t cy_nm = 0;
    std::int64_t radius_nm = 0;
    std::int64_t stroke_nm = 120000;
    bool filled = false;
};

struct FootprintArc {
    std::string layer;
    std::int64_t x0_nm = 0;
    std::int64_t y0_nm = 0;
    std::int64_t xm_nm = 0;
    std::int64_t ym_nm = 0;
    std::int64_t x1_nm = 0;
    std::int64_t y1_nm = 0;
    std::int64_t stroke_nm = 120000;
};

struct FootprintPoly {
    std::string layer;
    std::vector<std::pair<std::int64_t, std::int64_t>> pts_nm;
    std::int64_t stroke_nm = 100000;
    bool filled = false;
};

struct FootprintText {
    std::string kind;   // "user"
    std::string text;
    std::string layer;
    std::int64_t x_nm = 0;
    std::int64_t y_nm = 0;
    std::int64_t size_nm = 1000000;
    std::int64_t thickness_nm = 150000;
};

struct FootprintMetrics {
    std::int64_t pad_width_nm = 0;
    std::int64_t pad_length_nm = 0;
    std::int64_t z_max_nm = 0;
    std::int64_t g_min_nm = 0;
    std::int64_t pad_center_span_nm = 0;
    std::int64_t drill_diameter_nm = 0;
    std::int64_t solder_mask_margin_nm = 0;
    std::int64_t solder_paste_margin_nm = 0;
    std::int64_t courtyard_excess_nm = 0;
    std::int64_t courtyard_min_x_nm = 0;
    std::int64_t courtyard_max_x_nm = 0;
    std::int64_t courtyard_min_y_nm = 0;
    std::int64_t courtyard_max_y_nm = 0;
    std::int64_t min_pad_gap_nm = 0;
    std::int64_t min_mask_bridge_nm = 0;
    std::int64_t min_silk_to_mask_clearance_nm = 0;
    bool has_thermal_pad = false;
    int paste_grid_rows = 0;
    int paste_grid_cols = 0;
    std::int64_t paste_window_width_nm = 0;
    std::int64_t paste_window_length_nm = 0;
    double thermal_paste_ratio = 0.0;
    bool has_pin1_or_polarity_marker = false;
    std::int64_t marker_x_nm = 0;
    std::int64_t marker_y_nm = 0;
};

struct GeneratedFootprint {
    FootprintSpec spec;
    std::string name;
    std::vector<FootprintPad> pads;
    std::vector<FootprintLine> lines;
    std::vector<FootprintRect> rects;
    std::vector<FootprintCircle> circles;
    std::vector<FootprintArc> arcs;
    std::vector<FootprintPoly> polys;
    std::vector<FootprintText> texts;
    FootprintMetrics metrics;
    std::string kicad_mod;
};

// Enum string helpers.
const char* ipc_density_name(IpcDensity density);
const char* ipc_density_code(IpcDensity density);
bool parse_ipc_density(std::string_view text, IpcDensity& out);

const char* package_family_name(PackageFamily family);
bool parse_package_family(std::string_view text, PackageFamily& out);

const char* polarity_style_name(PolarityStyle style);
bool parse_polarity_style(std::string_view text, PolarityStyle& out);

// Exact 1 nm integer formatter to KiCad millimetre decimal text.
std::string format_nm_as_mm(std::int64_t nm);

// Built-in standard package presets.
bool lookup_footprint_preset(std::string_view preset_name,
                             FootprintSpec& out,
                             IpcDensity density = IpcDensity::Nominal);
std::vector<std::string> list_footprint_presets();

// Strict RFC-8259 JSON specification parser and validator.
bool parse_footprint_spec_json(std::string_view json_text,
                               FootprintSpec& out,
                               std::string& error);
bool validate_footprint_spec(const FootprintSpec& spec, std::string& error);

// Generate a KiCad 10 .kicad_mod footprint and its analytical IPC-7351 metrics.
GeneratedFootprint generate_footprint(const FootprintSpec& spec, std::string_view model_path = {});

// Serialize footprint metrics as deterministic schema_version=1 JSON.
std::string footprint_metrics_json(const GeneratedFootprint& fp);

}  // namespace kr
