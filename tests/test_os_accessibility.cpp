// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/os_accessibility.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <set>

namespace {
using namespace kr;
using namespace std::chrono_literals;
using Event = AppearanceEvent;

void check_contrast(const ChromePolicy& p, bool high) {
    for (auto color : {p.background, p.text, p.focus, p.selection, p.selected_text})
        CHECK(color.a == 1);
    CHECK(gui_contrast_ratio(p.background, p.text) >= (high ? 7 : 4.5));
    CHECK(gui_contrast_ratio(p.selection, p.selected_text) >= (high ? 7 : 4.5));
    CHECK(gui_contrast_ratio(p.background, p.focus) >= (high ? 7 : 3));
    CHECK(gui_contrast_ratio(p.background, p.selection) >= (high ? 7 : 3));
}

TEST_CASE("The Mac receives appearance and workspace changes", "[os_accessibility]") {
    std::vector<Event> events;
    OsAppearance last;
    AppearanceMonitor monitor({}, [&](Event e, OsAppearance s) {
        events.push_back(e);
        last = s;
    });
    REQUIRE(events == std::vector{Event::Startup});
    MacAppearance mac{};
    mac.name = "NSAppearanceNameDarkAqua";
    mac.accent = OsRgb{34, 56, 78};
    REQUIRE(monitor.mac(Event::EffectiveAppearance, mac));
    CHECK(last.theme == GuiThemeId::Dark);
    CHECK(last.accent == mac.accent);
    CHECK_FALSE(monitor.mac(Event::EffectiveAppearance, mac));
    const auto normal = chrome_policy(last, 220);
    CHECK_FALSE(normal.opaque);
    CHECK_FALSE(normal.require_shape);
    CHECK(normal.duration_ms == 220);
    mac.reduce_motion = mac.reduce_transparency = mac.differentiate_without_color = true;
    REQUIRE(monitor.mac(Event::WorkspaceAccessibility, mac));
    const auto reduced = chrome_policy(last, 220);
    CHECK(reduced.duration_ms == 0);
    CHECK(reduced.opaque);
    CHECK(reduced.require_text);
    CHECK(reduced.require_icon);
    CHECK(reduced.require_shape);
    CHECK_FALSE(last.high_contrast);
    CHECK(events == std::vector{Event::Startup, Event::EffectiveAppearance, Event::WorkspaceAccessibility});
    mac.increase_contrast = true;
    mac.name = "NSAppearanceNameAqua";
    REQUIRE(monitor.mac(Event::WorkspaceAccessibility, mac));
    CHECK(last.high_contrast);
    CHECK(last.theme == GuiThemeId::Light);
    mac.increase_contrast = false;
    for (auto name : {"NSAppearanceNameAccessibilityHighContrastDarkAqua",
                      "NSAppearanceNameAccessibilityHighContrastAqua"}) {
        mac.name = name;
        REQUIRE(monitor.mac(Event::EffectiveAppearance, mac));
        CHECK(last.high_contrast);
        check_contrast(chrome_policy(last, 50), true);
    }
    mac.name = "unknown";
    CHECK_FALSE(monitor.mac(Event::EffectiveAppearance, mac));
    CHECK_FALSE(monitor.mac(Event::ThemeChange, mac));
    CHECK(monitor.current() == last);
    CHECK(events.size() == 6);
}

TEST_CASE("Windows changes settings, theme, text size and monitor DPI", "[os_accessibility]") {
    std::vector<Event> events;
    AppearanceMonitor monitor({}, [&](Event e, OsAppearance) { events.push_back(e); });
    WindowsAppearance win{};
    win.ui_settings_theme = GuiThemeId::Dark;
    REQUIRE(monitor.windows(Event::UiSettings, win));
    CHECK(monitor.current().theme == GuiThemeId::Dark);
    win.apps_use_light_theme = 1;
    win.text_percent = 200;
    win.high_contrast = true;
    win.client_area_animation = win.advanced_effects = false;
    win.brushes = SystemBrushes{{0, 0, 0}, {255, 255, 255}, {255, 255, 0}, {0, 0, 0}};
    REQUIRE(monitor.windows(Event::SettingChange, win));
    const auto& state = monitor.current();
    CHECK(state.theme == GuiThemeId::Light);
    CHECK(state.high_contrast);
    CHECK(state.reduce_motion);
    CHECK(state.reduce_transparency);
    CHECK(state.text_percent == 200);
    auto p = chrome_policy(state, 400);
    CHECK(p.system_brushes);
    CHECK(p.selection.r == 1);
    CHECK(p.selection.g == 1);
    CHECK(p.selection.b == 0);
    CHECK(p.duration_ms == 0);
    CHECK(p.opaque);
    check_contrast(p, true);
    REQUIRE(monitor.windows_dpi_changed(240));
    win.apps_use_light_theme = 0;
    win.brushes->highlight_text = win.brushes->highlight;
    REQUIRE(monitor.windows(Event::ThemeChange, win));
    CHECK(state.dpi_percent == 250);
    CHECK(state.theme == GuiThemeId::Dark);
    p = chrome_policy(state, 400);
    CHECK_FALSE(p.system_brushes);
    check_contrast(p, true);
    win.brushes->highlight_text = win.brushes->window_text;
    win.brushes->highlight = win.brushes->window;
    REQUIRE(monitor.windows(Event::SettingChange, win));
    CHECK_FALSE(chrome_policy(state, 400).system_brushes);
    win.apps_use_light_theme = 2;
    CHECK_FALSE(monitor.windows(Event::SettingChange, win));
    CHECK_FALSE(monitor.windows(Event::PortalChanged, win));
    CHECK_FALSE(monitor.dpi_changed(0));
    CHECK_FALSE(monitor.windows_dpi_changed(0));
    CHECK_FALSE(monitor.windows_dpi_changed(65536));
    CHECK(events == std::vector{Event::Startup, Event::UiSettings, Event::SettingChange,
                                Event::DpiChanged, Event::ThemeChange, Event::SettingChange});
}

TEST_CASE("An OS update preserves the app text size", "[os_accessibility]") {
    AppearanceMonitor monitor({}, {});
    WindowsAppearance win{};
    REQUIRE(monitor.text_scale(200));
    win.high_contrast = true;
    REQUIRE(monitor.windows(Event::ThemeChange, win));
    CHECK(monitor.current().text_percent == 200);
    win.text_percent = 250;
    REQUIRE(monitor.windows(Event::UiSettings, win));
    CHECK(monitor.current().text_percent == 250);
    win.text_percent = 100;
    REQUIRE(monitor.windows(Event::UiSettings, win));
    CHECK(monitor.current().text_percent == 200);
    REQUIRE(monitor.windows_dpi_changed(288));
    CHECK(monitor.current().dpi_percent == 300);
    REQUIRE(monitor.windows_dpi_changed(96));
    CHECK(monitor.current().dpi_percent == 100);
}

TEST_CASE("The portal updates one key at a time and keeps toolkit defaults", "[os_accessibility]") {
    OsAppearance toolkit;
    toolkit.accent = OsRgb{30, 20, 10};
    int changes = 0;
    AppearanceMonitor monitor(toolkit, [&](Event e, OsAppearance) {
        if (e == Event::PortalChanged) ++changes;
    });
    constexpr auto group = "org.freedesktop.appearance";
    const auto& state = monitor.current();
    CHECK(monitor.portal({group, "color-scheme", 1u}));
    CHECK(monitor.portal({group, "contrast", 1u}));
    CHECK(monitor.portal({group, "accent-color", std::array{0., 0.5, 1.}}));
    CHECK(monitor.portal({group, "reduced-motion", true}));
    CHECK(state.theme == GuiThemeId::Dark);
    CHECK(state.accent == OsRgb{0, 128, 255});
    CHECK(state.high_contrast);
    CHECK(chrome_policy(state, 200).duration_ms == 0);
    const auto saved = state;
    CHECK_FALSE(monitor.portal({group, "contrast", 1u}));
    CHECK_FALSE(monitor.portal({"unknown", "contrast", 0u}));
    CHECK_FALSE(monitor.portal({group, "unknown", 0u}));
    CHECK_FALSE(monitor.portal({group, "contrast", 2u}));
    CHECK_FALSE(monitor.portal({group, "reduced-motion", 3u}));
    CHECK_FALSE(monitor.portal({group, "color-scheme", true}));
    CHECK_FALSE(monitor.portal({group, "accent-color", 1u}));
    CHECK_FALSE(monitor.portal({group, "accent-color", std::array{0., 0., 1.01}}));
    CHECK_FALSE(monitor.portal({group, "accent-color", std::array{0., std::numeric_limits<double>::quiet_NaN(), 0.}}));
    CHECK(state == saved);
    CHECK(changes == 4);
    CHECK(monitor.portal({group, "color-scheme", 2u}));
    CHECK(state.theme == GuiThemeId::Light);
    CHECK(monitor.portal({group, "color-scheme", 1u}));
    CHECK(monitor.portal({group, "color-scheme", 0u}));
    CHECK(monitor.portal({group, "accent-color", std::array{-1., -1., -1.}}));
    CHECK(monitor.portal({group, "reduced-motion", 0u}));
    CHECK(monitor.portal({group, "contrast", 0u}));
    CHECK(state == toolkit);
}

TEST_CASE("UI colors keep contrast with either theme and any gray accent", "[os_accessibility]") {
    OsAppearance state;
    for (auto theme : {GuiThemeId::Dark, GuiThemeId::Light}) {
        state.theme = theme;
        for (bool high : {false, true}) {
            state.high_contrast = high;
            for (unsigned i = 0; i <= 255; ++i) {
                const auto gray = static_cast<std::uint8_t>(i);
                state.accent = OsRgb{gray, gray, gray};
                const auto policy = chrome_policy(state, 0);
                CHECK(policy.opaque == high);
                check_contrast(policy, high);
            }
        }
    }
}

TEST_CASE("Status labels, icons and shapes stay distinct without color", "[os_accessibility]") {
    std::set<std::string_view> labels, icons, shapes;
    using S = VisualStatus;
    for (auto s : {S::Info, S::Pass, S::Warning, S::Error, S::Obsolete, S::Shortage,
                   S::Added, S::Moved, S::Removed, S::Selected}) {
        const auto cue = status_cue(s);
        CHECK_FALSE(cue.label.empty());
        CHECK_FALSE(cue.icon.empty());
        CHECK_FALSE(cue.shape.empty());
        CHECK(labels.insert(cue.label).second);
        CHECK(icons.insert(cue.icon).second);
        CHECK(shapes.insert(cue.shape).second);
    }
}

TEST_CASE("A monitor move measures complete labels at the new size", "[os_accessibility]") {
    AppearanceMonitor monitor({}, {});
    const std::array<std::string, 4> labels{"Cancel", "10.0 mm", "R100", "Long filename.kicad_pcb"};
    for (unsigned text : {100u, 150u, 200u, 250u, 300u}) {
        monitor.text_scale(text);
        for (unsigned dpi : {100u, 150u, 200u, 250u, 300u, 125u, 100u}) {
            monitor.dpi_changed(dpi);
            std::size_t count = 0;
            const auto measure = [&](std::string_view label, int font, bool tabular) {
                REQUIRE(label == labels.at(count++));
                CHECK(tabular);
                return TextExtent{static_cast<int>(label.size()) * font, font + 5};
            };
            const auto layout = layout_controls(monitor.current(), 13, {320, 160}, labels, measure);
            REQUIRE(layout);
            CHECK(count == labels.size());
            const int font = static_cast<int>((13 * dpi * text + 9999) / 10000);
            CHECK(layout->font_px == font);
            REQUIRE(layout->controls.size() == labels.size());
            int bottom = -1;
            for (std::size_t i = 0; i < labels.size(); ++i) {
                const auto& box = layout->controls[i];
                CHECK(box.width >= static_cast<int>(labels[i].size()) * font);
                CHECK(box.height >= font + 5);
                CHECK(box.x + box.width <= layout->content_width);
                CHECK(box.y > bottom);
                bottom = box.y + box.height;
            }
            CHECK(bottom == layout->content_height);
            CHECK(layout->scroll_y == (bottom > 160));
            CHECK(layout->scroll_x == (layout->content_width > 320));
            if (text >= 200) CHECK(layout->scroll_x);
        }
    }
    CHECK_FALSE(monitor.text_scale(0));
    CHECK(monitor.current().text_percent == 300);
}

TEST_CASE("Reject missing or invalid measurements before layout", "[os_accessibility]") {
    OsAppearance state;
    constexpr int limit = std::numeric_limits<int>::max();
    const std::array<std::string, 2> labels{"Save", "Close"};
    CHECK_FALSE(layout_controls(state, 14, {400, 200}, labels, {}));
    for (auto size : {TextExtent{0, 10}, TextExtent{20, -1}, TextExtent{limit, 12}, TextExtent{10, limit / 2}}) {
        const auto measure = [size](std::string_view, int, bool) { return size; };
        CHECK_FALSE(layout_controls(state, 14, {400, 200}, labels, measure));
    }
    state.dpi_percent = 300;
    CHECK_FALSE(layout_controls(state, limit, {400, 200}, labels,
                                [](std::string_view, int, bool) { return TextExtent{10, 10}; }));
}

TEST_CASE("Only dismissal or resolution removes critical feedback", "[os_accessibility]") {
    using Level = FeedbackLevel;
    FeedbackQueue queue;
    CHECK(queue.post({"save", Level::Error, "Write failed", "board.kicad_pcb", "Select another folder", 2500ms}));
    CHECK(queue.post({"rule", Level::Warning, "Small gap", "Net A", "Check clearance", 4s}));
    CHECK_FALSE(queue.post({"save", Level::Hint, "Wait", "", "", 1ms}));
    for (auto elapsed : {2500ms, 1500ms, 3596000ms, std::chrono::milliseconds::max()}) {
        queue.advance(elapsed);
        REQUIRE(queue.entries().size() == 2);
        CHECK(queue.entries()[0].id == "save");
        CHECK(queue.entries()[1].id == "rule");
        for (const auto& f : queue.entries()) {
            CHECK_FALSE(f.auto_dismiss());
            CHECK(f.remaining == 0ms);
        }
    }
    CHECK_FALSE(queue.dismiss("unknown"));
    REQUIRE(queue.dismiss("save"));
    REQUIRE(queue.entries().size() == 1);
    CHECK(queue.entries().front().id == "rule");
    CHECK(queue.resolve("rule"));
    CHECK(queue.entries().empty());
    CHECK_FALSE(queue.post({"", Level::Error, "Fault", "A", "Repair"}));
    CHECK_FALSE(queue.post({"bad", Level::Error, "", "A", "Repair"}));
    CHECK_FALSE(queue.post({"bad", Level::Warning, "Fault", "", "Repair"}));
    CHECK_FALSE(queue.post({"bad", Level::Warning, "Fault", "A", ""}));
}

TEST_CASE("A hint can expire with no animation", "[os_accessibility]") {
    FeedbackQueue queue;
    OsAppearance state;
    state.reduce_motion = true;
    CHECK(chrome_policy(state, 200).duration_ms == 0);
    CHECK(queue.post({"tip", FeedbackLevel::Hint, "Select a net", "", "", 4s}));
    CHECK(queue.post({"help", FeedbackLevel::Hint, "Press F1", "", ""}));
    CHECK_FALSE(queue.post({"bad", FeedbackLevel::Hint, "Wait", "", "", -1ms}));
    queue.advance(-1s);
    queue.advance(3999ms);
    REQUIRE(queue.entries().size() == 2);
    CHECK(queue.entries()[0].auto_dismiss());
    CHECK(queue.entries()[0].remaining == 1ms);
    queue.advance(1ms);
    queue.advance(3600s);
    REQUIRE(queue.entries().size() == 1);
    CHECK(queue.entries().front().id == "help");
    CHECK_FALSE(queue.entries().front().auto_dismiss());
}
}  // namespace
