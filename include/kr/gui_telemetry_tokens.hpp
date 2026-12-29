// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_theme_custom.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace kr::gui_telemetry {

struct Accessibility {
    bool high_contrast = false;
    bool reduce_transparency = false;
    float text_scale = 1.0f;
};

struct Ink {
    GuiColor surface;
    GuiColor text;
};

struct TelemetryTokenSet {
    GuiThemePresetId preset = GuiThemePresetId::Dark;
    GuiColor canvas_void, vignette;
    GuiColor hud_glass, hud_solid;
    GuiColor text, parameter, measured, border;
    Ink pass, warn, hold, unassessed;
    float text_px = 12, numeral_px = 12, hero_px = 16;
    static constexpr bool tabular_nums = true;
};

// Use the same contrast slider, accent_secondary override and system selection
// as the desktop. Glass is for chrome only. Use hud_solid over design content.
TelemetryTokenSet resolve_tokens(const GuiAppearancePrefs& prefs, GuiThemeId system_theme,
                                 Accessibility access = {});
double relative_luminance(GuiColor opaque);
double contrast_ratio(GuiColor foreground, GuiColor opaque_background);

// Inferno for temperature (°C), Magma for IR drop (mV) or power density,
// Viridis/Cividis for |B|, |E| or |J|. Delta runs from blue (negative)
// through neutral zero to orange (positive). Keep the signed labels.
enum class Colormap { Inferno, Magma, Viridis, Cividis, DivergingDelta };
using Ramp = std::array<GuiColor, 256>;
Ramp colormap_ramp(Colormap map);
bool strictly_increasing_luminance(const Ramp& ramp);

struct LegendStop {
    double value;
    GuiColor color;
    std::string label;
};

struct HorizontalLegend {
    Colormap map;
    std::string unit;
    std::array<LegendStop, 5> stops;  // Left to right, equally spaced.
    static constexpr const char* provenance = "SIMULATED";
};

// Delta expands to a symmetric range. Invalid or indistinguishable stops
// and missing units raise std::invalid_argument.
HorizontalLegend make_legend(Colormap map, double minimum, double maximum, std::string unit);

enum class Status { Pass, Warn, Hold, Unassessed, Running, Signed, Stale, Fail };
struct StatusRow {
    std::string label;
    Status status = Status::Unassessed;
};

struct MetricRow {
    StatusRow heading;
    std::string readout;
};

MetricRow metric_row(StatusRow heading, double value, double limit, const std::string& unit,
                     unsigned decimals = 1);

std::string render_metric_row_html(const MetricRow& row);

struct KpiTile {
    std::string label;
    std::string readout;
    float content_width = 0;  // Wider of the two measured lines.
};

struct Bounds {
    float x, y, width, height;
};

// Supply actual unwrapped label/readout widths at text_px/hero_px. The
// returned extents include padding. Stack when necessary and allow scrolling
// to the returned width if even one unbroken line exceeds the viewport.
std::array<Bounds, 2> layout_kpis(const TelemetryTokenSet& tokens, float viewport_width,
                                  const std::array<KpiTile, 2>& tiles);

struct PromptStudioHud {
    std::vector<StatusRow> stages;
    std::uint32_t bom_parts = 0;
    std::uint32_t verified_pinouts = 0;
    std::vector<StatusRow> gates;
    bool review_hold = true;  // Independent of the automated checks.
};

struct VerificationSummary {
    std::size_t passed;
    std::string coverage;
    bool auto_verified;
    bool review_hold;
};

// Incomplete or missing evidence always holds review. A complete pass never
// clears a hold set by the caller. Zero parts means coverage is unknown.
VerificationSummary summarize(const PromptStudioHud& hud);

// Serve the stylesheet separately. User labels only appear as text nodes.
std::string render_css_custom_properties(const TelemetryTokenSet& tokens);
std::string render_prompt_studio_hud_html(const PromptStudioHud& hud);
std::string to_json(const TelemetryTokenSet& tokens, const PromptStudioHud& hud,
                    const std::vector<HorizontalLegend>& legends = {});

}  // namespace kr::gui_telemetry
