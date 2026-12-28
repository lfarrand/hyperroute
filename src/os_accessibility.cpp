// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/os_accessibility.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace kr {

AppearanceMonitor::AppearanceMonitor(OsAppearance toolkit, Observer observer)
    : toolkit_(toolkit), state_(toolkit), observer_(std::move(observer)),
      os_text_percent_(toolkit.text_percent) {
    if (observer_) observer_(AppearanceEvent::Startup, state_);
}

bool AppearanceMonitor::publish(AppearanceEvent event, const OsAppearance& next) {
    if (next == state_) return false;
    state_ = next;
    if (observer_) observer_(event, state_);
    return true;
}

bool AppearanceMonitor::mac(AppearanceEvent event, const MacAppearance& settings) {
    if (event != AppearanceEvent::EffectiveAppearance &&
        event != AppearanceEvent::WorkspaceAccessibility) return false;
    const auto name = settings.name;
    const bool dark = name == "NSAppearanceNameDarkAqua" ||
                      name == "NSAppearanceNameAccessibilityHighContrastDarkAqua";
    const bool light = name == "NSAppearanceNameAqua" ||
                       name == "NSAppearanceNameAccessibilityHighContrastAqua";
    if (!dark && !light) return false;

    auto next = state_;
    next.theme = dark ? GuiThemeId::Dark : GuiThemeId::Light;
    next.high_contrast = settings.increase_contrast || name.starts_with("NSAppearanceNameAccessibility");
    next.reduce_motion = settings.reduce_motion;
    next.reduce_transparency = settings.reduce_transparency;
    next.differentiate_without_color = settings.differentiate_without_color;
    next.accent = settings.accent;
    next.brushes.reset();
    return publish(event, next);
}

bool AppearanceMonitor::windows(AppearanceEvent event, const WindowsAppearance& settings) {
    // Read the registry and UISettings again on WM_SETTINGCHANGE or WM_THEMECHANGED.
    if (event != AppearanceEvent::SettingChange && event != AppearanceEvent::ThemeChange &&
        event != AppearanceEvent::UiSettings) return false;
    if (settings.text_percent < 100 || settings.apps_use_light_theme > 1u) return false;
    auto next = state_;
    next.theme = settings.ui_settings_theme;
    if (settings.apps_use_light_theme)
        next.theme = *settings.apps_use_light_theme ? GuiThemeId::Light : GuiThemeId::Dark;
    next.high_contrast = settings.high_contrast;
    next.reduce_motion = !settings.client_area_animation;
    next.reduce_transparency = !settings.advanced_effects;
    next.accent = settings.accent;
    next.brushes = settings.brushes;
    os_text_percent_ = settings.text_percent;
    next.text_percent = std::max(os_text_percent_, app_text_percent_);
    return publish(event, next);
}

bool AppearanceMonitor::portal(const PortalSetting& setting) {
    if (setting.group != "org.freedesktop.appearance") return false;
    auto next = state_;
    const auto* value = std::get_if<std::uint32_t>(&setting.value);
    if (setting.key == "color-scheme") {
        if (!value || *value > 2) return false;
        next.theme = *value == 0 ? toolkit_.theme : (*value == 1 ? GuiThemeId::Dark : GuiThemeId::Light);
    } else if (setting.key == "contrast") {
        if (!value || *value > 1) return false;
        next.high_contrast = *value == 1;
    } else if (setting.key == "reduced-motion") {
        if (const auto* flag = std::get_if<bool>(&setting.value)) next.reduce_motion = *flag;
        else if (value && *value <= 1) next.reduce_motion = *value == 1;
        else return false;
    } else if (setting.key == "accent-color") {
        const auto* rgb = std::get_if<std::array<double, 3>>(&setting.value);
        if (!rgb) return false;
        if (*rgb == std::array{-1., -1., -1.}) {
            next.accent = toolkit_.accent;
        } else {
            for (double channel : *rgb)
                if (!(channel >= 0 && channel <= 1)) return false;
            const auto byte = [](double c) { return static_cast<std::uint8_t>(std::lround(c * 255)); };
            next.accent = OsRgb{byte((*rgb)[0]), byte((*rgb)[1]), byte((*rgb)[2])};
        }
    } else {
        return false;
    }
    return publish(AppearanceEvent::PortalChanged, next);
}

bool AppearanceMonitor::windows_dpi_changed(unsigned dpi) {
    // WM_DPICHANGED supplies the DPI in a 16-bit word. Round up to keep the full size.
    if (dpi < 96 || dpi > 65535) return false;
    return dpi_changed((dpi * 100 + 95) / 96);
}

bool AppearanceMonitor::dpi_changed(unsigned percent) {
    if (percent < 100) return false;
    auto next = state_;
    next.dpi_percent = percent;
    return publish(AppearanceEvent::DpiChanged, next);
}

bool AppearanceMonitor::text_scale(unsigned percent) {
    if (percent < 100) return false;
    auto next = state_;
    app_text_percent_ = percent;
    next.text_percent = std::max(os_text_percent_, app_text_percent_);
    return publish(AppearanceEvent::TextScale, next);
}

namespace {
GuiColor opaque(OsRgb rgb) {
    return GuiColor::from_rgba8(rgb.red, rgb.green, rgb.blue);
}
}  // namespace

ChromePolicy chrome_policy(const OsAppearance& state, unsigned requested_ms) {
    const bool high = state.high_contrast;
    const bool dark = state.theme == GuiThemeId::Dark;
    const GuiColor black = opaque({0, 0, 0}), white = opaque({255, 255, 255});
    const GuiColor ink = dark ? white : black;
    const GuiColor paper = dark ? black : white;
    ChromePolicy policy{paper, ink, ink, ink, paper, false, high || state.reduce_transparency,
                        state.differentiate_without_color, true, true, state.reduce_motion ? 0u : requested_ms};

    if (high && state.brushes) {
        const auto& b = *state.brushes;
        const auto bg = opaque(b.window), text = opaque(b.window_text);
        const auto mark = opaque(b.highlight), selected = opaque(b.highlight_text);
        if (gui_contrast_ratio(bg, text) >= 7 && gui_contrast_ratio(mark, selected) >= 7 &&
            gui_contrast_ratio(bg, mark) >= 7) {
            policy.background = bg;
            policy.text = text;
            policy.focus = policy.selection = mark;
            policy.selected_text = selected;
            policy.system_brushes = true;
        }
    } else if (!high) {
        const auto accent = opaque(state.accent.value_or(dark ? OsRgb{128, 192, 255} : OsRgb{0, 72, 160}));
        if (gui_contrast_ratio(paper, accent) >= 3) {
            policy.focus = policy.selection = accent;
            policy.selected_text = gui_contrast_ratio(accent, black) >= 4.5 ? black : white;
        }
    }
    return policy;
}

StatusCue status_cue(VisualStatus status) {
    switch (status) {
        case VisualStatus::Pass: return {"Pass", "check", "circle"};
        case VisualStatus::Warning: return {"Warning", "exclamation", "triangle"};
        case VisualStatus::Error: return {"Error", "cross", "octagon"};
        case VisualStatus::Obsolete: return {"Obsolete", "clock", "diamond"};
        case VisualStatus::Shortage: return {"Shortage", "empty", "pentagon"};
        case VisualStatus::Added: return {"Added", "plus", "square"};
        case VisualStatus::Moved: return {"Moved", "arrow", "chevron"};
        case VisualStatus::Removed: return {"Removed", "minus", "bar"};
        case VisualStatus::Selected: return {"Selected", "target", "ring"};
        case VisualStatus::Info: return {"Information", "info", "hexagon"};
    }
    return {"Unknown", "question", "oval"};
}

std::optional<TextLayout> layout_controls(const OsAppearance& state, int base_font_px,
                                         TextExtent viewport, std::span<const std::string> labels,
                                         const MeasureText& measure) {
    if (base_font_px <= 0 || viewport.width <= 0 || viewport.height <= 0 || !measure ||
        state.dpi_percent < 100 || state.text_percent < 100) return std::nullopt;
    const double font = std::ceil(double(base_font_px) * state.dpi_percent * state.text_percent / 10000);
    constexpr int limit = std::numeric_limits<int>::max();
    if (font > limit) return std::nullopt;
    const auto pad = (std::int64_t{4} * state.dpi_percent + 99) / 100;
    TextLayout layout{static_cast<int>(font), viewport.width, 0, false, false, {}};
    for (const auto& label : labels) {
        const auto size = measure(label, layout.font_px, true);
        if (size.width < 0 || (!label.empty() && size.width == 0) || size.height <= 0) return std::nullopt;
        const auto width = size.width + 2 * pad;
        const auto height = std::max(size.height, layout.font_px) + 2 * pad;
        const auto y = layout.content_height + (layout.controls.empty() ? 0 : pad);
        if (width > limit || y + height > limit) return std::nullopt;
        layout.controls.push_back({0, static_cast<int>(y), static_cast<int>(width), static_cast<int>(height)});
        layout.content_width = std::max(layout.content_width, static_cast<int>(width));
        layout.content_height = static_cast<int>(y + height);
    }
    layout.scroll_x = layout.content_width > viewport.width;
    layout.scroll_y = layout.content_height > viewport.height;
    return layout;
}

bool FeedbackQueue::post(Feedback notice) {
    if (notice.id.empty() || notice.cause.empty() || notice.remaining.count() < 0) return false;
    if (notice.level != FeedbackLevel::Hint) {
        if (notice.target.empty() || notice.action.empty()) return false;
        notice.remaining = {};
    }
    if (std::ranges::any_of(entries_, [&](const Feedback& f) { return f.id == notice.id; })) return false;
    entries_.push_back(std::move(notice));
    return true;
}

void FeedbackQueue::advance(std::chrono::milliseconds elapsed) {
    if (elapsed.count() <= 0) return;
    std::erase_if(entries_, [&](const Feedback& f) {
        return f.auto_dismiss() && elapsed >= f.remaining;
    });
    for (auto& f : entries_)
        if (f.auto_dismiss()) f.remaining -= elapsed;
}

bool FeedbackQueue::dismiss(std::string_view id) {
    const auto it = std::ranges::find(entries_, id, &Feedback::id);
    if (it == entries_.end()) return false;
    entries_.erase(it);
    return true;
}

}  // namespace kr
