// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "kr/gui_theme_custom.hpp"

namespace fs = std::filesystem;

namespace {

fs::path make_temp_dir(const std::string& suffix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path() / ("kr_theme_custom_" + suffix + "_" + std::to_string(stamp));
    fs::create_directories(dir);
    return dir;
}

std::string read_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

}  // namespace

TEST_CASE("All eight built-in presets pass WCAG 2.1 AA contrast checks", "[gui_theme_custom]") {
    const auto& presets = kr::gui_all_theme_presets();
    REQUIRE(presets.size() == 8);

    std::set<std::string> keys;
    std::set<std::string> labels;
    for (kr::GuiThemePresetId id : presets) {
        const std::string key = kr::gui_theme_preset_key(id);
        const std::string label = kr::gui_theme_preset_label(id);
        CHECK(keys.insert(key).second);
        CHECK(labels.insert(label).second);

        kr::GuiThemePresetId parsed = kr::GuiThemePresetId::Dark;
        CHECK(kr::gui_parse_theme_preset(key, parsed));
        CHECK(parsed == id);
        CHECK(kr::gui_parse_theme_preset("  " + label + "  ", parsed));
        CHECK(parsed == id);

        const kr::GuiThemeTokens tokens = kr::gui_builtin_preset_tokens(id);
        const kr::GuiContrastReport report = kr::gui_check_theme_contrast(tokens, false);
        INFO("Preset: " << label << ", warnings: " << (report.warnings.empty() ? "none" : report.warnings.front()));
        CHECK(report.passed_all);
        CHECK(report.warnings.empty());
        CHECK(report.min_normal_text_ratio >= 4.5);
        CHECK(report.min_large_text_ratio >= 3.0);
        CHECK(report.min_ui_control_ratio >= 3.0);
        CHECK(report.min_focus_indicator_ratio >= 3.0);
    }

    kr::GuiThemePresetId bad = kr::GuiThemePresetId::Dark;
    CHECK(!kr::gui_parse_theme_preset("sepia", bad));

    // Verify alpha compositing in WCAG contrast ratio calculation.
    const kr::GuiColor white{1.0f, 1.0f, 1.0f, 1.0f};
    const kr::GuiColor black{0.0f, 0.0f, 0.0f, 1.0f};
    const kr::GuiColor half_white{1.0f, 1.0f, 1.0f, 0.5f};
    CHECK(kr::gui_wcag_contrast_ratio(white, black) == Catch::Approx(21.0).margin(0.01));
    CHECK(kr::gui_wcag_contrast_ratio(half_white, black) < 21.0);
    CHECK(kr::gui_wcag_contrast_ratio(half_white, black) > 4.5);

    // Verify system appearance selection resolves to Dark or Light.
    kr::GuiAppearancePrefs prefs;
    prefs.selection_kind = kr::GuiThemeSelectionKind::System;
    const std::vector<std::string> fonts{"Inter", "Segoe UI"};
    const auto resolved_dark = kr::gui_resolve_appearance(prefs, kr::GuiThemeId::Dark, fonts);
    const auto resolved_light = kr::gui_resolve_appearance(prefs, kr::GuiThemeId::Light, fonts);
    CHECK(resolved_dark.base_preset == kr::GuiThemePresetId::Dark);
    CHECK(resolved_dark.is_dark);
    CHECK(resolved_dark.contrast.passed_all);
    CHECK(resolved_light.base_preset == kr::GuiThemePresetId::Light);
    CHECK(!resolved_light.is_dark);
    CHECK(resolved_light.contrast.passed_all);

    // Selection kind labels and parser.
    kr::GuiThemeSelectionKind kind = kr::GuiThemeSelectionKind::BuiltIn;
    CHECK(std::string(kr::gui_theme_selection_kind_key(kr::GuiThemeSelectionKind::System)) == "system");
    CHECK(std::string(kr::gui_theme_selection_kind_key(kr::GuiThemeSelectionKind::BuiltIn)) == "builtin");
    CHECK(std::string(kr::gui_theme_selection_kind_key(kr::GuiThemeSelectionKind::Custom)) == "custom");
    CHECK(kr::gui_parse_theme_selection_kind("SYSTEM", kind));
    CHECK(kind == kr::GuiThemeSelectionKind::System);
    CHECK(kr::gui_parse_theme_selection_kind("builtin", kind));
    CHECK(kind == kr::GuiThemeSelectionKind::BuiltIn);
    CHECK(kr::gui_parse_theme_selection_kind("custom", kind));
    CHECK(kind == kr::GuiThemeSelectionKind::Custom);
    CHECK(!kr::gui_parse_theme_selection_kind("invalid", kind));
}

TEST_CASE("Board palettes keep net identity and layer visibility independent of color", "[gui_theme_custom]") {
    const auto& palettes = kr::gui_all_board_palettes();
    REQUIRE(palettes.size() == 3);

    kr::GuiBoardPaletteId parsed = kr::GuiBoardPaletteId::Vivid;
    CHECK(kr::gui_parse_board_palette("Vivid", parsed));
    CHECK(parsed == kr::GuiBoardPaletteId::Vivid);
    CHECK(kr::gui_parse_board_palette("classic", parsed));
    CHECK(parsed == kr::GuiBoardPaletteId::Classic);
    CHECK(kr::gui_parse_board_palette("Altium-style", parsed));
    CHECK(parsed == kr::GuiBoardPaletteId::AltiumStyle);
    CHECK(kr::gui_parse_board_palette("altium", parsed));
    CHECK(parsed == kr::GuiBoardPaletteId::AltiumStyle);
    CHECK(!kr::gui_parse_board_palette("monochrome", parsed));

    const std::vector<kr::GuiBoardLayerState> layers{
        {0, "F.Cu", true, 0, true},
        {1, "In1.Cu", true, 0, true},
        {2, "In2.Cu", true, 1, false},
        {3, "In7.Cu", true, 6, true},
        {31, "B.Cu", true, 7, true},
        {36, "F.SilkS", false, 0, true},
        {37, "B.SilkS", false, 0, false},
        {44, "Edge.Cuts", false, 0, true},
        {48, "User.1", false, 0, true},
    };
    const std::vector<kr::GuiBoardNetItem> items{
        {10, "VCC_3V3", 0, "seg_1"},
        {11, "GND", 1, "seg_2"},
        {12, "USB_DP", 2, "seg_3"},
        {13, "USB_DM", 3, "seg_4"},
        {14, "CLK_OUT", 31, "seg_5"},
        {0, "", 36, "silk_1"},
        {0, "", 37, "silk_2"},
        {0, "", 44, "edge_1"},
        {0, "", 48, "user_1"},
        {99, "ORPHAN", 999, "missing_layer_item"},
    };

    std::vector<std::vector<kr::GuiBoardRenderedItem>> projected;
    std::set<std::string> front_colors;
    for (kr::GuiBoardPaletteId pid : palettes) {
        const kr::GuiBoardPaletteTokens p = kr::gui_board_palette_tokens(pid);
        CHECK(std::string(kr::gui_board_palette_key(pid)) == p.key);
        CHECK(std::string(kr::gui_board_palette_label(pid)) == p.label);
        const kr::GuiContrastReport report = kr::gui_check_board_palette_contrast(p);
        INFO("Board palette: " << p.label);
        CHECK(report.passed_all);
        CHECK(report.min_ui_control_ratio >= 3.0);
        CHECK(report.min_focus_indicator_ratio >= 3.0);
        front_colors.insert(p.copper_front.hex());
        projected.push_back(kr::gui_project_board_items(p, layers, items));
    }
    CHECK(front_colors.size() == 3);

    // Compare projected items across all three palettes: only colors may differ.
    for (std::size_t p_idx = 1; p_idx < projected.size(); ++p_idx) {
        REQUIRE(projected[p_idx].size() == projected[0].size());
        for (std::size_t i = 0; i < projected[0].size(); ++i) {
            CHECK(projected[p_idx][i].net_id == projected[0][i].net_id);
            CHECK(projected[p_idx][i].net_name == projected[0][i].net_name);
            CHECK(projected[p_idx][i].layer_id == projected[0][i].layer_id);
            CHECK(projected[p_idx][i].layer_name == projected[0][i].layer_name);
            CHECK(projected[p_idx][i].item_id == projected[0][i].item_id);
            CHECK(projected[p_idx][i].visible == projected[0][i].visible);
        }
    }

    // Hidden layer items stay hidden and unknown layer stays hidden.
    CHECK(projected[0][2].visible == false);
    CHECK(projected[0][6].visible == false);
    CHECK(projected[0][9].visible == false);

    // Board palette contrast check detects low-contrast board colors.
    kr::GuiBoardPaletteTokens low_palette = kr::gui_board_palette_tokens(kr::GuiBoardPaletteId::Vivid);
    low_palette.copper_front = low_palette.board_bg;
    low_palette.selection_highlight = low_palette.board_bg;
    const kr::GuiContrastReport bad_board = kr::gui_check_board_palette_contrast(low_palette);
    CHECK(!bad_board.passed_all);
    CHECK(bad_board.warnings.size() >= 2);
}

TEST_CASE("Large text clamps compact rows and missing font uses fallback", "[gui_theme_custom]") {
    kr::GuiAppearancePrefs prefs;
    prefs.selection_kind = kr::GuiThemeSelectionKind::BuiltIn;
    prefs.builtin_preset = kr::GuiThemePresetId::Workbench;
    prefs.adjustments.text_size = 24.0f;
    prefs.adjustments.row_height = 18.0f;
    prefs.adjustments.corner_radius = 10.0f;
    prefs.adjustments.padding = 16.0f;
    prefs.adjustments.depth = 0.80f;
    prefs.adjustments.lit_edges = 0.70f;
    prefs.adjustments.font_family = "MissingEngineeringFont";

    const std::vector<std::string> installed{"Noto Sans", "DejaVu Sans"};
    const kr::GuiResolvedTheme resolved = kr::gui_resolve_appearance(prefs, kr::GuiThemeId::Dark, installed);

    CHECK(resolved.row_height_clamped);
    CHECK(resolved.requested_row_height == Catch::Approx(18.0f));
    CHECK(resolved.effective_row_height == Catch::Approx(kr::gui_min_row_height_for_text(24.0f)));
    CHECK(resolved.effective_row_height >= 36.0f);
    CHECK(resolved.tokens.font_size_base == Catch::Approx(24.0f));
    CHECK(resolved.tokens.radius_control == Catch::Approx(10.0f));
    CHECK(resolved.tokens.spacing_md == Catch::Approx(16.0f));
    CHECK(resolved.depth_elevation_px == Catch::Approx(10.0f));
    CHECK(resolved.lit_edge_alpha > 0.2f);

    CHECK(resolved.font.fallback_used);
    CHECK(resolved.font.requested_family == "MissingEngineeringFont");
    CHECK(resolved.font.resolved_family == "Noto Sans");
    CHECK(!resolved.font.notice.empty());

    // Exact match does not trigger fallback.
    const auto exact = kr::gui_resolve_font_family("noto sans", installed);
    CHECK(!exact.fallback_used);
    CHECK(exact.resolved_family == "Noto Sans");

    // Non-priority installed list falls back deterministically to first sorted font.
    const auto custom_list = kr::gui_resolve_font_family("NoSuchFont", {"Zeta Sans", "Alpha Mono"});
    CHECK(custom_list.fallback_used);
    CHECK(custom_list.resolved_family == "Alpha Mono");

    // Empty font list falls back to "default".
    const auto empty_list = kr::gui_resolve_font_family("NoSuchFont", {});
    CHECK(empty_list.fallback_used);
    CHECK(empty_list.resolved_family == "default");

    // Normal text with default row height does not clamp.
    prefs.adjustments.text_size = 15.0f;
    prefs.adjustments.row_height = 28.0f;
    const kr::GuiResolvedTheme normal = kr::gui_resolve_appearance(prefs, kr::GuiThemeId::Dark, installed);
    CHECK(!normal.row_height_clamped);
    CHECK(normal.effective_row_height == Catch::Approx(28.0f));
}

TEST_CASE("Adjustment validation rejects out-of-range and non-finite values", "[gui_theme_custom]") {
    std::string err;
    kr::GuiThemeAdjustments base;
    CHECK(kr::gui_validate_theme_adjustments(base, err));

    auto check_bad = [&](auto mutator) {
        kr::GuiThemeAdjustments bad = base;
        mutator(bad);
        std::string local_err;
        CHECK(!kr::gui_validate_theme_adjustments(bad, local_err));
        CHECK(!local_err.empty());
    };

    check_bad([](auto& a) { a.contrast = 0.50f; });
    check_bad([](auto& a) { a.contrast = std::numeric_limits<float>::quiet_NaN(); });
    check_bad([](auto& a) { a.brightness = 0.50f; });
    check_bad([](auto& a) { a.depth = -0.10f; });
    check_bad([](auto& a) { a.corner_radius = 20.0f; });
    check_bad([](auto& a) { a.padding = 2.0f; });
    check_bad([](auto& a) { a.row_height = 60.0f; });
    check_bad([](auto& a) { a.lit_edges = 1.50f; });
    check_bad([](auto& a) { a.text_size = 8.0f; });
    check_bad([](auto& a) { a.font_family = "   "; });
    check_bad([](auto& a) { a.font_family = "Bad\nFont"; });
}

TEST_CASE("Built-in presets are immutable against Save as new and JSON import", "[gui_theme_custom]") {
    kr::GuiThemePreviewSession session;
    const kr::GuiAppearancePrefs original_active = session.active();
    const std::vector<std::string> forbidden{
        "Dark", "dark", " LIGHT ", "Workbench", "work-bench",
        "Night", "Daylight", "Warm", "Graphite", "Neon", "System", "auto",
    };

    for (const auto& name : forbidden) {
        CHECK(kr::gui_is_builtin_preset_name(name));
        std::string err;
        CHECK(!session.save_as_new(name, {}, err));
        CHECK(err.find("built-in preset") != std::string::npos);
        CHECK(session.active() == original_active);
        CHECK(session.preview() == original_active);

        const std::string bad_import =
            "{\"schema_version\": 1, \"name\": \"" + name + "\", \"base_preset\": \"dark\"}";
        std::string imported_name;
        CHECK(!session.import_custom_theme_json(bad_import, imported_name, err));
        CHECK(session.active() == original_active);
        CHECK(session.preview() == original_active);
    }

    // Invalid custom theme name (empty and control character).
    std::string err;
    CHECK(!kr::gui_validate_custom_theme_name("   ", err));
    CHECK(!kr::gui_validate_custom_theme_name("Lab\tTheme", err));
}

TEST_CASE("Preview session supports Save as new, Undo changes, and contrast warnings", "[gui_theme_custom]") {
    kr::GuiThemePreviewSession session;
    std::string err;
    CHECK(!session.has_pending_changes());
    CHECK(!session.can_undo());
    CHECK(!session.undo_changes());

    // Preview edits do not change active preferences until applied or saved.
    REQUIRE(session.select_preview_builtin(kr::GuiThemePresetId::Night, err));
    REQUIRE(session.set_preview_board_palette(kr::GuiBoardPaletteId::AltiumStyle, err));
    kr::GuiThemeAdjustments adj = session.preview().adjustments;
    adj.contrast = 0.75f;
    adj.brightness = 0.25f;
    REQUIRE(session.set_preview_adjustments(adj, err));
    CHECK(session.has_pending_changes());
    CHECK(session.active().builtin_preset == kr::GuiThemePresetId::Dark);
    CHECK(session.preview().builtin_preset == kr::GuiThemePresetId::Night);
    CHECK(session.preview().board_palette == kr::GuiBoardPaletteId::AltiumStyle);

    // Extreme tone adjustments produce WCAG AA contrast warnings on preview.
    const auto tone_preview = session.resolve_preview(kr::GuiThemeId::Dark, {"Inter"});
    CHECK(!tone_preview.contrast.passed_all);
    CHECK(!tone_preview.contrast.warnings.empty());

    // Undo discards uncommitted preview changes first.
    CHECK(session.undo_changes());
    CHECK(!session.has_pending_changes());
    CHECK(session.preview().builtin_preset == kr::GuiThemePresetId::Dark);

    // Save as new creates a custom theme with a low-contrast override and warns clearly.
    REQUIRE(session.select_preview_builtin(kr::GuiThemePresetId::Graphite, err));
    const std::map<std::string, std::string> low_contrast_overrides{
        {"text_primary", "#2b2b31"},
        {"focus_ring", "#242429"},
    };
    REQUIRE(session.save_as_new("Lab Low Contrast", low_contrast_overrides, err));
    CHECK(session.active().selection_kind == kr::GuiThemeSelectionKind::Custom);
    CHECK(session.active().active_custom_name == "Lab Low Contrast");
    CHECK(!session.has_pending_changes());

    const auto active_resolved = session.resolve_active(kr::GuiThemeId::Dark, {"Inter"});
    CHECK(active_resolved.is_custom);
    CHECK(!active_resolved.contrast.passed_all);
    CHECK(!active_resolved.contrast.warnings.empty());
    CHECK(active_resolved.contrast.warnings.front().find("Custom theme warning:") == 0);

    // Duplicate Save as new is rejected without changing state.
    CHECK(!session.save_as_new("lab low contrast", {}, err));

    // Export and re-import custom theme round trip.
    std::string exported_json;
    REQUIRE(session.export_custom_theme_json("Lab Low Contrast", exported_json, err));
    std::string missing_json;
    CHECK(!session.export_custom_theme_json("Unknown Theme", missing_json, err));

    std::string imported_name;
    REQUIRE(session.import_custom_theme_json(exported_json, imported_name, err));
    CHECK(imported_name == "Lab Low Contrast");

    // Select system, apply preview, select custom, and undo committed states.
    REQUIRE(session.select_preview_system(err));
    REQUIRE(session.apply_preview(err));
    CHECK(session.active().selection_kind == kr::GuiThemeSelectionKind::System);
    REQUIRE(session.select_preview_custom("Lab Low Contrast", err));
    CHECK(session.preview().selection_kind == kr::GuiThemeSelectionKind::Custom);
    CHECK(!session.select_preview_custom("No Such Theme", err));

    CHECK(session.undo_changes());  // discards preview selection
    CHECK(session.active().selection_kind == kr::GuiThemeSelectionKind::System);
    CHECK(session.undo_changes());  // restores previous committed state
    CHECK(session.active().selection_kind == kr::GuiThemeSelectionKind::Custom);

    // Invalid preview operations leave draft and committed unchanged.
    const kr::GuiAppearancePrefs snap_active = session.active();
    const kr::GuiAppearancePrefs snap_preview = session.preview();
    kr::GuiThemeAdjustments invalid_adj;
    invalid_adj.padding = 99.0f;
    CHECK(!session.set_preview_adjustments(invalid_adj, err));
    CHECK(!session.set_preview_board_palette(static_cast<kr::GuiBoardPaletteId>(99), err));
    CHECK(!session.select_preview_builtin(static_cast<kr::GuiThemePresetId>(99), err));
    CHECK(session.active() == snap_active);
    CHECK(session.preview() == snap_preview);
}

TEST_CASE("Versioned JSON round trip, invalid JSON rejection, reload, and design byte invariance",
          "[gui_theme_custom]") {
    kr::GuiThemePreviewSession session;
    std::string err;

    kr::GuiAppearancePrefs prefs;
    prefs.selection_kind = kr::GuiThemeSelectionKind::Custom;
    prefs.builtin_preset = kr::GuiThemePresetId::Warm;
    prefs.active_custom_name = "Copper Bench \"A\"";
    prefs.board_palette = kr::GuiBoardPaletteId::Classic;
    prefs.adjustments.contrast = 1.125f;
    prefs.adjustments.brightness = -0.05f;
    prefs.adjustments.depth = 0.60f;
    prefs.adjustments.corner_radius = 8.5f;
    prefs.adjustments.padding = 14.0f;
    prefs.adjustments.row_height = 30.0f;
    prefs.adjustments.lit_edges = 0.40f;
    prefs.adjustments.font_family = "Inter";
    prefs.adjustments.text_size = 16.0f;

    kr::GuiThemeDefinition def;
    def.name = prefs.active_custom_name;
    def.base_preset = kr::GuiThemePresetId::Warm;
    def.adjustments = prefs.adjustments;
    def.color_overrides = {{"focus_ring", "#1D4ED8"}};
    prefs.custom_themes.push_back(def);

    REQUIRE(session.update_preview(prefs, err));
    REQUIRE(session.apply_preview(err));

    const std::string json = kr::gui_serialize_appearance_prefs_json(session.active());
    kr::GuiAppearancePrefs parsed;
    REQUIRE(kr::gui_parse_appearance_prefs_json(json, parsed, err));
    CHECK(parsed == session.active());

    // Single theme export and import round trip.
    const std::string theme_json = kr::gui_export_custom_theme_json(def);
    kr::GuiThemeDefinition parsed_def;
    REQUIRE(kr::gui_import_custom_theme_json(theme_json, parsed_def, err));
    CHECK(parsed_def == def);

    // Every invalid JSON payload must fail without mutating existing preferences.
    const std::vector<std::string> invalid_prefs_payloads{
        "not json",
        "[]",
        "{\"selection_kind\": \"builtin\"}",
        "{\"schema_version\": 2}",
        "{\"schema_version\": 1.5}",
        "{\"schema_version\": 1, \"unknown\": true}",
        "{\"schema_version\": 1, \"selection_kind\": \"bogus\"}",
        "{\"schema_version\": 1, \"builtin_preset\": \"sepia\"}",
        "{\"schema_version\": 1, \"active_custom_name\": 42}",
        "{\"schema_version\": 1, \"board_palette\": \"rainbow\"}",
        "{\"schema_version\": 1, \"adjustments\": []}",
        "{\"schema_version\": 1, \"adjustments\": {\"contrast\": 9.0}}",
        "{\"schema_version\": 1, \"adjustments\": {\"contrast\": \"high\"}}",
        "{\"schema_version\": 1, \"adjustments\": {\"font_family\": 7}}",
        "{\"schema_version\": 1, \"adjustments\": {\"extra\": 1}}",
        "{\"schema_version\": 1, \"custom_themes\": {}}",
        "{\"schema_version\": 1, \"custom_themes\": [{\"name\": \"Dark\"}]}",
        "{\"schema_version\": 1, \"custom_themes\": [{\"name\": \"A\"}, {\"name\": \"a\"}]}",
        "{\"schema_version\": 1, \"selection_kind\": \"custom\", \"active_custom_name\": \"\"}",
        "{\"schema_version\": 1, \"selection_kind\": \"custom\", \"active_custom_name\": \"Missing\"}",
        "{\"schema_version\": 1, \"custom_themes\": [{\"name\": \"A\", \"color_overrides\": {\"bad_tok\": \"#FFFFFF\"}}]}",
        "{\"schema_version\": 1, \"custom_themes\": [{\"name\": \"A\", \"color_overrides\": {\"focus_ring\": \"#ZZZZZZ\"}}]}",
    };

    const kr::GuiAppearancePrefs sentinel = session.active();
    for (const auto& payload : invalid_prefs_payloads) {
        kr::GuiAppearancePrefs out = sentinel;
        std::string parse_err;
        INFO("Payload: " << payload);
        CHECK(!kr::gui_parse_appearance_prefs_json(payload, out, parse_err));
        CHECK(!parse_err.empty());
        CHECK(out == sentinel);
        CHECK(!session.import_appearance_prefs_json(payload, parse_err));
        CHECK(session.active() == sentinel);
    }

    // Invalid single-theme JSON payloads must not mutate out.
    const std::vector<std::string> invalid_theme_payloads{
        "[]",
        "{\"name\": \"MyTheme\"}",
        "{\"schema_version\": 1}",
        "{\"schema_version\": 9, \"name\": \"MyTheme\"}",
        "{\"schema_version\": 1, \"name\": 123}",
        "{\"schema_version\": 1, \"name\": \"MyTheme\", \"base_preset\": \"bad\"}",
        "{\"schema_version\": 1, \"name\": \"MyTheme\", \"color_overrides\": []}",
        "{\"schema_version\": 1, \"name\": \"MyTheme\", \"extra\": 1}",
    };
    for (const auto& payload : invalid_theme_payloads) {
        kr::GuiThemeDefinition out_def = def;
        std::string parse_err;
        INFO("Theme payload: " << payload);
        CHECK(!kr::gui_import_custom_theme_json(payload, out_def, parse_err));
        CHECK(out_def == def);
    }

    // Atomic save, overwrite, reload, and design-file byte invariance.
    const fs::path tmp = make_temp_dir("reload");
    const fs::path board_file = tmp / "sample.kicad_pcb";
    const std::string board_bytes = "(kicad_pcb (version 20260206) (generator \"test\"))\n";
    {
        std::ofstream out(board_file, std::ios::binary);
        out << board_bytes;
    }

    const std::string prefs_path = (tmp / "prefs" / "appearance.json").string();
    REQUIRE(kr::gui_save_appearance_prefs(prefs_path, session.active(), err));
    REQUIRE(kr::gui_save_appearance_prefs(prefs_path, session.active(), err));

    kr::GuiAppearancePrefs reloaded;
    REQUIRE(kr::gui_load_appearance_prefs(prefs_path, reloaded, err));
    CHECK(reloaded == session.active());

    kr::GuiAppearancePrefs missing_out;
    CHECK(!kr::gui_load_appearance_prefs((tmp / "no_such.json").string(), missing_out, err));
    CHECK(read_bytes(board_file) == board_bytes);

    std::error_code ec;
    fs::remove_all(tmp, ec);
}
