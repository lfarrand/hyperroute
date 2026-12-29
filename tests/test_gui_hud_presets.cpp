// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_hud_presets.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {
using namespace kr;
using P = HudParameter;

bool contains(ControlBox outer, ControlBox inner) {
    return inner.width > 0 && inner.height > 0 && inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.width <= outer.x + outer.width && inner.y + inner.height <= outer.y + outer.height;
}

bool separate(ControlBox a, ControlBox b) {
    return a.x + a.width <= b.x || b.x + b.width <= a.x ||
           a.y + a.height <= b.y || b.y + b.height <= a.y;
}

constexpr TextExtent sizes[]{{800, 600}, {1024, 680}, {1440, 900}, {1920, 1080}, {3840, 2160}};

TEST_CASE("Ambient chrome leaves over 95 percent of the physical canvas clear", "[hud]") {
    GuiHudPresetController hud;
    OsAppearance os;
    for (auto viewport : sizes) {
        const ControlBox canvas{0, 0, viewport.width, viewport.height};
        for (int dpi = 100; dpi <= 200; ++dpi) {
            CAPTURE(viewport.width, viewport.height, dpi);
            os.dpi_percent = static_cast<unsigned>(dpi);
            const auto collapsed = hud.layout(viewport, os);
            REQUIRE(collapsed);
            const auto& c = *collapsed;
            CHECK(c.drawer.width == 0);
            CHECK(c.slot.height == 0);
            CHECK(contains(canvas, c.pill));
            CHECK(contains(canvas, c.caption));
            CHECK(c.pill.x == c.caption.x);
            CHECK(c.pill.y == canvas.height - c.caption.y - c.caption.height);
            CHECK(c.pill.y + c.pill.height < c.caption.y);
            const int area = canvas.width * canvas.height;
            const int covered = c.pill.width * c.pill.height + c.caption.width * c.caption.height;
            CHECK(20 * covered < area);
            CHECK(c.unobstructed_percent == Catch::Approx(100.0 * (area - covered) / area));

            hud.toggle_inspector();
            const auto expanded = hud.layout(viewport, os);
            REQUIRE(expanded);
            const auto& e = *expanded;
            CHECK(contains(canvas, e.drawer));
            CHECK(contains(canvas, e.pill));
            CHECK(contains(canvas, e.caption));
            CHECK(separate(e.pill, e.drawer));
            CHECK(separate(e.caption, e.drawer));
            CHECK(contains(e.drawer, e.slot));
            CHECK(e.tokens.font_px * 100 >= 12 * dpi);
            std::vector<ControlBox> boxes;
            for (std::size_t i = 0; i < e.presets.size(); ++i) {
                const auto& b = e.presets[i];
                CHECK(b.x == e.presets[i % 2].x);
                CHECK(b.y == e.presets[i - i % 2].y);
                boxes.push_back(b);
            }
            for (auto b : e.overlays) {
                CHECK(b.x == e.presets[0].x);
                CHECK(b.x + b.width == e.presets[1].x + e.presets[1].width);
                boxes.push_back(b);
            }
            for (auto b : e.rows) {
                CHECK(contains(e.slot, b));
                boxes.push_back(b);
            }
            for (std::size_t i = 0; i < boxes.size(); ++i) {
                CHECK(contains(e.drawer, boxes[i]));
                CHECK(boxes[i].height * 100 >= 24 * dpi);
                for (std::size_t j = 0; j < i; ++j) REQUIRE(separate(boxes[i], boxes[j]));
            }
            hud.toggle_inspector();
        }
    }
}

TEST_CASE("Small and invalid viewports never produce clipped or overflowing targets", "[hud]") {
    GuiHudPresetController hud;
    OsAppearance os;
    CHECK_FALSE(hud.layout({-1, 680}, os));
    CHECK_FALSE(hud.layout({1024, 0}, os));
    CHECK_FALSE(hud.layout({160, 64}, os));
    os.dpi_percent = std::numeric_limits<unsigned>::max();
    CHECK_FALSE(hud.layout(sizes[0], os));
    os.dpi_percent = 250;
    auto tiny = hud.layout(sizes[1], os);
    REQUIRE(tiny);
    CHECK(tiny->unobstructed_percent > 95.0);
    CHECK(hud.preview_html(sizes[1], os).find("2 View") != std::string::npos);
    hud.toggle_inspector();
    CHECK(hud.layout(sizes[1], os));
    CHECK_FALSE(hud.layout(sizes[0], os));
    os.dpi_percent = 100;
    CHECK_FALSE(hud.layout({400, 264}, os));
    CHECK(hud.preview_html({250, 200}, os).empty());
    os.text_percent = 200;
    for (auto viewport : sizes) {
        const auto bounds = hud.layout(viewport, os);
        REQUIRE(bounds);
        CHECK(bounds->tokens.font_px >= 24);
    }
}

TEST_CASE("Only unmodified canvas shortcuts change the inspector", "[hud]") {
    GuiHudPresetController hud;
    CHECK(hud.state().collapsed);
    CHECK(hud.view_command().label == "Show Inspector");
    CHECK(hud.view_command().key == 'H');
    for (char k : std::string_view("12345678fFcCtThH\t")) {
        const auto before = hud.state();
        CHECK_FALSE(hud.key_down(k, true));
        CHECK_FALSE(hud.key_down(k, false, true));
        CHECK(hud.state() == before);
    }
    REQUIRE(hud.key_down('h', false));
    CHECK(hud.view_command().label == "Hide Inspector");
    REQUIRE(hud.key_down('7', false));
    REQUIRE(hud.key_down('\t', false));
    CHECK(hud.state().collapsed);
    REQUIRE(hud.activate(hud.view_command().key));
    CHECK_FALSE(hud.state().collapsed);
    CHECK(hud.state().preset == HudPreset::TopLogic);
    CHECK_FALSE(hud.set_shortcut('3'));
    CHECK_FALSE(hud.set_shortcut('f'));
    REQUIRE(hud.set_shortcut('i'));
    CHECK(hud.view_command().key == 'I');
    CHECK_FALSE(hud.key_down('H', false));
    CHECK_FALSE(hud.key_down('i', true));
    CHECK(hud.key_down('I', false));
    CHECK(hud.state().collapsed);
    CHECK_FALSE(hud.key_down('0', false));
    CHECK_FALSE(hud.key_down('9', false));
}

TEST_CASE("Each preset and overlay uses the same fixed parameter slot", "[hud]") {
    GuiHudPresetController hud;
    hud.toggle_inspector();
    const auto initial = hud.layout(sizes[1], {}).value();
    auto check = [&](char key, std::initializer_list<P> expected) {
        CAPTURE(key);
        REQUIRE(hud.key_down(key, false));
        const auto layout = hud.layout(sizes[1], {}).value();
        CHECK(layout.drawer.height == initial.drawer.height);
        CHECK(layout.slot.y == initial.slot.y);
        CHECK(layout.slot.height == initial.slot.height);
        REQUIRE(hud.controls().size() == expected.size());
        std::size_t i = 0;
        for (auto p : expected) CHECK(hud.controls()[i++].parameter == p);
    };
    check('1', {P::Spread});
    CHECK(hud.set_value(P::Spread, 0));
    CHECK(hud.set_value(P::Spread, 100));
    CHECK_FALSE(hud.set_value(P::Spread, 101));
    check('f', {P::ZPlane, P::Scale});
    CHECK(hud.controls().back().choices[1] == "Log");
    check('C', {P::SectionOffset, P::Axis});
    CHECK(hud.set_value(P::SectionOffset, -20));
    check('T', {P::LoadCase, P::Ambient, P::Layer});
    CHECK(hud.controls()[1].choices[0] == "25 C");
    CHECK(hud.controls()[1].choices[1] == "45 C");
    CHECK(hud.controls()[2].choices[1] == "IR Drop");
    check('t', {P::Spread});
    CHECK(hud.value(P::Spread) == 100);
    check('2', {P::Enclosure, P::Opacity});
    CHECK(hud.controls()[0].choices[0] == "Bare PCB");
    CHECK(hud.controls()[0].choices[1] == "Ghost Enclosure");
    for (char key = '3'; key <= '8'; ++key) {
        check(key, {P::Zoom});
        CHECK(static_cast<int>(hud.state().preset) == key - '0');
        for (char overlay : std::string_view("FCT")) {
            REQUIRE(hud.key_down(overlay, false));
            CHECK(hud.state().overlay != HudOverlay::None);
            REQUIRE(hud.key_down(overlay, false));
            CHECK(hud.state().overlay == HudOverlay::None);
        }
    }
    REQUIRE(hud.activate('F'));
    check('1', {P::Spread});
    CHECK(hud.state().overlay == HudOverlay::None);
    CHECK_FALSE(hud.set_value(P::Count, 0));
    CHECK_FALSE(hud.set_value(P::Layer, -1));
}

// Independent WCAG 2.2 calculation. Composite first, then linearise each sRGB channel.
double ratio(GuiColor ink, GuiColor glass, double backdrop) {
    const auto linear = [](double v) {
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    const auto luminance = [&](GuiColor c) {
        const auto channel = [&](double v) { return linear(v * c.a + backdrop * (1 - c.a)); };
        return 0.2126 * channel(c.r) + 0.7152 * channel(c.g) + 0.0722 * channel(c.b);
    };
    const double a = luminance(ink), b = luminance(glass);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

TEST_CASE("HUD contrast is measured on rendered glass and opaque system chrome", "[hud]") {
    GuiHudPresetController hud;
    OsAppearance os;
    for (auto theme : {GuiThemeId::Dark, GuiThemeId::Light}) {
        os.theme = theme;
        for (unsigned flags = 0; flags < 16; ++flags) {
            CAPTURE(flags);
            os.high_contrast = flags & 1;
            os.reduce_transparency = flags & 2;
            os.reduce_motion = flags & 4;
            const bool over_circuit = flags & 8;
            const auto tokens = hud.layout(sizes[0], os, over_circuit)->tokens;
            CHECK(tokens.surface.a == ((flags & 11) ? 1.0f : 0.84f));
            CHECK((tokens.transition_ms == 0) == os.reduce_motion);
            CHECK(tokens.text_contrast >= 4.5);
            CHECK(tokens.control_contrast >= 3.0);
            const auto worst = [&](GuiColor foreground) {
                return std::min(ratio(foreground, tokens.surface, 0), ratio(foreground, tokens.surface, 1));
            };
            CHECK(tokens.text_contrast == Catch::Approx(worst(tokens.text)).epsilon(1e-6));
            CHECK(tokens.control_contrast == Catch::Approx(worst(tokens.control)).epsilon(1e-6));
        }
    }
    os = {};
    os.theme = GuiThemeId::Dark;
    os.accent = OsRgb{94, 94, 94};
    const auto safe = hud.layout(sizes[0], os)->tokens;
    CHECK(safe.control.hex() == safe.text.hex());
    CHECK(safe.control_contrast >= 3);
    os.high_contrast = true;
    os.brushes = SystemBrushes{{0, 0, 0}, {255, 255, 255}, {255, 255, 0}, {0, 0, 0}};
    const auto system = hud.layout(sizes[0], os)->tokens;
    CHECK(system.control.hex() == "#FFFF00");
    CHECK(system.text_contrast == 21);
}

TEST_CASE("Inspector JSON is canonical and restores transactionally", "[hud]") {
    GuiHudPresetController hud;
    CHECK(hud.state() == GuiHudPresetState{});
    CHECK(hud.value(P::Zoom) == 100);
    REQUIRE(hud.set_shortcut('j'));
    hud.toggle_inspector();
    REQUIRE(hud.activate('8'));
    REQUIRE(hud.activate('T'));
    REQUIRE(hud.set_value(P::Ambient, 1));
    REQUIRE(hud.set_value(P::SectionOffset, -100));
    REQUIRE(hud.set_value(P::Spread, 0));
    const auto json = hud.to_json();
    GuiHudPresetController copy;
    std::string error;
    REQUIRE(copy.restore_json(" " + json + "\n", error));
    CHECK(error.empty());
    CHECK(copy.state() == hud.state());
    CHECK(copy.to_json() == json);
    for (auto bad : {"", "[]", "{}", "{\"x\":1,\"x\":2}"}) {
        CHECK_FALSE(copy.restore_json(bad, error));
        CHECK_FALSE(error.empty());
    }
    const auto reject = [&](std::string_view from, std::string_view to) {
        auto bad = json;
        const auto start = bad.find(from);
        REQUIRE(start != std::string::npos);
        bad.replace(start, from.size(), to);
        CHECK_FALSE(copy.restore_json(bad, error));
        CHECK_FALSE(error.empty());
        CHECK(copy.state() == hud.state());
    };
    reject("version\":1", "version\":2");
    reject("false", "1");
    reject("\"J\"", "\"F\"");
    reject("preset\":8", "preset\":0");
    reject("overlay\":3", "overlay\":4");
    reject("ambient\":1", "ambient\":2");
    reject("spread\":0", "spread\":0.1");
    reject("offset\":-100", "offset\":-101");
    reject("zoom", "other");
    reject("layer\":0", "layer\":4294967296");
}

TEST_CASE("Offline snapshot projects the controller state and the computed pixel boxes", "[hud]") {
    GuiHudPresetController hud;
    OsAppearance os;
    os.theme = GuiThemeId::Dark;
    os.dpi_percent = 200;
    const auto ambient = hud.preview_html(sizes[0], os);
    CHECK(ambient.find("<aside") == std::string::npos);
    CHECK(ambient.find("aria-label=\"Board H - Show Inspector\"") != std::string::npos);
    CHECK(ambient.find("@supports not (color:color-mix") != std::string::npos);
    CHECK(ambient.find("color-mix(in srgb") != std::string::npos);
    CHECK(ambient.find("left:8px;top:8px;width:160px;height:56px") != std::string::npos);
    CHECK(ambient.find("2 Assembled") != std::string::npos);

    hud.toggle_inspector();
    os.reduce_transparency = true;
    os.reduce_motion = true;
    const auto assembled = hud.preview_html(sizes[0], os);
    CHECK(assembled == hud.preview_html(sizes[0], os));
    CHECK(assembled.find("--glass:color-mix") == std::string::npos);
    CHECK(assembled.find("--duration:0ms") != std::string::npos);
    CHECK(assembled.find("font:24px system-ui") != std::string::npos);
    CHECK(assembled.find("tabular-nums") != std::string::npos);
    CHECK(assembled.find("Ghost Enclosure") != std::string::npos);
    CHECK(assembled.find("Hide Inspector") != std::string::npos);
    for (auto label : {"1 Exploded", "2 Assembled", "3 Copper/Coils", "4 Bottom I/O", "5 Silkscreen",
                       "6 Pads/Finish", "7 Top Logic", "8 Mechanical/Shields", "F EM Field",
                       "C Housing Cutaway", "T Electro-Thermal"})
        CHECK(assembled.find(label) != std::string::npos);
    REQUIRE(hud.activate('T'));
    const auto thermal = hud.preview_html(sizes[0], os);
    CHECK(thermal.find("aria-pressed=\"true\" aria-keyshortcuts=\"T\"") != std::string::npos);
    CHECK(thermal.find("<output aria-live=polite aria-label=\"Electro-Thermal\"") != std::string::npos);
    CHECK(thermal.find("Load Case") != std::string::npos);
    CHECK(thermal.find("Ghost Enclosure") == std::string::npos);
    REQUIRE(hud.activate('1'));
    CHECK(hud.preview_html(sizes[3], os).find("Spread<input type=range min=0 max=100") != std::string::npos);
}

}  // namespace
