// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_hud_presets.hpp"

#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <locale>
#include <sstream>

namespace kr {
namespace {

using P = HudParameter;
constexpr std::string_view enclosures[]{"Bare PCB", "Ghost Enclosure"};
constexpr std::string_view scales[]{"Linear", "Log"};
constexpr std::string_view axes[]{"X", "Y", "Z"};
constexpr std::string_view cases[]{"Bench", "Nominal", "Peak", "Stress"};
constexpr std::string_view temperatures[]{"25 C", "45 C"};
constexpr std::string_view layers[]{"Thermal", "IR Drop"};

constexpr HudControl parameters[]{
    {P::Spread, "Spread", 0, 100, "%", {}},
    {P::Enclosure, "Housing", 0, 1, "", enclosures},
    {P::Opacity, "Opacity", 0, 100, "%", {}},
    {P::Zoom, "Zoom", 25, 400, "%", {}},
    {P::ZPlane, "Z-Plane", 0, 10000, "um", {}},
    {P::Scale, "Scale", 0, 1, "", scales},
    {P::SectionOffset, "Section offset", -100, 100, "%", {}},
    {P::Axis, "Axis", 0, 2, "", axes},
    {P::LoadCase, "Load Case", 0, 3, "", cases},
    {P::Ambient, "Ambient", 0, 1, "", temperatures},
    {P::Layer, "Layer", 0, 1, "", layers},
};
constexpr std::string_view fields[]{
    "spread", "enclosure", "opacity", "zoom", "z_um", "scale", "offset", "axis", "load_case", "ambient", "layer"
};
constexpr auto index(P p) { return static_cast<std::size_t>(p); }
static_assert(std::size(parameters) == index(P::Count) && std::size(fields) == index(P::Count));

char upper(char key) {
    return key >= 'a' && key <= 'z' ? static_cast<char>(key - 'a' + 'A') : key;
}

bool valid(P p, int value) {
    return index(p) < std::size(parameters) && value >= parameters[index(p)].minimum &&
           value <= parameters[index(p)].maximum;
}

}  // namespace

GuiHudPresetState::GuiHudPresetState() {
    values[index(P::Spread)] = 50;
    values[index(P::Opacity)] = 35;
    values[index(P::Zoom)] = 100;
    values[index(P::LoadCase)] = 1;
}

HudCommand GuiHudPresetController::view_command() const {
    return {state_.shortcut, state_.collapsed ? "Show Inspector" : "Hide Inspector"};
}

bool GuiHudPresetController::set_shortcut(char key) {
    key = upper(key);
    if (key < 'A' || key > 'Z') return false;
    for (const auto& overlay : hud_overlays)
        if (key == overlay.key) return false;
    state_.shortcut = key;
    return true;
}

bool GuiHudPresetController::key_down(char key, bool text_input_focused, bool modified) {
    if (text_input_focused || modified) return false;
    return activate(upper(key));
}

bool GuiHudPresetController::activate(char command) {
    if (command == '\t' || command == state_.shortcut) {
        toggle_inspector();
        return true;
    }
    if (command >= '1' && command <= '8') {
        state_.preset = static_cast<HudPreset>(command - '0');
        state_.overlay = HudOverlay::None;
        return true;
    }
    for (std::size_t i = 0; i < hud_overlays.size(); ++i) {
        if (command != hud_overlays[i].key) continue;
        const auto overlay = static_cast<HudOverlay>(i + 1);
        state_.overlay = state_.overlay == overlay ? HudOverlay::None : overlay;
        return true;
    }
    return false;
}

std::span<const HudControl> GuiHudPresetController::controls() const {
    const std::span<const HudControl> all{parameters};
    switch (state_.overlay) {
        case HudOverlay::Field: return all.subspan(index(P::ZPlane), 2);
        case HudOverlay::Cutaway: return all.subspan(index(P::SectionOffset), 2);
        case HudOverlay::Thermal: return all.subspan(index(P::LoadCase), 3);
        case HudOverlay::None: break;
    }
    if (state_.preset == HudPreset::Exploded) return all.subspan(index(P::Spread), 1);
    if (state_.preset == HudPreset::Assembled) return all.subspan(index(P::Enclosure), 2);
    return all.subspan(index(P::Zoom), 1);
}

int GuiHudPresetController::value(P parameter) const {
    return state_.values.at(index(parameter));
}

bool GuiHudPresetController::set_value(P parameter, int value) {
    if (!valid(parameter, value)) return false;
    state_.values[index(parameter)] = value;
    return true;
}

std::string GuiHudPresetController::to_json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << R"({"schema_version":1,"collapsed":)" << std::boolalpha << state_.collapsed
        << R"(,"preset":)" << static_cast<int>(state_.preset)
        << R"(,"overlay":)" << static_cast<int>(state_.overlay)
        << R"(,"shortcut":")" << state_.shortcut << '"';
    for (const auto& control : parameters)
        out << ",\"" << fields[index(control.parameter)] << "\":" << value(control.parameter);
    return out.str() + "}";
}

bool GuiHudPresetController::restore_json(std::string_view json, std::string& error) {
    error.clear();
    detail::JsonValue root;
    if (!detail::StrictJsonParser(json).parse(root, error)) return false;
    using Kind = detail::JsonValue::Kind;
    auto& data = root.obj_val;
    const auto integer = [&](std::string_view field, int low, int high) {
        const auto& v = data[std::string(field)];
        return v.is_int && v.int_val >= low && v.int_val <= high;
    };
    GuiHudPresetController next;
    if (data.size() != 5 + std::size(parameters) || !integer("schema_version", 1, 1) ||
        !integer("preset", 1, 8) || !integer("overlay", 0, 3) || data["collapsed"].kind != Kind::Bool ||
        data["shortcut"].str_val.size() != 1 || !next.set_shortcut(data["shortcut"].str_val.front())) {
        error = "Invalid inspector settings or schema version";
        return false;
    }
    next.state_.collapsed = data["collapsed"].bool_val;
    next.state_.preset = static_cast<HudPreset>(data["preset"].int_val);
    next.state_.overlay = static_cast<HudOverlay>(data["overlay"].int_val);
    for (const auto& control : parameters) {
        const auto field = fields[index(control.parameter)];
        if (!integer(field, control.minimum, control.maximum)) {
            error = "Invalid inspector setting: " + std::string(field);
            return false;
        }
        next.set_value(control.parameter, static_cast<int>(data[std::string(field)].int_val));
    }
    state_ = next.state_;
    return true;
}

namespace {

// In sRGB source-over blending each resulting channel increases with its backdrop.
// Test the endpoint nearest the foreground in luminance, or 1 if they can coincide.
double minimum_contrast(GuiColor foreground, GuiColor surface) {
    const auto over = [&](float channel) {
        const float base = (1 - surface.a) * channel;
        return GuiColor{surface.r * surface.a + base, surface.g * surface.a + base,
                        surface.b * surface.a + base};
    };
    const auto darkest = over(0), lightest = over(1);
    if (foreground.relative_luminance() >= lightest.relative_luminance())
        return gui_contrast_ratio(foreground, lightest);
    if (foreground.relative_luminance() <= darkest.relative_luminance())
        return gui_contrast_ratio(foreground, darkest);
    return 1;
}

HudTokens tokens(const OsAppearance& appearance, int font_px, bool over_circuit) {
    const auto policy = chrome_policy(appearance, 140);
    const auto theme = gui_theme_tokens(appearance.theme);
    auto surface = appearance.high_contrast ? policy.background : theme.header_bg;
    const auto text = appearance.high_contrast ? policy.text : theme.text_primary;
    auto control = policy.focus;
    if (!policy.opaque && !over_circuit) surface.a = 0.84f;
    if (minimum_contrast(text, surface) < 4.5) surface.a = 1;
    if (minimum_contrast(control, surface) < 3) control = text;
    return {surface, text, control, theme.canvas_bg, font_px, policy.duration_ms,
            minimum_contrast(text, surface), minimum_contrast(control, surface)};
}

std::int64_t area(ControlBox box) {
    return std::int64_t{box.width} * box.height;
}

}  // namespace

std::optional<HudLayout> GuiHudPresetController::layout(TextExtent viewport, const OsAppearance& appearance,
                                                        bool over_circuit) const {
    const auto [width, height] = viewport;
    if (width <= 0 || height <= 0 || appearance.dpi_percent < 100 || appearance.text_percent < 100)
        return std::nullopt;
    const double scale = double(appearance.dpi_percent) * appearance.text_percent / 10000;
    // Reject impossible fits before converting scaled dimensions to pixel integers.
    if (width < 160 * scale || height < 64 * scale) return std::nullopt;
    const auto px = [scale](int n) { return static_cast<int>(std::ceil(n * scale)); };
    const auto pixels = std::int64_t{width} * height;
    const bool compact = width < 600 * scale || height < 360 * scale;
    const int margin = px(compact ? 4 : 12);
    HudLayout result{};
    result.tokens = tokens(appearance, px(compact ? 12 : 14), over_circuit);
    result.pill = {margin, margin, px(compact ? 80 : 112), px(compact ? 28 : 32)};
    const int caption_h = px(compact ? 24 : 28);
    result.caption = {margin, height - margin - caption_h, px(compact ? 148 : 188), caption_h};

    if (state_.collapsed) {
        // Shorten the caption to its key legend on very small canvases.
        const auto budget = (pixels - 1) / 20 - area(result.pill);
        if (budget < std::int64_t{px(64)} * caption_h) return std::nullopt;
        result.caption.width = static_cast<int>(std::min<std::int64_t>(result.caption.width, budget / caption_h));
    } else {
        // Reserve ten rows even when the slot needs only one. In short windows
        // reduce the inter-row spacing before sacrificing the 24 pt targets.
        if (width < 396 * scale || height < 264 * scale) return std::nullopt;
        const int padding = px(compact ? 8 : 16);
        const int row = px(compact ? 24 : 28);
        const int gap = std::min(px(4), (height - 2 * (margin + padding) - 10 * row) / 9);
        if (gap < 1) return std::nullopt;
        const int drawer_w = px(compact ? 316 : 368);
        const int drawer_h = 2 * padding + 10 * row + 9 * gap;
        result.drawer = {width - margin - drawer_w, margin, drawer_w, drawer_h};
        const int left = result.drawer.x - 2 * margin;
        result.pill.width = std::min(result.pill.width, left);
        result.caption.width = std::min(result.caption.width, left);
        const int x = result.drawer.x + padding;
        const int inner = drawer_w - 2 * padding;
        const int col = (inner - gap) / 2;
        const auto y = [&](int i) { return margin + padding + i * (row + gap); };
        for (int i = 0; i < 4; ++i) {
            result.presets[2 * i] = {x, y(i), col, row};
            result.presets[2 * i + 1] = {x + col + gap, y(i), inner - col - gap, row};
        }
        for (int i = 0; i < 3; ++i) {
            result.overlays[i] = {x, y(i + 4), inner, row};
            result.rows[i] = {x, y(i + 7), inner, row};
        }
        result.slot = {x, y(7), inner, 3 * row + 2 * gap};
    }
    // The three disjoint rectangles include their borders. Children occupy no extra area.
    const auto covered = area(result.pill) + area(result.caption) + area(result.drawer);
    result.unobstructed_percent = 100.0 * double(pixels - covered) / double(pixels);
    return result;
}

namespace {

std::string box_css(ControlBox box, ControlBox parent = {}) {
    return "left:" + std::to_string(box.x - parent.x) + "px;top:" + std::to_string(box.y - parent.y) +
           "px;width:" + std::to_string(box.width) + "px;height:" + std::to_string(box.height) + "px";
}

void write_control(std::ostream& out, const HudControl& control, int value) {
    if (control.choices.empty()) {
        out << "<label>" << control.label << "<input type=range min=" << control.minimum
            << " max=" << control.maximum << " value=" << value << ">" << value << ' ' << control.unit
            << "</label>";
        return;
    }
    out << "<span>" << control.label << "</span>";
    for (std::size_t i = 0; i < control.choices.size(); ++i)
        out << "<button aria-pressed=\"" << (static_cast<int>(i) == value) << "\">"
            << control.choices[i] << "</button>";
}

}  // namespace

std::string GuiHudPresetController::preview_html(TextExtent viewport, const OsAppearance& appearance) const {
    const auto layout_result = layout(viewport, appearance);
    if (!layout_result) return {};
    const auto& bounds = *layout_result;
    const auto& style = bounds.tokens;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha
        << "<!doctype html><html lang=en><meta charset=utf-8><title>Board inspector</title><style>"
        << ":root{--paper:" << style.surface.hex() << ";--ink:" << style.text.hex()
        << ";--mark:" << style.control.hex() << ";--glass:"
        << (style.surface.a == 1 ? "var(--paper)" : "color-mix(in srgb,var(--paper) 84%,transparent)")
        << ";--duration:" << style.transition_ms << "ms}"
        << "body{margin:0;background:" << style.canvas.hex() << ";color:var(--ink);font:"
        << style.font_px << "px system-ui,sans-serif;font-variant-numeric:tabular-nums}"
        << "main{position:relative;width:" << viewport.width << "px;height:" << viewport.height << "px}"
        << R"CSS(
*{box-sizing:border-box}
main>*,aside>*{position:absolute}
main>*{background:var(--glass);border-radius:.8em}
@supports not (color:color-mix(in srgb,black,white)){:root{--glass:var(--paper)}}
kbd{font:inherit;font-weight:600}
button,output,div,label{display:flex;align-items:center;justify-content:center;gap:.25em;white-space:nowrap}
button{font:inherit;color:inherit;border:1px solid var(--mark);border-radius:.45em;padding:0 .24em;transition:border-color var(--duration)}
aside button{background:transparent}
button[aria-pressed=true]{font-weight:600;text-decoration:underline;text-underline-offset:.15em}
:focus-visible{outline:2px solid var(--mark);outline-offset:-3px}
div button{height:100%;border-radius:2em;flex:auto}
label{width:100%;height:100%}
input{flex:1;min-width:0;height:100%;margin:0;accent-color:var(--mark)}
@media(prefers-reduced-motion:reduce){:root{--duration:0ms}}
@media(prefers-reduced-transparency:reduce),(prefers-contrast:more){:root{--glass:var(--paper)}}
@media(forced-colors:active){:root{--ink:CanvasText;--glass:Canvas;--mark:ButtonText}}
</style><main aria-label="Board canvas">)CSS";
    const auto command = view_command();
    out << "<button aria-label=\"Board " << command.key << " - " << command.label
        << "\" title=\"" << command.label << "\" aria-expanded=\"" << !state_.collapsed
        << "\" aria-keyshortcuts=\"" << command.key << " Tab\" style=\"" << box_css(bounds.pill)
        << "\">Board <kbd>" << command.key << "</kbd></button>";
    const auto preset = hud_presets[static_cast<std::size_t>(state_.preset) - 1];
    const auto context = state_.overlay == HudOverlay::None ? preset :
                         hud_overlays[static_cast<std::size_t>(state_.overlay) - 1];
    out << "<output aria-live=polite aria-label=\"" << context.label << "\" style=\"" << box_css(bounds.caption) << "\" title=\""
        << context.label << "\">" << context.key << ' ';
    if (bounds.caption.width >= 12 * style.font_px) out << context.label;
    else out << (state_.overlay == HudOverlay::None ? "View" : "Layer");
    out << "</output>";
    if (!state_.collapsed) {
        out << "<aside aria-label=\"Inspector\" style=\"" << box_css(bounds.drawer) << "\">";
        const auto buttons = [&](const auto& commands, const auto& boxes, char active) {
            for (std::size_t i = 0; i < commands.size(); ++i) {
                const auto [key, label] = commands[i];
                out << "<button style=\"" << box_css(boxes[i], bounds.drawer) << "\" aria-pressed=\""
                    << (key == active) << "\" aria-keyshortcuts=\"" << key << "\">" << key << ' '
                    << label << "</button>";
            }
        };
        buttons(hud_presets, bounds.presets, preset.key);
        buttons(hud_overlays, bounds.overlays, context.key);
        std::size_t row = 0;
        for (const auto& control : controls()) {
            out << "<div role=group aria-label=\"" << control.label << "\" style=\""
                << box_css(bounds.rows[row++], bounds.drawer) << "\">";
            write_control(out, control, value(control.parameter));
            out << "</div>";
        }
        out << "</aside>";
    }
    return out.str() + "</main></html>\n";
}

}  // namespace kr
