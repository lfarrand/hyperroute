// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_theme_custom.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

#include "strict_json.hpp"

namespace fs = std::filesystem;

namespace kr {

namespace {

struct PresetMeta {
    GuiThemePresetId id;
    const char* key;
    const char* label;
    bool is_dark;
};

constexpr std::array<PresetMeta, kGuiThemePresetCount> kPresetMeta = {{
    {GuiThemePresetId::Dark, "dark", "Dark", true},
    {GuiThemePresetId::Light, "light", "Light", false},
    {GuiThemePresetId::Workbench, "workbench", "Workbench", true},
    {GuiThemePresetId::Night, "night", "Night", true},
    {GuiThemePresetId::Daylight, "daylight", "Daylight", false},
    {GuiThemePresetId::Warm, "warm", "Warm", false},
    {GuiThemePresetId::Graphite, "graphite", "Graphite", true},
    {GuiThemePresetId::Neon, "neon", "Neon", true},
}};

struct PaletteMeta {
    GuiBoardPaletteId id;
    const char* key;
    const char* label;
};

constexpr std::array<PaletteMeta, kGuiBoardPaletteCount> kPaletteMeta = {{
    {GuiBoardPaletteId::Vivid, "vivid", "Vivid"},
    {GuiBoardPaletteId::Classic, "classic", "Classic"},
    {GuiBoardPaletteId::AltiumStyle, "altium-style", "Altium-style"},
}};

constexpr std::array<const char*, 3> kSelectionKeys = {{
    "system",
    "builtin",
    "custom",
}};

constexpr std::array<const char*, 6> kFallbackFontOrder = {{
    "Inter",
    "Segoe UI",
    "Noto Sans",
    "Liberation Sans",
    "DejaVu Sans",
    "System UI",
}};

struct TokenFieldBinding {
    const char* name;
    GuiColor GuiThemeTokens::*member;
};

constexpr std::array<TokenFieldBinding, 44> kTokenColorFields = {{
    {"canvas_bg", &GuiThemeTokens::canvas_bg},
    {"sidebar_bg", &GuiThemeTokens::sidebar_bg},
    {"header_bg", &GuiThemeTokens::header_bg},
    {"card_bg", &GuiThemeTokens::card_bg},
    {"card_elevated_bg", &GuiThemeTokens::card_elevated_bg},
    {"input_bg", &GuiThemeTokens::input_bg},
    {"input_hover_bg", &GuiThemeTokens::input_hover_bg},
    {"code_bg", &GuiThemeTokens::code_bg},
    {"dock_bg", &GuiThemeTokens::dock_bg},
    {"button_bg", &GuiThemeTokens::button_bg},
    {"button_hover_bg", &GuiThemeTokens::button_hover_bg},
    {"button_active_bg", &GuiThemeTokens::button_active_bg},
    {"scrollbar_bg", &GuiThemeTokens::scrollbar_bg},
    {"scrollbar_grab", &GuiThemeTokens::scrollbar_grab},
    {"scrollbar_grab_hover", &GuiThemeTokens::scrollbar_grab_hover},
    {"border_subtle", &GuiThemeTokens::border_subtle},
    {"border_default", &GuiThemeTokens::border_default},
    {"border_strong", &GuiThemeTokens::border_strong},
    {"focus_ring", &GuiThemeTokens::focus_ring},
    {"text_primary", &GuiThemeTokens::text_primary},
    {"text_secondary", &GuiThemeTokens::text_secondary},
    {"text_muted", &GuiThemeTokens::text_muted},
    {"text_on_accent", &GuiThemeTokens::text_on_accent},
    {"text_code", &GuiThemeTokens::text_code},
    {"accent_primary", &GuiThemeTokens::accent_primary},
    {"accent_primary_hover", &GuiThemeTokens::accent_primary_hover},
    {"accent_primary_active", &GuiThemeTokens::accent_primary_active},
    {"accent_subtle_bg", &GuiThemeTokens::accent_subtle_bg},
    {"accent_subtle_fg", &GuiThemeTokens::accent_subtle_fg},
    {"accent_secondary", &GuiThemeTokens::accent_secondary},
    {"accent_secondary_bg", &GuiThemeTokens::accent_secondary_bg},
    {"accent_secondary_fg", &GuiThemeTokens::accent_secondary_fg},
    {"status_ok_bg", &GuiThemeTokens::status_ok_bg},
    {"status_ok_fg", &GuiThemeTokens::status_ok_fg},
    {"status_ok_border", &GuiThemeTokens::status_ok_border},
    {"status_warn_bg", &GuiThemeTokens::status_warn_bg},
    {"status_warn_fg", &GuiThemeTokens::status_warn_fg},
    {"status_warn_border", &GuiThemeTokens::status_warn_border},
    {"status_error_bg", &GuiThemeTokens::status_error_bg},
    {"status_error_fg", &GuiThemeTokens::status_error_fg},
    {"status_error_border", &GuiThemeTokens::status_error_border},
    {"status_info_bg", &GuiThemeTokens::status_info_bg},
    {"status_info_fg", &GuiThemeTokens::status_info_fg},
    {"status_info_border", &GuiThemeTokens::status_info_border},
}};

std::size_t preset_index(GuiThemePresetId id) {
    const auto idx = static_cast<std::size_t>(id);
    return idx < kGuiThemePresetCount ? idx : 0u;
}

std::size_t palette_index(GuiBoardPaletteId id) {
    const auto idx = static_cast<std::size_t>(id);
    return idx < kGuiBoardPaletteCount ? idx : 0u;
}

std::size_t selection_index(GuiThemeSelectionKind kind) {
    const auto idx = static_cast<std::size_t>(kind);
    return idx < kSelectionKeys.size() ? idx : 1u;
}

std::string trim_ascii(std::string_view sv) {
    std::size_t start = 0;
    while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r' || sv[start] == '\n')) {
        ++start;
    }
    std::size_t end = sv.size();
    while (end > start && (sv[end - 1] == ' ' || sv[end - 1] == '\t' || sv[end - 1] == '\r' || sv[end - 1] == '\n')) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else out.push_back(static_cast<char>(ch));
    }
    return out;
}

std::string normalize_key_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '-' || ch == '_') continue;
        if (ch >= 'A' && ch <= 'Z') out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else out.push_back(static_cast<char>(ch));
    }
    return out;
}

bool is_valid_hex_rgb(std::string_view hex) {
    if (hex.size() != 7 || hex[0] != '#') return false;
    for (std::size_t i = 1; i < 7; ++i) {
        const char c = hex[i];
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

const TokenFieldBinding* find_token_field(std::string_view name) {
    for (const auto& entry : kTokenColorFields) {
        if (name == entry.name) return &entry;
    }
    return nullptr;
}

bool check_slider_range(std::string_view field, float value, GuiSliderBounds bounds, std::string& error) {
    if (!std::isfinite(value)) {
        error = std::string(field) + " must be a finite number.";
        return false;
    }
    if (value < bounds.min_value || value > bounds.max_value) {
        char buf[128];
        std::snprintf(
            buf,
            sizeof(buf),
            "%.*s is out of range [%.2f, %.2f].",
            static_cast<int>(field.size()),
            field.data(),
            static_cast<double>(bounds.min_value),
            static_cast<double>(bounds.max_value));
        error = buf;
        return false;
    }
    return true;
}

double srgb_to_linear(double channel) {
    const double clamped = std::clamp(channel, 0.0, 1.0);
    if (clamped <= 0.04045) return clamped / 12.92;
    return std::pow((clamped + 0.055) / 1.055, 2.4);
}

GuiColor composite_over(const GuiColor& fg, const GuiColor& bg) {
    const float alpha = std::clamp(fg.a, 0.0f, 1.0f);
    if (alpha >= 1.0f) return fg;
    const float inv = 1.0f - alpha;
    return {
        fg.r * alpha + bg.r * inv,
        fg.g * alpha + bg.g * inv,
        fg.b * alpha + bg.b * inv,
        1.0f,
    };
}

GuiColor adjust_color(const GuiColor& c, float contrast, float brightness) {
    if (contrast == 1.0f && brightness == 0.0f) return c;
    auto xf = [&](float ch) -> float {
        return std::clamp((ch - 0.5f) * contrast + 0.5f + brightness, 0.0f, 1.0f);
    };
    return {xf(c.r), xf(c.g), xf(c.b), c.a};
}

std::string json_escape(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 2);
    out.push_back('"');
    for (unsigned char ch : sv) {
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

// Locale-independent decimal formatter using integer ten-thousandths.
std::string format_fixed4(float value) {
    long long scaled = std::llround(static_cast<double>(value) * 10000.0);
    std::string out;
    if (scaled < 0) {
        out.push_back('-');
        scaled = -scaled;
    }
    const long long whole = scaled / 10000;
    long long frac = scaled % 10000;
    out += std::to_string(whole);
    if (frac != 0) {
        char fbuf[8];
        std::snprintf(fbuf, sizeof(fbuf), "%04lld", frac);
        std::size_t len = 4;
        while (len > 1 && fbuf[len - 1] == '0') --len;
        out.push_back('.');
        out.append(fbuf, len);
    }
    return out;
}

void write_adjustments_json(std::ostringstream& o, const GuiThemeAdjustments& adj, const char* indent) {
    o << "{\n"
      << indent << "  \"contrast\": " << format_fixed4(adj.contrast) << ",\n"
      << indent << "  \"brightness\": " << format_fixed4(adj.brightness) << ",\n"
      << indent << "  \"depth\": " << format_fixed4(adj.depth) << ",\n"
      << indent << "  \"corner_radius\": " << format_fixed4(adj.corner_radius) << ",\n"
      << indent << "  \"padding\": " << format_fixed4(adj.padding) << ",\n"
      << indent << "  \"row_height\": " << format_fixed4(adj.row_height) << ",\n"
      << indent << "  \"lit_edges\": " << format_fixed4(adj.lit_edges) << ",\n"
      << indent << "  \"font_family\": " << json_escape(adj.font_family) << ",\n"
      << indent << "  \"text_size\": " << format_fixed4(adj.text_size) << "\n"
      << indent << "}";
}

void write_color_overrides_json(
    std::ostringstream& o,
    const std::map<std::string, std::string>& overrides,
    const char* indent) {
    if (overrides.empty()) {
        o << "{}";
        return;
    }
    o << "{\n";
    std::size_t idx = 0;
    for (const auto& [k, v] : overrides) {
        if (idx++ > 0) o << ",\n";
        o << indent << "  " << json_escape(k) << ": " << json_escape(v);
    }
    o << "\n" << indent << "}";
}

bool read_float_field(const detail::JsonValue& v, std::string_view key, float& out, std::string& error) {
    if (v.kind != detail::JsonValue::Kind::Number || !std::isfinite(v.num_val)) {
        error = std::string(key) + " must be a finite number.";
        return false;
    }
    out = static_cast<float>(v.num_val);
    return true;
}

bool parse_adjustments_object(const detail::JsonValue& obj, GuiThemeAdjustments& out, std::string& error) {
    if (obj.kind != detail::JsonValue::Kind::Object) {
        error = "adjustments must be a JSON object.";
        return false;
    }
    GuiThemeAdjustments parsed;
    for (const auto& [k, v] : obj.obj_val) {
        if (k == "contrast") {
            if (!read_float_field(v, k, parsed.contrast, error)) return false;
        } else if (k == "brightness") {
            if (!read_float_field(v, k, parsed.brightness, error)) return false;
        } else if (k == "depth") {
            if (!read_float_field(v, k, parsed.depth, error)) return false;
        } else if (k == "corner_radius") {
            if (!read_float_field(v, k, parsed.corner_radius, error)) return false;
        } else if (k == "padding") {
            if (!read_float_field(v, k, parsed.padding, error)) return false;
        } else if (k == "row_height") {
            if (!read_float_field(v, k, parsed.row_height, error)) return false;
        } else if (k == "lit_edges") {
            if (!read_float_field(v, k, parsed.lit_edges, error)) return false;
        } else if (k == "text_size") {
            if (!read_float_field(v, k, parsed.text_size, error)) return false;
        } else if (k == "font_family") {
            if (v.kind != detail::JsonValue::Kind::String) {
                error = "font_family must be a string.";
                return false;
            }
            parsed.font_family = v.str_val;
        } else {
            error = "Unknown adjustments key '" + k + "'.";
            return false;
        }
    }
    if (!gui_validate_theme_adjustments(parsed, error)) return false;
    out = std::move(parsed);
    return true;
}

bool parse_color_overrides_object(
    const detail::JsonValue& obj,
    std::map<std::string, std::string>& out,
    std::string& error) {
    if (obj.kind != detail::JsonValue::Kind::Object) {
        error = "color_overrides must be a JSON object.";
        return false;
    }
    std::map<std::string, std::string> parsed;
    for (const auto& [k, v] : obj.obj_val) {
        if (find_token_field(k) == nullptr) {
            error = "Unknown color override token '" + k + "'.";
            return false;
        }
        if (v.kind != detail::JsonValue::Kind::String || !is_valid_hex_rgb(v.str_val)) {
            error = "Color override '" + k + "' must use #RRGGBB hex format.";
            return false;
        }
        parsed[k] = GuiColor::from_hex(v.str_val).hex();
    }
    out = std::move(parsed);
    return true;
}

bool parse_theme_definition_object(
    const detail::JsonValue& obj,
    bool require_schema_version,
    GuiThemeDefinition& out,
    std::string& error) {
    if (obj.kind != detail::JsonValue::Kind::Object) {
        error = "Theme definition must be a JSON object.";
        return false;
    }
    bool saw_schema = false;
    bool saw_name = false;
    GuiThemeDefinition parsed;
    for (const auto& [k, v] : obj.obj_val) {
        if (k == "schema_version") {
            if (v.kind != detail::JsonValue::Kind::Number || !v.is_int ||
                v.int_val != GuiThemeDefinition::kSchemaVersion) {
                error = "Unsupported theme schema_version.";
                return false;
            }
            saw_schema = true;
        } else if (k == "name") {
            if (v.kind != detail::JsonValue::Kind::String) {
                error = "Theme name must be a string.";
                return false;
            }
            parsed.name = v.str_val;
            saw_name = true;
        } else if (k == "base_preset") {
            if (v.kind != detail::JsonValue::Kind::String ||
                !gui_parse_theme_preset(v.str_val, parsed.base_preset)) {
                error = "Unknown base_preset value.";
                return false;
            }
        } else if (k == "adjustments") {
            if (!parse_adjustments_object(v, parsed.adjustments, error)) return false;
        } else if (k == "color_overrides") {
            if (!parse_color_overrides_object(v, parsed.color_overrides, error)) return false;
        } else {
            error = "Unknown theme key '" + k + "'.";
            return false;
        }
    }
    if (require_schema_version && !saw_schema) {
        error = "Theme JSON must include schema_version.";
        return false;
    }
    if (!saw_name) {
        error = "Theme JSON must include name.";
        return false;
    }
    if (!gui_validate_theme_definition(parsed, error)) return false;
    out = std::move(parsed);
    return true;
}

const GuiThemeDefinition* find_custom_theme(const GuiAppearancePrefs& prefs, std::string_view name) {
    const std::string target = to_lower_ascii(trim_ascii(name));
    for (const auto& def : prefs.custom_themes) {
        if (to_lower_ascii(trim_ascii(def.name)) == target) return &def;
    }
    return nullptr;
}

void sort_custom_themes(std::vector<GuiThemeDefinition>& list) {
    std::sort(list.begin(), list.end(), [](const GuiThemeDefinition& a, const GuiThemeDefinition& b) {
        return to_lower_ascii(a.name) < to_lower_ascii(b.name);
    });
}

GuiThemeTokens build_preset_tokens(GuiThemePresetId id) {
    GuiThemeTokens t;
    t.id = gui_theme_preset_is_dark(id) ? GuiThemeId::Dark : GuiThemeId::Light;
    t.name = gui_theme_preset_key(id);

    switch (id) {
        case GuiThemePresetId::Dark:
            t.canvas_bg = GuiColor::from_hex("#0E1116");
            t.sidebar_bg = GuiColor::from_hex("#12161D");
            t.header_bg = GuiColor::from_hex("#131820");
            t.card_bg = GuiColor::from_hex("#161B22");
            t.card_elevated_bg = GuiColor::from_hex("#1C222C");
            t.input_bg = GuiColor::from_hex("#0D1117");
            t.input_hover_bg = GuiColor::from_hex("#131922");
            t.code_bg = GuiColor::from_hex("#0A0D12");
            t.dock_bg = GuiColor::from_hex("#11161E");
            t.button_bg = GuiColor::from_hex("#212733");
            t.button_hover_bg = GuiColor::from_hex("#2B3342");
            t.button_active_bg = GuiColor::from_hex("#343E50");
            t.scrollbar_bg = GuiColor::from_hex("#0E1116");
            t.scrollbar_grab = GuiColor::from_hex("#6C7D94");
            t.scrollbar_grab_hover = GuiColor::from_hex("#8496B0");
            t.border_subtle = GuiColor::from_hex("#202631");
            t.border_default = GuiColor::from_hex("#2B3342");
            t.border_strong = GuiColor::from_hex("#74849B");
            t.focus_ring = GuiColor::from_hex("#58A6FF");
            t.text_primary = GuiColor::from_hex("#E6EDF3");
            t.text_secondary = GuiColor::from_hex("#A5B1C0");
            t.text_muted = GuiColor::from_hex("#95A1B0");
            t.text_on_accent = GuiColor::from_hex("#FFFFFF");
            t.text_code = GuiColor::from_hex("#79C0FF");
            t.accent_primary = GuiColor::from_hex("#2C6AE8");
            t.accent_primary_hover = GuiColor::from_hex("#2459C9");
            t.accent_primary_active = GuiColor::from_hex("#1E4DB2");
            t.accent_subtle_bg = GuiColor::from_hex("#16253E");
            t.accent_subtle_fg = GuiColor::from_hex("#84C5FF");
            t.accent_secondary = GuiColor::from_hex("#E08A45");
            t.accent_secondary_bg = GuiColor::from_hex("#2D1D12");
            t.accent_secondary_fg = GuiColor::from_hex("#F4B07A");
            t.status_ok_bg = GuiColor::from_hex("#122B1E");
            t.status_ok_fg = GuiColor::from_hex("#5CE08C");
            t.status_ok_border = GuiColor::from_hex("#49B974");
            t.status_warn_bg = GuiColor::from_hex("#2E220D");
            t.status_warn_fg = GuiColor::from_hex("#FBC638");
            t.status_warn_border = GuiColor::from_hex("#C99622");
            t.status_error_bg = GuiColor::from_hex("#331519");
            t.status_error_fg = GuiColor::from_hex("#FF8585");
            t.status_error_border = GuiColor::from_hex("#D65C63");
            t.status_info_bg = GuiColor::from_hex("#13263B");
            t.status_info_fg = GuiColor::from_hex("#74B4FF");
            t.status_info_border = GuiColor::from_hex("#4E8EDB");
            break;

        case GuiThemePresetId::Light:
            t.canvas_bg = GuiColor::from_hex("#F4F6F9");
            t.sidebar_bg = GuiColor::from_hex("#ECEFF4");
            t.header_bg = GuiColor::from_hex("#FFFFFF");
            t.card_bg = GuiColor::from_hex("#FFFFFF");
            t.card_elevated_bg = GuiColor::from_hex("#F8FAFC");
            t.input_bg = GuiColor::from_hex("#FFFFFF");
            t.input_hover_bg = GuiColor::from_hex("#F4F6FA");
            t.code_bg = GuiColor::from_hex("#ECF0F5");
            t.dock_bg = GuiColor::from_hex("#FFFFFF");
            t.button_bg = GuiColor::from_hex("#E5EAF2");
            t.button_hover_bg = GuiColor::from_hex("#D9E1EC");
            t.button_active_bg = GuiColor::from_hex("#CBD5E4");
            t.scrollbar_bg = GuiColor::from_hex("#F0F3F7");
            t.scrollbar_grab = GuiColor::from_hex("#687588");
            t.scrollbar_grab_hover = GuiColor::from_hex("#4E5B6E");
            t.border_subtle = GuiColor::from_hex("#E2E7EE");
            t.border_default = GuiColor::from_hex("#CFD7E2");
            t.border_strong = GuiColor::from_hex("#667385");
            t.focus_ring = GuiColor::from_hex("#1D4ED8");
            t.text_primary = GuiColor::from_hex("#171C26");
            t.text_secondary = GuiColor::from_hex("#4B5563");
            t.text_muted = GuiColor::from_hex("#555F6E");
            t.text_on_accent = GuiColor::from_hex("#FFFFFF");
            t.text_code = GuiColor::from_hex("#0A54A0");
            t.accent_primary = GuiColor::from_hex("#1D4ED8");
            t.accent_primary_hover = GuiColor::from_hex("#1E40AF");
            t.accent_primary_active = GuiColor::from_hex("#1E3A8A");
            t.accent_subtle_bg = GuiColor::from_hex("#E8F0FE");
            t.accent_subtle_fg = GuiColor::from_hex("#1A44B8");
            t.accent_secondary = GuiColor::from_hex("#A6460C");
            t.accent_secondary_bg = GuiColor::from_hex("#FCF0E6");
            t.accent_secondary_fg = GuiColor::from_hex("#8F3907");
            t.status_ok_bg = GuiColor::from_hex("#E6F6EC");
            t.status_ok_fg = GuiColor::from_hex("#136534");
            t.status_ok_border = GuiColor::from_hex("#2F855A");
            t.status_warn_bg = GuiColor::from_hex("#FEF4E2");
            t.status_warn_fg = GuiColor::from_hex("#854504");
            t.status_warn_border = GuiColor::from_hex("#B76A0E");
            t.status_error_bg = GuiColor::from_hex("#FDEBEB");
            t.status_error_fg = GuiColor::from_hex("#B41B1B");
            t.status_error_border = GuiColor::from_hex("#C53030");
            t.status_info_bg = GuiColor::from_hex("#E8F1FE");
            t.status_info_fg = GuiColor::from_hex("#1A44B8");
            t.status_info_border = GuiColor::from_hex("#2B6CB0");
            break;

        case GuiThemePresetId::Workbench:
            t.canvas_bg = GuiColor::from_hex("#12171C");
            t.sidebar_bg = GuiColor::from_hex("#161C22");
            t.header_bg = GuiColor::from_hex("#181F26");
            t.card_bg = GuiColor::from_hex("#1B222A");
            t.card_elevated_bg = GuiColor::from_hex("#222B35");
            t.input_bg = GuiColor::from_hex("#10151A");
            t.input_hover_bg = GuiColor::from_hex("#161D24");
            t.code_bg = GuiColor::from_hex("#0C1014");
            t.dock_bg = GuiColor::from_hex("#151B21");
            t.button_bg = GuiColor::from_hex("#242E38");
            t.button_hover_bg = GuiColor::from_hex("#2E3A47");
            t.button_active_bg = GuiColor::from_hex("#384655");
            t.scrollbar_bg = GuiColor::from_hex("#12171C");
            t.scrollbar_grab = GuiColor::from_hex("#718496");
            t.scrollbar_grab_hover = GuiColor::from_hex("#8BA0B4");
            t.border_subtle = GuiColor::from_hex("#232C36");
            t.border_default = GuiColor::from_hex("#313D4A");
            t.border_strong = GuiColor::from_hex("#7C90A3");
            t.focus_ring = GuiColor::from_hex("#4CC9F0");
            t.text_primary = GuiColor::from_hex("#EAF1F6");
            t.text_secondary = GuiColor::from_hex("#A8BAC9");
            t.text_muted = GuiColor::from_hex("#99ABB9");
            t.text_on_accent = GuiColor::from_hex("#07161C");
            t.text_code = GuiColor::from_hex("#6FD6F7");
            t.accent_primary = GuiColor::from_hex("#38B6DF");
            t.accent_primary_hover = GuiColor::from_hex("#28A2CC");
            t.accent_primary_active = GuiColor::from_hex("#1E8EB5");
            t.accent_subtle_bg = GuiColor::from_hex("#142C38");
            t.accent_subtle_fg = GuiColor::from_hex("#7BD8F8");
            t.accent_secondary = GuiColor::from_hex("#E5A93C");
            t.accent_secondary_bg = GuiColor::from_hex("#2E2310");
            t.accent_secondary_fg = GuiColor::from_hex("#F5C463");
            t.status_ok_bg = GuiColor::from_hex("#122B22");
            t.status_ok_fg = GuiColor::from_hex("#5CE0A4");
            t.status_ok_border = GuiColor::from_hex("#48B884");
            t.status_warn_bg = GuiColor::from_hex("#2F2410");
            t.status_warn_fg = GuiColor::from_hex("#FAC748");
            t.status_warn_border = GuiColor::from_hex("#C9992A");
            t.status_error_bg = GuiColor::from_hex("#33171C");
            t.status_error_fg = GuiColor::from_hex("#FF8A90");
            t.status_error_border = GuiColor::from_hex("#D9626B");
            t.status_info_bg = GuiColor::from_hex("#13293A");
            t.status_info_fg = GuiColor::from_hex("#6EC6FA");
            t.status_info_border = GuiColor::from_hex("#4A9AD0");
            break;

        case GuiThemePresetId::Night:
            t.canvas_bg = GuiColor::from_hex("#0A0E1C");
            t.sidebar_bg = GuiColor::from_hex("#0E1426");
            t.header_bg = GuiColor::from_hex("#10172B");
            t.card_bg = GuiColor::from_hex("#131B30");
            t.card_elevated_bg = GuiColor::from_hex("#1A2440");
            t.input_bg = GuiColor::from_hex("#090D19");
            t.input_hover_bg = GuiColor::from_hex("#101629");
            t.code_bg = GuiColor::from_hex("#070A14");
            t.dock_bg = GuiColor::from_hex("#0D1324");
            t.button_bg = GuiColor::from_hex("#1D2745");
            t.button_hover_bg = GuiColor::from_hex("#263358");
            t.button_active_bg = GuiColor::from_hex("#30406C");
            t.scrollbar_bg = GuiColor::from_hex("#0A0E1C");
            t.scrollbar_grab = GuiColor::from_hex("#6F7FA6");
            t.scrollbar_grab_hover = GuiColor::from_hex("#8A9BC4");
            t.border_subtle = GuiColor::from_hex("#1C2542");
            t.border_default = GuiColor::from_hex("#29365E");
            t.border_strong = GuiColor::from_hex("#798AB2");
            t.focus_ring = GuiColor::from_hex("#80B2FF");
            t.text_primary = GuiColor::from_hex("#E8EEFA");
            t.text_secondary = GuiColor::from_hex("#A6B4D4");
            t.text_muted = GuiColor::from_hex("#97A6C7");
            t.text_on_accent = GuiColor::from_hex("#0A1024");
            t.text_code = GuiColor::from_hex("#8CC2FF");
            t.accent_primary = GuiColor::from_hex("#6CA4FF");
            t.accent_primary_hover = GuiColor::from_hex("#5793F5");
            t.accent_primary_active = GuiColor::from_hex("#4782E3");
            t.accent_subtle_bg = GuiColor::from_hex("#18254A");
            t.accent_subtle_fg = GuiColor::from_hex("#99C4FF");
            t.accent_secondary = GuiColor::from_hex("#E8A252");
            t.accent_secondary_bg = GuiColor::from_hex("#2B1E13");
            t.accent_secondary_fg = GuiColor::from_hex("#F6BC73");
            t.status_ok_bg = GuiColor::from_hex("#102924");
            t.status_ok_fg = GuiColor::from_hex("#5CE0B2");
            t.status_ok_border = GuiColor::from_hex("#46B890");
            t.status_warn_bg = GuiColor::from_hex("#2C2212");
            t.status_warn_fg = GuiColor::from_hex("#FAC850");
            t.status_warn_border = GuiColor::from_hex("#C99A2E");
            t.status_error_bg = GuiColor::from_hex("#311520");
            t.status_error_fg = GuiColor::from_hex("#FF8A9E");
            t.status_error_border = GuiColor::from_hex("#D86078");
            t.status_info_bg = GuiColor::from_hex("#152445");
            t.status_info_fg = GuiColor::from_hex("#82B6FF");
            t.status_info_border = GuiColor::from_hex("#5A8EDB");
            break;

        case GuiThemePresetId::Daylight:
            t.canvas_bg = GuiColor::from_hex("#F5F8FC");
            t.sidebar_bg = GuiColor::from_hex("#EBF1F8");
            t.header_bg = GuiColor::from_hex("#FFFFFF");
            t.card_bg = GuiColor::from_hex("#FFFFFF");
            t.card_elevated_bg = GuiColor::from_hex("#F7FAFE");
            t.input_bg = GuiColor::from_hex("#FFFFFF");
            t.input_hover_bg = GuiColor::from_hex("#F0F5FC");
            t.code_bg = GuiColor::from_hex("#EAEFF7");
            t.dock_bg = GuiColor::from_hex("#FFFFFF");
            t.button_bg = GuiColor::from_hex("#E3ECF5");
            t.button_hover_bg = GuiColor::from_hex("#D4E1EF");
            t.button_active_bg = GuiColor::from_hex("#C4D5E8");
            t.scrollbar_bg = GuiColor::from_hex("#EDF2F8");
            t.scrollbar_grab = GuiColor::from_hex("#637387");
            t.scrollbar_grab_hover = GuiColor::from_hex("#4B5B70");
            t.border_subtle = GuiColor::from_hex("#DCE4EE");
            t.border_default = GuiColor::from_hex("#C6D2E0");
            t.border_strong = GuiColor::from_hex("#617185");
            t.focus_ring = GuiColor::from_hex("#1D4ED8");
            t.text_primary = GuiColor::from_hex("#0F172A");
            t.text_secondary = GuiColor::from_hex("#415066");
            t.text_muted = GuiColor::from_hex("#4D5C72");
            t.text_on_accent = GuiColor::from_hex("#FFFFFF");
            t.text_code = GuiColor::from_hex("#0B4F9E");
            t.accent_primary = GuiColor::from_hex("#1E40AF");
            t.accent_primary_hover = GuiColor::from_hex("#1E3A8A");
            t.accent_primary_active = GuiColor::from_hex("#172E6E");
            t.accent_subtle_bg = GuiColor::from_hex("#E5EEFF");
            t.accent_subtle_fg = GuiColor::from_hex("#1A3A9C");
            t.accent_secondary = GuiColor::from_hex("#9A3412");
            t.accent_secondary_bg = GuiColor::from_hex("#FCEEE6");
            t.accent_secondary_fg = GuiColor::from_hex("#8A2E0E");
            t.status_ok_bg = GuiColor::from_hex("#E5F6EC");
            t.status_ok_fg = GuiColor::from_hex("#116132");
            t.status_ok_border = GuiColor::from_hex("#2B7F4E");
            t.status_warn_bg = GuiColor::from_hex("#FEF3E0");
            t.status_warn_fg = GuiColor::from_hex("#824203");
            t.status_warn_border = GuiColor::from_hex("#B3650B");
            t.status_error_bg = GuiColor::from_hex("#FDEAEA");
            t.status_error_fg = GuiColor::from_hex("#B01919");
            t.status_error_border = GuiColor::from_hex("#C42E2E");
            t.status_info_bg = GuiColor::from_hex("#E6F0FE");
            t.status_info_fg = GuiColor::from_hex("#1A3FA8");
            t.status_info_border = GuiColor::from_hex("#2864B0");
            break;

        case GuiThemePresetId::Warm:
            t.canvas_bg = GuiColor::from_hex("#F5EFE4");
            t.sidebar_bg = GuiColor::from_hex("#EDE5D6");
            t.header_bg = GuiColor::from_hex("#FBF8F1");
            t.card_bg = GuiColor::from_hex("#FCF9F2");
            t.card_elevated_bg = GuiColor::from_hex("#F7F1E5");
            t.input_bg = GuiColor::from_hex("#FFFDF8");
            t.input_hover_bg = GuiColor::from_hex("#F5EEE0");
            t.code_bg = GuiColor::from_hex("#EFE7D8");
            t.dock_bg = GuiColor::from_hex("#FBF8F1");
            t.button_bg = GuiColor::from_hex("#E7DEC9");
            t.button_hover_bg = GuiColor::from_hex("#DDD1B8");
            t.button_active_bg = GuiColor::from_hex("#D1C2A5");
            t.scrollbar_bg = GuiColor::from_hex("#EFE7D9");
            t.scrollbar_grab = GuiColor::from_hex("#736556");
            t.scrollbar_grab_hover = GuiColor::from_hex("#5B4E41");
            t.border_subtle = GuiColor::from_hex("#E2D8C5");
            t.border_default = GuiColor::from_hex("#CFC2AA");
            t.border_strong = GuiColor::from_hex("#706253");
            t.focus_ring = GuiColor::from_hex("#9A3412");
            t.text_primary = GuiColor::from_hex("#221912");
            t.text_secondary = GuiColor::from_hex("#564536");
            t.text_muted = GuiColor::from_hex("#614F3F");
            t.text_on_accent = GuiColor::from_hex("#FFFFFF");
            t.text_code = GuiColor::from_hex("#7C3408");
            t.accent_primary = GuiColor::from_hex("#A63A14");
            t.accent_primary_hover = GuiColor::from_hex("#8C3010");
            t.accent_primary_active = GuiColor::from_hex("#75270C");
            t.accent_subtle_bg = GuiColor::from_hex("#FBECE2");
            t.accent_subtle_fg = GuiColor::from_hex("#8D2F0E");
            t.accent_secondary = GuiColor::from_hex("#1D5B7A");
            t.accent_secondary_bg = GuiColor::from_hex("#E7F2F7");
            t.accent_secondary_fg = GuiColor::from_hex("#164D68");
            t.status_ok_bg = GuiColor::from_hex("#E7F4E9");
            t.status_ok_fg = GuiColor::from_hex("#1B6130");
            t.status_ok_border = GuiColor::from_hex("#347D48");
            t.status_warn_bg = GuiColor::from_hex("#FBF0D9");
            t.status_warn_fg = GuiColor::from_hex("#7D4304");
            t.status_warn_border = GuiColor::from_hex("#A8620C");
            t.status_error_bg = GuiColor::from_hex("#FCE9E7");
            t.status_error_fg = GuiColor::from_hex("#A81E1E");
            t.status_error_border = GuiColor::from_hex("#BF3232");
            t.status_info_bg = GuiColor::from_hex("#E8F1F8");
            t.status_info_fg = GuiColor::from_hex("#1A4F7A");
            t.status_info_border = GuiColor::from_hex("#2E6F9E");
            break;

        case GuiThemePresetId::Graphite:
            t.canvas_bg = GuiColor::from_hex("#141416");
            t.sidebar_bg = GuiColor::from_hex("#19191C");
            t.header_bg = GuiColor::from_hex("#1C1C20");
            t.card_bg = GuiColor::from_hex("#1F1F23");
            t.card_elevated_bg = GuiColor::from_hex("#26262B");
            t.input_bg = GuiColor::from_hex("#121214");
            t.input_hover_bg = GuiColor::from_hex("#19191D");
            t.code_bg = GuiColor::from_hex("#0E0E10");
            t.dock_bg = GuiColor::from_hex("#18181B");
            t.button_bg = GuiColor::from_hex("#2B2B31");
            t.button_hover_bg = GuiColor::from_hex("#35353D");
            t.button_active_bg = GuiColor::from_hex("#40404A");
            t.scrollbar_bg = GuiColor::from_hex("#141416");
            t.scrollbar_grab = GuiColor::from_hex("#7E7E8A");
            t.scrollbar_grab_hover = GuiColor::from_hex("#9696A4");
            t.border_subtle = GuiColor::from_hex("#28282E");
            t.border_default = GuiColor::from_hex("#383840");
            t.border_strong = GuiColor::from_hex("#868692");
            t.focus_ring = GuiColor::from_hex("#6CB6FF");
            t.text_primary = GuiColor::from_hex("#F0F0F4");
            t.text_secondary = GuiColor::from_hex("#B2B2BC");
            t.text_muted = GuiColor::from_hex("#A2A2AD");
            t.text_on_accent = GuiColor::from_hex("#0E1218");
            t.text_code = GuiColor::from_hex("#88C4FF");
            t.accent_primary = GuiColor::from_hex("#6CB2F7");
            t.accent_primary_hover = GuiColor::from_hex("#57A1EB");
            t.accent_primary_active = GuiColor::from_hex("#458FD9");
            t.accent_subtle_bg = GuiColor::from_hex("#1F2936");
            t.accent_subtle_fg = GuiColor::from_hex("#8EC6FF");
            t.accent_secondary = GuiColor::from_hex("#DF9C4E");
            t.accent_secondary_bg = GuiColor::from_hex("#2E2418");
            t.accent_secondary_fg = GuiColor::from_hex("#F2B872");
            t.status_ok_bg = GuiColor::from_hex("#172A1E");
            t.status_ok_fg = GuiColor::from_hex("#63DE8D");
            t.status_ok_border = GuiColor::from_hex("#4AB872");
            t.status_warn_bg = GuiColor::from_hex("#2E2412");
            t.status_warn_fg = GuiColor::from_hex("#F7C548");
            t.status_warn_border = GuiColor::from_hex("#C79728");
            t.status_error_bg = GuiColor::from_hex("#33181B");
            t.status_error_fg = GuiColor::from_hex("#FA878E");
            t.status_error_border = GuiColor::from_hex("#D4606A");
            t.status_info_bg = GuiColor::from_hex("#182738");
            t.status_info_fg = GuiColor::from_hex("#7BB8FA");
            t.status_info_border = GuiColor::from_hex("#5291D6");
            break;

        case GuiThemePresetId::Neon:
            t.canvas_bg = GuiColor::from_hex("#080810");
            t.sidebar_bg = GuiColor::from_hex("#0C0C18");
            t.header_bg = GuiColor::from_hex("#0E0E1C");
            t.card_bg = GuiColor::from_hex("#121222");
            t.card_elevated_bg = GuiColor::from_hex("#1A1A30");
            t.input_bg = GuiColor::from_hex("#07070E");
            t.input_hover_bg = GuiColor::from_hex("#0F0F1E");
            t.code_bg = GuiColor::from_hex("#05050A");
            t.dock_bg = GuiColor::from_hex("#0B0B16");
            t.button_bg = GuiColor::from_hex("#1D1D34");
            t.button_hover_bg = GuiColor::from_hex("#272745");
            t.button_active_bg = GuiColor::from_hex("#323258");
            t.scrollbar_bg = GuiColor::from_hex("#080810");
            t.scrollbar_grab = GuiColor::from_hex("#747AA8");
            t.scrollbar_grab_hover = GuiColor::from_hex("#9097C8");
            t.border_subtle = GuiColor::from_hex("#1C1C34");
            t.border_default = GuiColor::from_hex("#2D2D52");
            t.border_strong = GuiColor::from_hex("#7D84B5");
            t.focus_ring = GuiColor::from_hex("#38F2FF");
            t.text_primary = GuiColor::from_hex("#EEF8FF");
            t.text_secondary = GuiColor::from_hex("#A8B8DC");
            t.text_muted = GuiColor::from_hex("#99A8CC");
            t.text_on_accent = GuiColor::from_hex("#04131A");
            t.text_code = GuiColor::from_hex("#5CEBFF");
            t.accent_primary = GuiColor::from_hex("#1CE0F7");
            t.accent_primary_hover = GuiColor::from_hex("#0BCBE3");
            t.accent_primary_active = GuiColor::from_hex("#08B3C9");
            t.accent_subtle_bg = GuiColor::from_hex("#0E2838");
            t.accent_subtle_fg = GuiColor::from_hex("#6AF0FF");
            t.accent_secondary = GuiColor::from_hex("#F774B8");
            t.accent_secondary_bg = GuiColor::from_hex("#2E1328");
            t.accent_secondary_fg = GuiColor::from_hex("#FF99CE");
            t.status_ok_bg = GuiColor::from_hex("#0C2A1E");
            t.status_ok_fg = GuiColor::from_hex("#4CF29A");
            t.status_ok_border = GuiColor::from_hex("#34C77B");
            t.status_warn_bg = GuiColor::from_hex("#2E210A");
            t.status_warn_fg = GuiColor::from_hex("#FFD038");
            t.status_warn_border = GuiColor::from_hex("#D4A21A");
            t.status_error_bg = GuiColor::from_hex("#34111D");
            t.status_error_fg = GuiColor::from_hex("#FF7A9C");
            t.status_error_border = GuiColor::from_hex("#DB5278");
            t.status_info_bg = GuiColor::from_hex("#0F2440");
            t.status_info_fg = GuiColor::from_hex("#68C0FF");
            t.status_info_border = GuiColor::from_hex("#4296DE");
            break;
    }
    return t;
}

}  // namespace

const std::array<GuiThemePresetId, kGuiThemePresetCount>& gui_all_theme_presets() {
    static constexpr std::array<GuiThemePresetId, kGuiThemePresetCount> kPresets = {{
        GuiThemePresetId::Dark,
        GuiThemePresetId::Light,
        GuiThemePresetId::Workbench,
        GuiThemePresetId::Night,
        GuiThemePresetId::Daylight,
        GuiThemePresetId::Warm,
        GuiThemePresetId::Graphite,
        GuiThemePresetId::Neon,
    }};
    return kPresets;
}

const char* gui_theme_preset_key(GuiThemePresetId id) {
    return kPresetMeta[preset_index(id)].key;
}

const char* gui_theme_preset_label(GuiThemePresetId id) {
    return kPresetMeta[preset_index(id)].label;
}

bool gui_theme_preset_is_dark(GuiThemePresetId id) {
    return kPresetMeta[preset_index(id)].is_dark;
}

bool gui_parse_theme_preset(std::string_view text, GuiThemePresetId& out) {
    const std::string key = normalize_key_ascii(text);
    for (const auto& meta : kPresetMeta) {
        if (key == meta.key) {
            out = meta.id;
            return true;
        }
    }
    return false;
}

bool gui_is_builtin_preset_name(std::string_view name) {
    const std::string key = normalize_key_ascii(name);
    if (key == "system" || key == "auto") return true;
    for (const auto& meta : kPresetMeta) {
        if (key == meta.key) return true;
    }
    return false;
}

const char* gui_theme_selection_kind_key(GuiThemeSelectionKind kind) {
    return kSelectionKeys[selection_index(kind)];
}

bool gui_parse_theme_selection_kind(std::string_view text, GuiThemeSelectionKind& out) {
    const std::string lower = to_lower_ascii(trim_ascii(text));
    if (lower == "system") {
        out = GuiThemeSelectionKind::System;
        return true;
    }
    if (lower == "builtin") {
        out = GuiThemeSelectionKind::BuiltIn;
        return true;
    }
    if (lower == "custom") {
        out = GuiThemeSelectionKind::Custom;
        return true;
    }
    return false;
}

GuiThemeTokens gui_builtin_preset_tokens(GuiThemePresetId id) {
    return build_preset_tokens(kPresetMeta[preset_index(id)].id);
}

const std::array<GuiBoardPaletteId, kGuiBoardPaletteCount>& gui_all_board_palettes() {
    static constexpr std::array<GuiBoardPaletteId, kGuiBoardPaletteCount> kPalettes = {{
        GuiBoardPaletteId::Vivid,
        GuiBoardPaletteId::Classic,
        GuiBoardPaletteId::AltiumStyle,
    }};
    return kPalettes;
}

const char* gui_board_palette_key(GuiBoardPaletteId id) {
    return kPaletteMeta[palette_index(id)].key;
}

const char* gui_board_palette_label(GuiBoardPaletteId id) {
    return kPaletteMeta[palette_index(id)].label;
}

bool gui_parse_board_palette(std::string_view text, GuiBoardPaletteId& out) {
    const std::string key = normalize_key_ascii(text);
    if (key == "vivid") {
        out = GuiBoardPaletteId::Vivid;
        return true;
    }
    if (key == "classic") {
        out = GuiBoardPaletteId::Classic;
        return true;
    }
    if (key == "altiumstyle" || key == "altium") {
        out = GuiBoardPaletteId::AltiumStyle;
        return true;
    }
    return false;
}

GuiBoardPaletteTokens gui_board_palette_tokens(GuiBoardPaletteId id) {
    const auto idx = palette_index(id);
    GuiBoardPaletteTokens p;
    p.id = kPaletteMeta[idx].id;
    p.key = kPaletteMeta[idx].key;
    p.label = kPaletteMeta[idx].label;

    switch (p.id) {
        case GuiBoardPaletteId::Vivid:
            p.board_bg = GuiColor::from_hex("#0B0F14");
            p.grid_minor = GuiColor::from_hex("#1A222D");
            p.grid_major = GuiColor::from_hex("#2A3646");
            p.board_edge = GuiColor::from_hex("#FACC15");
            p.copper_front = GuiColor::from_hex("#FF5A67");
            p.copper_back = GuiColor::from_hex("#38B6FF");
            p.copper_inner = {
                GuiColor::from_hex("#4ADE80"),
                GuiColor::from_hex("#FBBF24"),
                GuiColor::from_hex("#C084FC"),
                GuiColor::from_hex("#2DD4BF"),
                GuiColor::from_hex("#FB923C"),
                GuiColor::from_hex("#F472B6"),
            };
            p.silk_front = GuiColor::from_hex("#E2E8F0");
            p.silk_back = GuiColor::from_hex("#94A3B8");
            p.pad_through_hole = GuiColor::from_hex("#F5C542");
            p.via_barrel = GuiColor::from_hex("#D8E2EC");
            p.via_drill = GuiColor::from_hex("#0B0F14");
            p.ratsnest = GuiColor::from_hex("#A5B4FC");
            p.selection_highlight = GuiColor::from_hex("#FFFFFF");
            p.drc_marker = GuiColor::from_hex("#FF6B6B");
            break;

        case GuiBoardPaletteId::Classic:
            p.board_bg = GuiColor::from_hex("#101216");
            p.grid_minor = GuiColor::from_hex("#1E2229");
            p.grid_major = GuiColor::from_hex("#2F3642");
            p.board_edge = GuiColor::from_hex("#E5D150");
            p.copper_front = GuiColor::from_hex("#E05252");
            p.copper_back = GuiColor::from_hex("#4D8CE8");
            p.copper_inner = {
                GuiColor::from_hex("#52B788"),
                GuiColor::from_hex("#D9A441"),
                GuiColor::from_hex("#B072D9"),
                GuiColor::from_hex("#42B4B8"),
                GuiColor::from_hex("#D97B48"),
                GuiColor::from_hex("#CC6B99"),
            };
            p.silk_front = GuiColor::from_hex("#DFE6EE");
            p.silk_back = GuiColor::from_hex("#9BA6B2");
            p.pad_through_hole = GuiColor::from_hex("#DFB448");
            p.via_barrel = GuiColor::from_hex("#C7D0D9");
            p.via_drill = GuiColor::from_hex("#101216");
            p.ratsnest = GuiColor::from_hex("#B8C4D4");
            p.selection_highlight = GuiColor::from_hex("#F8FAFC");
            p.drc_marker = GuiColor::from_hex("#FF6464");
            break;

        case GuiBoardPaletteId::AltiumStyle:
            p.board_bg = GuiColor::from_hex("#0E1014");
            p.grid_minor = GuiColor::from_hex("#1D2026");
            p.grid_major = GuiColor::from_hex("#2E333D");
            p.board_edge = GuiColor::from_hex("#D4A6E8");
            p.copper_front = GuiColor::from_hex("#F04848");
            p.copper_back = GuiColor::from_hex("#4C8DFF");
            p.copper_inner = {
                GuiColor::from_hex("#D4B63B"),
                GuiColor::from_hex("#5EC468"),
                GuiColor::from_hex("#B37AE8"),
                GuiColor::from_hex("#42C2C2"),
                GuiColor::from_hex("#E68A45"),
                GuiColor::from_hex("#E86FA8"),
            };
            p.silk_front = GuiColor::from_hex("#F5E663");
            p.silk_back = GuiColor::from_hex("#A6B86C");
            p.pad_through_hole = GuiColor::from_hex("#B8C2CC");
            p.via_barrel = GuiColor::from_hex("#D0D8E0");
            p.via_drill = GuiColor::from_hex("#0E1014");
            p.ratsnest = GuiColor::from_hex("#D4D8E0");
            p.selection_highlight = GuiColor::from_hex("#FFFFFF");
            p.drc_marker = GuiColor::from_hex("#FF5E7E");
            break;
    }
    return p;
}

GuiColor gui_board_layer_color(const GuiBoardPaletteTokens& palette, const GuiBoardLayerState& layer) {
    if (layer.is_copper) {
        if (layer.canonical_name == "F.Cu") return palette.copper_front;
        if (layer.canonical_name == "B.Cu") return palette.copper_back;
        if (!palette.copper_inner.empty()) {
            const std::size_t idx = static_cast<std::size_t>(std::max(0, layer.copper_index)) %
                                    palette.copper_inner.size();
            return palette.copper_inner[idx];
        }
        return palette.copper_front;
    }
    if (layer.canonical_name == "F.SilkS" || layer.canonical_name == "F.Silkscreen") return palette.silk_front;
    if (layer.canonical_name == "B.SilkS" || layer.canonical_name == "B.Silkscreen") return palette.silk_back;
    if (layer.canonical_name == "Edge.Cuts") return palette.board_edge;
    return palette.ratsnest;
}

std::vector<GuiBoardRenderedItem> gui_project_board_items(
    const GuiBoardPaletteTokens& palette,
    const std::vector<GuiBoardLayerState>& layers,
    const std::vector<GuiBoardNetItem>& items) {
    std::map<int, const GuiBoardLayerState*> layer_by_id;
    for (const auto& layer : layers) {
        layer_by_id[layer.layer_id] = &layer;
    }
    std::vector<GuiBoardRenderedItem> out;
    out.reserve(items.size());
    for (const auto& item : items) {
        GuiBoardRenderedItem rendered;
        rendered.net_id = item.net_id;
        rendered.net_name = item.net_name;
        rendered.layer_id = item.layer_id;
        rendered.item_id = item.item_id;
        const auto it = layer_by_id.find(item.layer_id);
        if (it != layer_by_id.end()) {
            rendered.layer_name = it->second->canonical_name;
            rendered.visible = it->second->visible;
            rendered.color = gui_board_layer_color(palette, *it->second);
        } else {
            rendered.visible = false;
            rendered.color = palette.ratsnest;
        }
        out.push_back(std::move(rendered));
    }
    return out;
}

bool gui_validate_theme_adjustments(const GuiThemeAdjustments& adjustments, std::string& error) {
    if (!check_slider_range("contrast", adjustments.contrast, GuiThemeAdjustmentLimits::kContrast, error)) {
        return false;
    }
    if (!check_slider_range("brightness", adjustments.brightness, GuiThemeAdjustmentLimits::kBrightness, error)) {
        return false;
    }
    if (!check_slider_range("depth", adjustments.depth, GuiThemeAdjustmentLimits::kDepth, error)) {
        return false;
    }
    if (!check_slider_range("corner_radius", adjustments.corner_radius, GuiThemeAdjustmentLimits::kCornerRadius, error)) {
        return false;
    }
    if (!check_slider_range("padding", adjustments.padding, GuiThemeAdjustmentLimits::kPadding, error)) {
        return false;
    }
    if (!check_slider_range("row_height", adjustments.row_height, GuiThemeAdjustmentLimits::kRowHeight, error)) {
        return false;
    }
    if (!check_slider_range("lit_edges", adjustments.lit_edges, GuiThemeAdjustmentLimits::kLitEdges, error)) {
        return false;
    }
    if (!check_slider_range("text_size", adjustments.text_size, GuiThemeAdjustmentLimits::kTextSize, error)) {
        return false;
    }
    const std::string font = trim_ascii(adjustments.font_family);
    if (font.empty() || font.size() > 64) {
        error = "font_family must contain 1 to 64 characters.";
        return false;
    }
    for (unsigned char ch : adjustments.font_family) {
        if (ch < 0x20u || ch == 0x7Fu) {
            error = "font_family must not contain control characters.";
            return false;
        }
    }
    return true;
}

bool gui_validate_custom_theme_name(std::string_view name, std::string& error) {
    const std::string trimmed = trim_ascii(name);
    if (trimmed.empty() || trimmed.size() > 64) {
        error = "Custom theme name must contain 1 to 64 characters.";
        return false;
    }
    for (unsigned char ch : trimmed) {
        if (ch < 0x20u || ch == 0x7Fu) {
            error = "Custom theme name must not contain control characters.";
            return false;
        }
    }
    if (gui_is_builtin_preset_name(trimmed)) {
        error = "Custom theme name cannot overwrite a built-in preset.";
        return false;
    }
    return true;
}

bool gui_validate_theme_definition(const GuiThemeDefinition& theme, std::string& error) {
    if (!gui_validate_custom_theme_name(theme.name, error)) return false;
    if (!gui_validate_theme_adjustments(theme.adjustments, error)) return false;
    for (const auto& [k, v] : theme.color_overrides) {
        if (find_token_field(k) == nullptr) {
            error = "Unknown color override token '" + k + "'.";
            return false;
        }
        if (!is_valid_hex_rgb(v)) {
            error = "Color override '" + k + "' must use #RRGGBB hex format.";
            return false;
        }
    }
    return true;
}

bool gui_validate_appearance_prefs(const GuiAppearancePrefs& prefs, std::string& error) {
    if (!gui_validate_theme_adjustments(prefs.adjustments, error)) return false;
    std::vector<std::string> seen_names;
    seen_names.reserve(prefs.custom_themes.size());
    for (const auto& def : prefs.custom_themes) {
        if (!gui_validate_theme_definition(def, error)) return false;
        const std::string lower = to_lower_ascii(trim_ascii(def.name));
        if (std::find(seen_names.begin(), seen_names.end(), lower) != seen_names.end()) {
            error = "Duplicate custom theme name '" + def.name + "'.";
            return false;
        }
        seen_names.push_back(lower);
    }
    if (prefs.selection_kind == GuiThemeSelectionKind::Custom) {
        if (trim_ascii(prefs.active_custom_name).empty()) {
            error = "Custom selection requires active_custom_name.";
            return false;
        }
        if (find_custom_theme(prefs, prefs.active_custom_name) == nullptr) {
            error = "Active custom theme '" + prefs.active_custom_name + "' does not exist.";
            return false;
        }
    }
    return true;
}

float gui_min_row_height_for_text(float text_size_px) {
    return std::ceil(text_size_px * 1.35f + 4.0f);
}

GuiFontResolution gui_resolve_font_family(
    std::string_view requested,
    const std::vector<std::string>& available_fonts) {
    GuiFontResolution res;
    res.requested_family = trim_ascii(requested);
    const std::string wanted = to_lower_ascii(res.requested_family);

    for (const auto& avail : available_fonts) {
        if (to_lower_ascii(trim_ascii(avail)) == wanted) {
            res.resolved_family = trim_ascii(avail);
            res.fallback_used = false;
            return res;
        }
    }

    res.fallback_used = true;
    for (const char* fallback : kFallbackFontOrder) {
        const std::string target = to_lower_ascii(fallback);
        for (const auto& avail : available_fonts) {
            if (to_lower_ascii(trim_ascii(avail)) == target) {
                res.resolved_family = trim_ascii(avail);
                res.notice = "Requested font '" + res.requested_family +
                             "' is not installed. Using '" + res.resolved_family + "'.";
                return res;
            }
        }
    }

    if (!available_fonts.empty()) {
        std::vector<std::string> sorted;
        sorted.reserve(available_fonts.size());
        for (const auto& avail : available_fonts) {
            const std::string trimmed = trim_ascii(avail);
            if (!trimmed.empty()) sorted.push_back(trimmed);
        }
        if (!sorted.empty()) {
            std::sort(sorted.begin(), sorted.end());
            res.resolved_family = sorted.front();
            res.notice = "Requested font '" + res.requested_family +
                         "' is not installed. Using '" + res.resolved_family + "'.";
            return res;
        }
    }

    res.resolved_family = "default";
    res.notice = "Requested font '" + res.requested_family + "' is not installed. Using default font.";
    return res;
}

double gui_wcag_relative_luminance(const GuiColor& color) {
    const double rl = srgb_to_linear(static_cast<double>(color.r));
    const double gl = srgb_to_linear(static_cast<double>(color.g));
    const double bl = srgb_to_linear(static_cast<double>(color.b));
    return 0.2126 * rl + 0.7152 * gl + 0.0722 * bl;
}

double gui_wcag_contrast_ratio(const GuiColor& foreground, const GuiColor& background) {
    const GuiColor effective_fg = composite_over(foreground, background);
    const double la = gui_wcag_relative_luminance(effective_fg);
    const double lb = gui_wcag_relative_luminance(background);
    const double lighter = std::max(la, lb);
    const double darker = std::min(la, lb);
    return (lighter + 0.05) / (darker + 0.05);
}

GuiContrastReport gui_check_theme_contrast(const GuiThemeTokens& tokens, bool is_custom_theme) {
    GuiContrastReport report;
    report.passed_all = true;
    report.min_normal_text_ratio = std::numeric_limits<double>::infinity();
    report.min_large_text_ratio = std::numeric_limits<double>::infinity();
    report.min_ui_control_ratio = std::numeric_limits<double>::infinity();
    report.min_focus_indicator_ratio = std::numeric_limits<double>::infinity();

    auto check_pair = [&](const char* name, GuiContrastCategory category, const GuiColor& fg, const GuiColor& bg) {
        const double req = (category == GuiContrastCategory::NormalText) ? 4.5 : 3.0;
        const double ratio = gui_wcag_contrast_ratio(fg, bg);
        const bool ok = ratio >= req;
        report.checks.push_back({name, category, ratio, req, ok});

        if (category == GuiContrastCategory::NormalText) {
            report.min_normal_text_ratio = std::min(report.min_normal_text_ratio, ratio);
        } else if (category == GuiContrastCategory::LargeText) {
            report.min_large_text_ratio = std::min(report.min_large_text_ratio, ratio);
        } else if (category == GuiContrastCategory::UiControl) {
            report.min_ui_control_ratio = std::min(report.min_ui_control_ratio, ratio);
        } else {
            report.min_focus_indicator_ratio = std::min(report.min_focus_indicator_ratio, ratio);
        }

        if (!ok) {
            report.passed_all = false;
            char buf[192];
            std::snprintf(
                buf,
                sizeof(buf),
                "%sContrast loss on %s: ratio %.2f is below WCAG AA limit %.1f.",
                is_custom_theme ? "Custom theme warning: " : "",
                name,
                ratio,
                req);
            report.warnings.emplace_back(buf);
        }
    };

    // Normal text checks (>= 4.5:1).
    check_pair("text_primary / canvas_bg", GuiContrastCategory::NormalText, tokens.text_primary, tokens.canvas_bg);
    check_pair("text_primary / card_bg", GuiContrastCategory::NormalText, tokens.text_primary, tokens.card_bg);
    check_pair("text_primary / sidebar_bg", GuiContrastCategory::NormalText, tokens.text_primary, tokens.sidebar_bg);
    check_pair("text_primary / header_bg", GuiContrastCategory::NormalText, tokens.text_primary, tokens.header_bg);
    check_pair("text_primary / input_bg", GuiContrastCategory::NormalText, tokens.text_primary, tokens.input_bg);
    check_pair("text_primary / button_bg", GuiContrastCategory::NormalText, tokens.text_primary, tokens.button_bg);
    check_pair(
        "text_primary / card_elevated_bg",
        GuiContrastCategory::NormalText,
        tokens.text_primary,
        tokens.card_elevated_bg);
    check_pair("text_secondary / canvas_bg", GuiContrastCategory::NormalText, tokens.text_secondary, tokens.canvas_bg);
    check_pair("text_secondary / card_bg", GuiContrastCategory::NormalText, tokens.text_secondary, tokens.card_bg);
    check_pair(
        "text_secondary / sidebar_bg",
        GuiContrastCategory::NormalText,
        tokens.text_secondary,
        tokens.sidebar_bg);
    check_pair("text_muted / card_bg", GuiContrastCategory::NormalText, tokens.text_muted, tokens.card_bg);
    check_pair("text_muted / canvas_bg", GuiContrastCategory::NormalText, tokens.text_muted, tokens.canvas_bg);
    check_pair("text_code / code_bg", GuiContrastCategory::NormalText, tokens.text_code, tokens.code_bg);
    check_pair(
        "text_on_accent / accent_primary",
        GuiContrastCategory::NormalText,
        tokens.text_on_accent,
        tokens.accent_primary);
    check_pair(
        "text_on_accent / accent_primary_hover",
        GuiContrastCategory::NormalText,
        tokens.text_on_accent,
        tokens.accent_primary_hover);
    check_pair(
        "text_on_accent / accent_primary_active",
        GuiContrastCategory::NormalText,
        tokens.text_on_accent,
        tokens.accent_primary_active);
    check_pair(
        "accent_subtle_fg / accent_subtle_bg",
        GuiContrastCategory::NormalText,
        tokens.accent_subtle_fg,
        tokens.accent_subtle_bg);
    check_pair(
        "accent_secondary_fg / accent_secondary_bg",
        GuiContrastCategory::NormalText,
        tokens.accent_secondary_fg,
        tokens.accent_secondary_bg);
    check_pair("status_ok_fg / status_ok_bg", GuiContrastCategory::NormalText, tokens.status_ok_fg, tokens.status_ok_bg);
    check_pair(
        "status_warn_fg / status_warn_bg",
        GuiContrastCategory::NormalText,
        tokens.status_warn_fg,
        tokens.status_warn_bg);
    check_pair(
        "status_error_fg / status_error_bg",
        GuiContrastCategory::NormalText,
        tokens.status_error_fg,
        tokens.status_error_bg);
    check_pair(
        "status_info_fg / status_info_bg",
        GuiContrastCategory::NormalText,
        tokens.status_info_fg,
        tokens.status_info_bg);

    // Large text and heading checks (>= 3.0:1).
    check_pair("heading / header_bg", GuiContrastCategory::LargeText, tokens.text_primary, tokens.header_bg);
    check_pair("accent_secondary / card_bg", GuiContrastCategory::LargeText, tokens.accent_secondary, tokens.card_bg);

    // UI control boundary and indicator checks (>= 3.0:1).
    check_pair("border_strong / card_bg", GuiContrastCategory::UiControl, tokens.border_strong, tokens.card_bg);
    check_pair("border_strong / input_bg", GuiContrastCategory::UiControl, tokens.border_strong, tokens.input_bg);
    check_pair("border_strong / button_bg", GuiContrastCategory::UiControl, tokens.border_strong, tokens.button_bg);
    check_pair(
        "scrollbar_grab / scrollbar_bg",
        GuiContrastCategory::UiControl,
        tokens.scrollbar_grab,
        tokens.scrollbar_bg);
    check_pair("accent_primary / card_bg", GuiContrastCategory::UiControl, tokens.accent_primary, tokens.card_bg);
    check_pair("accent_primary / canvas_bg", GuiContrastCategory::UiControl, tokens.accent_primary, tokens.canvas_bg);
    check_pair(
        "status_ok_border / status_ok_bg",
        GuiContrastCategory::UiControl,
        tokens.status_ok_border,
        tokens.status_ok_bg);
    check_pair(
        "status_warn_border / status_warn_bg",
        GuiContrastCategory::UiControl,
        tokens.status_warn_border,
        tokens.status_warn_bg);
    check_pair(
        "status_error_border / status_error_bg",
        GuiContrastCategory::UiControl,
        tokens.status_error_border,
        tokens.status_error_bg);
    check_pair(
        "status_info_border / status_info_bg",
        GuiContrastCategory::UiControl,
        tokens.status_info_border,
        tokens.status_info_bg);

    // Focus indicator checks (>= 3.0:1).
    check_pair("focus_ring / canvas_bg", GuiContrastCategory::FocusIndicator, tokens.focus_ring, tokens.canvas_bg);
    check_pair("focus_ring / card_bg", GuiContrastCategory::FocusIndicator, tokens.focus_ring, tokens.card_bg);
    check_pair("focus_ring / input_bg", GuiContrastCategory::FocusIndicator, tokens.focus_ring, tokens.input_bg);
    check_pair("focus_ring / button_bg", GuiContrastCategory::FocusIndicator, tokens.focus_ring, tokens.button_bg);
    check_pair("focus_ring / sidebar_bg", GuiContrastCategory::FocusIndicator, tokens.focus_ring, tokens.sidebar_bg);

    return report;
}

GuiContrastReport gui_check_board_palette_contrast(const GuiBoardPaletteTokens& palette) {
    GuiContrastReport report;
    report.passed_all = true;
    report.min_ui_control_ratio = std::numeric_limits<double>::infinity();
    report.min_focus_indicator_ratio = std::numeric_limits<double>::infinity();

    auto check_board_pair = [&](const std::string& name, GuiContrastCategory category, const GuiColor& fg) {
        const double ratio = gui_wcag_contrast_ratio(fg, palette.board_bg);
        const bool ok = ratio >= 3.0;
        report.checks.push_back({name, category, ratio, 3.0, ok});
        if (category == GuiContrastCategory::FocusIndicator) {
            report.min_focus_indicator_ratio = std::min(report.min_focus_indicator_ratio, ratio);
        } else {
            report.min_ui_control_ratio = std::min(report.min_ui_control_ratio, ratio);
        }
        if (!ok) {
            report.passed_all = false;
            char buf[160];
            std::snprintf(
                buf,
                sizeof(buf),
                "Board palette contrast loss on %s: ratio %.2f is below 3.0.",
                name.c_str(),
                ratio);
            report.warnings.emplace_back(buf);
        }
    };

    check_board_pair("board_edge / board_bg", GuiContrastCategory::UiControl, palette.board_edge);
    check_board_pair("copper_front / board_bg", GuiContrastCategory::UiControl, palette.copper_front);
    check_board_pair("copper_back / board_bg", GuiContrastCategory::UiControl, palette.copper_back);
    for (std::size_t i = 0; i < palette.copper_inner.size(); ++i) {
        check_board_pair(
            "copper_inner_" + std::to_string(i + 1) + " / board_bg",
            GuiContrastCategory::UiControl,
            palette.copper_inner[i]);
    }
    check_board_pair("silk_front / board_bg", GuiContrastCategory::UiControl, palette.silk_front);
    check_board_pair("silk_back / board_bg", GuiContrastCategory::UiControl, palette.silk_back);
    check_board_pair("pad_through_hole / board_bg", GuiContrastCategory::UiControl, palette.pad_through_hole);
    check_board_pair("via_barrel / board_bg", GuiContrastCategory::UiControl, palette.via_barrel);
    check_board_pair("ratsnest / board_bg", GuiContrastCategory::UiControl, palette.ratsnest);
    check_board_pair(
        "selection_highlight / board_bg",
        GuiContrastCategory::FocusIndicator,
        palette.selection_highlight);
    check_board_pair("drc_marker / board_bg", GuiContrastCategory::FocusIndicator, palette.drc_marker);
    return report;
}

GuiResolvedTheme gui_resolve_appearance(
    const GuiAppearancePrefs& prefs,
    GuiThemeId system_theme,
    const std::vector<std::string>& available_fonts) {
    GuiResolvedTheme out;
    const GuiThemeDefinition* custom_def = nullptr;

    if (prefs.selection_kind == GuiThemeSelectionKind::System) {
        out.base_preset = (system_theme == GuiThemeId::Light) ? GuiThemePresetId::Light : GuiThemePresetId::Dark;
        out.active_name = gui_theme_preset_label(out.base_preset);
        out.is_custom = false;
    } else if (prefs.selection_kind == GuiThemeSelectionKind::Custom) {
        custom_def = find_custom_theme(prefs, prefs.active_custom_name);
        if (custom_def != nullptr) {
            out.base_preset = custom_def->base_preset;
            out.active_name = custom_def->name;
            out.is_custom = true;
        } else {
            out.base_preset = prefs.builtin_preset;
            out.active_name = gui_theme_preset_label(out.base_preset);
            out.is_custom = false;
        }
    } else {
        out.base_preset = prefs.builtin_preset;
        out.active_name = gui_theme_preset_label(out.base_preset);
        out.is_custom = false;
    }

    out.is_dark = gui_theme_preset_is_dark(out.base_preset);
    out.tokens = gui_builtin_preset_tokens(out.base_preset);

    const GuiThemeAdjustments& adj = prefs.adjustments;
    const bool tone_modified = (adj.contrast != 1.0f || adj.brightness != 0.0f);
    if (tone_modified) {
        for (const auto& binding : kTokenColorFields) {
            out.tokens.*(binding.member) = adjust_color(out.tokens.*(binding.member), adj.contrast, adj.brightness);
        }
    }

    if (custom_def != nullptr) {
        for (const auto& [k, hex] : custom_def->color_overrides) {
            if (const auto* binding = find_token_field(k); binding != nullptr && is_valid_hex_rgb(hex)) {
                out.tokens.*(binding->member) = GuiColor::from_hex(hex);
            }
        }
    }

    out.tokens.radius_control = adj.corner_radius;
    out.tokens.radius_card = std::clamp(adj.corner_radius + 2.0f, 0.0f, 18.0f);
    out.tokens.radius_pill = std::clamp(adj.corner_radius + 4.0f, 0.0f, 20.0f);

    out.tokens.spacing_md = adj.padding;
    out.tokens.spacing_sm = std::max(2.0f, adj.padding * 0.5f);
    out.tokens.spacing_lg = adj.padding * 1.5f;
    out.padding_x = adj.padding;
    out.padding_y = std::max(4.0f, std::round(adj.padding * 0.65f));

    out.tokens.font_size_base = adj.text_size;
    out.tokens.font_size_heading = std::round(adj.text_size * 1.25f);
    out.tokens.font_size_mono = std::max(9.0f, adj.text_size - 1.5f);

    out.requested_row_height = adj.row_height;
    const float min_row = gui_min_row_height_for_text(adj.text_size);
    out.effective_row_height = std::max(adj.row_height, min_row);
    out.row_height_clamped = out.effective_row_height > adj.row_height;

    out.depth_shadow_alpha = out.is_dark ? (0.16f + 0.54f * adj.depth) : (0.08f + 0.42f * adj.depth);
    out.depth_elevation_px = std::round(adj.depth * 12.0f);

    out.lit_edge_alpha = adj.lit_edges * (out.is_dark ? 0.35f : 0.65f);
    out.lit_edge_color = {1.0f, 1.0f, 1.0f, out.lit_edge_alpha};

    out.font = gui_resolve_font_family(adj.font_family, available_fonts);
    out.board_palette = gui_board_palette_tokens(prefs.board_palette);
    out.contrast = gui_check_theme_contrast(out.tokens, out.is_custom || tone_modified);
    return out;
}

std::string gui_export_custom_theme_json(const GuiThemeDefinition& theme) {
    std::ostringstream o;
    o << "{\n"
      << "  \"schema_version\": " << GuiThemeDefinition::kSchemaVersion << ",\n"
      << "  \"name\": " << json_escape(theme.name) << ",\n"
      << "  \"base_preset\": " << json_escape(gui_theme_preset_key(theme.base_preset)) << ",\n"
      << "  \"adjustments\": ";
    write_adjustments_json(o, theme.adjustments, "  ");
    o << ",\n"
      << "  \"color_overrides\": ";
    write_color_overrides_json(o, theme.color_overrides, "  ");
    o << "\n}\n";
    return o.str();
}

bool gui_import_custom_theme_json(std::string_view json_text, GuiThemeDefinition& out, std::string& error) {
    detail::JsonValue root;
    detail::StrictJsonParser parser(json_text);
    if (!parser.parse(root, error)) return false;
    GuiThemeDefinition parsed;
    if (!parse_theme_definition_object(root, true, parsed, error)) return false;
    out = std::move(parsed);
    return true;
}

std::string gui_serialize_appearance_prefs_json(const GuiAppearancePrefs& prefs) {
    std::ostringstream o;
    o << "{\n"
      << "  \"schema_version\": " << GuiAppearancePrefs::kSchemaVersion << ",\n"
      << "  \"selection_kind\": " << json_escape(gui_theme_selection_kind_key(prefs.selection_kind)) << ",\n"
      << "  \"builtin_preset\": " << json_escape(gui_theme_preset_key(prefs.builtin_preset)) << ",\n"
      << "  \"active_custom_name\": " << json_escape(prefs.active_custom_name) << ",\n"
      << "  \"board_palette\": " << json_escape(gui_board_palette_key(prefs.board_palette)) << ",\n"
      << "  \"adjustments\": ";
    write_adjustments_json(o, prefs.adjustments, "  ");
    o << ",\n"
      << "  \"custom_themes\": [";
    if (!prefs.custom_themes.empty()) {
        o << "\n";
        for (std::size_t i = 0; i < prefs.custom_themes.size(); ++i) {
            const auto& def = prefs.custom_themes[i];
            if (i > 0) o << ",\n";
            o << "    {\n"
              << "      \"name\": " << json_escape(def.name) << ",\n"
              << "      \"base_preset\": " << json_escape(gui_theme_preset_key(def.base_preset)) << ",\n"
              << "      \"adjustments\": ";
            write_adjustments_json(o, def.adjustments, "      ");
            o << ",\n"
              << "      \"color_overrides\": ";
            write_color_overrides_json(o, def.color_overrides, "      ");
            o << "\n    }";
        }
        o << "\n  ";
    }
    o << "]\n"
      << "}\n";
    return o.str();
}

bool gui_parse_appearance_prefs_json(std::string_view json_text, GuiAppearancePrefs& out, std::string& error) {
    detail::JsonValue root;
    detail::StrictJsonParser parser(json_text);
    if (!parser.parse(root, error)) return false;
    if (root.kind != detail::JsonValue::Kind::Object) {
        error = "Appearance preferences root must be a JSON object.";
        return false;
    }

    bool saw_schema = false;
    GuiAppearancePrefs parsed;
    for (const auto& [k, v] : root.obj_val) {
        if (k == "schema_version") {
            if (v.kind != detail::JsonValue::Kind::Number || !v.is_int ||
                v.int_val != GuiAppearancePrefs::kSchemaVersion) {
                error = "Unsupported appearance preferences schema_version.";
                return false;
            }
            saw_schema = true;
        } else if (k == "selection_kind") {
            if (v.kind != detail::JsonValue::Kind::String ||
                !gui_parse_theme_selection_kind(v.str_val, parsed.selection_kind)) {
                error = "selection_kind must be system, builtin, or custom.";
                return false;
            }
        } else if (k == "builtin_preset") {
            if (v.kind != detail::JsonValue::Kind::String ||
                !gui_parse_theme_preset(v.str_val, parsed.builtin_preset)) {
                error = "Unknown builtin_preset value.";
                return false;
            }
        } else if (k == "active_custom_name") {
            if (v.kind != detail::JsonValue::Kind::String) {
                error = "active_custom_name must be a string.";
                return false;
            }
            parsed.active_custom_name = v.str_val;
        } else if (k == "board_palette") {
            if (v.kind != detail::JsonValue::Kind::String ||
                !gui_parse_board_palette(v.str_val, parsed.board_palette)) {
                error = "Unknown board_palette value.";
                return false;
            }
        } else if (k == "adjustments") {
            if (!parse_adjustments_object(v, parsed.adjustments, error)) return false;
        } else if (k == "custom_themes") {
            if (v.kind != detail::JsonValue::Kind::Array) {
                error = "custom_themes must be an array.";
                return false;
            }
            for (const auto& elem : v.arr_val) {
                GuiThemeDefinition def;
                if (!parse_theme_definition_object(elem, false, def, error)) return false;
                parsed.custom_themes.push_back(std::move(def));
            }
        } else {
            error = "Unknown appearance preferences key '" + k + "'.";
            return false;
        }
    }

    if (!saw_schema) {
        error = "Appearance preferences JSON must include schema_version.";
        return false;
    }
    sort_custom_themes(parsed.custom_themes);
    if (!gui_validate_appearance_prefs(parsed, error)) return false;
    out = std::move(parsed);
    return true;
}

bool gui_save_appearance_prefs(const std::string& path, const GuiAppearancePrefs& prefs, std::string& error) {
    if (!gui_validate_appearance_prefs(prefs, error)) return false;
    std::error_code ec;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
        if (ec) {
            error = "Cannot create appearance preferences directory: " + ec.message();
            return false;
        }
    }
    const std::string text = gui_serialize_appearance_prefs_json(prefs);
    const fs::path tmp = fs::path(path + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "Cannot open temporary appearance preferences file.";
            return false;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out.good()) {
            error = "Cannot write appearance preferences file.";
            return false;
        }
    }
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(p, ec);
        ec.clear();
        fs::rename(tmp, p, ec);
        if (ec) {
            fs::remove(tmp, ec);
            error = "Cannot replace appearance preferences file: " + ec.message();
            return false;
        }
    }
    return true;
}

bool gui_load_appearance_prefs(const std::string& path, GuiAppearancePrefs& out, std::string& error) {
    std::ifstream in(fs::path(path), std::ios::binary);
    if (!in) {
        error = "Cannot open appearance preferences file.";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return gui_parse_appearance_prefs_json(ss.str(), out, error);
}

GuiThemePreviewSession::GuiThemePreviewSession(GuiAppearancePrefs initial) {
    std::string error;
    if (gui_validate_appearance_prefs(initial, error)) {
        sort_custom_themes(initial.custom_themes);
        committed_ = std::move(initial);
    }
    draft_ = committed_;
}

bool GuiThemePreviewSession::update_preview(const GuiAppearancePrefs& candidate, std::string& error) {
    if (!gui_validate_appearance_prefs(candidate, error)) return false;
    draft_ = candidate;
    sort_custom_themes(draft_.custom_themes);
    return true;
}

bool GuiThemePreviewSession::set_preview_adjustments(const GuiThemeAdjustments& adjustments, std::string& error) {
    if (!gui_validate_theme_adjustments(adjustments, error)) return false;
    draft_.adjustments = adjustments;
    return true;
}

bool GuiThemePreviewSession::set_preview_board_palette(GuiBoardPaletteId palette, std::string& error) {
    const auto idx = static_cast<std::size_t>(palette);
    if (idx >= kGuiBoardPaletteCount) {
        error = "Unknown board palette.";
        return false;
    }
    draft_.board_palette = palette;
    return true;
}

bool GuiThemePreviewSession::select_preview_builtin(GuiThemePresetId preset, std::string& error) {
    const auto idx = static_cast<std::size_t>(preset);
    if (idx >= kGuiThemePresetCount) {
        error = "Unknown built-in theme preset.";
        return false;
    }
    draft_.selection_kind = GuiThemeSelectionKind::BuiltIn;
    draft_.builtin_preset = preset;
    draft_.active_custom_name.clear();
    return true;
}

bool GuiThemePreviewSession::select_preview_system(std::string& error) {
    error.clear();
    draft_.selection_kind = GuiThemeSelectionKind::System;
    draft_.active_custom_name.clear();
    return true;
}

bool GuiThemePreviewSession::select_preview_custom(std::string_view custom_name, std::string& error) {
    const auto* found = find_custom_theme(draft_, custom_name);
    if (found == nullptr) {
        error = "Custom theme '" + std::string(custom_name) + "' does not exist.";
        return false;
    }
    draft_.selection_kind = GuiThemeSelectionKind::Custom;
    draft_.active_custom_name = found->name;
    draft_.builtin_preset = found->base_preset;
    draft_.adjustments = found->adjustments;
    return true;
}

bool GuiThemePreviewSession::apply_preview(std::string& error) {
    if (!gui_validate_appearance_prefs(draft_, error)) return false;
    if (draft_ == committed_) return true;
    undo_stack_.push_back(committed_);
    committed_ = draft_;
    return true;
}

bool GuiThemePreviewSession::save_as_new(
    std::string_view new_name,
    const std::map<std::string, std::string>& color_overrides,
    std::string& error) {
    GuiThemeDefinition def;
    def.name = trim_ascii(new_name);
    if (draft_.selection_kind == GuiThemeSelectionKind::Custom) {
        if (const auto* active_custom = find_custom_theme(draft_, draft_.active_custom_name);
            active_custom != nullptr) {
            def.base_preset = active_custom->base_preset;
        } else {
            def.base_preset = draft_.builtin_preset;
        }
    } else {
        def.base_preset = draft_.builtin_preset;
    }
    def.adjustments = draft_.adjustments;
    def.color_overrides = color_overrides;
    if (!gui_validate_theme_definition(def, error)) return false;
    for (auto& [k, v] : def.color_overrides) {
        (void)k;
        v = GuiColor::from_hex(v).hex();
    }
    if (find_custom_theme(draft_, def.name) != nullptr) {
        error = "Custom theme '" + def.name + "' already exists.";
        return false;
    }

    GuiAppearancePrefs next = draft_;
    next.custom_themes.push_back(def);
    sort_custom_themes(next.custom_themes);
    next.selection_kind = GuiThemeSelectionKind::Custom;
    next.active_custom_name = def.name;
    if (!gui_validate_appearance_prefs(next, error)) return false;

    undo_stack_.push_back(committed_);
    committed_ = next;
    draft_ = next;
    return true;
}

bool GuiThemePreviewSession::undo_changes() {
    if (has_pending_changes()) {
        draft_ = committed_;
        return true;
    }
    if (undo_stack_.empty()) return false;
    committed_ = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    draft_ = committed_;
    return true;
}

bool GuiThemePreviewSession::import_custom_theme_json(
    std::string_view json_text,
    std::string& imported_name,
    std::string& error) {
    GuiThemeDefinition def;
    if (!gui_import_custom_theme_json(json_text, def, error)) return false;

    GuiAppearancePrefs next = draft_;
    bool replaced = false;
    const std::string target = to_lower_ascii(trim_ascii(def.name));
    for (auto& existing : next.custom_themes) {
        if (to_lower_ascii(trim_ascii(existing.name)) == target) {
            existing = def;
            replaced = true;
            break;
        }
    }
    if (!replaced) next.custom_themes.push_back(def);
    sort_custom_themes(next.custom_themes);
    next.selection_kind = GuiThemeSelectionKind::Custom;
    next.active_custom_name = def.name;
    next.builtin_preset = def.base_preset;
    next.adjustments = def.adjustments;
    if (!gui_validate_appearance_prefs(next, error)) return false;

    undo_stack_.push_back(committed_);
    committed_ = next;
    draft_ = next;
    imported_name = def.name;
    return true;
}

bool GuiThemePreviewSession::export_custom_theme_json(
    std::string_view custom_name,
    std::string& json_out,
    std::string& error) const {
    const auto* found = find_custom_theme(draft_, custom_name);
    if (found == nullptr) {
        error = "Custom theme '" + std::string(custom_name) + "' does not exist.";
        return false;
    }
    json_out = gui_export_custom_theme_json(*found);
    return true;
}

bool GuiThemePreviewSession::import_appearance_prefs_json(std::string_view json_text, std::string& error) {
    GuiAppearancePrefs parsed;
    if (!gui_parse_appearance_prefs_json(json_text, parsed, error)) return false;
    undo_stack_.push_back(committed_);
    committed_ = parsed;
    draft_ = parsed;
    return true;
}

GuiResolvedTheme GuiThemePreviewSession::resolve_preview(
    GuiThemeId system_theme,
    const std::vector<std::string>& available_fonts) const {
    return gui_resolve_appearance(draft_, system_theme, available_fonts);
}

GuiResolvedTheme GuiThemePreviewSession::resolve_active(
    GuiThemeId system_theme,
    const std::vector<std::string>& available_fonts) const {
    return gui_resolve_appearance(committed_, system_theme, available_fonts);
}

}  // namespace kr
