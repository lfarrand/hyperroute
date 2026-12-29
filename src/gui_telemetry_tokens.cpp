// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_telemetry_tokens.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace kr::gui_telemetry {
namespace {

GuiColor mix(GuiColor from, GuiColor to, float weight) {
    return {std::lerp(from.r, to.r, weight), std::lerp(from.g, to.g, weight),
            std::lerp(from.b, to.b, weight)};
}

// Test the same rounded sRGB values sent to clients. Move only as far
// towards the chosen pole as needed, preserving the original hue.
GuiColor boost(GuiColor color, GuiColor pole, GuiColor against, double minimum) {
    for (int i = 0; i <= 64; ++i) {
        const auto rgb = mix(color, pole, i / 64.0f);
        auto byte = [](float v) { return static_cast<std::uint8_t>(std::lround(v * 255.0)); };
        const auto candidate = GuiColor::from_rgba8(byte(rgb.r), byte(rgb.g), byte(rgb.b));
        if (gui_contrast_ratio(candidate, against) >= minimum) return candidate;
    }
    throw std::invalid_argument("Unresolvable telemetry contrast");
}

void require_unit(const std::string& unit) {
    if (unit.find_first_not_of(" \t\r\n") == std::string::npos)
        throw std::invalid_argument("Missing telemetry unit");
}

std::string number(double value, int decimals = -1) {
    if (!std::isfinite(value)) throw std::invalid_argument("Non-finite telemetry value");
    char buf[384];  // Sign, 309 integral digits, decimal point and up to nine decimals.
    const double normalized = value == 0 ? 0 : value;
    const auto end = decimals < 0 ? std::to_chars(buf, buf + sizeof buf, normalized)
                                  : std::to_chars(buf, buf + sizeof buf, normalized,
                                                  std::chars_format::fixed, decimals);
    return {buf, end.ptr};
}

}  // namespace

double relative_luminance(GuiColor opaque) {
    return gui_wcag_relative_luminance(opaque);
}

double contrast_ratio(GuiColor foreground, GuiColor opaque_background) {
    return gui_wcag_contrast_ratio(foreground, opaque_background);
}

TelemetryTokenSet resolve_tokens(const GuiAppearancePrefs& prefs, GuiThemeId system_theme,
                                 Accessibility access) {
    std::string error;
    if (!gui_validate_appearance_prefs(prefs, error)) throw std::invalid_argument(error);
    if (!std::isfinite(access.text_scale)) throw std::invalid_argument("Invalid text scale");
    const auto theme = gui_resolve_appearance(prefs, system_theme, {});
    const auto& base = theme.tokens;
    const GuiColor black{}, white{1, 1, 1};
    const auto paper = theme.is_dark ? black : white;
    const auto ink = theme.is_dark ? white : black;
    const double target = access.high_contrast ? 10.0 : 7.0;
    auto surface = [&](GuiColor c) { return boost(c, paper, ink, target + 1); };

    TelemetryTokenSet t{};
    t.preset = theme.base_preset;
    t.canvas_void = surface(base.canvas_bg);
    t.vignette = surface(mix(base.sidebar_bg, paper, 0.4f));
    t.hud_solid = surface(base.card_bg);
    t.hud_glass = t.hud_solid;
    if (!access.high_contrast && !access.reduce_transparency) t.hud_glass.a = 235.0f / 255;

    // A channel-wise bound covers the entire vignette and every composite
    // between either endpoint and the opaque dock, even with custom colors.
    const auto worst = [&](float a, float b, float c) {
        return theme.is_dark ? std::max({a, b, c}) : std::min({a, b, c});
    };
    const auto& a = t.canvas_void;
    const auto& b = t.vignette;
    const auto& c = t.hud_solid;
    const GuiColor backdrop{worst(a.r, b.r, c.r), worst(a.g, b.g, c.g), worst(a.b, b.b, c.b)};
    t.text = boost(base.text_primary, ink, backdrop, target);
    auto accent = base.accent_secondary;
    if (!theme.is_custom && !(accent.r > accent.g && accent.g > accent.b))
        accent = gui_theme_tokens(base.id).accent_secondary;
    t.parameter = boost(accent, ink, backdrop, 4.5);
    t.measured = boost(GuiColor::from_hex(theme.is_dark ? "#45E2F2" : "#006878"), ink, backdrop, target);
    t.border = boost(base.border_strong, ink, backdrop, access.high_contrast ? 4.5 : 3.0);
    auto pill = [&](GuiColor bg, GuiColor fg) {
        const auto solid = surface(bg);
        // The text color also draws the outline against the dock.
        const auto against = contrast_ratio(ink, solid) < contrast_ratio(ink, t.hud_solid)
                                 ? solid : t.hud_solid;
        return Ink{solid, boost(fg, ink, against, target)};
    };
    t.pass = pill(base.status_ok_bg, base.status_ok_fg);
    t.warn = pill(base.status_warn_bg, base.status_warn_fg);
    t.hold = pill(base.status_error_bg, base.status_error_fg);
    t.unassessed = pill(base.input_bg, base.text_secondary);
    const float scale = std::clamp(access.text_scale, 1.0f, 2.0f);
    t.text_px = std::max(12.0f, base.font_size_base) * scale;
    t.numeral_px = std::max(12.0f, base.font_size_mono) * scale;
    t.hero_px = std::max(16.0f, base.font_size_heading) * scale;
    return t;
}

namespace {

// sRGB calibration knots at indices 0, 16, ..., 240, 255 from the published
// data in matplotlib 3.10.0, lib/matplotlib/_cm_listed.py. Interpolate in
// integer RGB so desktop and browser legends have exactly the same bytes.
using Knots = std::array<unsigned, 17>;
constexpr Knots inferno{0x000004, 0x0b0724, 0x210c4a, 0x3d0965, 0x57106e, 0x71196e,
                        0x8a226a, 0xa32c61, 0xbc3754, 0xd24644, 0xe45a31, 0xf1731d,
                        0xf98e09, 0xfcac11, 0xf9cb35, 0xf2ea69, 0xfcffa4};
constexpr Knots magma{0x000004, 0x0a0822, 0x1d1147, 0x36106b, 0x51127c, 0x6a1c81,
                      0x832681, 0x9c2e7f, 0xb73779, 0xd0416f, 0xe75263, 0xf56b5c,
                      0xfc8961, 0xfea772, 0xfec488, 0xfde2a3, 0xfcfdbf};
constexpr Knots viridis{0x440154, 0x48186a, 0x472d7b, 0x424086, 0x3b528b, 0x33638d,
                        0x2c728e, 0x26828e, 0x21918c, 0x1fa088, 0x28ae80, 0x3fbc73,
                        0x5ec962, 0x84d44b, 0xaddc30, 0xd8e219, 0xfde725};
constexpr Knots cividis{0x00224e, 0x002e6a, 0x1a386f, 0x32436d, 0x434e6c, 0x535a6d,
                        0x61656f, 0x6f7073, 0x7d7c78, 0x8c8878, 0x9b9476, 0xaba072,
                        0xbcae6c, 0xcdbb63, 0xdec958, 0xf0d846, 0xfee838};

GuiColor interpolate(unsigned a, unsigned b, unsigned i, unsigned n) {
    auto channel = [&](unsigned shift) {
        const auto x = (a >> shift) & 255u;
        const auto y = (b >> shift) & 255u;
        return static_cast<std::uint8_t>((x * (n - i) + y * i + n / 2) / n);
    };
    return GuiColor::from_rgba8(channel(16), channel(8), channel(0));
}

}  // namespace

Ramp colormap_ramp(Colormap map) {
    Ramp ramp;
    if (map == Colormap::DivergingDelta) {
        // Both center samples are neutral so interpolation at 0.5 is neutral.
        for (unsigned i = 0; i < 128; ++i) {
            ramp[i] = interpolate(0x174780, 0xf3f3f3, i, 127);
            ramp[255 - i] = interpolate(0x923900, 0xf3f3f3, i, 127);
        }
        return ramp;
    }

    constexpr std::array palettes{inferno, magma, viridis, cividis};
    const auto& knots = palettes.at(static_cast<std::size_t>(map));
    for (unsigned i = 0; i < ramp.size(); ++i) {
        const auto k = i / 16;
        auto color = interpolate(knots[k], knots[k + 1], i % 16, k == 15 ? 15 : 16);
        // Rounding creates a few flat or inverted pairs. One blue code
        // point restores strict ordering for the calibrated maps.
        if (i && relative_luminance(color) <= relative_luminance(ramp[i - 1]))
            color.b += 1.0f / 255;
        ramp[i] = color;
    }
    return ramp;
}

bool strictly_increasing_luminance(const Ramp& ramp) {
    for (std::size_t i = 1; i < ramp.size(); ++i)
        if (!(relative_luminance(ramp[i]) > relative_luminance(ramp[i - 1]))) return false;
    return true;
}

HorizontalLegend make_legend(Colormap map, double minimum, double maximum, std::string unit) {
    require_unit(unit);
    if (!std::isfinite(minimum) || !std::isfinite(maximum) || minimum >= maximum)
        throw std::invalid_argument("Invalid legend range");
    if (map == Colormap::DivergingDelta) {
        maximum = std::max(std::abs(minimum), std::abs(maximum));
        minimum = -maximum;
    }
    // Avoid floating-point noise in labels, but retain full precision for
    // narrow ranges where rounding could collapse adjacent ticks.
    const bool narrow = maximum - minimum < 0.0001 * std::max(std::abs(minimum), std::abs(maximum));
    const auto ramp = colormap_ramp(map);
    HorizontalLegend legend{map, std::move(unit), {}};
    for (std::size_t i = 0; i < legend.stops.size(); ++i) {
        const auto value = std::lerp(minimum, maximum, i / 4.0);
        if (i && value <= legend.stops[i - 1].value)
            throw std::invalid_argument("Indistinguishable legend stops");
        char label[32];
        const auto end = std::to_chars(label, label + sizeof label, value, std::chars_format::general, 6);
        const auto text = narrow ? number(value) : std::string(label, end.ptr);
        legend.stops[i] = {value, ramp[(255 * i + 2) / 4], text + " " + legend.unit};
    }
    return legend;
}

MetricRow metric_row(StatusRow heading, double value, double limit, const std::string& unit,
                     unsigned decimals) {
    require_unit(unit);
    if (decimals > 9) throw std::invalid_argument("Invalid metric precision");
    return {std::move(heading), number(value, decimals) + " / " + number(limit, decimals) + " " + unit};
}

std::array<Bounds, 2> layout_kpis(const TelemetryTokenSet& tokens, float viewport_width,
                                  const std::array<KpiTile, 2>& tiles) {
    constexpr float gap = 8, padding = 12;
    const float height = 2 * padding + std::ceil(1.4f * tokens.text_px) + std::ceil(1.4f * tokens.hero_px);
    for (float width : {viewport_width, tiles[0].content_width, tiles[1].content_width})
        if (!std::isfinite(width) || width < 0) throw std::invalid_argument("Invalid KPI width");
    const float left = std::ceil(tiles[0].content_width) + 2 * padding;
    const float right = std::ceil(tiles[1].content_width) + 2 * padding;
    if (left + gap + right > viewport_width)
        return {{{0, 0, std::max(viewport_width, left), height},
                 {0, height + gap, std::max(viewport_width, right), height}}};
    const float first = std::clamp(std::floor((viewport_width - gap) / 2), left, viewport_width - gap - right);
    return {{{0, 0, first, height}, {first + gap, 0, viewport_width - first - gap, height}}};
}

VerificationSummary summarize(const PromptStudioHud& hud) {
    if (hud.verified_pinouts > hud.bom_parts) throw std::invalid_argument("Pinout count exceeds BOM");
    auto pass = [](const StatusRow& row) {
        return row.status == Status::Pass || row.status == Status::Signed;
    };
    const auto passed = static_cast<std::size_t>(std::count_if(hud.gates.begin(), hud.gates.end(), pass));
    // Round down so incomplete coverage cannot be reported as 100%.
    const auto coverage = hud.bom_parts ? std::to_string(100ULL * hud.verified_pinouts / hud.bom_parts) + "%"
                                        : "UNASSESSED";
    const bool verified = hud.bom_parts > 0 && hud.verified_pinouts == hud.bom_parts &&
                          !hud.stages.empty() && std::all_of(hud.stages.begin(), hud.stages.end(), pass) &&
                          !hud.gates.empty() && passed == hud.gates.size();
    return {passed, coverage, verified, hud.review_hold || !verified};
}

namespace {

struct Pill {
    const char* role;
    const char* label;
};

Pill pill_for(Status status) {
    constexpr std::array pills{Pill{"pass", "PASS"}, Pill{"warn", "WARN"}, Pill{"hold", "HOLD"},
                               Pill{"unassessed", "UNASSESSED"}, Pill{"unassessed", "RUNNING"},
                               Pill{"pass", "SIGNED"}, Pill{"warn", "STALE"}, Pill{"hold", "FAIL"}};
    return pills.at(static_cast<std::size_t>(status));
}

std::string pill_html(Pill p) {
    return std::string("<span class=\"pill ") + p.role +
           "\"><span aria-hidden=\"true\">&#9679;</span> " + p.label + "</span>";
}

// Use one set of names and byte values for the stylesheet and JSON.
auto colors(const TelemetryTokenSet& t) {
    using Color = std::pair<const char*, GuiColor>;
    return std::array{Color{"canvas-void", t.canvas_void}, Color{"vignette", t.vignette},
                      Color{"hud-solid", t.hud_solid}, Color{"hud-glass", t.hud_glass},
                      Color{"text", t.text}, Color{"parameter", t.parameter},
                      Color{"measured", t.measured}, Color{"border", t.border},
                      Color{"pass", t.pass.surface}, Color{"pass-text", t.pass.text},
                      Color{"warn", t.warn.surface}, Color{"warn-text", t.warn.text},
                      Color{"hold", t.hold.surface}, Color{"hold-text", t.hold.text},
                      Color{"unassessed", t.unassessed.surface}, Color{"unassessed-text", t.unassessed.text}};
}

std::string rgba(GuiColor color) {
    auto hex = color.hex();
    if (color.a < 1) {
        constexpr char digits[] = "0123456789ABCDEF";
        const auto alpha = std::lround(std::clamp(color.a, 0.0f, 1.0f) * 255.0);
        hex += digits[alpha >> 4];
        hex += digits[alpha & 15];
    }
    return hex;
}

std::string html_text(const std::string& text) {
    std::string out;
    for (char ch : text) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            case '=': out += "&#61;"; break;
            case ':': out += "&#58;"; break;
            default: out += ch;
        }
    }
    return out;
}

std::string json_string(const std::string& text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char ch : text) {
        if (ch < 32 || ch == '<' || ch == '>' || ch == '&') {
            out += "\\u00";
            out += hex[ch >> 4];
            out += hex[ch & 15];
        } else {
            if (ch == '"' || ch == '\\') out += '\\';
            out += static_cast<char>(ch);
        }
    }
    return out + '"';
}

}  // namespace

std::string render_css_custom_properties(const TelemetryTokenSet& t) {
    std::string css = ".kr-hud{\n";
    for (const auto& [name, color] : colors(t)) css += std::string("--kr-") + name + ":" + rgba(color) + ";\n";
    css += "--kr-text-size:" + number(t.text_px) + "px;--kr-numeral-size:" + number(t.numeral_px) +
           "px;--kr-hero-size:" + number(t.hero_px) + "px;\n";
    css += R"CSS(background:var(--kr-hud-solid);color:var(--kr-text);border:1px solid var(--kr-border);
font:var(--kr-text-size)/1.4 system-ui,sans-serif;font-variant-numeric: tabular-nums;
padding:16px;overflow-wrap:anywhere;min-width:0}
.kr-hud ol,.kr-hud ul{margin:8px 0;padding:0;list-style:none}
.kr-hud li,.kr-hud p{display:flex;flex-wrap:wrap;gap:4px 12px;justify-content:space-between;margin:4px 0}
.kr-hud .metric b{display:block}
.kr-hud b{color:var(--kr-measured);font-size:var(--kr-numeral-size);text-align:right}
.kr-hud .pill{border-radius:1em;padding:0 8px;border:1px solid currentColor}
.kr-hud .pass{background:var(--kr-pass);color:var(--kr-pass-text)}
.kr-hud .warn{background:var(--kr-warn);color:var(--kr-warn-text)}
.kr-hud .hold{background:var(--kr-hold);color:var(--kr-hold-text)}
.kr-hud .unassessed{background:var(--kr-unassessed);color:var(--kr-unassessed-text)}
@media (prefers-reduced-transparency:reduce){.kr-hud{--kr-hud-glass:var(--kr-hud-solid)}}
@media (prefers-contrast:more),(forced-colors:active){
.kr-hud,.kr-hud .pill,.kr-hud b{background:Canvas;color:CanvasText;border-color:CanvasText}}
)CSS";
    return css;
}

std::string render_metric_row_html(const MetricRow& row) {
    return "<div class=\"metric\"><p><span>" + html_text(row.heading.label) + "</span>" +
           pill_html(pill_for(row.heading.status)) + "</p><b>" + html_text(row.readout) + "</b></div>";
}

std::string render_prompt_studio_hud_html(const PromptStudioHud& hud) {
    const auto summary = summarize(hud);
    std::string html = R"(<aside class="kr-hud" aria-label="Live verification"><div role="status" aria-live="polite">)";
    html += "<p>";
    if (summary.auto_verified) html += pill_html({"pass", "AUTO-VERIFIED"});
    if (summary.review_hold) html += pill_html({"hold", "REVIEW HOLD"});
    html += "</p>";
    auto rows = [&](const auto& list) {
        for (const auto& row : list) {
            html += "<li><span>" + html_text(row.label) + "</span>";
            html += pill_html(pill_for(row.status));
            html += "</li>";
        }
    };
    html += "<ol aria-label=\"Pipeline\">";
    rows(hud.stages);
    html += "</ol><p>BOM parts <b>" + std::to_string(hud.bom_parts) + "</b></p><p>Verified pinouts <b>" +
            summary.coverage + "</b></p><p>Checks <b>" + std::to_string(summary.passed) + " / " +
            std::to_string(hud.gates.size()) + " GATES</b></p><ul aria-label=\"Gate scorecard\">";
    rows(hud.gates);
    return html + "</ul></div></aside>";
}

std::string to_json(const TelemetryTokenSet& t, const PromptStudioHud& hud,
                    const std::vector<HorizontalLegend>& legends) {
    const auto summary = summarize(hud);
    std::string json = "{\"schema_version\":1,\"preset\":" + json_string(gui_theme_preset_key(t.preset)) +
                       ",\"text_px\":" + number(t.text_px) + ",\"numeral_px\":" + number(t.numeral_px) +
                       ",\"hero_px\":" + number(t.hero_px) + ",\"tabular_nums\":true,\"colors\":{";
    for (const auto& [name, color] : colors(t)) {
        if (json.back() != '{') json += ',';
        json += json_string(name) + ":" + json_string(rgba(color));
    }
    json += "},\"hud\":{\"bom_parts\":" + std::to_string(hud.bom_parts) +
            ",\"verified_pinouts\":" + std::to_string(hud.verified_pinouts) +
            ",\"coverage\":" + json_string(summary.coverage) + ",\"passed\":" + std::to_string(summary.passed);
    json += summary.auto_verified ? ",\"auto_verified\":true" : ",\"auto_verified\":false";
    json += summary.review_hold ? ",\"review_hold\":true" : ",\"review_hold\":false";
    auto rows = [&](const auto& list) {
        for (const auto& row : list) {
            if (json.back() != '[') json += ',';
            json += "{\"label\":" + json_string(row.label) + ",\"status\":" +
                    json_string(pill_for(row.status).label) + "}";
        }
    };
    json += ",\"stages\":[";
    rows(hud.stages);
    json += "],\"gates\":[";
    rows(hud.gates);
    json += "]},\"legends\":[";
    constexpr std::array names{"Inferno", "Magma", "Viridis", "Cividis", "DivergingDelta"};
    for (const auto& legend : legends) {
        if (json.back() != '[') json += ',';
        json += "{\"map\":" + json_string(names.at(static_cast<std::size_t>(legend.map))) +
                ",\"unit\":" + json_string(legend.unit) + ",\"provenance\":" + json_string(legend.provenance) +
                ",\"stops\":[";
        for (const auto& stop : legend.stops) {
            if (json.back() != '[') json += ',';
            json += "{\"value\":" + number(stop.value) + ",\"color\":" + json_string(stop.color.hex()) +
                    ",\"label\":" + json_string(stop.label) + "}";
        }
        json += "],\"ramp\":[";
        for (const auto& color : colormap_ramp(legend.map)) {
            if (json.back() != '[') json += ',';
            json += json_string(color.hex());
        }
        json += "]}";
    }
    return json + "]}";
}

}  // namespace kr::gui_telemetry
