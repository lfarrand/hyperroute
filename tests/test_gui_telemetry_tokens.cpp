// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_telemetry_tokens.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::gui_telemetry;

constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double nan_value = std::numeric_limits<double>::quiet_NaN();

void audit(const TelemetryTokenSet& t, bool solid) {
    CHECK(t.hud_solid.a == 1);
    CHECK((t.hud_glass.a == 1) == solid);
    CHECK(t.hud_glass.a > 0);
    CHECK(t.hud_glass.hex() == t.hud_solid.hex());
    auto check_surface = [&](GuiColor bg) {
        CHECK(bg.a == 1);
        CHECK(contrast_ratio(t.text, bg) >= 7);
        CHECK(contrast_ratio(t.measured, bg) >= 7);
        CHECK(contrast_ratio(t.parameter, bg) >= 4.5);
        CHECK(contrast_ratio(t.border, bg) >= 3);
    };
    check_surface(t.hud_solid);
    for (auto backdrop : {t.canvas_void, t.vignette}) {
        check_surface(backdrop);
        const auto g = t.hud_glass;
        const float a = g.a;
        check_surface({g.r * a + backdrop.r * (1 - a), g.g * a + backdrop.g * (1 - a),
                       g.b * a + backdrop.b * (1 - a)});
    }
    for (auto ink : {t.pass, t.warn, t.hold, t.unassessed}) {
        CHECK(ink.surface.a == 1);
        CHECK(contrast_ratio(ink.text, ink.surface) >= 4.5);
        CHECK(contrast_ratio(ink.text, t.hud_solid) >= 3);
    }
}

TEST_CASE("Telemetry checks composited WCAG pairs for every preset and accessibility mode",
          "[gui_telemetry]") {
    const auto black = GuiColor::from_hex("#000000"), white = GuiColor::from_hex("#FFFFFF");
    CHECK(relative_luminance(black) == 0);
    CHECK(relative_luminance(white) == Catch::Approx(1));
    CHECK(contrast_ratio(white, black) == Catch::Approx(21));
    CHECK(contrast_ratio({1, 1, 1, 0.5f}, black) == Catch::Approx(5.28082));
    REQUIRE(gui_all_theme_presets().size() == 8);
    GuiAppearancePrefs prefs;
    for (const auto preset : gui_all_theme_presets()) {
        prefs.builtin_preset = preset;
        for (bool high : {false, true}) {
            for (bool reduce : {false, true}) {
                for (float contrast : {0.75f, 1.0f, 1.5f}) {
                    CAPTURE(preset, high, reduce, contrast);
                    prefs.adjustments.contrast = contrast;
                    auto t = resolve_tokens(prefs, GuiThemeId::Dark, {high, reduce});
                    CHECK(t.preset == preset);
                    CHECK(t.parameter.r > t.parameter.g);
                    CHECK(t.parameter.g > t.parameter.b);
                    CHECK(t.measured.b > t.measured.r);
                    audit(t, high || reduce);
                }
            }
        }
    }
    prefs.selection_kind = GuiThemeSelectionKind::System;
    for (auto id : {GuiThemeId::Light, GuiThemeId::Dark}) {
        const auto t = resolve_tokens(prefs, id);
        CHECK(t.preset == (id == GuiThemeId::Light ? GuiThemePresetId::Light : GuiThemePresetId::Dark));
        audit(t, false);
    }
}

TEST_CASE("Custom telemetry honors readable accents and repairs or refuses unsafe preferences",
          "[gui_telemetry]") {
    GuiAppearancePrefs prefs;
    prefs.selection_kind = GuiThemeSelectionKind::Custom;
    prefs.active_custom_name = "Scope";
    prefs.custom_themes.push_back({"Scope", GuiThemePresetId::Dark, {}, {{"accent_secondary", "#FEDD22"}}});
    CHECK(resolve_tokens(prefs, GuiThemeId::Light).parameter.hex() == "#FEDD22");
    auto& overrides = prefs.custom_themes.front().color_overrides;
    for (const auto* name : {"canvas_bg", "card_bg", "text_primary", "accent_secondary", "border_strong",
                             "status_ok_bg", "status_ok_fg", "status_warn_fg", "status_error_fg"})
        overrides[name] = "#888888";
    audit(resolve_tokens(prefs, GuiThemeId::Light), false);
    audit(resolve_tokens(prefs, GuiThemeId::Light, {true}), true);
    CHECK_THROWS_AS(resolve_tokens(prefs, GuiThemeId::Dark, {false, false, NAN}), std::invalid_argument);
    // Each can support bright text alone, but their combined channel
    // bound cannot guarantee it everywhere over glass.
    overrides["canvas_bg"] = "#FF0000";
    overrides["card_bg"] = "#0000FF";
    CHECK_THROWS_AS(resolve_tokens(prefs, GuiThemeId::Dark), std::invalid_argument);
    prefs.adjustments.contrast = 0;
    CHECK_THROWS_AS(resolve_tokens(prefs, GuiThemeId::Dark), std::invalid_argument);
}

TEST_CASE("Dense metric rows and measured KPI extents reflow at every text scale", "[gui_telemetry]") {
    const auto row = metric_row({"Peak Copper", Status::Pass}, 24.8, 85, "°C");
    CHECK(row.heading.status == Status::Pass);
    auto metric = render_metric_row_html(row);
    CHECK(metric.find("&#9679;</span> PASS") != std::string::npos);
    CHECK(metric.find("</p><b>24.8 / 85.0 °C</b>") != std::string::npos);
    CHECK(render_metric_row_html({{"<Probe>", Status::Stale}, "A&B"}).find("&lt;Probe&gt;") != std::string::npos);
    CHECK(row.readout == "24.8 / 85.0 °C");
    CHECK(metric_row({"Checks"}, 7, 7, "GATES", 0).readout == "7 / 7 GATES");
    CHECK_THROWS_AS(metric_row({}, nan_value, 2, "A"), std::invalid_argument);
    CHECK_THROWS_AS(metric_row({}, 1, infinity, "A"), std::invalid_argument);
    CHECK_THROWS_AS(metric_row({}, 1, 2, "A", 10), std::invalid_argument);

    GuiAppearancePrefs prefs;
    prefs.adjustments.text_size = 10;
    float previous = 0;
    for (float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        const auto t = resolve_tokens(prefs, GuiThemeId::Dark, {false, false, scale});
        CHECK(t.text_px == 12 * scale);
        CHECK(t.numeral_px == 12 * scale);
        CHECK(t.text_px > previous);
        previous = t.text_px;
        CHECK(t.tabular_nums);
        const std::array tiles{KpiTile{"Peak Copper", "24.8 °C", 90 * scale},
                               KpiTile{"Total Joule Loss", "1.2 W", 140 * scale}};
        for (float width : {160.f, 320.f, 540.f, 1024.f}) {
            const auto [left, right] = layout_kpis(t, width, tiles);
            CHECK(left.width >= tiles[0].content_width + 24);
            CHECK(right.width >= tiles[1].content_width + 24);
            CHECK(left.height >= t.text_px + t.hero_px + 24);
            CHECK(right.height == left.height);
            if (left.y == right.y) {
                CHECK(right.x >= left.x + left.width + 8);
                CHECK(right.x + right.width <= width);
            } else {
                CHECK(right.y >= left.y + left.height + 8);
                CHECK(width < 230 * scale + 56);
            }
        }
        CHECK_THROWS_AS(layout_kpis(t, -1, tiles), std::invalid_argument);
    }
}

TEST_CASE("All sequential maps are strictly ordered after 8-bit conversion", "[gui_telemetry]") {
    struct Expected {
        Colormap map;
        const char* start;
        const char* middle;
        const char* end;
    };
    for (auto [map, start, middle, end] : {
             Expected{Colormap::Inferno, "#000004", "#BC3754", "#FCFFA4"},
             Expected{Colormap::Magma, "#000004", "#B73779", "#FCFDBF"},
             Expected{Colormap::Viridis, "#440154", "#21918C", "#FDE725"},
             Expected{Colormap::Cividis, "#00224E", "#7D7C78", "#FEE838"}}) {
        CAPTURE(map);
        auto ramp = colormap_ramp(map);
        REQUIRE(ramp.size() == 256);
        CHECK(ramp.front().hex() == start);
        CHECK(ramp[128].hex() == middle);
        CHECK(ramp.back().hex() == end);
        CHECK(strictly_increasing_luminance(ramp));
        for (auto& color : ramp) color = GuiColor::from_hex(color.hex());
        CHECK(strictly_increasing_luminance(ramp));
        ramp[10] = ramp[9];
        CHECK_FALSE(strictly_increasing_luminance(ramp));
    }
}

TEST_CASE("Sequential legend stops remain ordered under simulated color vision deficiencies",
          "[gui_telemetry]") {
    // Machado et al. (2009), severity 1.0 matrices for protanopia,
    // deuteranopia and tritanopia. Apply in linear RGB, then clip to gamut.
    using Matrix = std::array<double, 9>;
    constexpr Matrix protan{0.152286, 1.052583, -0.204868, 0.114503, 0.786281, 0.099216,
                            -0.003882, -0.048116, 1.051998};
    constexpr Matrix deutan{0.367322, 0.860646, -0.227968, 0.280085, 0.672501, 0.047413,
                            -0.011820, 0.042940, 0.968881};
    constexpr Matrix tritan{1.255528, -0.076749, -0.178779, -0.078411, 0.930809, 0.147602,
                            0.004733, 0.691367, 0.303900};
    for (auto map : {Colormap::Inferno, Colormap::Magma, Colormap::Viridis, Colormap::Cividis}) {
        const auto legend = make_legend(map, 0, 100, "%");
        for (const auto& m : {protan, deutan, tritan}) {
            double previous = -1;
            for (const auto& stop : legend.stops) {
                const auto c = stop.color;
                auto linear = [](float v) { return relative_luminance({v, v, v}); };
                auto channel = [&](int i) {
                    return std::clamp(m[i] * linear(c.r) + m[i + 1] * linear(c.g) + m[i + 2] * linear(c.b),
                                      0.0, 1.0);
                };
                const double luminance = 0.2126 * channel(0) + 0.7152 * channel(3) + 0.0722 * channel(6);
                CHECK(luminance > previous);
                previous = luminance;
            }
        }
    }
}

TEST_CASE("Calibrated legends center delta and reject invalid ranges", "[gui_telemetry]") {
    const auto heat = make_legend(Colormap::Inferno, 20, 100, "°C");
    CHECK(std::string(heat.provenance) == "SIMULATED");
    const auto ramp = colormap_ramp(heat.map);
    for (unsigned i = 0; i < 5; ++i) {
        CHECK(heat.stops[i].value == 20 + 20 * i);
        CHECK(heat.stops[i].label == std::to_string(20 + 20 * i) + " °C");
        CHECK(heat.stops[i].color.hex() == ramp[(255 * i + 2) / 4].hex());
    }
    const auto field = make_legend(Colormap::Viridis, 0.1, 0.3, "T");
    CHECK(field.stops[1].label == "0.15 T");
    const auto narrow = make_legend(Colormap::Cividis, 1, 1.0000001, "V/m");
    CHECK(narrow.stops[0].label != narrow.stops[1].label);
    const auto delta = make_legend(Colormap::DivergingDelta, -5, 3, "mV");
    CHECK(delta.stops[0].value == -5);
    CHECK(delta.stops[4].value == 5);
    CHECK(delta.stops[2].label == "0 mV");
    const auto d = colormap_ramp(delta.map);
    CHECK(d[127].hex() == d[128].hex());
    CHECK(d[128].r == d[128].g);
    CHECK(d[128].g == d[128].b);
    for (std::size_t i = 1; i < 128; ++i) {
        CHECK(relative_luminance(d[i - 1]) < relative_luminance(d[i]));
        CHECK(relative_luminance(d[256 - i]) < relative_luminance(d[255 - i]));
    }
    for (double bad : {nan_value, infinity, -infinity}) {
        CHECK_THROWS_AS(make_legend(heat.map, bad, 1, "C"), std::invalid_argument);
        CHECK_THROWS_AS(make_legend(delta.map, 0, bad, "mV"), std::invalid_argument);
    }
    CHECK_THROWS_AS(make_legend(heat.map, 0, 1, " "), std::invalid_argument);
    CHECK_THROWS_AS(make_legend(heat.map, 1, 1, "C"), std::invalid_argument);
    CHECK_THROWS_AS(make_legend(heat.map, 1, std::nextafter(1., 2.), "C"), std::invalid_argument);
}

PromptStudioHud passing_hud() {
    return {{{"Schematic", Status::Pass}, {"Routing", Status::Pass}}, 12, 12,
            {{"DRC", Status::Pass}, {"ERC", Status::Pass}}, true};
}

TEST_CASE("Verification HUD separates automated checks from the review hold", "[gui_telemetry]") {
    auto hud = passing_hud();
    CHECK(summarize(hud).review_hold);
    CHECK(summarize(hud).auto_verified);
    const auto html = render_prompt_studio_hud_html(hud);
    for (auto required : {"<aside", "role=\"status\"", "aria-live=\"polite\"", "Pipeline", "Schematic", "Routing",
                          "BOM parts <b>12", "Verified pinouts <b>100%", "2 / 2 GATES", "DRC", "ERC",
                          "&#9679;", "PASS", "AUTO-VERIFIED", "REVIEW HOLD"})
        CHECK(html.find(required) != std::string::npos);
    hud.review_hold = false;
    hud.gates[1].status = Status::Signed;
    CHECK(render_prompt_studio_hud_html(hud).find("SIGNED") != std::string::npos);
    CHECK(render_prompt_studio_hud_html(hud).find("REVIEW HOLD") == std::string::npos);
    auto held = [](const PromptStudioHud& input) {
        auto result = render_prompt_studio_hud_html(input);
        CHECK(result.find("AUTO-VERIFIED") == std::string::npos);
        CHECK(result.find("REVIEW HOLD") != std::string::npos);
        return result;
    };
    CHECK(held({}).find("UNASSESSED") != std::string::npos);
    for (auto status : {Status::Hold, Status::Warn, Status::Running, Status::Unassessed, Status::Stale, Status::Fail}) {
        hud.gates.front().status = status;
        CHECK(held(hud).find("1 / 2 GATES") != std::string::npos);
    }
    hud.gates.front().status = Status::Pass;
    hud.stages.front().status = Status::Running;
    CHECK(held(hud).find("RUNNING") != std::string::npos);
    hud.stages.front().status = Status::Pass;
    hud.bom_parts = 1001;
    hud.verified_pinouts = 1000;
    CHECK(held(hud).find("99%") != std::string::npos);
    auto no_gates = passing_hud();
    no_gates.gates.clear();
    held(no_gates);
    auto no_stages = passing_hud();
    no_stages.stages.clear();
    held(no_stages);
    hud.verified_pinouts = 1002;
    CHECK_THROWS_AS(render_prompt_studio_hud_html(hud), std::invalid_argument);
}

TEST_CASE("Static dock labels cannot introduce markup, stylesheet rules or executable attributes",
          "[gui_telemetry]") {
    const auto t = resolve_tokens({}, GuiThemeId::Dark);
    auto hud = passing_hud();
    hud.stages[0] = {"<script>alert('P&N')</script>", Status::Warn};
    hud.gates[1] = {"<a href=\"javascript:x\" onclick=x onerror=x>fault</a>", Status::Hold};
    const auto html = render_prompt_studio_hud_html(hud);
    const auto css = render_css_custom_properties(t);
    for (auto forbidden : {"<script", "<style", "style=", "javascript:", "onclick=", "onerror=", "url(", "@import"}) {
        CHECK(html.find(forbidden) == std::string::npos);
        CHECK(css.find(forbidden) == std::string::npos);
    }
    CHECK(html.find("&lt;script&gt;") != std::string::npos);
    CHECK(html.find("P&amp;N") != std::string::npos);
    CHECK(html.find("WARN") != std::string::npos);
    CHECK(html.find("pill hold") != std::string::npos);
    CHECK(css.find("font-variant-numeric: tabular-nums") != std::string::npos);
    CHECK(css.find("--kr-measured:" + t.measured.hex()) != std::string::npos);
    CHECK(css.find("background:var(--kr-hud-solid)") != std::string::npos);
    CHECK(css.find("forced-colors:active") != std::string::npos);
    CHECK(css == render_css_custom_properties(t));
}

TEST_CASE("Telemetry schema v1 preserves order, escaping, palette, calibrated stops and hold",
          "[gui_telemetry]") {
    auto hud = passing_hud();
    hud.stages[0].label = "A \"quoted\" net\nB\\C <&> µ";
    const auto t = resolve_tokens({}, GuiThemeId::Dark);
    const std::vector legends{make_legend(Colormap::Magma, 0, 20, "mV"),
                              make_legend(Colormap::Cividis, 1, 3, "V/m")};
    const auto encoded = to_json(t, hud, legends);
    CHECK(encoded == to_json(resolve_tokens({}, GuiThemeId::Dark), hud, legends));
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(encoded).parse(root, error));
    const auto& fields = root.obj_val;
    CHECK(fields.at("schema_version").int_val == 1);
    CHECK(fields.at("tabular_nums").bool_val);
    CHECK(fields.at("colors").obj_val.at("parameter").str_val == t.parameter.hex());
    const auto& state = fields.at("hud").obj_val;
    CHECK(state.at("review_hold").bool_val);
    CHECK(state.at("auto_verified").bool_val);
    CHECK(state.at("stages").arr_val.at(0).obj_val.at("label").str_val == hud.stages[0].label);
    CHECK(state.at("gates").arr_val.at(1).obj_val.at("label").str_val == "ERC");
    const auto& maps = fields.at("legends").arr_val;
    REQUIRE(maps.size() == 2);
    CHECK(maps[0].obj_val.at("map").str_val == "Magma");
    CHECK(maps[1].obj_val.at("provenance").str_val == "SIMULATED");
    CHECK(maps[1].obj_val.at("stops").arr_val.at(2).obj_val.at("label").str_val == "2 V/m");
    CHECK(maps[1].obj_val.at("ramp").arr_val.size() == 256);
    hud.review_hold = false;
    CHECK(to_json(t, hud).find("\"review_hold\":false") != std::string::npos);
    CHECK(to_json(t, {}).find("\"auto_verified\":false") != std::string::npos);
}

}  // namespace
