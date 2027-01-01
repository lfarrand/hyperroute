// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_theme.hpp"
#include "kr/gui_schematic_themes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "strict_json.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace kr {

namespace {

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

double srgb_channel_to_linear(double c) {
    const double clamped = std::clamp(c, 0.0, 1.0);
    if (clamped <= 0.04045) return clamped / 12.92;
    return std::pow((clamped + 0.055) / 1.055, 2.4);
}

std::string json_escape_str(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 2);
    out.push_back('"');
    for (unsigned char ch : sv) {
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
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

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else out.push_back(static_cast<char>(ch));
    }
    return out;
}

}  // namespace

GuiColor GuiColor::from_rgba8(std::uint8_t r8, std::uint8_t g8, std::uint8_t b8, std::uint8_t a8) {
    return {
        static_cast<float>(r8) / 255.0f,
        static_cast<float>(g8) / 255.0f,
        static_cast<float>(b8) / 255.0f,
        static_cast<float>(a8) / 255.0f,
    };
}

GuiColor GuiColor::from_hex(std::string_view hex, float alpha) {
    if (!hex.empty() && hex.front() == '#') hex.remove_prefix(1);
    if (hex.size() != 6 && hex.size() != 8) return {0.0f, 0.0f, 0.0f, alpha};
    auto byte_at = [&](std::size_t idx, std::uint8_t& dst) -> bool {
        const int hi = hex_nibble(hex[idx]);
        const int lo = hex_nibble(hex[idx + 1]);
        if (hi < 0 || lo < 0) return false;
        dst = static_cast<std::uint8_t>((hi << 4) | lo);
        return true;
    };
    std::uint8_t r8 = 0, g8 = 0, b8 = 0, a8 = 255;
    if (!byte_at(0, r8) || !byte_at(2, g8) || !byte_at(4, b8)) return {0.0f, 0.0f, 0.0f, alpha};
    if (hex.size() == 8) {
        if (!byte_at(6, a8)) return {0.0f, 0.0f, 0.0f, alpha};
        return from_rgba8(r8, g8, b8, a8);
    }
    GuiColor c = from_rgba8(r8, g8, b8, 255);
    c.a = alpha;
    return c;
}

std::string GuiColor::hex() const {
    auto clamp8 = [](float f) -> unsigned int {
        const float c = std::clamp(f, 0.0f, 1.0f);
        return static_cast<unsigned int>(std::lround(static_cast<double>(c) * 255.0));
    };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", clamp8(r), clamp8(g), clamp8(b));
    return std::string(buf);
}

double GuiColor::relative_luminance() const {
    const double rl = srgb_channel_to_linear(static_cast<double>(r));
    const double gl = srgb_channel_to_linear(static_cast<double>(g));
    const double bl = srgb_channel_to_linear(static_cast<double>(b));
    return 0.2126 * rl + 0.7152 * gl + 0.0722 * bl;
}

double gui_contrast_ratio(const GuiColor& a, const GuiColor& b) {
    const double la = a.relative_luminance();
    const double lb = b.relative_luminance();
    const double lighter = std::max(la, lb);
    const double darker = std::min(la, lb);
    return (lighter + 0.05) / (darker + 0.05);
}

GuiThemeTokens gui_theme_tokens(GuiThemeId id) {
    GuiThemeTokens t;
    t.id = id;
    if (id == GuiThemeId::Dark) {
        // Dark workspace: deep charcoal-obsidian canvas,
        // elevated slate-graphite cards, crisp 1px borders, high-contrast typography,
        // electric cobalt-cyan + warm copper-amber technical accents.
        t.name = "dark";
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
        t.scrollbar_grab = GuiColor::from_hex("#2E3746");
        t.scrollbar_grab_hover = GuiColor::from_hex("#434F63");

        t.border_subtle = GuiColor::from_hex("#202631");
        t.border_default = GuiColor::from_hex("#262D38");
        t.border_strong = GuiColor::from_hex("#3A4556");
        t.focus_ring = GuiColor::from_hex("#58A6FF");

        t.text_primary = GuiColor::from_hex("#E6EDF3");
        t.text_secondary = GuiColor::from_hex("#9AA4B2");
        t.text_muted = GuiColor::from_hex("#8B949E");
        t.text_on_accent = GuiColor::from_hex("#FFFFFF");
        t.text_code = GuiColor::from_hex("#79C0FF");

        t.accent_primary = GuiColor::from_hex("#2563EB");
        t.accent_primary_hover = GuiColor::from_hex("#1D4ED8");
        t.accent_primary_active = GuiColor::from_hex("#1E40AF");
        t.accent_subtle_bg = GuiColor::from_hex("#16253E");
        t.accent_subtle_fg = GuiColor::from_hex("#79C0FF");
        t.accent_secondary = GuiColor::from_hex("#D97736");
        t.accent_secondary_bg = GuiColor::from_hex("#2D1D12");
        t.accent_secondary_fg = GuiColor::from_hex("#F4A46A");

        t.status_ok_bg = GuiColor::from_hex("#122B1E");
        t.status_ok_fg = GuiColor::from_hex("#4ADE80");
        t.status_ok_border = GuiColor::from_hex("#1F4D34");
        t.status_warn_bg = GuiColor::from_hex("#2E220D");
        t.status_warn_fg = GuiColor::from_hex("#FBBF24");
        t.status_warn_border = GuiColor::from_hex("#573E14");
        t.status_error_bg = GuiColor::from_hex("#331519");
        t.status_error_fg = GuiColor::from_hex("#F87171");
        t.status_error_border = GuiColor::from_hex("#66262E");
        t.status_info_bg = GuiColor::from_hex("#13263B");
        t.status_info_fg = GuiColor::from_hex("#60A5FA");
        t.status_info_border = GuiColor::from_hex("#23456B");
    } else {
        // Light workspace: warm-white canvas, crisp pure-white cards,
        // soft hairline borders, sharp dark-ink text, cobalt primary + copper technical accents.
        t.name = "light";
        t.canvas_bg = GuiColor::from_hex("#F7F8FA");
        t.sidebar_bg = GuiColor::from_hex("#F2F4F8");
        t.header_bg = GuiColor::from_hex("#FFFFFF");
        t.card_bg = GuiColor::from_hex("#FFFFFF");
        t.card_elevated_bg = GuiColor::from_hex("#F9FAFC");
        t.input_bg = GuiColor::from_hex("#FFFFFF");
        t.input_hover_bg = GuiColor::from_hex("#F4F6FA");
        t.code_bg = GuiColor::from_hex("#EEF2F7");
        t.dock_bg = GuiColor::from_hex("#FFFFFF");
        t.button_bg = GuiColor::from_hex("#EEF1F6");
        t.button_hover_bg = GuiColor::from_hex("#E2E7F0");
        t.button_active_bg = GuiColor::from_hex("#D4DCE9");
        t.scrollbar_bg = GuiColor::from_hex("#F4F6F9");
        t.scrollbar_grab = GuiColor::from_hex("#C4CDD9");
        t.scrollbar_grab_hover = GuiColor::from_hex("#9EABB9");

        t.border_subtle = GuiColor::from_hex("#E5EAF0");
        t.border_default = GuiColor::from_hex("#D8DEE6");
        t.border_strong = GuiColor::from_hex("#B5C0CE");
        t.focus_ring = GuiColor::from_hex("#2563EB");

        t.text_primary = GuiColor::from_hex("#1A1F29");
        t.text_secondary = GuiColor::from_hex("#57606A");
        t.text_muted = GuiColor::from_hex("#5D6670");
        t.text_on_accent = GuiColor::from_hex("#FFFFFF");
        t.text_code = GuiColor::from_hex("#0B5CAD");

        t.accent_primary = GuiColor::from_hex("#2563EB");
        t.accent_primary_hover = GuiColor::from_hex("#1D4ED8");
        t.accent_primary_active = GuiColor::from_hex("#1E40AF");
        t.accent_subtle_bg = GuiColor::from_hex("#EAF1FF");
        t.accent_subtle_fg = GuiColor::from_hex("#1D4ED8");
        t.accent_secondary = GuiColor::from_hex("#A84A10");
        t.accent_secondary_bg = GuiColor::from_hex("#FDF1E8");
        t.accent_secondary_fg = GuiColor::from_hex("#9A3D08");

        t.status_ok_bg = GuiColor::from_hex("#E8F7EE");
        t.status_ok_fg = GuiColor::from_hex("#146C38");
        t.status_ok_border = GuiColor::from_hex("#B7E4C7");
        t.status_warn_bg = GuiColor::from_hex("#FEF5E4");
        t.status_warn_fg = GuiColor::from_hex("#8F4B05");
        t.status_warn_border = GuiColor::from_hex("#F5D69E");
        t.status_error_bg = GuiColor::from_hex("#FDECEC");
        t.status_error_fg = GuiColor::from_hex("#B91C1C");
        t.status_error_border = GuiColor::from_hex("#F5C2C2");
        t.status_info_bg = GuiColor::from_hex("#EAF2FE");
        t.status_info_fg = GuiColor::from_hex("#1D4ED8");
        t.status_info_border = GuiColor::from_hex("#BFD7FD");
    }
    return t;
}

GuiThemeId gui_resolve_theme(GuiThemeMode mode, GuiThemeId system_theme) {
    if (mode == GuiThemeMode::Dark) return GuiThemeId::Dark;
    if (mode == GuiThemeMode::Light) return GuiThemeId::Light;
    return system_theme;
}

GuiThemeId gui_detect_system_theme() {
#ifdef _WIN32
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    if (status == ERROR_SUCCESS) {
        return value != 0 ? GuiThemeId::Light : GuiThemeId::Dark;
    }
    return GuiThemeId::Dark;
#else
    if (const char* gtk = std::getenv("GTK_THEME")) {
        const std::string lower = to_lower_ascii(gtk);
        if (lower.find("dark") != std::string::npos) return GuiThemeId::Dark;
        if (lower.find("light") != std::string::npos) return GuiThemeId::Light;
    }
    if (const char* colorfgbg = std::getenv("COLORFGBG")) {
        const std::string s(colorfgbg);
        const std::size_t semi = s.rfind(';');
        if (semi != std::string::npos && semi + 1 < s.size()) {
            const int bg = std::atoi(s.substr(semi + 1).c_str());
            if (bg >= 7) return GuiThemeId::Light;
            return GuiThemeId::Dark;
        }
    }
    return GuiThemeId::Dark;
#endif
}

const char* gui_theme_mode_label(GuiThemeMode mode) {
    switch (mode) {
        case GuiThemeMode::Dark:   return "dark";
        case GuiThemeMode::Light:  return "light";
        case GuiThemeMode::System: return "system";
    }
    return "dark";
}

const char* gui_theme_id_label(GuiThemeId id) {
    switch (id) {
        case GuiThemeId::Dark:  return "dark";
        case GuiThemeId::Light: return "light";
    }
    return "dark";
}

bool gui_parse_theme_mode(std::string_view text, GuiThemeMode& out) {
    const std::string lower = to_lower_ascii(text);
    if (lower == "dark") {
        out = GuiThemeMode::Dark;
        return true;
    }
    if (lower == "light") {
        out = GuiThemeMode::Light;
        return true;
    }
    if (lower == "system" || lower == "auto") {
        out = GuiThemeMode::System;
        return true;
    }
    return false;
}

float gui_clamp_zoom(float zoom) {
    if (!std::isfinite(zoom)) return kGuiZoomDefault;
    const float clamped = std::clamp(zoom, kGuiZoomMin, kGuiZoomMax);
    return std::round(clamped * 100.0f) / 100.0f;
}

float gui_step_zoom(float current_zoom, int steps) {
    static constexpr float kStops[] = {
        0.75f, 0.80f, 0.90f, 1.00f, 1.10f, 1.20f, 1.30f, 1.40f, 1.50f,
        1.60f, 1.70f, 1.80f, 1.90f, 2.00f, 2.10f, 2.20f, 2.30f, 2.40f, 2.50f,
    };
    constexpr int kCount = static_cast<int>(sizeof(kStops) / sizeof(kStops[0]));
    const float cur = gui_clamp_zoom(current_zoom);
    if (steps == 0) return cur;

    int idx = 0;
    if (steps > 0) {
        idx = kCount - 1;
        for (int i = 0; i < kCount; ++i) {
            if (kStops[i] > cur + 0.004f) {
                idx = std::min(kCount - 1, i + (steps - 1));
                break;
            }
        }
    } else {
        idx = 0;
        for (int i = kCount - 1; i >= 0; --i) {
            if (kStops[i] < cur - 0.004f) {
                idx = std::max(0, i + (steps + 1));
                break;
            }
        }
    }
    return kStops[idx];
}

int gui_zoom_percent(float zoom) {
    return static_cast<int>(std::lround(static_cast<double>(gui_clamp_zoom(zoom)) * 100.0));
}

bool gui_parse_zoom(std::string_view text, float& out) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    if (text.empty()) return false;

    bool is_percent = false;
    if (text.back() == '%') {
        is_percent = true;
        text.remove_suffix(1);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    }
    if (text.empty()) return false;

    std::string copy(text);
    char* end = nullptr;
    const double raw = std::strtod(copy.c_str(), &end);
    if (end == copy.c_str() || *end != '\0' || !std::isfinite(raw) || raw <= 0.0) return false;

    const double factor = is_percent ? (raw / 100.0) : raw;
    if (factor < static_cast<double>(kGuiZoomMin) - 1e-6 ||
        factor > static_cast<double>(kGuiZoomMax) + 1e-6) {
        return false;
    }
    out = gui_clamp_zoom(static_cast<float>(factor));
    return true;
}

void gui_prefs_record_recent(std::vector<std::string>& list, const std::string& path, std::size_t max_items) {
    if (path.empty() || max_items == 0) return;
    list.erase(std::remove(list.begin(), list.end(), path), list.end());
    list.insert(list.begin(), path);
    if (list.size() > max_items) list.resize(max_items);
}

std::string serialize_gui_user_prefs_json(const GuiUserPrefs& prefs) {
    const int zoom_pct = gui_zoom_percent(prefs.ui_zoom);
    char zoom_buf[16];
    std::snprintf(zoom_buf, sizeof(zoom_buf), "%d.%02d", zoom_pct / 100, zoom_pct % 100);
    std::ostringstream o;
    o << "{\n"
      << "  \"schema_version\": " << GuiUserPrefs::kSchemaVersion << ",\n"
      << "  \"theme_mode\": " << json_escape_str(gui_theme_mode_label(prefs.theme_mode)) << ",\n"
      << "  \"show_advanced\": " << (prefs.show_advanced ? "true" : "false") << ",\n"
      << "  \"layer_mode\": " << static_cast<unsigned>(prefs.canvas.layers) << ",\n"
      << "  \"crosshair\": " << (prefs.canvas.crosshair ? "true" : "false") << ",\n"
      << "  \"transparent_2d\": " << (prefs.canvas.transparent ? "true" : "false") << ",\n"
      << "  \"copper_percent\": " << std::clamp(prefs.canvas.copper_percent, 15, 100) << ",\n"
      << "  \"schematic_theme\": " << prefs.canvas.schematic_theme << ",\n"
      << "  \"ui_zoom\": " << zoom_buf << ",\n"
      << "  \"onboarding\": " << json_escape_str(prefs.onboarding) << ",\n"
      << "  \"router_binary\": " << json_escape_str(prefs.router_binary) << ",\n"
      << "  \"recent_inputs\": [";
    for (std::size_t i = 0; i < prefs.recent_inputs.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape_str(prefs.recent_inputs[i]);
    }
    o << "],\n"
      << "  \"recent_presets\": [";
    for (std::size_t i = 0; i < prefs.recent_presets.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape_str(prefs.recent_presets[i]);
    }
    o << "]\n"
      << "}\n";
    return o.str();
}

bool parse_gui_user_prefs_json(std::string_view json_text, GuiUserPrefs& out, std::string& error) {
    detail::JsonValue root;
    detail::StrictJsonParser parser(json_text);
    if (!parser.parse(root, error)) return false;
    if (root.kind != detail::JsonValue::Kind::Object) {
        error = "preferences root must be a JSON object";
        return false;
    }
    GuiUserPrefs parsed;
    for (const auto& [k, v] : root.obj_val) {
        if (k == "schema_version") {
            if (v.kind != detail::JsonValue::Kind::Number ||
                v.num_val != static_cast<double>(GuiUserPrefs::kSchemaVersion)) {
                error = "unsupported preferences schema_version";
                return false;
            }
        } else if (k == "theme_mode") {
            if (v.kind != detail::JsonValue::Kind::String ||
                !gui_parse_theme_mode(v.str_val, parsed.theme_mode)) {
                error = "theme_mode must be dark, light, or system";
                return false;
            }
        } else if (k == "show_advanced") {
            if (v.kind != detail::JsonValue::Kind::Bool) {
                error = "show_advanced must be a boolean";
                return false;
            }
            parsed.show_advanced = v.bool_val;
        } else if (k == "crosshair" || k == "transparent_2d") {
            if (v.kind != detail::JsonValue::Kind::Bool) {
                error = k + " must be a boolean";
                return false;
            }
            (k == "crosshair" ? parsed.canvas.crosshair : parsed.canvas.transparent) = v.bool_val;
        } else if (k == "layer_mode" || k == "schematic_theme" || k == "copper_percent") {
            const auto upper = k == "layer_mode" ? 2u : k == "copper_percent" ? 100u : schematic_themes().size() - 1;
            if (v.kind != detail::JsonValue::Kind::Number || !(v.num_val >= (k == "copper_percent" ? 15 : 0) &&
                v.num_val <= upper) || std::floor(v.num_val) != v.num_val) {
                error = "invalid " + k;
                return false;
            }
            const auto value = static_cast<unsigned>(v.num_val);
            if (k == "layer_mode") parsed.canvas.layers = static_cast<LayerMode>(value);
            else if (k == "schematic_theme") parsed.canvas.schematic_theme = value;
            else parsed.canvas.copper_percent = static_cast<int>(value);
        } else if (k == "ui_zoom") {
            if (v.kind != detail::JsonValue::Kind::Number || !std::isfinite(v.num_val) || v.num_val <= 0.0) {
                error = "ui_zoom must be a positive number";
                return false;
            }
            parsed.ui_zoom = gui_clamp_zoom(static_cast<float>(v.num_val));
        } else if (k == "onboarding") {
            if (v.kind != detail::JsonValue::Kind::String) {
                error = "onboarding must be a string";
                return false;
            }
            parsed.onboarding = v.str_val;
        } else if (k == "router_binary") {
            if (v.kind != detail::JsonValue::Kind::String) {
                error = "router_binary must be a string";
                return false;
            }
            parsed.router_binary = v.str_val;
        } else if (k == "recent_inputs" || k == "recent_presets") {
            if (v.kind != detail::JsonValue::Kind::Array) {
                error = k + " must be an array of strings";
                return false;
            }
            auto& dst = (k == "recent_inputs") ? parsed.recent_inputs : parsed.recent_presets;
            for (const auto& elem : v.arr_val) {
                if (elem.kind != detail::JsonValue::Kind::String) {
                    error = k + " elements must be strings";
                    return false;
                }
                if (!elem.str_val.empty() && dst.size() < GuiUserPrefs::kMaxRecentPaths) {
                    dst.push_back(elem.str_val);
                }
            }
        } else {
            error = "unknown preferences key '" + k + "'";
            return false;
        }
    }
    out = std::move(parsed);
    return true;
}

std::string gui_default_prefs_path() {
#ifdef _WIN32
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
        return (fs::path(appdata) / "HyperRoute" / "gui_prefs.json").string();
    }
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) {
        return (fs::path(local) / "HyperRoute" / "gui_prefs.json").string();
    }
    return (fs::temp_directory_path() / "hyperroute_gui_prefs.json").string();
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home) {
        return (fs::path(home) / "Library" / "Application Support" / "HyperRoute" / "gui_prefs.json").string();
    }
    return (fs::temp_directory_path() / "hyperroute_gui_prefs.json").string();
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return (fs::path(xdg) / "hyperroute" / "gui_prefs.json").string();
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return (fs::path(home) / ".config" / "hyperroute" / "gui_prefs.json").string();
    }
    return (fs::temp_directory_path() / "hyperroute_gui_prefs.json").string();
#endif
}

bool load_gui_user_prefs(const std::string& path, GuiUserPrefs& out, std::string& error) {
    std::ifstream in(fs::path(path), std::ios::binary);
    if (!in) {
        error = "cannot open preferences file";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return parse_gui_user_prefs_json(ss.str(), out, error);
}

bool save_gui_user_prefs(const std::string& path, const GuiUserPrefs& prefs, std::string& error) {
    std::error_code ec;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
        if (ec) {
            error = "cannot create preferences directory: " + ec.message();
            return false;
        }
    }
    const std::string text = serialize_gui_user_prefs_json(prefs);
    const fs::path tmp = fs::path(path + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "cannot open temporary preferences file";
            return false;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out.good()) {
            error = "failed writing preferences file";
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
            error = "cannot replace preferences file: " + ec.message();
            return false;
        }
    }
    return true;
}

}  // namespace kr
