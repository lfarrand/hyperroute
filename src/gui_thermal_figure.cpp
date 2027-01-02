// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_thermal_figure.hpp"

#include "board_shapes.hpp"
#include "gui_png.hpp"
#include "kr/project_view_only.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

namespace fs = std::filesystem;

namespace kr {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::uint8_t clamp_u8(double v) {
    if (!std::isfinite(v) || v <= 0.0) return 0u;
    if (v >= 255.0) return 255u;
    return static_cast<std::uint8_t>(v + 0.5);
}

std::uint32_t pack_rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    return (static_cast<std::uint32_t>(r) << 16) |
           (static_cast<std::uint32_t>(g) << 8) |
           static_cast<std::uint32_t>(b);
}

struct RgbStop {
    double t;
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
};

std::uint32_t lerp_stops(const RgbStop* stops, std::size_t n, double t) {
    t = std::clamp(t, 0.0, 1.0);
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (t <= stops[i + 1].t) {
            const double span = stops[i + 1].t - stops[i].t;
            const double u = span > 0.0 ? (t - stops[i].t) / span : 0.0;
            const auto r = clamp_u8(stops[i].r + u * (static_cast<double>(stops[i + 1].r) - stops[i].r));
            const auto g = clamp_u8(stops[i].g + u * (static_cast<double>(stops[i + 1].g) - stops[i].g));
            const auto b = clamp_u8(stops[i].b + u * (static_cast<double>(stops[i + 1].b) - stops[i].b));
            return pack_rgb(r, g, b);
        }
    }
    return pack_rgb(stops[n - 1].r, stops[n - 1].g, stops[n - 1].b);
}

std::string fmt_fixed(double v, int decimals = 1) {
    if (!std::isfinite(v)) return "--";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(decimals) << v;
    return o.str();
}

std::string fmt_temp_int(double v) {
    if (!std::isfinite(v)) return "--";
    const long long rounded = static_cast<long long>(std::llround(v));
    return std::to_string(rounded);
}

std::string fmt_compact(double v) {
    if (!std::isfinite(v)) return "--";
    const double r = std::round(v);
    if (std::fabs(v - r) < 0.05) return std::to_string(static_cast<long long>(r));
    return fmt_fixed(v, 1);
}

std::string hex_rgb(std::uint32_t rgb) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x",
                  static_cast<unsigned>((rgb >> 16) & 0xFFu),
                  static_cast<unsigned>((rgb >> 8) & 0xFFu),
                  static_cast<unsigned>(rgb & 0xFFu));
    return std::string(buf);
}

std::string xml_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (static_cast<unsigned char>(c) >= 32) out += c;
    }
    return out;
}

std::string pdf_escape(std::string_view s) {
    // Convert common UTF-8 symbols to clean WinAnsi / ASCII for Type1 Helvetica.
    std::string out;
    out.reserve(s.size() + 8);
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xB0) {
            out += "\\260";  // WinAnsi degree sign
            i += 2;
        } else if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xB2) {
            out += "\\262";  // WinAnsi superscript 2
            i += 2;
        } else if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xB7) {
            out += "\\267";  // WinAnsi middle dot
            i += 2;
        } else if (c == 0xCE && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0x94) {
            out += "d";  // Delta fallback in WinAnsi Helvetica
            i += 2;
        } else if (c == 0xE2 && i + 2 < s.size() &&
                   static_cast<unsigned char>(s[i + 1]) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 2]) == 0x93 ||
                    static_cast<unsigned char>(s[i + 2]) == 0x94)) {
            out += "-";
            i += 3;
        } else if (c == '(' || c == ')' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
            ++i;
        } else if (c >= 32 && c < 127) {
            out += static_cast<char>(c);
            ++i;
        } else {
            ++i;
        }
    }
    return out;
}

std::string infer_role_from_ref(std::string_view ref, std::string_view value, bool is_hottest) {
    std::string up_ref;
    for (char c : ref) up_ref.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    std::string up_val;
    for (char c : value) up_val.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));

    if (up_ref.starts_with("Q")) {
        return is_hottest ? "Hottest MOSFET" : "Power MOSFET";
    }
    if (up_ref.starts_with("RT") || up_ref.starts_with("TH") || up_ref.starts_with("NTC") ||
        up_val.find("NTC") != std::string::npos || up_val.find("THERM") != std::string::npos) {
        return "Temp sensor";
    }
    if (up_ref.find("SHUNT") != std::string::npos || up_val.find("SHUNT") != std::string::npos ||
        up_val.find("MOHM") != std::string::npos) {
        return "Current shunt";
    }
    if (up_ref.starts_with("U")) return is_hottest ? "Hottest IC" : "IC";
    if (up_ref.starts_with("D")) return is_hottest ? "Hottest diode" : "Diode";
    if (up_ref.starts_with("L")) return "Inductor";
    if (up_ref.starts_with("R")) return is_hottest ? "Hottest resistor" : "Resistor";
    if (is_hottest) return "Peak hotspot";
    return "Probe";
}

bool is_silk_layer(std::string_view layer, bool& is_front) {
    if (layer == "F.SilkS" || layer == "F.Silkscreen") {
        is_front = true;
        return true;
    }
    if (layer == "B.SilkS" || layer == "B.Silkscreen") {
        is_front = false;
        return true;
    }
    return false;
}

Vec2 transform_fp_local(Vec2 fp_pos, double fp_rot_deg, Vec2 local_um) {
    // KiCad footprint local -> board world rotation (Y-down, CCW angle in KiCad = negative screen rotation).
    const double rad = -fp_rot_deg * kPi / 180.0;
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {fp_pos.x + local_um.x * c - local_um.y * s,
            fp_pos.y + local_um.x * s + local_um.y * c};
}

double read_stroke_width_um(const KiCadSExpr& node, double fallback_um = 120.0) {
    if (const auto* stroke = node.find("stroke")) {
        if (const auto* w = stroke->find("width"); w && w->size() >= 2) {
            return std::max(50.0, w->number_at(1) * 1000.0);
        }
    }
    if (const auto* w = node.find("width"); w && w->size() >= 2) {
        return std::max(50.0, w->number_at(1) * 1000.0);
    }
    return fallback_um;
}

std::string read_node_layer(const KiCadSExpr& node) {
    if (const auto* lay = node.find("layer"); lay && lay->size() >= 2) {
        return lay->atom_at(1);
    }
    return {};
}

// ---------------------------------------------------------------------------
// Crisp built-in 5x7 bitmap font (ASCII 32..126 + degree, delta, dot, sup2)
// ---------------------------------------------------------------------------

struct Glyph5x7 {
    std::array<std::uint8_t, 7> rows;  // 5 LSBs per row, bit 4 = leftmost pixel
};

Glyph5x7 lookup_glyph(std::uint32_t cp) {
    switch (cp) {
        case ' ': return {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
        case '!': return {{0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}};
        case '"': return {{0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00}};
        case '#': return {{0x0A, 0x1F, 0x0A, 0x0A, 0x1F, 0x0A, 0x00}};
        case '%': return {{0x19, 0x19, 0x02, 0x04, 0x08, 0x13, 0x13}};
        case '&': return {{0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}};
        case '\'': return {{0x04, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00}};
        case '(': return {{0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}};
        case ')': return {{0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}};
        case '*': return {{0x00, 0x0A, 0x04, 0x1F, 0x04, 0x0A, 0x00}};
        case '+': return {{0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}};
        case ',': return {{0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x08}};
        case '-': return {{0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}};
        case '.': return {{0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}};
        case '/': return {{0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}};
        case '0': return {{0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}};
        case '1': return {{0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}};
        case '2': return {{0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}};
        case '3': return {{0x1F, 0x02, 0x04, 0x06, 0x01, 0x11, 0x0E}};
        case '4': return {{0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}};
        case '5': return {{0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}};
        case '6': return {{0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}};
        case '7': return {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}};
        case '8': return {{0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}};
        case '9': return {{0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}};
        case ':': return {{0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00}};
        case ';': return {{0x00, 0x06, 0x06, 0x00, 0x06, 0x04, 0x08}};
        case '<': return {{0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}};
        case '=': return {{0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}};
        case '>': return {{0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}};
        case '?': return {{0x0E, 0x11, 0x01, 0x06, 0x04, 0x00, 0x04}};
        case 'A': return {{0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}};
        case 'B': return {{0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}};
        case 'C': return {{0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}};
        case 'D': return {{0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}};
        case 'E': return {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}};
        case 'F': return {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}};
        case 'G': return {{0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}};
        case 'H': return {{0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}};
        case 'I': return {{0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}};
        case 'J': return {{0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}};
        case 'K': return {{0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}};
        case 'L': return {{0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}};
        case 'M': return {{0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}};
        case 'N': return {{0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}};
        case 'O': return {{0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}};
        case 'P': return {{0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}};
        case 'Q': return {{0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}};
        case 'R': return {{0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}};
        case 'S': return {{0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}};
        case 'T': return {{0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}};
        case 'U': return {{0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}};
        case 'V': return {{0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}};
        case 'W': return {{0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}};
        case 'X': return {{0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}};
        case 'Y': return {{0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}};
        case 'Z': return {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}};
        case '[': return {{0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}};
        case ']': return {{0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}};
        case '_': return {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}};
        case 'a': return {{0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}};
        case 'b': return {{0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x1E}};
        case 'c': return {{0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E}};
        case 'd': return {{0x01, 0x01, 0x0F, 0x11, 0x11, 0x11, 0x0F}};
        case 'e': return {{0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}};
        case 'f': return {{0x06, 0x08, 0x1C, 0x08, 0x08, 0x08, 0x08}};
        case 'g': return {{0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E}};
        case 'h': return {{0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x11}};
        case 'i': return {{0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}};
        case 'j': return {{0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}};
        case 'k': return {{0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}};
        case 'l': return {{0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}};
        case 'm': return {{0x00, 0x00, 0x1A, 0x15, 0x15, 0x15, 0x15}};
        case 'n': return {{0x00, 0x00, 0x1E, 0x11, 0x11, 0x11, 0x11}};
        case 'o': return {{0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}};
        case 'p': return {{0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}};
        case 'q': return {{0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x01}};
        case 'r': return {{0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}};
        case 's': return {{0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E}};
        case 't': return {{0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}};
        case 'u': return {{0x00, 0x00, 0x11, 0x11, 0x11, 0x11, 0x0F}};
        case 'v': return {{0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}};
        case 'w': return {{0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}};
        case 'x': return {{0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}};
        case 'y': return {{0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}};
        case 'z': return {{0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}};
        case '|': return {{0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}};
        case 0x00B0: return {{0x06, 0x09, 0x09, 0x06, 0x00, 0x00, 0x00}};  // °
        case 0x00B2: return {{0x0C, 0x02, 0x04, 0x0E, 0x00, 0x00, 0x00}};  // ²
        case 0x00B7: return {{0x00, 0x00, 0x00, 0x06, 0x06, 0x00, 0x00}};  // ·
        case 0x0394: return {{0x04, 0x04, 0x0A, 0x0A, 0x11, 0x11, 0x1F}};  // Δ
        case 0x2013:
        case 0x2014: return {{0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}};  // – / —
        default:     return {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
    }
}

std::vector<std::uint32_t> decode_utf8(std::string_view s) {
    std::vector<std::uint32_t> out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80u) {
            out.push_back(c);
            ++i;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            const std::uint32_t cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
            out.push_back(cp);
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            const std::uint32_t cp = ((c & 0x0Fu) << 12) |
                                     ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                                     (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
            out.push_back(cp);
            i += 3;
        } else {
            ++i;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Software RGBA rasterizer helpers (zero external deps, deterministic)
// ---------------------------------------------------------------------------

struct CanvasRgba {
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> data;
    int clip_x0 = 0;
    int clip_y0 = 0;
    int clip_x1 = 0;
    int clip_y1 = 0;

    CanvasRgba(int width, int height, std::uint32_t bg_rgb)
        : w(width), h(height), data(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u),
          clip_x0(0), clip_y0(0), clip_x1(width), clip_y1(height) {
        const std::uint8_t r = static_cast<std::uint8_t>((bg_rgb >> 16) & 0xFFu);
        const std::uint8_t g = static_cast<std::uint8_t>((bg_rgb >> 8) & 0xFFu);
        const std::uint8_t b = static_cast<std::uint8_t>(bg_rgb & 0xFFu);
        for (std::size_t i = 0; i < data.size(); i += 4) {
            data[i + 0] = r;
            data[i + 1] = g;
            data[i + 2] = b;
            data[i + 3] = 255u;
        }
    }

    void set_clip(int x0, int y0, int x1, int y1) {
        clip_x0 = std::clamp(x0, 0, w);
        clip_y0 = std::clamp(y0, 0, h);
        clip_x1 = std::clamp(x1, clip_x0, w);
        clip_y1 = std::clamp(y1, clip_y0, h);
    }

    void reset_clip() {
        clip_x0 = 0;
        clip_y0 = 0;
        clip_x1 = w;
        clip_y1 = h;
    }

    void blend_px(int x, int y, std::uint32_t rgb, double alpha) {
        if (x < clip_x0 || x >= clip_x1 || y < clip_y0 || y >= clip_y1 || alpha <= 0.0) return;
        const double a = std::clamp(alpha, 0.0, 1.0);
        const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                 static_cast<std::size_t>(x)) * 4u;
        const double sr = static_cast<double>((rgb >> 16) & 0xFFu);
        const double sg = static_cast<double>((rgb >> 8) & 0xFFu);
        const double sb = static_cast<double>(rgb & 0xFFu);
        data[idx + 0] = clamp_u8(sr * a + data[idx + 0] * (1.0 - a));
        data[idx + 1] = clamp_u8(sg * a + data[idx + 1] * (1.0 - a));
        data[idx + 2] = clamp_u8(sb * a + data[idx + 2] * (1.0 - a));
        data[idx + 3] = 255u;
    }

    void fill_rect(double x0, double y0, double x1, double y1, std::uint32_t rgb, double alpha = 1.0) {
        const int ix0 = std::max(clip_x0, static_cast<int>(std::floor(std::min(x0, x1))));
        const int iy0 = std::max(clip_y0, static_cast<int>(std::floor(std::min(y0, y1))));
        const int ix1 = std::min(clip_x1, static_cast<int>(std::ceil(std::max(x0, x1))));
        const int iy1 = std::min(clip_y1, static_cast<int>(std::ceil(std::max(y0, y1))));
        for (int y = iy0; y < iy1; ++y) {
            for (int x = ix0; x < ix1; ++x) {
                blend_px(x, y, rgb, alpha);
            }
        }
    }

    void stroke_rect(double x0, double y0, double x1, double y1, double thickness,
                     std::uint32_t rgb, double alpha = 1.0) {
        const double t = std::max(1.0, thickness);
        fill_rect(x0, y0, x1, y0 + t, rgb, alpha);
        fill_rect(x0, y1 - t, x1, y1, rgb, alpha);
        fill_rect(x0, y0, x0 + t, y1, rgb, alpha);
        fill_rect(x1 - t, y0, x1, y1, rgb, alpha);
    }

    void fill_rounded_rect(double x0, double y0, double x1, double y1, double radius,
                           std::uint32_t rgb, double alpha = 1.0) {
        const double rx0 = std::min(x0, x1);
        const double ry0 = std::min(y0, y1);
        const double rx1 = std::max(x0, x1);
        const double ry1 = std::max(y0, y1);
        const double r = std::clamp(radius, 0.0, 0.5 * std::min(rx1 - rx0, ry1 - ry0));
        const int ix0 = std::max(clip_x0, static_cast<int>(std::floor(rx0 - 1.0)));
        const int iy0 = std::max(clip_y0, static_cast<int>(std::floor(ry0 - 1.0)));
        const int ix1 = std::min(clip_x1, static_cast<int>(std::ceil(rx1 + 1.0)));
        const int iy1 = std::min(clip_y1, static_cast<int>(std::ceil(ry1 + 1.0)));
        for (int y = iy0; y < iy1; ++y) {
            const double py = y + 0.5;
            for (int x = ix0; x < ix1; ++x) {
                const double px = x + 0.5;
                const double cx = std::clamp(px, rx0 + r, rx1 - r);
                const double cy = std::clamp(py, ry0 + r, ry1 - r);
                const double d = std::hypot(px - cx, py - cy) - r;
                if (d <= -0.5) blend_px(x, y, rgb, alpha);
                else if (d < 0.5) blend_px(x, y, rgb, alpha * (0.5 - d));
            }
        }
    }

    void stroke_rounded_rect(double x0, double y0, double x1, double y1, double radius,
                             double thickness, std::uint32_t rgb, double alpha = 1.0) {
        const double rx0 = std::min(x0, x1);
        const double ry0 = std::min(y0, y1);
        const double rx1 = std::max(x0, x1);
        const double ry1 = std::max(y0, y1);
        const double r = std::clamp(radius, 0.0, 0.5 * std::min(rx1 - rx0, ry1 - ry0));
        const double half_t = std::max(0.5, thickness * 0.5);
        const int ix0 = std::max(clip_x0, static_cast<int>(std::floor(rx0 - half_t - 1.5)));
        const int iy0 = std::max(clip_y0, static_cast<int>(std::floor(ry0 - half_t - 1.5)));
        const int ix1 = std::min(clip_x1, static_cast<int>(std::ceil(rx1 + half_t + 1.5)));
        const int iy1 = std::min(clip_y1, static_cast<int>(std::ceil(ry1 + half_t + 1.5)));
        for (int y = iy0; y < iy1; ++y) {
            const double py = y + 0.5;
            for (int x = ix0; x < ix1; ++x) {
                const double px = x + 0.5;
                const double cx = std::clamp(px, rx0 + r, rx1 - r);
                const double cy = std::clamp(py, ry0 + r, ry1 - r);
                const double d_outer = std::hypot(px - cx, py - cy) - r;
                const double dist = std::fabs(d_outer) - half_t;
                if (dist <= -0.5) blend_px(x, y, rgb, alpha);
                else if (dist < 0.5) blend_px(x, y, rgb, alpha * (0.5 - dist));
            }
        }
    }

    void fill_circle(double cx, double cy, double r, std::uint32_t rgb, double alpha = 1.0) {
        if (r <= 0.0) return;
        const int ix0 = std::max(clip_x0, static_cast<int>(std::floor(cx - r - 1.0)));
        const int iy0 = std::max(clip_y0, static_cast<int>(std::floor(cy - r - 1.0)));
        const int ix1 = std::min(clip_x1, static_cast<int>(std::ceil(cx + r + 1.0)));
        const int iy1 = std::min(clip_y1, static_cast<int>(std::ceil(cy + r + 1.0)));
        for (int y = iy0; y < iy1; ++y) {
            const double dy = (y + 0.5) - cy;
            for (int x = ix0; x < ix1; ++x) {
                const double dx = (x + 0.5) - cx;
                const double d = std::hypot(dx, dy) - r;
                if (d <= -0.5) blend_px(x, y, rgb, alpha);
                else if (d < 0.5) blend_px(x, y, rgb, alpha * (0.5 - d));
            }
        }
    }

    void stroke_circle(double cx, double cy, double r, double thickness,
                       std::uint32_t rgb, double alpha = 1.0) {
        if (r <= 0.0) return;
        const double half_t = std::max(0.5, thickness * 0.5);
        const int ix0 = std::max(clip_x0, static_cast<int>(std::floor(cx - r - half_t - 1.5)));
        const int iy0 = std::max(clip_y0, static_cast<int>(std::floor(cy - r - half_t - 1.5)));
        const int ix1 = std::min(clip_x1, static_cast<int>(std::ceil(cx + r + half_t + 1.5)));
        const int iy1 = std::min(clip_y1, static_cast<int>(std::ceil(cy + r + half_t + 1.5)));
        for (int y = iy0; y < iy1; ++y) {
            const double dy = (y + 0.5) - cy;
            for (int x = ix0; x < ix1; ++x) {
                const double dx = (x + 0.5) - cx;
                const double d = std::fabs(std::hypot(dx, dy) - r) - half_t;
                if (d <= -0.5) blend_px(x, y, rgb, alpha);
                else if (d < 0.5) blend_px(x, y, rgb, alpha * (0.5 - d));
            }
        }
    }

    void draw_line(double x0, double y0, double x1, double y1, double thickness,
                   std::uint32_t rgb, double alpha = 1.0) {
        const double half_t = std::max(0.5, thickness * 0.5);
        const int ix0 = std::max(clip_x0, static_cast<int>(std::floor(std::min(x0, x1) - half_t - 1.5)));
        const int iy0 = std::max(clip_y0, static_cast<int>(std::floor(std::min(y0, y1) - half_t - 1.5)));
        const int ix1 = std::min(clip_x1, static_cast<int>(std::ceil(std::max(x0, x1) + half_t + 1.5)));
        const int iy1 = std::min(clip_y1, static_cast<int>(std::ceil(std::max(y0, y1) + half_t + 1.5)));
        const double vx = x1 - x0;
        const double vy = y1 - y0;
        const double len2 = vx * vx + vy * vy;
        for (int y = iy0; y < iy1; ++y) {
            const double py = y + 0.5;
            for (int x = ix0; x < ix1; ++x) {
                const double px = x + 0.5;
                double t = 0.0;
                if (len2 > 1e-12) {
                    t = std::clamp(((px - x0) * vx + (py - y0) * vy) / len2, 0.0, 1.0);
                }
                const double cx = x0 + t * vx;
                const double cy = y0 + t * vy;
                const double d = std::hypot(px - cx, py - cy) - half_t;
                if (d <= -0.5) blend_px(x, y, rgb, alpha);
                else if (d < 0.5) blend_px(x, y, rgb, alpha * (0.5 - d));
            }
        }
    }

    void fill_polygon(const std::vector<Vec2>& pts, std::uint32_t rgb, double alpha = 1.0) {
        if (pts.size() < 3) return;
        double min_y = pts[0].y, max_y = pts[0].y;
        for (const auto& p : pts) {
            min_y = std::min(min_y, p.y);
            max_y = std::max(max_y, p.y);
        }
        const int iy0 = std::max(clip_y0, static_cast<int>(std::floor(min_y)));
        const int iy1 = std::min(clip_y1, static_cast<int>(std::ceil(max_y)));
        std::vector<double> xs;
        xs.reserve(pts.size());
        for (int y = iy0; y < iy1; ++y) {
            const double py = y + 0.5;
            xs.clear();
            for (std::size_t i = 0; i < pts.size(); ++i) {
                const Vec2 a = pts[i];
                const Vec2 b = pts[(i + 1) % pts.size()];
                if ((a.y <= py && b.y > py) || (b.y <= py && a.y > py)) {
                    const double t = (py - a.y) / (b.y - a.y);
                    xs.push_back(a.x + t * (b.x - a.x));
                }
            }
            std::sort(xs.begin(), xs.end());
            for (std::size_t i = 0; i + 1 < xs.size(); i += 2) {
                const int ix0 = std::max(clip_x0, static_cast<int>(std::floor(xs[i])));
                const int ix1 = std::min(clip_x1, static_cast<int>(std::ceil(xs[i + 1])));
                for (int x = ix0; x < ix1; ++x) {
                    blend_px(x, y, rgb, alpha);
                }
            }
        }
    }

    static double measure_text_w(std::string_view text, int scale) {
        const auto cps = decode_utf8(text);
        if (cps.empty()) return 0.0;
        const int s = std::max(1, scale);
        return static_cast<double>(cps.size() * static_cast<std::size_t>(6 * s) - static_cast<std::size_t>(s));
    }

    void draw_text(double x, double y, std::string_view text, int scale,
                   std::uint32_t rgb, double alpha = 1.0, bool bold = false) {
        const auto cps = decode_utf8(text);
        const int s = std::max(1, scale);
        int cursor_x = static_cast<int>(std::lround(x));
        const int base_y = static_cast<int>(std::lround(y));
        for (std::uint32_t cp : cps) {
            const Glyph5x7 g = lookup_glyph(cp);
            for (int r = 0; r < 7; ++r) {
                for (int c = 0; c < 5; ++c) {
                    if ((g.rows[static_cast<std::size_t>(r)] & (1u << (4 - c))) == 0u) continue;
                    const int px0 = cursor_x + c * s;
                    const int py0 = base_y + r * s;
                    for (int dy = 0; dy < s; ++dy) {
                        for (int dx = 0; dx < s + (bold ? 1 : 0); ++dx) {
                            blend_px(px0 + dx, py0 + dy, rgb, alpha);
                        }
                    }
                }
            }
            cursor_x += 6 * s;
        }
    }

    void draw_text_halo(double x, double y, std::string_view text, int scale,
                        std::uint32_t fg_rgb, std::uint32_t halo_rgb, double alpha = 1.0,
                        bool bold = false) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0) continue;
                draw_text(x + dx, y + dy, text, scale, halo_rgb, alpha * 0.72, bold);
            }
        }
        draw_text(x, y, text, scale, fg_rgb, alpha, bold);
    }
};

std::vector<std::string> wrap_lines(std::string_view text, std::size_t max_chars) {
    std::vector<std::string> lines;
    std::string cur;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i] == ' ') ++i;
        if (i >= text.size()) break;
        std::size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\n') ++j;
        const std::string word(text.substr(i, j - i));
        if (!cur.empty() && cur.size() + 1 + word.size() > max_chars) {
            lines.push_back(cur);
            cur = word;
        } else {
            if (!cur.empty()) cur.push_back(' ');
            cur += word;
        }
        if (j < text.size() && text[j] == '\n') {
            lines.push_back(cur);
            cur.clear();
            ++j;
        }
        i = j;
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

bool boxes_overlap(const Box& a, const Box& b, double pad = 0.0) {
    return (a.x0 - pad < b.x1) && (a.x1 + pad > b.x0) &&
           (a.y0 - pad < b.y1) && (a.y1 + pad > b.y0);
}

bool leaders_cross(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    auto orient = [](Vec2 p, Vec2 q, Vec2 r) {
        return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
    };
    const double o1 = orient(a, b, c);
    const double o2 = orient(a, b, d);
    const double o3 = orient(c, d, a);
    const double o4 = orient(c, d, b);
    return (o1 * o2 < 0.0) && (o3 * o4 < 0.0);
}

Vec2 closest_point_on_box_border(Vec2 p, const Box& b) {
    const double cx = std::clamp(p.x, b.x0, b.x1);
    const double cy = std::clamp(p.y, b.y0, b.y1);
    if (p.x >= b.x0 && p.x <= b.x1 && p.y >= b.y0 && p.y <= b.y1) {
        // Inside: project to nearest edge.
        const double dl = std::fabs(p.x - b.x0);
        const double dr = std::fabs(b.x1 - p.x);
        const double dt = std::fabs(p.y - b.y0);
        const double db = std::fabs(b.y1 - p.y);
        const double m = std::min({dl, dr, dt, db});
        if (m == dl) return {b.x0, p.y};
        if (m == dr) return {b.x1, p.y};
        if (m == dt) return {p.x, b.y0};
        return {p.x, b.y1};
    }
    return {cx, cy};
}

}  // namespace

// ---------------------------------------------------------------------------
// Colormaps
// ---------------------------------------------------------------------------

const char* thermal_colormap_name(ThermalColormap cm) {
    switch (cm) {
        case ThermalColormap::ThermalClassic: return "Thermal Classic";
        case ThermalColormap::Inferno:        return "Inferno";
        case ThermalColormap::Turbo:          return "Turbo";
        case ThermalColormap::Viridis:        return "Viridis";
    }
    return "Thermal Classic";
}

const char* thermal_figure_mode_name(ThermalFigureMode mode) {
    switch (mode) {
        case ThermalFigureMode::HotEnd:      return "Hot end (insulated underside)";
        case ThermalFigureMode::CoolEnd:     return "Cool end (free-air underside)";
        case ThermalFigureMode::DeltaSpread: return "Delta-T spread (hot - cool)";
    }
    return "Hot end (insulated underside)";
}

std::uint32_t sample_thermal_colormap(ThermalColormap cm, double t_01) {
    const double t = std::clamp(std::isfinite(t_01) ? t_01 : 0.0, 0.0, 1.0);
    if (cm == ThermalColormap::Inferno) {
        return ThermalIrOverlayEngine::inferno(clamp_u8(t * 255.0));
    }
    if (cm == ThermalColormap::ThermalClassic) {
        // Publication green -> yellow-green -> golden yellow -> orange -> bright red -> crimson
        static constexpr RgbStop kStops[] = {
            {0.00,  22, 134,  70},
            {0.22,  94, 184,  62},
            {0.44, 212, 224,  48},
            {0.62, 252, 206,  38},
            {0.78, 246, 126,  24},
            {0.92, 228,  34,  24},
            {1.00, 178,   8,  18},
        };
        return lerp_stops(kStops, std::size(kStops), t);
    }
    if (cm == ThermalColormap::Viridis) {
        // CC0 Viridis perceptual stops (N. Smith & S. van der Walt)
        static constexpr RgbStop kStops[] = {
            {0.00,  68,   1,  84},
            {0.14,  72,  40, 120},
            {0.29,  62,  73, 137},
            {0.43,  49, 104, 142},
            {0.57,  38, 130, 142},
            {0.71,  53, 183, 121},
            {0.86, 144, 215,  67},
            {1.00, 253, 231,  37},
        };
        return lerp_stops(kStops, std::size(kStops), t);
    }
    // Turbo (Google AI smooth perceptual rainbow polynomial)
    const double t2 = t * t;
    const double t3 = t2 * t;
    const double t4 = t2 * t2;
    const double t5 = t4 * t;
    const double r = 0.13572138 + 4.61539260 * t - 42.66032258 * t2 +
                     132.13108234 * t3 - 152.94239396 * t4 + 59.28637943 * t5;
    const double g = 0.09140261 + 2.19418839 * t + 4.84296658 * t2 -
                     14.18503333 * t3 + 4.27729857 * t4 + 2.82956604 * t5;
    const double b = 0.10667330 + 12.64194608 * t - 60.58204836 * t2 +
                     110.36276771 * t3 - 89.90310912 * t4 + 27.34824973 * t5;
    return pack_rgb(clamp_u8(r * 255.0), clamp_u8(g * 255.0), clamp_u8(b * 255.0));
}

// ---------------------------------------------------------------------------
// Board Geometry Extraction
// ---------------------------------------------------------------------------

ThermalFigureBoardGeometry ThermalFigureBoardGeometry::from_kicad_pcb(const KiCadPcb& pcb) {
    ThermalFigureBoardGeometry geom;

    const auto edges = detail::read_edge_cuts(pcb);
    for (const auto& seg : edges.segments) {
        geom.edge_segments.push_back({seg.a, seg.b, std::max(100.0, seg.half_stroke_um * 2.0), "Edge.Cuts", true});
        geom.bounds_um.add(seg.a);
        geom.bounds_um.add(seg.b);
    }

    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            ThermalFigurePolygon poly;
            poly.pts_um = fp.pts_um;
            poly.layer = fp.layer;
            poly.is_front = (fp.layer != "B.Cu");
            for (const auto& p : fp.pts_um) geom.bounds_um.add(p);
            geom.pours.push_back(std::move(poly));
        }
        if (z.filled_polygons.empty() && z.outline_um.size() >= 3) {
            ThermalFigurePolygon poly;
            poly.pts_um = z.outline_um;
            poly.holes_um = z.cutouts_um;
            poly.layer = z.layers.empty() ? std::string("F.Cu") : z.layers.front();
            poly.is_front = (poly.layer != "B.Cu");
            for (const auto& p : z.outline_um) geom.bounds_um.add(p);
            geom.pours.push_back(std::move(poly));
        }
    }

    for (const auto& seg : pcb.segments) {
        const bool front = (seg.layer != "B.Cu");
        geom.tracks.push_back({seg.start_um, seg.end_um, seg.width_um, seg.layer, front});
        geom.bounds_um.add(seg.start_um);
        geom.bounds_um.add(seg.end_um);
    }
    for (const auto& arc : pcb.arcs) {
        const bool front = (arc.layer != "B.Cu");
        for (const auto& ch : arc.chords()) {
            geom.tracks.push_back({ch.start_um, ch.end_um, ch.width_um, ch.layer, front});
            geom.bounds_um.add(ch.start_um);
            geom.bounds_um.add(ch.end_um);
        }
    }

    for (const auto& via : pcb.vias) {
        geom.vias.push_back({via.position_um, via.size_um, via.drill_um});
        const double r = via.size_um * 0.5;
        geom.bounds_um.add(Vec2{via.position_um.x - r, via.position_um.y - r});
        geom.bounds_um.add(Vec2{via.position_um.x + r, via.position_um.y + r});
    }

    // Extract top-level silkscreen primitives from AST.
    for (const auto& item : pcb.root.items) {
        if (!item.is_list) continue;
        const auto& h = item.head();
        bool front = true;
        if (!is_silk_layer(read_node_layer(item), front)) continue;
        const double w = read_stroke_width_um(item);
        if (h == "gr_line") {
            const auto* s = item.find("start");
            const auto* e = item.find("end");
            if (s && e && s->size() >= 3 && e->size() >= 3) {
                geom.silk_lines.push_back({{s->number_at(1) * 1000.0, s->number_at(2) * 1000.0},
                                           {e->number_at(1) * 1000.0, e->number_at(2) * 1000.0},
                                           w, front ? "F.SilkS" : "B.SilkS", front});
            }
        } else if (h == "gr_rect") {
            const auto* s = item.find("start");
            const auto* e = item.find("end");
            if (s && e && s->size() >= 3 && e->size() >= 3) {
                const Vec2 p0{s->number_at(1) * 1000.0, s->number_at(2) * 1000.0};
                const Vec2 p1{e->number_at(1) * 1000.0, e->number_at(2) * 1000.0};
                const std::string ln = front ? "F.SilkS" : "B.SilkS";
                geom.silk_lines.push_back({{p0.x, p0.y}, {p1.x, p0.y}, w, ln, front});
                geom.silk_lines.push_back({{p1.x, p0.y}, {p1.x, p1.y}, w, ln, front});
                geom.silk_lines.push_back({{p1.x, p1.y}, {p0.x, p1.y}, w, ln, front});
                geom.silk_lines.push_back({{p0.x, p1.y}, {p0.x, p0.y}, w, ln, front});
            }
        } else if (h == "gr_text" && item.size() >= 2) {
            const auto* at = item.find("at");
            if (at && at->size() >= 3) {
                const double rot = at->size() >= 4 ? at->number_at(3) : 0.0;
                geom.silk_texts.push_back({{at->number_at(1) * 1000.0, at->number_at(2) * 1000.0},
                                           item.atom_at(1), 1000.0, rot, front});
            }
        }
    }

    for (const auto& fp : pcb.footprints) {
        const bool fp_front = (fp.layer != "B.Cu");
        Box fp_box;
        for (const auto& pad : fp.pads) {
            const bool pad_front = pad.on_layer("F.Cu") || (!pad.on_layer("B.Cu") && fp_front);
            ThermalFigurePad gp;
            gp.pos_um = pad.position_um;
            gp.size_um = pad.size_um;
            gp.rotation_deg = pad.rotation_deg;
            gp.drill_um = pad.drill_um;
            gp.is_circle = (pad.pad_shape == "circle");
            gp.is_front = pad_front;
            gp.ref = fp.reference;
            const Box pb = pad.copper_shape_world().bbox();
            fp_box.add(pb);
            geom.bounds_um.add(pb);
            geom.pads.push_back(std::move(gp));
        }

        // Extract footprint silkscreen strokes and reference label from AST.
        bool added_ref_silk = false;
        if (fp.top_level_index < pcb.root.items.size()) {
            const auto& fp_node = pcb.root.items[fp.top_level_index];
            for (const auto& child : fp_node.items) {
                if (!child.is_list) continue;
                const auto& ch = child.head();
                bool front = fp_front;
                const std::string lay = read_node_layer(child);
                if (!lay.empty() && !is_silk_layer(lay, front)) continue;
                const double w = read_stroke_width_um(child);
                if (ch == "fp_line") {
                    const auto* s = child.find("start");
                    const auto* e = child.find("end");
                    if (s && e && s->size() >= 3 && e->size() >= 3) {
                        const Vec2 a = transform_fp_local(fp.position_um, fp.rotation_deg,
                                                          {s->number_at(1) * 1000.0, s->number_at(2) * 1000.0});
                        const Vec2 b = transform_fp_local(fp.position_um, fp.rotation_deg,
                                                          {e->number_at(1) * 1000.0, e->number_at(2) * 1000.0});
                        geom.silk_lines.push_back({a, b, w, front ? "F.SilkS" : "B.SilkS", front});
                        fp_box.add(a);
                        fp_box.add(b);
                    }
                } else if (ch == "fp_rect") {
                    const auto* s = child.find("start");
                    const auto* e = child.find("end");
                    if (s && e && s->size() >= 3 && e->size() >= 3) {
                        const Vec2 l0{s->number_at(1) * 1000.0, s->number_at(2) * 1000.0};
                        const Vec2 l1{e->number_at(1) * 1000.0, e->number_at(2) * 1000.0};
                        const Vec2 p0 = transform_fp_local(fp.position_um, fp.rotation_deg, {l0.x, l0.y});
                        const Vec2 p1 = transform_fp_local(fp.position_um, fp.rotation_deg, {l1.x, l0.y});
                        const Vec2 p2 = transform_fp_local(fp.position_um, fp.rotation_deg, {l1.x, l1.y});
                        const Vec2 p3 = transform_fp_local(fp.position_um, fp.rotation_deg, {l0.x, l1.y});
                        const std::string ln = front ? "F.SilkS" : "B.SilkS";
                        geom.silk_lines.push_back({p0, p1, w, ln, front});
                        geom.silk_lines.push_back({p1, p2, w, ln, front});
                        geom.silk_lines.push_back({p2, p3, w, ln, front});
                        geom.silk_lines.push_back({p3, p0, w, ln, front});
                        fp_box.add(p0);
                        fp_box.add(p2);
                    }
                } else if ((ch == "fp_text" && child.size() >= 3 && child.atom_at(1) == "reference") ||
                           (ch == "property" && child.size() >= 3 && child.atom_at(1) == "Reference")) {
                    const bool hidden = (child.find("hide") != nullptr);
                    if (!hidden && !child.atom_at(2).empty()) {
                        const auto* at = child.find("at");
                        Vec2 pos = fp.position_um;
                        double rot = 0.0;
                        if (at && at->size() >= 3) {
                            pos = transform_fp_local(fp.position_um, fp.rotation_deg,
                                                     {at->number_at(1) * 1000.0, at->number_at(2) * 1000.0});
                            if (at->size() >= 4) rot = at->number_at(3);
                        }
                        geom.silk_texts.push_back({pos, child.atom_at(2), 1000.0, rot, front});
                        added_ref_silk = true;
                    }
                }
            }
        }
        if (fp_box.empty()) {
            fp_box = {fp.position_um.x - 600.0, fp.position_um.y - 600.0,
                      fp.position_um.x + 600.0, fp.position_um.y + 600.0};
        }
        if (!added_ref_silk && !fp.reference.empty()) {
            geom.silk_texts.push_back({{0.5 * (fp_box.x0 + fp_box.x1), fp_box.y0 - 350.0},
                                       fp.reference, 900.0, 0.0, fp_front});
        }
        geom.parts.push_back({fp.reference, fp.value, fp.position_um, fp_box, fp_front});
    }

    return geom;
}

ThermalFigureBoardGeometry ThermalFigureBoardGeometry::from_thermal_board(const ThermalDcBoard& board) {
    ThermalFigureBoardGeometry geom;
    geom.bounds_um = board.domain_um;
    geom.outline_um = board.thermal_outline_um;
    if (!geom.outline_um.empty()) {
        for (std::size_t i = 0; i < geom.outline_um.size(); ++i) {
            const Vec2 a = geom.outline_um[i];
            const Vec2 b = geom.outline_um[(i + 1) % geom.outline_um.size()];
            geom.edge_segments.push_back({a, b, 150.0, "Edge.Cuts", true});
            geom.bounds_um.add(a);
        }
    } else if (!geom.bounds_um.empty()) {
        const Box& b = geom.bounds_um;
        geom.edge_segments.push_back({{b.x0, b.y0}, {b.x1, b.y0}, 150.0, "Edge.Cuts", true});
        geom.edge_segments.push_back({{b.x1, b.y0}, {b.x1, b.y1}, 150.0, "Edge.Cuts", true});
        geom.edge_segments.push_back({{b.x1, b.y1}, {b.x0, b.y1}, 150.0, "Edge.Cuts", true});
        geom.edge_segments.push_back({{b.x0, b.y1}, {b.x0, b.y0}, 150.0, "Edge.Cuts", true});
    }

    const int last_layer = std::max(0, board.stackup.num_layers() - 1);
    for (const auto& pour : board.pours) {
        if (pour.outline_um.size() < 3) continue;
        const bool front = (pour.layer == 0 || pour.layer < last_layer);
        const std::string lname =
            (pour.layer >= 0 && pour.layer < static_cast<int>(board.stackup.layer_names.size()))
                ? board.stackup.layer_names[static_cast<std::size_t>(pour.layer)]
                : std::string("F.Cu");
        geom.pours.push_back({pour.outline_um, pour.holes_um, lname, front});
        for (const auto& p : pour.outline_um) geom.bounds_um.add(p);
    }
    for (const auto& tr : board.tracks) {
        const bool front = (tr.layer == 0 || tr.layer < last_layer);
        const std::string lname =
            (tr.layer >= 0 && tr.layer < static_cast<int>(board.stackup.layer_names.size()))
                ? board.stackup.layer_names[static_cast<std::size_t>(tr.layer)]
                : std::string("F.Cu");
        geom.tracks.push_back({tr.start_um, tr.end_um, tr.width_um, lname, front});
        geom.bounds_um.add(tr.start_um);
        geom.bounds_um.add(tr.end_um);
    }
    std::map<std::string, Box> ref_boxes;
    for (const auto& pad : board.pads) {
        const Box pb = pad.shape_um.bbox();
        const bool front = (pad.layer == 0 || pad.top_layer == 0);
        ThermalFigurePad gp;
        gp.pos_um = pad.center_um;
        gp.size_um = {std::max(100.0, pb.x1 - pb.x0), std::max(100.0, pb.y1 - pb.y0)};
        gp.drill_um = pad.drill_um;
        gp.is_circle = (pad.shape_um.kind == Shape::Kind::Circle);
        gp.is_front = front;
        gp.ref = pad.ref;
        geom.pads.push_back(std::move(gp));
        geom.bounds_um.add(pb);
        if (!pad.ref.empty()) ref_boxes[pad.ref].add(pb);
    }
    for (const auto& via : board.vias) {
        geom.vias.push_back({via.pos_um, via.diameter_um, via.drill_um});
        geom.bounds_um.add(via.pos_um);
    }
    for (const auto& hs : board.heat_sources) {
        if (!hs.footprint_um.empty()) {
            const Box& b = hs.footprint_um;
            ref_boxes[hs.ref].add(b);
            const bool front = (hs.layer == 0);
            const std::string sl = front ? "F.SilkS" : "B.SilkS";
            geom.silk_lines.push_back({{b.x0, b.y0}, {b.x1, b.y0}, 140.0, sl, front});
            geom.silk_lines.push_back({{b.x1, b.y0}, {b.x1, b.y1}, 140.0, sl, front});
            geom.silk_lines.push_back({{b.x1, b.y1}, {b.x0, b.y1}, 140.0, sl, front});
            geom.silk_lines.push_back({{b.x0, b.y1}, {b.x0, b.y0}, 140.0, sl, front});
            geom.bounds_um.add(b);
        }
    }
    for (const auto& [ref, box] : ref_boxes) {
        if (ref.empty() || box.empty()) continue;
        const Vec2 c{0.5 * (box.x0 + box.x1), 0.5 * (box.y0 + box.y1)};
        geom.parts.push_back({ref, "", c, box, true});
        geom.silk_texts.push_back({{c.x, box.y0 - 350.0}, ref, 1000.0, 0.0, true});
    }
    return geom;
}

// ---------------------------------------------------------------------------
// Probes & Pane Coordinate Transforms
// ---------------------------------------------------------------------------

double ThermalCalloutProbe::value_for_mode(ThermalFigureMode mode) const {
    switch (mode) {
        case ThermalFigureMode::HotEnd:      return hot_temp_c;
        case ThermalFigureMode::CoolEnd:     return cool_temp_c;
        case ThermalFigureMode::DeltaSpread: return hot_temp_c - cool_temp_c;
    }
    return hot_temp_c;
}

Vec2 ThermalFigurePaneMap::world_to_px(Vec2 world_um) const {
    const double wx = visible_world_um.x1 - visible_world_um.x0;
    const double wy = visible_world_um.y1 - visible_world_um.y0;
    if (!(wx > 0.0) || !(wy > 0.0)) return {width_px * 0.5, height_px * 0.5};
    const double nx = (world_um.x - visible_world_um.x0) / wx;
    const double ny = (world_um.y - visible_world_um.y0) / wy;
    const double gx = bottom_view ? (1.0 - nx) : nx;
    return {gx * width_px, ny * height_px};
}

Vec2 ThermalFigurePaneMap::px_to_world(Vec2 px) const {
    const double wx = visible_world_um.x1 - visible_world_um.x0;
    const double wy = visible_world_um.y1 - visible_world_um.y0;
    if (!(width_px > 0.0) || !(height_px > 0.0)) {
        return {0.5 * (visible_world_um.x0 + visible_world_um.x1),
                0.5 * (visible_world_um.y0 + visible_world_um.y1)};
    }
    const double gx = px.x / width_px;
    const double nx = bottom_view ? (1.0 - gx) : gx;
    const double ny = px.y / height_px;
    return {visible_world_um.x0 + nx * wx, visible_world_um.y0 + ny * wy};
}

Box ThermalFigurePaneMap::world_box_to_px(Box world_box_um) const {
    const Vec2 a = world_to_px({world_box_um.x0, world_box_um.y0});
    const Vec2 b = world_to_px({world_box_um.x1, world_box_um.y1});
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
}

// ---------------------------------------------------------------------------
// PlaneField (collapsed max across layers, bilinear interpolation)
// ---------------------------------------------------------------------------

ThermalFigureComposer::PlaneField ThermalFigureComposer::build_plane_field(const ThermalDcReport& report) {
    PlaneField pf;
    const auto& a = report.assumptions;
    const auto& t = report.thermal_result;
    if (!report.ok || !report.converged || !t.ok || a.nx <= 0 || a.ny <= 0 || a.num_layers <= 0) {
        return pf;
    }
    const std::size_t plane = static_cast<std::size_t>(a.nx) * static_cast<std::size_t>(a.ny);
    const std::size_t expected = plane * static_cast<std::size_t>(a.num_layers);
    if (t.cell_temp_c.size() != expected) return pf;
    if (!t.in_board.empty() && t.in_board.size() != plane) return pf;

    pf.nx = a.nx;
    pf.ny = a.ny;
    pf.domain_um = a.domain_um;
    pf.dx_um = a.dx_um;
    pf.dy_um = a.dy_um;
    pf.values.assign(plane, kNaN);
    pf.min_val = std::numeric_limits<double>::infinity();
    pf.max_val = -std::numeric_limits<double>::infinity();

    for (std::size_t i = 0; i < plane; ++i) {
        if (!t.in_board.empty() && t.in_board[i] == 0u) continue;
        double best = -std::numeric_limits<double>::infinity();
        bool any = false;
        for (int l = 0; l < a.num_layers; ++l) {
            const double v = t.cell_temp_c[static_cast<std::size_t>(l) * plane + i];
            if (std::isfinite(v) && (!any || v > best)) {
                best = v;
                any = true;
            }
        }
        if (any) {
            pf.values[i] = best;
            pf.min_val = std::min(pf.min_val, best);
            pf.max_val = std::max(pf.max_val, best);
        }
    }
    pf.valid = std::isfinite(pf.min_val) && std::isfinite(pf.max_val);
    return pf;
}

ThermalFigureComposer::PlaneField ThermalFigureComposer::build_delta_field(
    const PlaneField& cool, const PlaneField& hot) {
    PlaneField pf;
    if (!cool.valid || !hot.valid || cool.nx != hot.nx || cool.ny != hot.ny) return pf;
    pf.nx = hot.nx;
    pf.ny = hot.ny;
    pf.domain_um = hot.domain_um;
    pf.dx_um = hot.dx_um;
    pf.dy_um = hot.dy_um;
    pf.values.assign(hot.values.size(), kNaN);
    pf.min_val = std::numeric_limits<double>::infinity();
    pf.max_val = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < hot.values.size(); ++i) {
        if (!std::isfinite(cool.values[i]) || !std::isfinite(hot.values[i])) continue;
        const double d = hot.values[i] - cool.values[i];
        pf.values[i] = d;
        pf.min_val = std::min(pf.min_val, d);
        pf.max_val = std::max(pf.max_val, d);
    }
    pf.valid = std::isfinite(pf.min_val) && std::isfinite(pf.max_val);
    return pf;
}

std::optional<double> ThermalFigureComposer::PlaneField::sample(Vec2 world_um) const {
    if (!valid || nx <= 0 || ny <= 0 || !(dx_um > 0.0) || !(dy_um > 0.0)) return std::nullopt;
    const double x1 = domain_um.x0 + dx_um * nx;
    const double y1 = domain_um.y0 + dy_um * ny;
    if (world_um.x < domain_um.x0 || world_um.x > x1 ||
        world_um.y < domain_um.y0 || world_um.y > y1) {
        return std::nullopt;
    }
    // Check nearest cell first so voids stay crisply transparent.
    const int nxi = std::clamp(static_cast<int>(std::floor((world_um.x - domain_um.x0) / dx_um)), 0, nx - 1);
    const int nyi = std::clamp(static_cast<int>(std::floor((world_um.y - domain_um.y0) / dy_um)), 0, ny - 1);
    const double center_val = values[static_cast<std::size_t>(nyi) * static_cast<std::size_t>(nx) +
                                     static_cast<std::size_t>(nxi)];
    if (!std::isfinite(center_val)) return std::nullopt;

    // Bilinear interpolation over cell centers, falling back to valid neighbors on void boundaries.
    const double fx = (world_um.x - domain_um.x0) / dx_um - 0.5;
    const double fy = (world_um.y - domain_um.y0) / dy_um - 0.5;
    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, nx - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, ny - 1);
    const int x_hi = std::min(x0 + 1, nx - 1);
    const int y_hi = std::min(y0 + 1, ny - 1);
    const double tx = std::clamp(fx - x0, 0.0, 1.0);
    const double ty = std::clamp(fy - y0, 0.0, 1.0);

    const double v00 = values[static_cast<std::size_t>(y0) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x0)];
    const double v10 = values[static_cast<std::size_t>(y0) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x_hi)];
    const double v01 = values[static_cast<std::size_t>(y_hi) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x0)];
    const double v11 = values[static_cast<std::size_t>(y_hi) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x_hi)];

    const double w00 = (1.0 - tx) * (1.0 - ty);
    const double w10 = tx * (1.0 - ty);
    const double w01 = (1.0 - tx) * ty;
    const double w11 = tx * ty;

    double sum = 0.0;
    double wsum = 0.0;
    auto acc = [&](double v, double w) {
        if (std::isfinite(v)) {
            sum += v * w;
            wsum += w;
        }
    };
    acc(v00, w00);
    acc(v10, w10);
    acc(v01, w01);
    acc(v11, w11);
    return wsum > 0.0 ? std::optional<double>(sum / wsum) : std::optional<double>(center_val);
}

// ---------------------------------------------------------------------------
// ThermalFigureComposer core
// ---------------------------------------------------------------------------

bool ThermalFigureComposer::load(ThermalFigureBoardGeometry geometry,
                                 ThermalBracketReport bracket,
                                 std::string title) {
    ready_ = false;
    error_.clear();
    probes_.clear();
    next_probe_seq_ = 1;

    if (!bracket.ok || !bracket.cool_end.ok || !bracket.hot_end.ok) {
        error_ = bracket.error.empty() ? "Thermal bracket report is not valid" : bracket.error;
        return false;
    }

    cool_field_ = build_plane_field(bracket.cool_end);
    hot_field_ = build_plane_field(bracket.hot_end);
    delta_field_ = build_delta_field(cool_field_, hot_field_);
    if (!cool_field_.valid || !hot_field_.valid || !delta_field_.valid) {
        error_ = "Incomplete or non-finite thermal grid in boundary bracket report";
        return false;
    }

    geometry_ = std::move(geometry);
    if (geometry_.bounds_um.empty()) {
        geometry_.bounds_um = hot_field_.domain_um;
    } else {
        geometry_.bounds_um.add(hot_field_.domain_um);
    }

    bracket_ = std::move(bracket);
    if (!title.empty()) {
        config_.title = std::move(title);
    } else if (!bracket_.assumptions.scenario_name.empty()) {
        config_.title = bracket_.assumptions.scenario_name;
    } else {
        config_.title = "PCB Thermal Simulation";
    }

    ready_ = true;
    reset_roi_to_hotspot();
    auto_seed_probes(5);
    return true;
}

void ThermalFigureComposer::set_heatmap_opacity(double opacity_01) {
    if (!std::isfinite(opacity_01)) return;
    config_.heatmap_opacity = std::clamp(opacity_01, 0.0, 1.0);
}

void ThermalFigureComposer::set_locked_scale(std::optional<OverlayScale> scale) {
    if (scale && (!std::isfinite(scale->low) || !std::isfinite(scale->high) || !(scale->low < scale->high))) {
        return;
    }
    config_.locked_scale_c = scale;
}

const ThermalFigureComposer::PlaneField& ThermalFigureComposer::active_field() const {
    switch (config_.mode) {
        case ThermalFigureMode::HotEnd:      return hot_field_;
        case ThermalFigureMode::CoolEnd:     return cool_field_;
        case ThermalFigureMode::DeltaSpread: return delta_field_;
    }
    return hot_field_;
}

OverlayScale ThermalFigureComposer::active_scale() const {
    if (config_.locked_scale_c) return *config_.locked_scale_c;
    const auto& f = active_field();
    if (!f.valid) return {25.0, 100.0};
    if (f.max_val <= f.min_val + 1e-9) {
        return {f.min_val - 0.5, f.max_val + 0.5};
    }
    return {f.min_val, f.max_val};
}

std::array<OverlayStop, 5> ThermalFigureComposer::colorbar_stops() const {
    const auto scale = active_scale();
    const char* unit = (config_.mode == ThermalFigureMode::DeltaSpread) ? " K" : " °C";
    std::array<OverlayStop, 5> stops{};
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const double frac = static_cast<double>(i) * 0.25;
        const double v = scale.low + frac * (scale.high - scale.low);
        stops[i] = {v, sample_thermal_colormap(config_.colormap, frac), fmt_compact(v) + unit};
    }
    return stops;
}

void ThermalFigureComposer::set_roi_um(Box roi) {
    if (!ready_ || geometry_.bounds_um.empty()) return;
    const Box b = geometry_.bounds_um;
    const double bw = std::max(100.0, b.x1 - b.x0);
    const double bh = std::max(100.0, b.y1 - b.y0);
    const double min_w = std::min(bw, std::max(500.0, bw * 0.08));
    const double min_h = std::min(bh, std::max(500.0, bh * 0.08));

    double x0 = std::min(roi.x0, roi.x1);
    double x1 = std::max(roi.x0, roi.x1);
    double y0 = std::min(roi.y0, roi.y1);
    double y1 = std::max(roi.y0, roi.y1);

    double rw = std::clamp(x1 - x0, min_w, bw);
    double rh = std::clamp(y1 - y0, min_h, bh);
    double cx = std::clamp(0.5 * (x0 + x1), b.x0 + 0.5 * rw, b.x1 - 0.5 * rw);
    double cy = std::clamp(0.5 * (y0 + y1), b.y0 + 0.5 * rh, b.y1 - 0.5 * rh);

    roi_um_ = {cx - 0.5 * rw, cy - 0.5 * rh, cx + 0.5 * rw, cy + 0.5 * rh};
}

void ThermalFigureComposer::drag_roi_um(Vec2 delta_um) {
    if (!ready_) return;
    Box moved = roi_um_;
    moved.x0 += delta_um.x;
    moved.x1 += delta_um.x;
    moved.y0 += delta_um.y;
    moved.y1 += delta_um.y;
    set_roi_um(moved);
}

void ThermalFigureComposer::reset_roi_to_hotspot() {
    if (!ready_) return;
    const Box b = geometry_.bounds_um;
    const double bw = std::max(100.0, b.x1 - b.x0);
    const double bh = std::max(100.0, b.y1 - b.y0);

    // Build an ROI tightly framing the hottest component cluster around the peak.
    Vec2 center = bracket_.hot_end.hottest_pos_um;
    Box cluster;
    cluster.add(center);
    if (!bracket_.parts.empty()) {
        const double peak_t = bracket_.parts.front().hot_max_temp_c;
        const double thresh_t = bracket_.assumptions.ambient_c +
                                0.85 * std::max(0.0, peak_t - bracket_.assumptions.ambient_c);
        const double max_cluster_r = 0.45 * std::max(bw, bh);
        for (const auto& p : bracket_.parts) {
            if (p.hot_max_temp_c >= thresh_t && norm(p.pos_um - center) <= max_cluster_r) {
                cluster.add(p.pos_um);
                for (const auto& gp : geometry_.parts) {
                    if (gp.ref == p.ref && !gp.bbox_um.empty()) {
                        cluster.add(gp.bbox_um);
                        break;
                    }
                }
            }
        }
    }
    const double cw = std::max(bw * 0.34, (cluster.x1 - cluster.x0) * 1.45);
    const double ch = std::max(bh * 0.42, (cluster.y1 - cluster.y0) * 1.45);
    const double target_w = std::min(bw * 0.56, std::max(cw, 2000.0));
    const double target_h = std::min(bh * 0.72, std::max(ch, 2000.0));
    const Vec2 cc{0.5 * (cluster.x0 + cluster.x1), 0.5 * (cluster.y0 + cluster.y1)};
    set_roi_um({cc.x - 0.5 * target_w, cc.y - 0.5 * target_h,
                cc.x + 0.5 * target_w, cc.y + 0.5 * target_h});
}

Box ThermalFigureComposer::effective_roi_um(double pane_b_w_px, double pane_b_h_px) const {
    if (!ready_ || !(pane_b_w_px > 0.0) || !(pane_b_h_px > 0.0)) return roi_um_;
    const Box b = geometry_.bounds_um;
    const double bw = std::max(100.0, b.x1 - b.x0);
    const double bh = std::max(100.0, b.y1 - b.y0);
    const double aspect = pane_b_w_px / pane_b_h_px;

    double rw = std::max(100.0, roi_um_.x1 - roi_um_.x0);
    double rh = std::max(100.0, roi_um_.y1 - roi_um_.y0);
    if (rw / rh < aspect) {
        rw = rh * aspect;
    } else {
        rh = rw / aspect;
    }
    // Keep the aspect-matched ROI inside board bounds whenever possible.
    if (rw > bw || rh > bh) {
        const double s = std::min(bw / rw, bh / rh);
        rw *= s;
        rh *= s;
    }
    double cx = 0.5 * (roi_um_.x0 + roi_um_.x1);
    double cy = 0.5 * (roi_um_.y0 + roi_um_.y1);
    if (rw <= bw) cx = std::clamp(cx, b.x0 + 0.5 * rw, b.x1 - 0.5 * rw);
    else cx = 0.5 * (b.x0 + b.x1);
    if (rh <= bh) cy = std::clamp(cy, b.y0 + 0.5 * rh, b.y1 - 0.5 * rh);
    else cy = 0.5 * (b.y0 + b.y1);
    return {cx - 0.5 * rw, cy - 0.5 * rh, cx + 0.5 * rw, cy + 0.5 * rh};
}

ThermalFigurePaneMap ThermalFigureComposer::pane_a_map(double pane_w_px, double pane_h_px) const {
    ThermalFigurePaneMap m;
    m.width_px = std::max(1.0, pane_w_px);
    m.height_px = std::max(1.0, pane_h_px);
    m.bottom_view = config_.bottom_view;
    const Box b = geometry_.bounds_um;
    const double bw = std::max(100.0, b.x1 - b.x0);
    const double bh = std::max(100.0, b.y1 - b.y0);
    const double pad_x = bw * 0.05;
    const double pad_y = bh * 0.05;
    double vw = bw + 2.0 * pad_x;
    double vh = bh + 2.0 * pad_y;
    const double aspect = m.width_px / m.height_px;
    if (vw / vh < aspect) {
        vw = vh * aspect;
    } else {
        vh = vw / aspect;
    }
    const double cx = 0.5 * (b.x0 + b.x1);
    const double cy = 0.5 * (b.y0 + b.y1);
    m.visible_world_um = {cx - 0.5 * vw, cy - 0.5 * vh, cx + 0.5 * vw, cy + 0.5 * vh};
    m.scale_px_per_um = m.width_px / vw;
    return m;
}

ThermalFigurePaneMap ThermalFigureComposer::pane_b_map(double pane_w_px, double pane_h_px) const {
    ThermalFigurePaneMap m;
    m.width_px = std::max(1.0, pane_w_px);
    m.height_px = std::max(1.0, pane_h_px);
    m.bottom_view = config_.bottom_view;
    m.visible_world_um = effective_roi_um(m.width_px, m.height_px);
    const double vw = std::max(100.0, m.visible_world_um.x1 - m.visible_world_um.x0);
    m.scale_px_per_um = m.width_px / vw;
    return m;
}

Box ThermalFigureComposer::roi_box_in_pane_a_px(double pane_a_w_px, double pane_a_h_px,
                                                double pane_b_w_px, double pane_b_h_px) const {
    const auto map_a = pane_a_map(pane_a_w_px, pane_a_h_px);
    const Box eff = effective_roi_um(pane_b_w_px, pane_b_h_px);
    return map_a.world_box_to_px(eff);
}

std::optional<double> ThermalFigureComposer::sample_cool_c(Vec2 world_um) const {
    return cool_field_.sample(world_um);
}

std::optional<double> ThermalFigureComposer::sample_hot_c(Vec2 world_um) const {
    return hot_field_.sample(world_um);
}

std::optional<double> ThermalFigureComposer::sample_value(ThermalFigureMode mode, Vec2 world_um) const {
    switch (mode) {
        case ThermalFigureMode::HotEnd:      return hot_field_.sample(world_um);
        case ThermalFigureMode::CoolEnd:     return cool_field_.sample(world_um);
        case ThermalFigureMode::DeltaSpread: return delta_field_.sample(world_um);
    }
    return hot_field_.sample(world_um);
}

// ---------------------------------------------------------------------------
// Auto-seeding and interactive probes
// ---------------------------------------------------------------------------

void ThermalFigureComposer::auto_seed_probes(std::size_t max_probes) {
    probes_.clear();
    next_probe_seq_ = 1;
    if (!ready_ || max_probes == 0) return;

    std::set<std::string> used_ids;
    auto find_part_value = [&](std::string_view ref) -> std::string {
        for (const auto& gp : geometry_.parts) {
            if (gp.ref == ref) return gp.value;
        }
        return {};
    };

    // 1. Seed powered bracket parts sorted by hot_max_temp_c descending.
    for (std::size_t i = 0; i < bracket_.parts.size() && probes_.size() < max_probes; ++i) {
        const auto& p = bracket_.parts[i];
        if (p.ref.empty() || !used_ids.insert(p.ref).second) continue;
        ThermalCalloutProbe probe;
        probe.id = p.ref;
        probe.label = p.ref;
        probe.role = infer_role_from_ref(p.ref, find_part_value(p.ref), i == 0);
        probe.anchor_um = p.pos_um;
        probe.cool_temp_c = p.cool_max_temp_c;
        probe.hot_temp_c = p.hot_max_temp_c;
        probe.is_peak_hotspot = (i == 0);
        probes_.push_back(std::move(probe));
    }

    // 2. Also include named thermal sensors (RT*, TH*, NTC*) or shunts inside/near the ROI
    // even when they dissipate zero direct heat (so e.g. RT1 thermistor appears automatically).
    if (probes_.size() < max_probes) {
        struct SensorCand {
            std::string ref;
            std::string role;
            Vec2 pos;
            double cool_c;
            double hot_c;
        };
        std::vector<SensorCand> sensors;
        for (const auto& gp : geometry_.parts) {
            if (gp.ref.empty() || used_ids.contains(gp.ref)) continue;
            const std::string role = infer_role_from_ref(gp.ref, gp.value, false);
            if (role != "Temp sensor" && role != "Current shunt") continue;
            const auto ct = sample_cool_c(gp.pos_um);
            const auto ht = sample_hot_c(gp.pos_um);
            if (!ct || !ht) continue;
            sensors.push_back({gp.ref, role, gp.pos_um, *ct, *ht});
        }
        std::sort(sensors.begin(), sensors.end(), [](const SensorCand& a, const SensorCand& b) {
            if (a.hot_c != b.hot_c) return a.hot_c > b.hot_c;
            return a.ref < b.ref;
        });
        for (const auto& s : sensors) {
            if (probes_.size() >= max_probes) break;
            if (!used_ids.insert(s.ref).second) continue;
            ThermalCalloutProbe probe;
            probe.id = s.ref;
            probe.label = s.ref;
            probe.role = s.role;
            probe.anchor_um = s.pos;
            probe.cool_temp_c = s.cool_c;
            probe.hot_temp_c = s.hot_c;
            probes_.push_back(std::move(probe));
        }
    }

    // 3. Fallback: if no parts were present (pure copper Joule heating), seed the hottest board point.
    if (probes_.empty()) {
        const Vec2 hp = bracket_.hot_end.hottest_pos_um;
        const double ct = sample_cool_c(hp).value_or(bracket_.cool_end.max_temp_c);
        const double ht = sample_hot_c(hp).value_or(bracket_.hot_end.max_temp_c);
        ThermalCalloutProbe probe;
        probe.id = "HOT1";
        probe.label = "Peak";
        probe.role = "Peak hotspot";
        probe.anchor_um = hp;
        probe.cool_temp_c = ct;
        probe.hot_temp_c = ht;
        probe.is_peak_hotspot = true;
        probes_.push_back(std::move(probe));
    }
}

std::string ThermalFigureComposer::add_probe(Vec2 world_um, std::string label, std::string role) {
    if (!ready_) return {};
    const auto ct = sample_cool_c(world_um);
    const auto ht = sample_hot_c(world_um);
    if (!ct || !ht) return {};

    // Snap label/role to enclosing footprint if user did not specify one.
    if (label.empty()) {
        double best_dist = std::numeric_limits<double>::infinity();
        const ThermalFigurePart* nearest = nullptr;
        for (const auto& gp : geometry_.parts) {
            if (gp.ref.empty()) continue;
            if (world_um.x >= gp.bbox_um.x0 - 300.0 && world_um.x <= gp.bbox_um.x1 + 300.0 &&
                world_um.y >= gp.bbox_um.y0 - 300.0 && world_um.y <= gp.bbox_um.y1 + 300.0) {
                const double d = norm(world_um - gp.pos_um);
                if (d < best_dist) {
                    best_dist = d;
                    nearest = &gp;
                }
            }
        }
        if (nearest) {
            label = nearest->ref;
            if (role.empty()) role = infer_role_from_ref(nearest->ref, nearest->value, false);
        }
    }

    std::string id = label.empty() ? ("P" + std::to_string(next_probe_seq_++)) : label;
    if (label.empty()) label = id;
    if (role.empty()) role = infer_role_from_ref(label, {}, false);

    // Ensure unique id.
    std::string unique_id = id;
    int suffix = 2;
    auto has_id = [&](std::string_view cand) {
        return std::any_of(probes_.begin(), probes_.end(),
                           [&](const ThermalCalloutProbe& p) { return p.id == cand; });
    };
    while (has_id(unique_id)) {
        unique_id = id + "_" + std::to_string(suffix++);
    }

    ThermalCalloutProbe probe;
    probe.id = unique_id;
    probe.label = std::move(label);
    probe.role = std::move(role);
    probe.anchor_um = world_um;
    probe.cool_temp_c = *ct;
    probe.hot_temp_c = *ht;
    probe.pinned_by_user = true;
    probes_.push_back(std::move(probe));
    return unique_id;
}

bool ThermalFigureComposer::remove_probe(std::string_view probe_id) {
    const auto it = std::find_if(probes_.begin(), probes_.end(),
                                 [&](const ThermalCalloutProbe& p) { return p.id == probe_id; });
    if (it == probes_.end()) return false;
    probes_.erase(it);
    return true;
}

bool ThermalFigureComposer::set_probe_measured(std::string_view probe_id,
                                               std::optional<double> measured_c) {
    if (measured_c && !std::isfinite(*measured_c)) return false;
    for (auto& p : probes_) {
        if (p.id == probe_id) {
            p.measured_temp_c = measured_c;
            return true;
        }
    }
    return false;
}

bool ThermalFigureComposer::move_probe_badge(std::string_view probe_id, Vec2 pane_b_center_px,
                                             double pane_b_w_px, double pane_b_h_px) {
    if (!(pane_b_w_px > 0.0) || !(pane_b_h_px > 0.0)) return false;
    for (auto& p : probes_) {
        if (p.id == probe_id) {
            p.custom_badge_center_norm = Vec2{
                std::clamp(pane_b_center_px.x / pane_b_w_px, 0.05, 0.95),
                std::clamp(pane_b_center_px.y / pane_b_h_px, 0.05, 0.95)};
            return true;
        }
    }
    return false;
}

void ThermalFigureComposer::reset_badge_positions() {
    for (auto& p : probes_) p.custom_badge_center_norm.reset();
}

// ---------------------------------------------------------------------------
// Deterministic non-overlapping leader-line callout layout
// ---------------------------------------------------------------------------

std::vector<PlacedCalloutBadge> ThermalFigureComposer::layout_callouts(
    double pane_b_w_px, double pane_b_h_px) const {
    std::vector<PlacedCalloutBadge> out;
    if (!ready_ || !(pane_b_w_px > 40.0) || !(pane_b_h_px > 40.0)) return out;

    const auto map_b = pane_b_map(pane_b_w_px, pane_b_h_px);
    const Box vis = map_b.visible_world_um;

    struct ActiveProbe {
        const ThermalCalloutProbe* probe;
        Vec2 anchor_px;
        std::string text;
        double bw;
        double bh;
    };
    std::vector<ActiveProbe> active;
    for (const auto& p : probes_) {
        if (p.anchor_um.x < vis.x0 || p.anchor_um.x > vis.x1 ||
            p.anchor_um.y < vis.y0 || p.anchor_um.y > vis.y1) {
            continue;
        }
        const Vec2 apx = map_b.world_to_px(p.anchor_um);
        const double v = p.value_for_mode(config_.mode);
        std::string text;
        if (config_.mode == ThermalFigureMode::DeltaSpread) {
            text = p.label + " +" + fmt_compact(v) + " K";
        } else {
            text = p.label + " " + fmt_temp_int(v) + " °C";
        }
        const double char_w = 12.2;
        const double bw = std::max(84.0, 28.0 + static_cast<double>(decode_utf8(text).size()) * char_w);
        const double bh = 30.0;
        active.push_back({&p, apx, std::move(text), bw, bh});
    }
    if (active.empty()) return out;

    // Sort deterministically: peak hotspot first, then custom-placed, then top-to-bottom, left-to-right.
    std::sort(active.begin(), active.end(), [](const ActiveProbe& a, const ActiveProbe& b) {
        if (a.probe->is_peak_hotspot != b.probe->is_peak_hotspot) return a.probe->is_peak_hotspot;
        if (a.probe->custom_badge_center_norm.has_value() != b.probe->custom_badge_center_norm.has_value()) {
            return a.probe->custom_badge_center_norm.has_value();
        }
        if (a.anchor_px.y != b.anchor_px.y) return a.anchor_px.y < b.anchor_px.y;
        if (a.anchor_px.x != b.anchor_px.x) return a.anchor_px.x < b.anchor_px.x;
        return a.probe->id < b.probe->id;
    });

    Vec2 centroid{0.0, 0.0};
    for (const auto& ap : active) {
        centroid.x += ap.anchor_px.x;
        centroid.y += ap.anchor_px.y;
    }
    centroid.x /= static_cast<double>(active.size());
    centroid.y /= static_cast<double>(active.size());

    constexpr double kMargin = 10.0;
    constexpr double kBadgePad = 6.0;
    std::vector<Box> placed_boxes;
    std::vector<std::pair<Vec2, Vec2>> placed_leaders;
    placed_boxes.reserve(active.size());
    placed_leaders.reserve(active.size());

    auto make_clamped_box = [&](Vec2 center, double bw, double bh) -> Box {
        const double x0 = std::clamp(center.x - 0.5 * bw, kMargin, std::max(kMargin, pane_b_w_px - kMargin - bw));
        const double y0 = std::clamp(center.y - 0.5 * bh, kMargin, std::max(kMargin, pane_b_h_px - kMargin - bh));
        return {x0, y0, x0 + bw, y0 + bh};
    };

    auto overlaps_any_badge = [&](const Box& cand) {
        for (const auto& pb : placed_boxes) {
            if (boxes_overlap(cand, pb, kBadgePad)) return true;
        }
        return false;
    };

    auto overlaps_any_anchor = [&](const Box& cand) {
        for (const auto& ap : active) {
            const double r = ap.probe->is_peak_hotspot ? 17.0 : 11.0;
            const Box ab{ap.anchor_px.x - r, ap.anchor_px.y - r,
                         ap.anchor_px.x + r, ap.anchor_px.y + r};
            if (boxes_overlap(cand, ab, 2.0)) return true;
        }
        return false;
    };

    for (std::size_t idx = 0; idx < active.size(); ++idx) {
        const auto& ap = active[idx];
        Box chosen{};
        bool found = false;

        if (ap.probe->custom_badge_center_norm) {
            const Vec2 cc{ap.probe->custom_badge_center_norm->x * pane_b_w_px,
                          ap.probe->custom_badge_center_norm->y * pane_b_h_px};
            chosen = make_clamped_box(cc, ap.bw, ap.bh);
            found = true;
        } else {
            double base_angle = std::atan2(ap.anchor_px.y - centroid.y, ap.anchor_px.x - centroid.x);
            if (norm(ap.anchor_px - centroid) < 1.0) {
                base_angle = -0.35 * kPi + static_cast<double>(idx) * 0.85;
            }

            double best_cost = std::numeric_limits<double>::infinity();
            auto evaluate = [&](Vec2 cand_center, bool allow_anchor_overlap) {
                const Box cand = make_clamped_box(cand_center, ap.bw, ap.bh);
                if (overlaps_any_badge(cand)) return;
                const bool hit_anchor = overlaps_any_anchor(cand);
                if (hit_anchor && !allow_anchor_overlap) return;

                const Vec2 edge = closest_point_on_box_border(ap.anchor_px, cand);
                const double dist = norm(edge - ap.anchor_px);
                int crossings = 0;
                for (const auto& [la, lb] : placed_leaders) {
                    if (leaders_cross(ap.anchor_px, edge, la, lb)) ++crossings;
                }
                const double ang = std::atan2(0.5 * (cand.y0 + cand.y1) - ap.anchor_px.y,
                                              0.5 * (cand.x0 + cand.x1) - ap.anchor_px.x);
                double diff_ang = std::fabs(std::remainder(ang - base_angle, 2.0 * kPi));
                const double cost = dist + 140.0 * crossings + 14.0 * diff_ang + (hit_anchor ? 1000.0 : 0.0);
                if (cost < best_cost) {
                    best_cost = cost;
                    chosen = cand;
                    found = true;
                }
            };

            static constexpr double kRadii[] = {76.0, 106.0, 138.0, 174.0, 214.0, 256.0};
            for (double r : kRadii) {
                for (int k = 0; k < 16; ++k) {
                    const int step = (k % 2 == 0) ? (k / 2) : -((k + 1) / 2);
                    const double a = base_angle + static_cast<double>(step) * (kPi / 8.0);
                    evaluate({ap.anchor_px.x + std::cos(a) * r, ap.anchor_px.y + std::sin(a) * r}, false);
                }
                if (found) break;
            }
            // Full deterministic interior grid scan fallback if dense cluster blocked all rings.
            if (!found) {
                for (bool allow_anchor : {false, true}) {
                    for (double gy = kMargin + 0.5 * ap.bh; gy <= pane_b_h_px - kMargin - 0.5 * ap.bh; gy += 16.0) {
                        for (double gx = kMargin + 0.5 * ap.bw; gx <= pane_b_w_px - kMargin - 0.5 * ap.bw; gx += 18.0) {
                            evaluate({gx, gy}, allow_anchor);
                        }
                    }
                    if (found) break;
                }
            }
            if (!found) {
                chosen = make_clamped_box({ap.anchor_px.x + 60.0, ap.anchor_px.y - 36.0}, ap.bw, ap.bh);
            }
        }

        const Vec2 badge_edge = closest_point_on_box_border(ap.anchor_px, chosen);
        const Vec2 dir = badge_edge - ap.anchor_px;
        const double d = norm(dir);
        const double start_r = ap.probe->is_peak_hotspot ? 11.0 : 5.5;
        Vec2 line_start = ap.anchor_px;
        if (d > start_r + 1.0) {
            line_start = ap.anchor_px + dir * (start_r / d);
        }

        PlacedCalloutBadge placed;
        placed.probe_id = ap.probe->id;
        placed.text = ap.text;
        placed.anchor_px = ap.anchor_px;
        placed.badge_rect_px = chosen;
        placed.leader_pts_px = {line_start, badge_edge};
        placed.is_peak_hotspot = ap.probe->is_peak_hotspot;

        placed_boxes.push_back(chosen);
        placed_leaders.emplace_back(ap.anchor_px, badge_edge);
        out.push_back(std::move(placed));
    }

    return out;
}

// ---------------------------------------------------------------------------
// Boundary-Bracket Table & Caption
// ---------------------------------------------------------------------------

std::vector<ThermalBracketTableRow> ThermalFigureComposer::table_rows() const {
    std::vector<ThermalBracketTableRow> rows;
    rows.reserve(probes_.size());
    for (const auto& p : probes_) {
        ThermalBracketTableRow r;
        r.probe_id = p.id;
        r.label = p.label;
        r.role = p.role;
        r.cool_temp_c = p.cool_temp_c;
        r.hot_temp_c = p.hot_temp_c;
        r.measured_temp_c = p.measured_temp_c;
        r.simulated_range_text = fmt_temp_int(p.cool_temp_c) + " to " + fmt_temp_int(p.hot_temp_c) + " °C";
        if (p.measured_temp_c && std::isfinite(*p.measured_temp_c)) {
            r.measured_text = fmt_compact(*p.measured_temp_c) + " °C";
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

bool ThermalFigureComposer::has_measured_values() const {
    return std::any_of(probes_.begin(), probes_.end(), [](const ThermalCalloutProbe& p) {
        return p.measured_temp_c.has_value() && std::isfinite(*p.measured_temp_c);
    });
}

std::string ThermalFigureComposer::disclaimer_text() const {
    if (!has_measured_values()) return kThermalDcDisclaimer;
    const bool all_measured = !probes_.empty() &&
        std::all_of(probes_.begin(), probes_.end(), [](const ThermalCalloutProbe& p) {
            return p.measured_temp_c.has_value() && std::isfinite(*p.measured_temp_c);
        });
    if (all_measured) return "User-supplied bench readings shown alongside simulated boundary bracket";
    return std::string("Partially measured; remaining probes: ") + kThermalDcDisclaimer;
}

std::string ThermalFigureComposer::caption_text() const {
    const auto& a = bracket_.assumptions;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "Figure: Steady-state PCB thermal simulation of " << config_.title;
    if (a.load_current_a > 0.0) o << " at " << fmt_compact(a.load_current_a) << " A load";
    o << ", " << fmt_compact(a.ambient_c) << " °C ambient, " << a.heatsink_note << ". ";
    o << "Boundary bracket: cool end (free-air underside, h_top = h_bot = "
      << fmt_compact(a.film_coeff_top_w_m2k) << " W/m²K) to hot end (insulated underside, h_bot = "
      << fmt_compact(a.hot_film_coeff_bot_w_m2k) << " W/m²K). ";
    o << "Active view: " << thermal_figure_mode_name(config_.mode)
      << " (" << thermal_colormap_name(config_.colormap) << " colormap, "
      << static_cast<int>(std::llround(config_.heatmap_opacity * 100.0)) << "% opacity). ";
    if (!has_measured_values()) {
        o << "Status: " << kThermalDcDisclaimer << ".";
    } else {
        o << disclaimer_text() << ".";
    }
    return o.str();
}

// ---------------------------------------------------------------------------
// Publication Layout Geometry (shared by SVG, PNG, PDF)
// ---------------------------------------------------------------------------

namespace {

struct PubLayout {
    int w = 1600;
    int h = 1040;
    int pad = 28;
    int header_h = 64;
    int caption_h = 74;
    int gap = 28;

    int left_x = 0, left_w = 0;
    int right_x = 0, right_w = 0;

    int pane_a_x = 0, pane_a_y = 0, pane_a_w = 0, pane_a_h = 0;
    int cbar_x = 0, cbar_y = 0, cbar_w = 0, cbar_h = 20;
    int table_x = 0, table_y = 0, table_w = 0, table_h = 0;

    int pane_b_x = 0, pane_b_y = 0, pane_b_w = 0, pane_b_h = 0;
    int caption_y = 0;

    static PubLayout compute(int width, int height) {
        PubLayout L;
        L.w = std::clamp(width, 640, 8192);
        L.h = std::clamp(height, 440, 8192);
        L.pad = std::max(16, L.w / 56);
        L.header_h = std::max(48, L.h / 16);
        L.caption_h = std::max(56, L.h / 14);
        L.gap = std::max(18, L.w / 56);

        const int content_top = L.header_h + 22;
        const int content_bot = L.h - L.caption_h - 14;
        const int content_h = std::max(240, content_bot - content_top);

        const int usable_w = L.w - 2 * L.pad - L.gap;
        L.left_w = static_cast<int>(usable_w * 0.47);
        L.right_w = usable_w - L.left_w;
        L.left_x = L.pad;
        L.right_x = L.left_x + L.left_w + L.gap;

        // Pane (a) Top view
        L.pane_a_x = L.left_x;
        L.pane_a_y = content_top + 26;
        L.pane_a_w = L.left_w;
        L.pane_a_h = static_cast<int>((content_h - 26) * 0.56);

        // Colorbar under Pane (a)
        L.cbar_x = L.left_x;
        L.cbar_y = L.pane_a_y + L.pane_a_h + 20;
        L.cbar_w = L.left_w;
        L.cbar_h = std::max(16, L.h / 52);

        // Table under Colorbar
        L.table_x = L.left_x;
        L.table_y = L.cbar_y + L.cbar_h + 38;
        L.table_w = L.left_w;
        L.table_h = std::max(80, content_bot - L.table_y);

        // Pane (b) PCB view (Zoomed Hotspot Inset) fills full right height
        L.pane_b_x = L.right_x;
        L.pane_b_y = content_top + 26;
        L.pane_b_w = L.right_w;
        L.pane_b_h = std::max(200, content_bot - L.pane_b_y);

        L.caption_y = content_bot + 10;
        return L;
    }
};

}  // namespace

// ---------------------------------------------------------------------------
// High-DPI RGBA Rasterizer & PNG Export
// ---------------------------------------------------------------------------

void ThermalFigureComposer::render_board_pane_rgba(
    std::vector<std::uint8_t>& rgba, int img_w, int img_h,
    int ox, int oy, int pw, int ph,
    const ThermalFigurePaneMap& map,
    bool draw_roi_box,
    const Box* roi_px_in_pane,
    bool draw_callouts,
    const std::vector<PlacedCalloutBadge>* badges) const {
    CanvasRgba tmp(img_w, img_h, 0xFFFFFF);
    tmp.data.swap(rgba);
    tmp.set_clip(ox, oy, ox + pw, oy + ph);

    // Light neutral canvas backdrop outside the PCB outline (keeps voids transparent/distinct).
    tmp.fill_rect(ox, oy, ox + pw, oy + ph, 0xEBF0F4, 1.0);

    // Fill board substrate inside outline / board bounds.
    if (geometry_.outline_um.size() >= 3) {
        std::vector<Vec2> pts;
        pts.reserve(geometry_.outline_um.size());
        for (const auto& p : geometry_.outline_um) {
            const Vec2 px = map.world_to_px(p);
            pts.push_back({ox + px.x, oy + px.y});
        }
        tmp.fill_polygon(pts, 0x16261E, 1.0);
    } else {
        const Box bb = map.world_box_to_px(geometry_.bounds_um);
        tmp.fill_rect(ox + bb.x0, oy + bb.y0, ox + bb.x1, oy + bb.y1, 0x16261E, 1.0);
    }

    // Copper geometry (pours, tracks, pads, vias, drill holes).
    if (config_.show_copper) {
        const bool show_front_primary = !config_.bottom_view;
        for (const auto& pour : geometry_.pours) {
            std::vector<Vec2> pts;
            pts.reserve(pour.pts_um.size());
            for (const auto& p : pour.pts_um) {
                const Vec2 px = map.world_to_px(p);
                pts.push_back({ox + px.x, oy + px.y});
            }
            const bool primary = (pour.is_front == show_front_primary);
            tmp.fill_polygon(pts, primary ? 0x2F6644 : 0x22495E, primary ? 0.85 : 0.45);
        }
        for (const auto& tr : geometry_.tracks) {
            const Vec2 a = map.world_to_px(tr.a_um);
            const Vec2 b = map.world_to_px(tr.b_um);
            const double w_px = std::max(1.2, tr.width_um * map.scale_px_per_um);
            const bool primary = (tr.is_front == show_front_primary);
            tmp.draw_line(ox + a.x, oy + a.y, ox + b.x, oy + b.y, w_px,
                          primary ? 0x458E5E : 0x326582, primary ? 0.92 : 0.55);
        }
        for (const auto& pad : geometry_.pads) {
            const Vec2 c = map.world_to_px(pad.pos_um);
            const double pw_px = std::max(2.0, pad.size_um.x * map.scale_px_per_um);
            const double ph_px = std::max(2.0, pad.size_um.y * map.scale_px_per_um);
            const bool primary = (pad.is_front == show_front_primary);
            const std::uint32_t pad_col = primary ? 0xCFA84A : 0x8F8A6A;
            if (pad.is_circle) {
                tmp.fill_circle(ox + c.x, oy + c.y, 0.5 * std::max(pw_px, ph_px), pad_col, primary ? 0.95 : 0.65);
            } else if (std::fabs(std::remainder(pad.rotation_deg, 180.0)) < 1.0) {
                tmp.fill_rounded_rect(ox + c.x - 0.5 * pw_px, oy + c.y - 0.5 * ph_px,
                                      ox + c.x + 0.5 * pw_px, oy + c.y + 0.5 * ph_px,
                                      std::min(pw_px, ph_px) * 0.14, pad_col, primary ? 0.95 : 0.65);
            } else {
                const double rad = -pad.rotation_deg * kPi / 180.0;
                const double cs = std::cos(rad);
                const double sn = std::sin(rad);
                const double hx = 0.5 * pw_px;
                const double hy = 0.5 * ph_px;
                std::vector<Vec2> corners = {
                    {ox + c.x + (-hx * cs - -hy * sn), oy + c.y + (-hx * sn + -hy * cs)},
                    {ox + c.x + ( hx * cs - -hy * sn), oy + c.y + ( hx * sn + -hy * cs)},
                    {ox + c.x + ( hx * cs -  hy * sn), oy + c.y + ( hx * sn +  hy * cs)},
                    {ox + c.x + (-hx * cs -  hy * sn), oy + c.y + (-hx * sn +  hy * cs)},
                };
                tmp.fill_polygon(corners, pad_col, primary ? 0.95 : 0.65);
            }
            if (pad.drill_um > 0.0) {
                const double dr = std::max(0.8, 0.5 * pad.drill_um * map.scale_px_per_um);
                tmp.fill_circle(ox + c.x, oy + c.y, dr, 0x0E1519, 1.0);
            }
        }
        for (const auto& via : geometry_.vias) {
            const Vec2 c = map.world_to_px(via.pos_um);
            const double vr = std::max(1.4, 0.5 * via.diameter_um * map.scale_px_per_um);
            const double dr = std::max(0.7, 0.5 * via.drill_um * map.scale_px_per_um);
            tmp.fill_circle(ox + c.x, oy + c.y, vr, 0xC6CCD2, 0.95);
            tmp.fill_circle(ox + c.x, oy + c.y, dr, 0x0E1519, 1.0);
        }
    }

    // Translucent bilinear-interpolated thermal heatmap overlay (voids remain transparent!).
    const double opacity = config_.heatmap_opacity;
    if (opacity > 0.0) {
        const OverlayScale scale = active_scale();
        const double span = scale.high - scale.low;
        const auto& field = active_field();
        for (int py = 0; py < ph; ++py) {
            for (int px = 0; px < pw; ++px) {
                const Vec2 wpt = map.px_to_world({px + 0.5, py + 0.5});
                const auto val = field.sample(wpt);
                if (!val) continue;  // Transparent board void or outside domain
                const double t = span > 0.0 ? (*val - scale.low) / span : 0.5;
                const std::uint32_t rgb = sample_thermal_colormap(config_.colormap, t);
                tmp.blend_px(ox + px, oy + py, rgb, opacity);
            }
        }
    }

    // Re-punch tiny dark drill centers slightly above heatmap so via arrays stay razor-sharp in zoomed view.
    if (config_.show_copper && map.scale_px_per_um > 0.015) {
        for (const auto& via : geometry_.vias) {
            const Vec2 c = map.world_to_px(via.pos_um);
            const double dr = 0.5 * via.drill_um * map.scale_px_per_um;
            if (dr >= 1.2) {
                tmp.stroke_circle(ox + c.x, oy + c.y, dr + 0.7, 0.9, 0xE2E8F0, 0.55);
                tmp.fill_circle(ox + c.x, oy + c.y, dr, 0x101820, 0.85);
            }
        }
    }

    // Crisp board edge cuts.
    for (const auto& es : geometry_.edge_segments) {
        const Vec2 a = map.world_to_px(es.a_um);
        const Vec2 b = map.world_to_px(es.b_um);
        tmp.draw_line(ox + a.x, oy + a.y, ox + b.x, oy + b.y, 1.6, 0x1F2937, 0.95);
    }

    // Crisp white silkscreen ON TOP of heatmap for guaranteed legibility.
    if (config_.show_silkscreen) {
        const bool show_front = !config_.bottom_view;
        for (const auto& sl : geometry_.silk_lines) {
            if (sl.is_front != show_front) continue;
            const Vec2 a = map.world_to_px(sl.a_um);
            const Vec2 b = map.world_to_px(sl.b_um);
            const double w_px = std::clamp(sl.width_um * map.scale_px_per_um, 1.1, 2.8);
            tmp.draw_line(ox + a.x, oy + a.y, ox + b.x, oy + b.y, w_px, 0xFFFFFF, 0.94);
        }
        const int silk_scale = (map.scale_px_per_um >= 0.025) ? 2 : 1;
        for (const auto& st : geometry_.silk_texts) {
            if (st.is_front != show_front || st.text.empty()) continue;
            const Vec2 p = map.world_to_px(st.pos_um);
            const double tw = CanvasRgba::measure_text_w(st.text, silk_scale);
            const double th = 7.0 * silk_scale;
            tmp.draw_text_halo(ox + p.x - 0.5 * tw, oy + p.y - 0.5 * th,
                               st.text, silk_scale, 0xFFFFFF, 0x0B1016, 0.96, silk_scale >= 2);
        }
    }

    // High-contrast black ROI zoom box in Pane (a) with subtle white outer halo.
    if (draw_roi_box && roi_px_in_pane) {
        const Box r = *roi_px_in_pane;
        tmp.stroke_rect(ox + r.x0 - 1.5, oy + r.y0 - 1.5, ox + r.x1 + 1.5, oy + r.y1 + 1.5,
                        5.5, 0xFFFFFF, 0.85);
        tmp.stroke_rect(ox + r.x0, oy + r.y0, ox + r.x1, oy + r.y1, 3.0, 0x000000, 1.0);
    }

    // Callout leader lines, anchor dots/crosshairs, and dark rounded pill badges in Pane (b).
    if (draw_callouts && badges) {
        for (const auto& b : *badges) {
            // Leader line (dark shadow + bright white core)
            for (std::size_t i = 0; i + 1 < b.leader_pts_px.size(); ++i) {
                const Vec2 p0 = b.leader_pts_px[i];
                const Vec2 p1 = b.leader_pts_px[i + 1];
                tmp.draw_line(ox + p0.x, oy + p0.y, ox + p1.x, oy + p1.y, 4.0, 0x0B0F17, 0.78);
                tmp.draw_line(ox + p0.x, oy + p0.y, ox + p1.x, oy + p1.y, 1.8, 0xFFFFFF, 0.98);
            }
            // Anchor marker
            const double ax = ox + b.anchor_px.x;
            const double ay = oy + b.anchor_px.y;
            if (b.is_peak_hotspot) {
                // Precision target crosshair
                tmp.stroke_circle(ax, ay, 10.5, 3.2, 0x0B0F17, 0.92);
                tmp.stroke_circle(ax, ay, 10.5, 1.6, 0xFFFFFF, 1.0);
                tmp.draw_line(ax - 15.0, ay, ax - 5.5, ay, 3.0, 0x0B0F17, 0.9);
                tmp.draw_line(ax + 5.5, ay, ax + 15.0, ay, 3.0, 0x0B0F17, 0.9);
                tmp.draw_line(ax, ay - 15.0, ax, ay - 5.5, 3.0, 0x0B0F17, 0.9);
                tmp.draw_line(ax, ay + 5.5, ax, ay + 15.0, 3.0, 0x0B0F17, 0.9);
                tmp.draw_line(ax - 15.0, ay, ax - 5.5, ay, 1.5, 0xFFFFFF, 1.0);
                tmp.draw_line(ax + 5.5, ay, ax + 15.0, ay, 1.5, 0xFFFFFF, 1.0);
                tmp.draw_line(ax, ay - 15.0, ax, ay - 5.5, 1.5, 0xFFFFFF, 1.0);
                tmp.draw_line(ax, ay + 5.5, ax, ay + 15.0, 1.5, 0xFFFFFF, 1.0);
                tmp.fill_circle(ax, ay, 2.4, 0xFFFFFF, 1.0);
            } else {
                // White-outlined anchor dot
                tmp.fill_circle(ax, ay, 5.2, 0xFFFFFF, 1.0);
                tmp.fill_circle(ax, ay, 3.1, 0x111827, 1.0);
            }
            // High-contrast dark rounded pill badge
            const Box& br = b.badge_rect_px;
            const double rad = 0.5 * (br.y1 - br.y0);
            tmp.fill_rounded_rect(ox + br.x0, oy + br.y0, ox + br.x1, oy + br.y1, rad, 0x141B26, 0.93);
            tmp.stroke_rounded_rect(ox + br.x0, oy + br.y0, ox + br.x1, oy + br.y1, rad, 1.6, 0xFFFFFF, 0.96);
            const int bscale = 2;
            const double tw = CanvasRgba::measure_text_w(b.text, bscale);
            const double th = 7.0 * bscale;
            const double tx = ox + 0.5 * (br.x0 + br.x1) - 0.5 * tw;
            const double ty = oy + 0.5 * (br.y0 + br.y1) - 0.5 * th;
            tmp.draw_text(tx, ty, b.text, bscale, 0xFFFFFF, 1.0, false);
        }
    }

    tmp.reset_clip();
    tmp.data.swap(rgba);
}

std::vector<std::uint8_t> ThermalFigureComposer::render_rgba(int width_px, int height_px) const {
    const PubLayout L = PubLayout::compute(width_px, height_px);
    CanvasRgba canvas(L.w, L.h, 0xFFFFFF);

    // Outer card subtle border + header bar.
    canvas.fill_rect(0, 0, L.w, L.header_h, 0xF4F7FA, 1.0);
    canvas.fill_rect(0, L.header_h - 1, L.w, L.header_h, 0xD0D7DE, 1.0);
    canvas.stroke_rect(0, 0, L.w, L.h, 1.0, 0xD0D7DE, 1.0);

    // Header title + provenance pill.
    const int title_scale = (L.w >= 1200) ? 3 : 2;
    canvas.draw_text(L.pad, (L.header_h - 7 * title_scale) * 0.5 - 6,
                     config_.title, title_scale, 0x111827, 1.0, true);
    std::string sub = std::string(thermal_figure_mode_name(config_.mode)) + "  ·  " +
                      fmt_compact(bracket_.assumptions.ambient_c) + " °C ambient";
    if (bracket_.assumptions.load_current_a > 0.0) {
        sub += "  ·  " + fmt_compact(bracket_.assumptions.load_current_a) + " A";
    }
    canvas.draw_text(L.pad, L.header_h - 19, sub, 1, 0x4B5563, 1.0, false);

    // Right provenance badge in header.
    const std::string badge_lbl = has_measured_values()
                                      ? "SIMULATED + BENCH READINGS"
                                      : "SIMULATED (UNVALIDATED)";
    const double pbw = CanvasRgba::measure_text_w(badge_lbl, 2) + 22.0;
    const double pbh = 28.0;
    const double pbx = L.w - L.pad - pbw;
    const double pby = (L.header_h - pbh) * 0.5;
    canvas.fill_rounded_rect(pbx, pby, pbx + pbw, pby + pbh, 14.0,
                             has_measured_values() ? 0x1E3A5F : 0x7C2D12, 1.0);
    canvas.draw_text(pbx + 11.0, pby + 7.0, badge_lbl, 2, 0xFFFFFF, 1.0, false);

    // Panel headings.
    canvas.draw_text(L.pane_a_x, L.pane_a_y - 21, "(a) Top view", 2, 0x111827, 1.0, true);
    canvas.draw_text(L.pane_b_x, L.pane_b_y - 21, "(b) PCB view", 2, 0x111827, 1.0, true);

    if (ready_) {
        const auto map_a = pane_a_map(L.pane_a_w, L.pane_a_h);
        const auto map_b = pane_b_map(L.pane_b_w, L.pane_b_h);
        const Box roi_a = roi_box_in_pane_a_px(L.pane_a_w, L.pane_a_h, L.pane_b_w, L.pane_b_h);
        const auto badges = layout_callouts(L.pane_b_w, L.pane_b_h);

        render_board_pane_rgba(canvas.data, L.w, L.h,
                               L.pane_a_x, L.pane_a_y, L.pane_a_w, L.pane_a_h,
                               map_a, true, &roi_a, false, nullptr);
        render_board_pane_rgba(canvas.data, L.w, L.h,
                               L.pane_b_x, L.pane_b_y, L.pane_b_w, L.pane_b_h,
                               map_b, false, nullptr, true, &badges);
    }

    // Crisp borders around Pane (a) and Pane (b).
    canvas.stroke_rect(L.pane_a_x, L.pane_a_y, L.pane_a_x + L.pane_a_w, L.pane_a_y + L.pane_a_h, 1.5, 0x334155, 1.0);
    canvas.stroke_rect(L.pane_b_x, L.pane_b_y, L.pane_b_x + L.pane_b_w, L.pane_b_y + L.pane_b_h, 1.5, 0x334155, 1.0);

    // Continuous colorbar beneath Pane (a).
    for (int x = 0; x < L.cbar_w; ++x) {
        const double t = (L.cbar_w > 1) ? static_cast<double>(x) / static_cast<double>(L.cbar_w - 1) : 0.5;
        const std::uint32_t rgb = sample_thermal_colormap(config_.colormap, t);
        canvas.fill_rect(L.cbar_x + x, L.cbar_y, L.cbar_x + x + 1, L.cbar_y + L.cbar_h, rgb, 1.0);
    }
    canvas.stroke_rect(L.cbar_x, L.cbar_y, L.cbar_x + L.cbar_w, L.cbar_y + L.cbar_h, 1.0, 0x334155, 1.0);
    const auto stops = colorbar_stops();
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const double frac = static_cast<double>(i) * 0.25;
        const double tx = L.cbar_x + frac * L.cbar_w;
        canvas.draw_line(tx, L.cbar_y + L.cbar_h, tx, L.cbar_y + L.cbar_h + 5, 1.2, 0x334155, 1.0);
        const double lw = CanvasRgba::measure_text_w(stops[i].label, 2);
        double lx = tx - 0.5 * lw;
        if (i == 0) lx = L.cbar_x;
        else if (i + 1 == stops.size()) lx = L.cbar_x + L.cbar_w - lw;
        canvas.draw_text(lx, L.cbar_y + L.cbar_h + 8, stops[i].label, 2, 0x1F2937, 1.0, false);
    }

    // Simulated-range vs. optional Measured comparison table beneath Colorbar.
    const auto rows = table_rows();
    const bool show_meas = has_measured_values();
    const int row_h = 28;
    const int hdr_h = 30;
    const int col1_w = show_meas ? static_cast<int>(L.table_w * 0.48) : static_cast<int>(L.table_w * 0.60);
    const int col2_w = show_meas ? static_cast<int>(L.table_w * 0.30) : (L.table_w - col1_w);

    canvas.fill_rect(L.table_x, L.table_y, L.table_x + L.table_w, L.table_y + hdr_h, 0x1E293B, 1.0);
    canvas.draw_text(L.table_x + 10, L.table_y + 8, "Component / Probe", 2, 0xFFFFFF, 1.0, false);
    canvas.draw_text(L.table_x + col1_w + 8, L.table_y + 8, "Simulated", 2, 0xFFFFFF, 1.0, false);
    if (show_meas) {
        canvas.draw_text(L.table_x + col1_w + col2_w + 8, L.table_y + 8, "Measured", 2, 0xFFFFFF, 1.0, false);
    }

    int cur_y = L.table_y + hdr_h;
    const int max_table_y = L.table_y + L.table_h - 24;
    for (std::size_t i = 0; i < rows.size() && cur_y + row_h <= max_table_y; ++i) {
        const auto& r = rows[i];
        canvas.fill_rect(L.table_x, cur_y, L.table_x + L.table_w, cur_y + row_h,
                         (i % 2 == 0) ? 0xFFFFFF : 0xF8FAFC, 1.0);
        canvas.fill_rect(L.table_x, cur_y + row_h - 1, L.table_x + L.table_w, cur_y + row_h, 0xE2E8F0, 1.0);
        const std::string name_col = r.role.empty() ? r.label : (r.label + " (" + r.role + ")");
        canvas.draw_text(L.table_x + 10, cur_y + 7, name_col, 2, 0x111827, 1.0, false);
        canvas.draw_text(L.table_x + col1_w + 8, cur_y + 7, r.simulated_range_text, 2, 0x1F2937, 1.0, false);
        if (show_meas) {
            canvas.draw_text(L.table_x + col1_w + col2_w + 8, cur_y + 7,
                             r.measured_text.empty() ? "--" : r.measured_text, 2, 0x0F766E, 1.0, false);
        }
        cur_y += row_h;
    }
    canvas.stroke_rect(L.table_x, L.table_y, L.table_x + L.table_w, cur_y, 1.0, 0xCBD5E1, 1.0);
    canvas.draw_text(L.table_x + 2, cur_y + 6, "Note: " + disclaimer_text(), 1, 0x64748B, 1.0, false);

    // Caption bar at bottom.
    canvas.fill_rect(0, L.caption_y - 4, L.w, L.h, 0xF8FAFC, 1.0);
    canvas.fill_rect(0, L.caption_y - 4, L.w, L.caption_y - 3, 0xD0D7DE, 1.0);
    const std::size_t max_chars = static_cast<std::size_t>(std::max(40, (L.w - 2 * L.pad) / 7));
    const auto cap_lines = wrap_lines(caption_text(), max_chars);
    for (std::size_t i = 0; i < cap_lines.size() && i < 4; ++i) {
        canvas.draw_text(L.pad, L.caption_y + 4 + static_cast<int>(i) * 15,
                         cap_lines[i], 1, 0x334155, 1.0, false);
    }

    return canvas.data;
}

bool ThermalFigureComposer::export_png(const std::string& path, std::string& error,
                                       int width_px, int height_px) const {
    if (!ready_) {
        error = error_.empty() ? "Thermal figure composer is not loaded" : error_;
        return false;
    }
    const PubLayout L = PubLayout::compute(width_px, height_px);
    const auto rgba = render_rgba(L.w, L.h);
    return gui_write_png_rgba(path, L.w, L.h, rgba.data(), L.w * 4, error);
}

// ---------------------------------------------------------------------------
// Deterministic Vector SVG Publication Export
// ---------------------------------------------------------------------------

std::string ThermalFigureComposer::export_svg(int width_px, int height_px) const {
    const PubLayout L = PubLayout::compute(width_px, height_px);
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(2);

    o << R"(<svg xmlns="http://www.w3.org/2000/svg" width=")" << L.w << R"(" height=")" << L.h
      << R"(" viewBox="0 0 )" << L.w << " " << L.h << R"(" role="img">)" << "\n";
    o << "<title>" << xml_escape(config_.title) << "</title>\n";
    o << "<desc>" << xml_escape(caption_text()) << "</desc>\n";
    o << R"(<defs>)"
      << R"(<clipPath id="clipA"><rect x=")" << L.pane_a_x << R"(" y=")" << L.pane_a_y
      << R"(" width=")" << L.pane_a_w << R"(" height=")" << L.pane_a_h << R"("/></clipPath>)"
      << R"(<clipPath id="clipB"><rect x=")" << L.pane_b_x << R"(" y=")" << L.pane_b_y
      << R"(" width=")" << L.pane_b_w << R"(" height=")" << L.pane_b_h << R"("/></clipPath>)"
      << R"(<linearGradient id="cbarGrad" x1="0%" y1="0%" x2="100%" y2="0%">)";
    for (int i = 0; i <= 16; ++i) {
        const double t = static_cast<double>(i) / 16.0;
        o << R"(<stop offset=")" << (t * 100.0) << R"(%" stop-color=")"
          << hex_rgb(sample_thermal_colormap(config_.colormap, t)) << R"("/>)";
    }
    o << "</linearGradient></defs>\n";
    o << R"(<style>text{font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;font-variant-numeric:tabular-nums}</style>)" << "\n";

    // Card background & header bar.
    o << R"(<rect width=")" << L.w << R"(" height=")" << L.h << R"(" fill="#ffffff" stroke="#d0d7de"/>)" << "\n";
    o << R"(<rect width=")" << L.w << R"(" height=")" << L.header_h << R"(" fill="#f4f7fa"/>)" << "\n";
    o << R"(<line x1="0" y1=")" << L.header_h << R"(" x2=")" << L.w << R"(" y2=")" << L.header_h
      << R"(" stroke="#d0d7de"/>)" << "\n";
    o << R"(<text x=")" << L.pad << R"(" y=")" << (L.header_h / 2 - 2)
      << R"(" font-size="22" font-weight="700" fill="#111827">)" << xml_escape(config_.title) << "</text>\n";

    std::string sub = std::string(thermal_figure_mode_name(config_.mode)) + " · " +
                      fmt_compact(bracket_.assumptions.ambient_c) + " °C ambient";
    if (bracket_.assumptions.load_current_a > 0.0) {
        sub += " · " + fmt_compact(bracket_.assumptions.load_current_a) + " A";
    }
    o << R"(<text x=")" << L.pad << R"(" y=")" << (L.header_h - 10)
      << R"(" font-size="13" fill="#4b5563">)" << xml_escape(sub) << "</text>\n";

    const std::string prov = has_measured_values()
                                 ? "SIMULATED + BENCH READINGS"
                                 : "SIMULATED (UNVALIDATED)";
    o << R"(<rect x=")" << (L.w - L.pad - 250) << R"(" y=")" << (L.header_h / 2 - 14)
      << R"(" width="250" height="28" rx="14" fill=")"
      << (has_measured_values() ? "#1e3a5f" : "#7c2d12") << R"("/>)" << "\n";
    o << R"(<text x=")" << (L.w - L.pad - 125) << R"(" y=")" << (L.header_h / 2 + 5)
      << R"(" text-anchor="middle" font-size="12" font-weight="600" fill="#ffffff">)"
      << xml_escape(prov) << "</text>\n";

    o << R"(<text x=")" << L.pane_a_x << R"(" y=")" << (L.pane_a_y - 8)
      << R"(" font-size="16" font-weight="700" fill="#111827">(a) Top view</text>)" << "\n";
    o << R"(<text x=")" << L.pane_b_x << R"(" y=")" << (L.pane_b_y - 8)
      << R"(" font-size="16" font-weight="700" fill="#111827">(b) PCB view</text>)" << "\n";

    auto emit_pane = [&](const char* clip_id, int ox, int oy, int pw, int ph,
                         const ThermalFigurePaneMap& map, bool draw_roi,
                         const Box* roi_px, bool draw_callouts,
                         const std::vector<PlacedCalloutBadge>* badges) {
        o << R"SVG(<g clip-path="url(#)SVG" << clip_id << R"SVG()">)SVG" << "\n";
        o << R"(<rect x=")" << ox << R"(" y=")" << oy << R"(" width=")" << pw << R"(" height=")" << ph
          << R"(" fill="#ebf0f4"/>)" << "\n";

        // Substrate
        if (geometry_.outline_um.size() >= 3) {
            o << R"(<polygon fill="#16261e" points=")";
            for (const auto& p : geometry_.outline_um) {
                const Vec2 q = map.world_to_px(p);
                o << (ox + q.x) << "," << (oy + q.y) << " ";
            }
            o << "\"/>\n";
        } else {
            const Box bb = map.world_box_to_px(geometry_.bounds_um);
            o << R"(<rect x=")" << (ox + bb.x0) << R"(" y=")" << (oy + bb.y0)
              << R"(" width=")" << (bb.x1 - bb.x0) << R"(" height=")" << (bb.y1 - bb.y0)
              << R"(" fill="#16261e"/>)" << "\n";
        }

        // Copper
        if (config_.show_copper) {
            const bool front_prim = !config_.bottom_view;
            for (const auto& pour : geometry_.pours) {
                const bool prim = (pour.is_front == front_prim);
                o << R"(<polygon fill=")" << (prim ? "#2f6644" : "#22495e")
                  << R"(" fill-opacity=")" << (prim ? 0.85 : 0.45) << R"(" points=")";
                for (const auto& p : pour.pts_um) {
                    const Vec2 q = map.world_to_px(p);
                    o << (ox + q.x) << "," << (oy + q.y) << " ";
                }
                o << "\"/>\n";
            }
            for (const auto& tr : geometry_.tracks) {
                const Vec2 a = map.world_to_px(tr.a_um);
                const Vec2 b = map.world_to_px(tr.b_um);
                const bool prim = (tr.is_front == front_prim);
                o << R"(<line x1=")" << (ox + a.x) << R"(" y1=")" << (oy + a.y)
                  << R"(" x2=")" << (ox + b.x) << R"(" y2=")" << (oy + b.y)
                  << R"(" stroke=")" << (prim ? "#458e5e" : "#326582")
                  << R"(" stroke-width=")" << std::max(1.0, tr.width_um * map.scale_px_per_um)
                  << R"(" stroke-linecap="round"/>)" << "\n";
            }
            for (const auto& pad : geometry_.pads) {
                const Vec2 c = map.world_to_px(pad.pos_um);
                const double w_px = std::max(2.0, pad.size_um.x * map.scale_px_per_um);
                const double h_px = std::max(2.0, pad.size_um.y * map.scale_px_per_um);
                const bool prim = (pad.is_front == front_prim);
                if (pad.is_circle) {
                    o << R"(<circle cx=")" << (ox + c.x) << R"(" cy=")" << (oy + c.y)
                      << R"(" r=")" << (0.5 * std::max(w_px, h_px))
                      << R"(" fill=")" << (prim ? "#cfa84a" : "#8f8a6a") << R"("/>)" << "\n";
                } else {
                    o << R"(<rect x=")" << (ox + c.x - 0.5 * w_px) << R"(" y=")" << (oy + c.y - 0.5 * h_px)
                      << R"(" width=")" << w_px << R"(" height=")" << h_px << R"(" rx=")"
                      << (0.14 * std::min(w_px, h_px)) << R"(" fill=")"
                      << (prim ? "#cfa84a" : "#8f8a6a") << R"("/>)" << "\n";
                }
                if (pad.drill_um > 0.0) {
                    o << R"(<circle cx=")" << (ox + c.x) << R"(" cy=")" << (oy + c.y)
                      << R"(" r=")" << std::max(0.8, 0.5 * pad.drill_um * map.scale_px_per_um)
                      << R"(" fill="#0e1519"/>)" << "\n";
                }
            }
            for (const auto& via : geometry_.vias) {
                const Vec2 c = map.world_to_px(via.pos_um);
                o << R"(<circle cx=")" << (ox + c.x) << R"(" cy=")" << (oy + c.y)
                  << R"(" r=")" << std::max(1.4, 0.5 * via.diameter_um * map.scale_px_per_um)
                  << R"(" fill="#c6ccd2"/>)"
                  << R"(<circle cx=")" << (ox + c.x) << R"(" cy=")" << (oy + c.y)
                  << R"(" r=")" << std::max(0.7, 0.5 * via.drill_um * map.scale_px_per_um)
                  << R"(" fill="#0e1519"/>)" << "\n";
            }
        }

        // Translucent thermal heatmap grid (only cells inside visible world box; voids omitted).
        const auto& field = active_field();
        if (config_.heatmap_opacity > 0.0 && field.valid) {
            const OverlayScale sc = active_scale();
            const double span = sc.high - sc.low;
            const Box vis = map.visible_world_um;
            const int ix0 = std::max(0, static_cast<int>(std::floor((vis.x0 - field.domain_um.x0) / field.dx_um)));
            const int ix1 = std::min(field.nx - 1, static_cast<int>(std::ceil((vis.x1 - field.domain_um.x0) / field.dx_um)));
            const int iy0 = std::max(0, static_cast<int>(std::floor((vis.y0 - field.domain_um.y0) / field.dy_um)));
            const int iy1 = std::min(field.ny - 1, static_cast<int>(std::ceil((vis.y1 - field.domain_um.y0) / field.dy_um)));
            // Coarsen stride only if an enormous grid would emit >25k SVG rects.
            const int cells_x = std::max(1, ix1 - ix0 + 1);
            const int cells_y = std::max(1, iy1 - iy0 + 1);
            int stride = 1;
            while ((cells_x / stride) * (cells_y / stride) > 12000) ++stride;

            o << R"(<g shape-rendering="crispEdges" fill-opacity=")" << config_.heatmap_opacity << R"(">)" << "\n";
            for (int iy = iy0; iy <= iy1; iy += stride) {
                for (int ix = ix0; ix <= ix1; ix += stride) {
                    const double v = field.values[static_cast<std::size_t>(iy) * static_cast<std::size_t>(field.nx) +
                                                  static_cast<std::size_t>(ix)];
                    if (!std::isfinite(v)) continue;
                    const Box cell_um{
                        field.domain_um.x0 + ix * field.dx_um,
                        field.domain_um.y0 + iy * field.dy_um,
                        field.domain_um.x0 + std::min(field.nx, ix + stride) * field.dx_um,
                        field.domain_um.y0 + std::min(field.ny, iy + stride) * field.dy_um};
                    const Box cpx = map.world_box_to_px(cell_um);
                    const double t = span > 0.0 ? (v - sc.low) / span : 0.5;
                    o << R"(<rect x=")" << (ox + cpx.x0) << R"(" y=")" << (oy + cpx.y0)
                      << R"(" width=")" << std::max(0.5, cpx.x1 - cpx.x0 + 0.35)
                      << R"(" height=")" << std::max(0.5, cpx.y1 - cpx.y0 + 0.35)
                      << R"(" fill=")" << hex_rgb(sample_thermal_colormap(config_.colormap, t)) << R"("/>)";
                }
            }
            o << "\n</g>\n";
        }

        // Crisp white silkscreen ON TOP of thermal overlay.
        if (config_.show_silkscreen) {
            const bool show_front = !config_.bottom_view;
            o << R"(<g stroke="#ffffff" stroke-opacity="0.94" fill="none">)";
            for (const auto& sl : geometry_.silk_lines) {
                if (sl.is_front != show_front) continue;
                const Vec2 a = map.world_to_px(sl.a_um);
                const Vec2 b = map.world_to_px(sl.b_um);
                o << R"(<line x1=")" << (ox + a.x) << R"(" y1=")" << (oy + a.y)
                  << R"(" x2=")" << (ox + b.x) << R"(" y2=")" << (oy + b.y)
                  << R"(" stroke-width=")" << std::clamp(sl.width_um * map.scale_px_per_um, 1.0, 2.5) << R"("/>)";
            }
            o << "</g>\n";
            const double fs = (map.scale_px_per_um >= 0.025) ? 13.0 : 10.0;
            for (const auto& st : geometry_.silk_texts) {
                if (st.is_front != show_front || st.text.empty()) continue;
                const Vec2 p = map.world_to_px(st.pos_um);
                o << R"(<text x=")" << (ox + p.x) << R"(" y=")" << (oy + p.y + fs * 0.35)
                  << R"(" text-anchor="middle" font-size=")" << fs
                  << R"(" font-weight="700" fill="#ffffff" stroke="#0b1016" stroke-width="2.5" paint-order="stroke">)"
                  << xml_escape(st.text) << "</text>\n";
            }
        }

        if (draw_roi && roi_px) {
            const Box r = *roi_px;
            o << R"(<rect id="roi-box-halo" x=")" << (ox + r.x0) << R"(" y=")" << (oy + r.y0)
              << R"(" width=")" << (r.x1 - r.x0) << R"(" height=")" << (r.y1 - r.y0)
              << R"(" fill="none" stroke="#ffffff" stroke-width="5.5" stroke-opacity="0.85"/>)" << "\n";
            o << R"(<rect id="roi-box" x=")" << (ox + r.x0) << R"(" y=")" << (oy + r.y0)
              << R"(" width=")" << (r.x1 - r.x0) << R"(" height=")" << (r.y1 - r.y0)
              << R"(" fill="none" stroke="#000000" stroke-width="3"/>)" << "\n";
        }

        if (draw_callouts && badges) {
            o << R"(<g id="callouts">)" << "\n";
            for (const auto& b : *badges) {
                for (std::size_t i = 0; i + 1 < b.leader_pts_px.size(); ++i) {
                    const Vec2 p0 = b.leader_pts_px[i];
                    const Vec2 p1 = b.leader_pts_px[i + 1];
                    o << R"(<line x1=")" << (ox + p0.x) << R"(" y1=")" << (oy + p0.y)
                      << R"(" x2=")" << (ox + p1.x) << R"(" y2=")" << (oy + p1.y)
                      << R"(" stroke="#0b0f17" stroke-width="4" stroke-opacity="0.78"/>)"
                      << R"(<line x1=")" << (ox + p0.x) << R"(" y1=")" << (oy + p0.y)
                      << R"(" x2=")" << (ox + p1.x) << R"(" y2=")" << (oy + p1.y)
                      << R"(" stroke="#ffffff" stroke-width="1.8"/>)" << "\n";
                }
                const double ax = ox + b.anchor_px.x;
                const double ay = oy + b.anchor_px.y;
                if (b.is_peak_hotspot) {
                    o << R"(<g id="peak-crosshair" fill="none">)"
                      << R"(<circle cx=")" << ax << R"(" cy=")" << ay << R"(" r="10.5" stroke="#0b0f17" stroke-width="3.2"/>)"
                      << R"(<circle cx=")" << ax << R"(" cy=")" << ay << R"(" r="10.5" stroke="#ffffff" stroke-width="1.6"/>)"
                      << R"(<line x1=")" << (ax - 15) << R"(" y1=")" << ay << R"(" x2=")" << (ax - 5.5) << R"(" y2=")" << ay << R"(" stroke="#ffffff" stroke-width="1.6"/>)"
                      << R"(<line x1=")" << (ax + 5.5) << R"(" y1=")" << ay << R"(" x2=")" << (ax + 15) << R"(" y2=")" << ay << R"(" stroke="#ffffff" stroke-width="1.6"/>)"
                      << R"(<line x1=")" << ax << R"(" y1=")" << (ay - 15) << R"(" x2=")" << ax << R"(" y2=")" << (ay - 5.5) << R"(" stroke="#ffffff" stroke-width="1.6"/>)"
                      << R"(<line x1=")" << ax << R"(" y1=")" << (ay + 5.5) << R"(" x2=")" << ax << R"(" y2=")" << (ay + 15) << R"(" stroke="#ffffff" stroke-width="1.6"/>)"
                      << R"(<circle cx=")" << ax << R"(" cy=")" << ay << R"(" r="2.2" fill="#ffffff"/>)"
                      << "</g>\n";
                } else {
                    o << R"(<circle cx=")" << ax << R"(" cy=")" << ay << R"(" r="5.2" fill="#ffffff"/>)"
                      << R"(<circle cx=")" << ax << R"(" cy=")" << ay << R"(" r="3.1" fill="#111827"/>)" << "\n";
                }
                const Box& br = b.badge_rect_px;
                const double rad = 0.5 * (br.y1 - br.y0);
                o << R"(<rect x=")" << (ox + br.x0) << R"(" y=")" << (oy + br.y0)
                  << R"(" width=")" << (br.x1 - br.x0) << R"(" height=")" << (br.y1 - br.y0)
                  << R"(" rx=")" << rad << R"(" fill="#141b26" fill-opacity="0.93" stroke="#ffffff" stroke-width="1.6"/>)"
                  << R"(<text x=")" << (ox + 0.5 * (br.x0 + br.x1)) << R"(" y=")" << (oy + 0.5 * (br.y0 + br.y1) + 5.0)
                  << R"(" text-anchor="middle" font-size="14" font-weight="700" fill="#ffffff">)"
                  << xml_escape(b.text) << "</text>\n";
            }
            o << "</g>\n";
        }
        o << "</g>\n";
    };

    if (ready_) {
        const auto map_a = pane_a_map(L.pane_a_w, L.pane_a_h);
        const auto map_b = pane_b_map(L.pane_b_w, L.pane_b_h);
        const Box roi_a = roi_box_in_pane_a_px(L.pane_a_w, L.pane_a_h, L.pane_b_w, L.pane_b_h);
        const auto badges = layout_callouts(L.pane_b_w, L.pane_b_h);
        emit_pane("clipA", L.pane_a_x, L.pane_a_y, L.pane_a_w, L.pane_a_h, map_a, true, &roi_a, false, nullptr);
        emit_pane("clipB", L.pane_b_x, L.pane_b_y, L.pane_b_w, L.pane_b_h, map_b, false, nullptr, true, &badges);
    }

    // Pane borders
    o << R"(<rect x=")" << L.pane_a_x << R"(" y=")" << L.pane_a_y << R"(" width=")" << L.pane_a_w
      << R"(" height=")" << L.pane_a_h << R"(" fill="none" stroke="#334155" stroke-width="1.5"/>)" << "\n";
    o << R"(<rect x=")" << L.pane_b_x << R"(" y=")" << L.pane_b_y << R"(" width=")" << L.pane_b_w
      << R"(" height=")" << L.pane_b_h << R"(" fill="none" stroke="#334155" stroke-width="1.5"/>)" << "\n";

    // Colorbar
    o << R"(<rect x=")" << L.cbar_x << R"(" y=")" << L.cbar_y << R"(" width=")" << L.cbar_w
      << R"(" height=")" << L.cbar_h << R"SVG(" fill="url(#cbarGrad)" stroke="#334155"/>)SVG" << "\n";
    const auto stops = colorbar_stops();
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const double tx = L.cbar_x + static_cast<double>(i) * 0.25 * L.cbar_w;
        const char* anchor = (i == 0) ? "start" : ((i + 1 == stops.size()) ? "end" : "middle");
        o << R"(<line x1=")" << tx << R"(" y1=")" << (L.cbar_y + L.cbar_h)
          << R"(" x2=")" << tx << R"(" y2=")" << (L.cbar_y + L.cbar_h + 5) << R"(" stroke="#334155"/>)"
          << R"(<text x=")" << tx << R"(" y=")" << (L.cbar_y + L.cbar_h + 20)
          << R"(" text-anchor=")" << anchor << R"(" font-size="13" fill="#1f2937">)"
          << xml_escape(stops[i].label) << "</text>\n";
    }

    // Table
    const auto rows = table_rows();
    const bool show_meas = has_measured_values();
    const int hdr_h = 30;
    const int row_h = 28;
    const int col1_w = show_meas ? static_cast<int>(L.table_w * 0.48) : static_cast<int>(L.table_w * 0.60);
    const int col2_w = show_meas ? static_cast<int>(L.table_w * 0.30) : (L.table_w - col1_w);
    o << R"(<g id="bracket-table">)" << "\n";
    o << R"(<rect x=")" << L.table_x << R"(" y=")" << L.table_y << R"(" width=")" << L.table_w
      << R"(" height=")" << hdr_h << R"(" fill="#1e293b"/>)" << "\n";
    o << R"(<text x=")" << (L.table_x + 10) << R"(" y=")" << (L.table_y + 20)
      << R"(" font-size="13" font-weight="600" fill="#ffffff">Component / Probe</text>)"
      << R"(<text x=")" << (L.table_x + col1_w + 8) << R"(" y=")" << (L.table_y + 20)
      << R"(" font-size="13" font-weight="600" fill="#ffffff">Simulated</text>)";
    if (show_meas) {
        o << R"(<text x=")" << (L.table_x + col1_w + col2_w + 8) << R"(" y=")" << (L.table_y + 20)
          << R"(" font-size="13" font-weight="600" fill="#ffffff">Measured</text>)";
    }
    o << "\n";
    int cur_y = L.table_y + hdr_h;
    const int max_ty = L.table_y + L.table_h - 24;
    for (std::size_t i = 0; i < rows.size() && cur_y + row_h <= max_ty; ++i) {
        const auto& r = rows[i];
        o << R"(<rect x=")" << L.table_x << R"(" y=")" << cur_y << R"(" width=")" << L.table_w
          << R"(" height=")" << row_h << R"(" fill=")" << (i % 2 == 0 ? "#ffffff" : "#f8fafc") << R"("/>)"
          << R"(<line x1=")" << L.table_x << R"(" y1=")" << (cur_y + row_h)
          << R"(" x2=")" << (L.table_x + L.table_w) << R"(" y2=")" << (cur_y + row_h)
          << R"(" stroke="#e2e8f0"/>)";
        const std::string name_col = r.role.empty() ? r.label : (r.label + " (" + r.role + ")");
        o << R"(<text x=")" << (L.table_x + 10) << R"(" y=")" << (cur_y + 19)
          << R"(" font-size="13" fill="#111827">)" << xml_escape(name_col) << "</text>"
          << R"(<text x=")" << (L.table_x + col1_w + 8) << R"(" y=")" << (cur_y + 19)
          << R"(" font-size="13" fill="#1f2937">)" << xml_escape(r.simulated_range_text) << "</text>";
        if (show_meas) {
            o << R"(<text x=")" << (L.table_x + col1_w + col2_w + 8) << R"(" y=")" << (cur_y + 19)
              << R"(" font-size="13" font-weight="600" fill="#0f766e">)"
              << xml_escape(r.measured_text.empty() ? "--" : r.measured_text) << "</text>";
        }
        o << "\n";
        cur_y += row_h;
    }
    o << R"(<rect x=")" << L.table_x << R"(" y=")" << L.table_y << R"(" width=")" << L.table_w
      << R"(" height=")" << (cur_y - L.table_y) << R"(" fill="none" stroke="#cbd5e1"/>)" << "\n";
    o << R"(<text x=")" << L.table_x << R"(" y=")" << (cur_y + 16)
      << R"(" font-size="11" fill="#64748b">Note: )" << xml_escape(disclaimer_text()) << "</text>\n";
    o << "</g>\n";

    // Caption bar
    o << R"(<rect x="0" y=")" << (L.caption_y - 4) << R"(" width=")" << L.w << R"(" height=")"
      << (L.h - L.caption_y + 4) << R"(" fill="#f8fafc"/>)"
      << R"(<line x1="0" y1=")" << (L.caption_y - 4) << R"(" x2=")" << L.w << R"(" y2=")"
      << (L.caption_y - 4) << R"(" stroke="#d0d7de"/>)" << "\n";
    const auto cap_lines = wrap_lines(caption_text(), static_cast<std::size_t>(std::max(60, (L.w - 2 * L.pad) / 7)));
    for (std::size_t i = 0; i < cap_lines.size() && i < 4; ++i) {
        o << R"(<text x=")" << L.pad << R"(" y=")" << (L.caption_y + 14 + static_cast<int>(i) * 16)
          << R"(" font-size="12" fill="#334155">)" << xml_escape(cap_lines[i]) << "</text>\n";
    }
    o << "</svg>\n";
    return o.str();
}

bool ThermalFigureComposer::export_svg_file(const std::string& path, std::string& error,
                                            int width_px, int height_px) const {
    if (!ready_) {
        error = error_.empty() ? "Thermal figure composer is not loaded" : error_;
        return false;
    }
    const fs::path p(path);
    if (inspect::locked(p)) {
        error = inspect::refusal;
        return false;
    }
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    const std::string svg = export_svg(width_px, height_px);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot open SVG output path '" + path + "'";
        return false;
    }
    out.write(svg.data(), static_cast<std::streamsize>(svg.size()));
    if (!out.good()) {
        error = "failed writing SVG file '" + path + "'";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Deterministic Vector + Lossless Embedded-Pane PDF 1.4 Export
// ---------------------------------------------------------------------------

std::string ThermalFigureComposer::export_pdf_bytes(int width_px, int height_px) const {
    const PubLayout L = PubLayout::compute(width_px, height_px);
    // Use landscape PDF points scaled cleanly (1 pt = 0.5 px -> 800 x 520 pt at 1600 x 1040).
    const double s = 0.5;
    const double pw_pt = L.w * s;
    const double ph_pt = L.h * s;
    auto px_x = [&](double x) { return x * s; };
    auto px_y = [&](double y) { return ph_pt - y * s; };  // PDF Y-up

    // Render high-res RGB image buffers for Pane (a) and Pane (b) (without vector overlays on top).
    auto render_pane_rgb = [&](int pw, int ph, const ThermalFigurePaneMap& map) -> std::vector<std::uint8_t> {
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph) * 4u, 255u);
        render_board_pane_rgba(rgba, pw, ph, 0, 0, pw, ph, map, false, nullptr, false, nullptr);
        std::vector<std::uint8_t> rgb;
        rgb.reserve(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph) * 3u);
        for (std::size_t i = 0; i < rgba.size(); i += 4) {
            rgb.push_back(rgba[i + 0]);
            rgb.push_back(rgba[i + 1]);
            rgb.push_back(rgba[i + 2]);
        }
        return gui_zlib_store(rgb);
    };

    const auto map_a = pane_a_map(L.pane_a_w, L.pane_a_h);
    const auto map_b = pane_b_map(L.pane_b_w, L.pane_b_h);
    const Box roi_a = roi_box_in_pane_a_px(L.pane_a_w, L.pane_a_h, L.pane_b_w, L.pane_b_h);
    const auto badges = layout_callouts(L.pane_b_w, L.pane_b_h);

    const auto img_a_z = ready_ ? render_pane_rgb(L.pane_a_w, L.pane_a_h, map_a) : std::vector<std::uint8_t>{};
    const auto img_b_z = ready_ ? render_pane_rgb(L.pane_b_w, L.pane_b_h, map_b) : std::vector<std::uint8_t>{};

    std::ostringstream cs;
    cs.imbue(std::locale::classic());
    cs << std::fixed << std::setprecision(3);

    auto set_fill = [&](std::uint32_t rgb) {
        cs << (((rgb >> 16) & 0xFFu) / 255.0) << " "
           << (((rgb >> 8) & 0xFFu) / 255.0) << " "
           << ((rgb & 0xFFu) / 255.0) << " rg\n";
    };
    auto set_stroke = [&](std::uint32_t rgb) {
        cs << (((rgb >> 16) & 0xFFu) / 255.0) << " "
           << (((rgb >> 8) & 0xFFu) / 255.0) << " "
           << ((rgb & 0xFFu) / 255.0) << " RG\n";
    };
    auto rect_fill = [&](double x, double y, double w, double h, std::uint32_t rgb) {
        set_fill(rgb);
        cs << px_x(x) << " " << px_y(y + h) << " " << (w * s) << " " << (h * s) << " re f\n";
    };
    auto rect_stroke = [&](double x, double y, double w, double h, double lw, std::uint32_t rgb) {
        set_stroke(rgb);
        cs << (lw * s) << " w " << px_x(x) << " " << px_y(y + h) << " " << (w * s) << " " << (h * s) << " re S\n";
    };
    auto draw_text_pdf = [&](double x, double y_base, std::string_view text, double size_px,
                             bool bold, std::uint32_t rgb) {
        set_fill(rgb);
        cs << "BT " << (bold ? "/F2 " : "/F1 ") << (size_px * s) << " Tf "
           << px_x(x) << " " << px_y(y_base) << " Td (" << pdf_escape(text) << ") Tj ET\n";
    };

    // White card background + header
    rect_fill(0, 0, L.w, L.h, 0xFFFFFF);
    rect_fill(0, 0, L.w, L.header_h, 0xF4F7FA);
    rect_stroke(0, 0, L.w, L.h, 1.0, 0xD0D7DE);
    draw_text_pdf(L.pad, L.header_h * 0.5 - 2, config_.title, 22.0, true, 0x111827);
    std::string sub = std::string(thermal_figure_mode_name(config_.mode)) + " - " +
                      fmt_compact(bracket_.assumptions.ambient_c) + " °C ambient";
    if (bracket_.assumptions.load_current_a > 0.0) {
        sub += " - " + fmt_compact(bracket_.assumptions.load_current_a) + " A";
    }
    draw_text_pdf(L.pad, L.header_h - 10, sub, 13.0, false, 0x4B5563);

    const std::string prov = has_measured_values()
                                 ? "SIMULATED + BENCH READINGS"
                                 : "SIMULATED (UNVALIDATED)";
    rect_fill(L.w - L.pad - 250, L.header_h * 0.5 - 14, 250, 28,
              has_measured_values() ? 0x1E3A5F : 0x7C2D12);
    draw_text_pdf(L.w - L.pad - 238, L.header_h * 0.5 + 4, prov, 11.5, true, 0xFFFFFF);

    draw_text_pdf(L.pane_a_x, L.pane_a_y - 8, "(a) Top view", 16.0, true, 0x111827);
    draw_text_pdf(L.pane_b_x, L.pane_b_y - 8, "(b) PCB view", 16.0, true, 0x111827);

    // Embed lossless raster panes
    if (ready_) {
        cs << "q " << (L.pane_a_w * s) << " 0 0 " << (L.pane_a_h * s) << " "
           << px_x(L.pane_a_x) << " " << px_y(L.pane_a_y + L.pane_a_h) << " cm /ImA Do Q\n";
        cs << "q " << (L.pane_b_w * s) << " 0 0 " << (L.pane_b_h * s) << " "
           << px_x(L.pane_b_x) << " " << px_y(L.pane_b_y + L.pane_b_h) << " cm /ImB Do Q\n";

        // Crisp vector ROI zoom box in Pane (a)
        rect_stroke(L.pane_a_x + roi_a.x0, L.pane_a_y + roi_a.y0,
                    roi_a.x1 - roi_a.x0, roi_a.y1 - roi_a.y0, 5.0, 0xFFFFFF);
        rect_stroke(L.pane_a_x + roi_a.x0, L.pane_a_y + roi_a.y0,
                    roi_a.x1 - roi_a.x0, roi_a.y1 - roi_a.y0, 2.8, 0x000000);

        // Crisp vector leader lines, crosshair & callout pill badges in Pane (b)
        for (const auto& b : badges) {
            for (std::size_t i = 0; i + 1 < b.leader_pts_px.size(); ++i) {
                const Vec2 p0 = b.leader_pts_px[i];
                const Vec2 p1 = b.leader_pts_px[i + 1];
                set_stroke(0x0B0F17);
                cs << (3.6 * s) << " w " << px_x(L.pane_b_x + p0.x) << " " << px_y(L.pane_b_y + p0.y)
                   << " m " << px_x(L.pane_b_x + p1.x) << " " << px_y(L.pane_b_y + p1.y) << " l S\n";
                set_stroke(0xFFFFFF);
                cs << (1.6 * s) << " w " << px_x(L.pane_b_x + p0.x) << " " << px_y(L.pane_b_y + p0.y)
                   << " m " << px_x(L.pane_b_x + p1.x) << " " << px_y(L.pane_b_y + p1.y) << " l S\n";
            }
            const double ax = L.pane_b_x + b.anchor_px.x;
            const double ay = L.pane_b_y + b.anchor_px.y;
            if (b.is_peak_hotspot) {
                set_stroke(0xFFFFFF);
                cs << (1.8 * s) << " w "
                   << px_x(ax - 12) << " " << px_y(ay) << " m " << px_x(ax + 12) << " " << px_y(ay) << " l S\n"
                   << px_x(ax) << " " << px_y(ay - 12) << " m " << px_x(ax) << " " << px_y(ay + 12) << " l S\n";
                rect_stroke(ax - 7, ay - 7, 14, 14, 1.8, 0xFFFFFF);
            } else {
                rect_fill(ax - 4, ay - 4, 8, 8, 0xFFFFFF);
                rect_fill(ax - 2.2, ay - 2.2, 4.4, 4.4, 0x111827);
            }
            const Box& br = b.badge_rect_px;
            rect_fill(L.pane_b_x + br.x0, L.pane_b_y + br.y0, br.x1 - br.x0, br.y1 - br.y0, 0x141B26);
            rect_stroke(L.pane_b_x + br.x0, L.pane_b_y + br.y0, br.x1 - br.x0, br.y1 - br.y0, 1.5, 0xFFFFFF);
            draw_text_pdf(L.pane_b_x + br.x0 + 8, L.pane_b_y + 0.5 * (br.y0 + br.y1) + 4.5,
                          b.text, 13.5, true, 0xFFFFFF);
        }
    }

    rect_stroke(L.pane_a_x, L.pane_a_y, L.pane_a_w, L.pane_a_h, 1.5, 0x334155);
    rect_stroke(L.pane_b_x, L.pane_b_y, L.pane_b_w, L.pane_b_h, 1.5, 0x334155);

    // Vector colorbar strips
    constexpr int kCbarStrips = 64;
    const double strip_w = static_cast<double>(L.cbar_w) / static_cast<double>(kCbarStrips);
    for (int i = 0; i < kCbarStrips; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kCbarStrips - 1);
        rect_fill(L.cbar_x + i * strip_w, L.cbar_y, strip_w + 0.5, L.cbar_h,
                  sample_thermal_colormap(config_.colormap, t));
    }
    rect_stroke(L.cbar_x, L.cbar_y, L.cbar_w, L.cbar_h, 1.0, 0x334155);
    const auto stops = colorbar_stops();
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const double tx = L.cbar_x + static_cast<double>(i) * 0.25 * L.cbar_w;
        const double lx = (i == 0) ? tx : ((i + 1 == stops.size()) ? (tx - 48.0) : (tx - 20.0));
        draw_text_pdf(lx, L.cbar_y + L.cbar_h + 18, stops[i].label, 12.0, false, 0x1F2937);
    }

    // Vector table
    const auto rows = table_rows();
    const bool show_meas = has_measured_values();
    const int hdr_h = 30;
    const int row_h = 28;
    const int col1_w = show_meas ? static_cast<int>(L.table_w * 0.48) : static_cast<int>(L.table_w * 0.60);
    const int col2_w = show_meas ? static_cast<int>(L.table_w * 0.30) : (L.table_w - col1_w);
    rect_fill(L.table_x, L.table_y, L.table_w, hdr_h, 0x1E293B);
    draw_text_pdf(L.table_x + 10, L.table_y + 20, "Component / Probe", 13.0, true, 0xFFFFFF);
    draw_text_pdf(L.table_x + col1_w + 8, L.table_y + 20, "Simulated", 13.0, true, 0xFFFFFF);
    if (show_meas) {
        draw_text_pdf(L.table_x + col1_w + col2_w + 8, L.table_y + 20, "Measured", 13.0, true, 0xFFFFFF);
    }
    int cur_y = L.table_y + hdr_h;
    const int max_ty = L.table_y + L.table_h - 24;
    for (std::size_t i = 0; i < rows.size() && cur_y + row_h <= max_ty; ++i) {
        const auto& r = rows[i];
        rect_fill(L.table_x, cur_y, L.table_w, row_h, (i % 2 == 0) ? 0xFFFFFF : 0xF8FAFC);
        const std::string name_col = r.role.empty() ? r.label : (r.label + " (" + r.role + ")");
        draw_text_pdf(L.table_x + 10, cur_y + 19, name_col, 12.5, false, 0x111827);
        draw_text_pdf(L.table_x + col1_w + 8, cur_y + 19, r.simulated_range_text, 12.5, false, 0x1F2937);
        if (show_meas) {
            draw_text_pdf(L.table_x + col1_w + col2_w + 8, cur_y + 19,
                          r.measured_text.empty() ? "--" : r.measured_text, 12.5, true, 0x0F766E);
        }
        cur_y += row_h;
    }
    rect_stroke(L.table_x, L.table_y, L.table_w, cur_y - L.table_y, 1.0, 0xCBD5E1);
    draw_text_pdf(L.table_x, cur_y + 16, "Note: " + disclaimer_text(), 11.0, false, 0x64748B);

    // Caption bar
    rect_fill(0, L.caption_y - 4, L.w, L.h - L.caption_y + 4, 0xF8FAFC);
    const auto cap_lines = wrap_lines(caption_text(), static_cast<std::size_t>(std::max(60, (L.w - 2 * L.pad) / 7)));
    for (std::size_t i = 0; i < cap_lines.size() && i < 4; ++i) {
        draw_text_pdf(L.pad, L.caption_y + 14 + static_cast<int>(i) * 16, cap_lines[i], 11.5, false, 0x334155);
    }

    const std::string content_stream = cs.str();

    // Assemble deterministic PDF 1.4 container.
    std::string pdf = "%PDF-1.4\n%\xe2\xe3\xcf\xd3\n";
    std::vector<std::size_t> offsets;
    auto add_obj = [&](const std::string& body) -> std::size_t {
        offsets.push_back(pdf.size());
        const std::size_t id = offsets.size();
        pdf += std::to_string(id) + " 0 obj\n" + body + "\nendobj\n";
        return id;
    };

    // Reserve IDs: 1=Catalog, 2=Pages, 3=Helvetica, 4=Helvetica-Bold, 5=Page, 6=Contents, [7=ImA, 8=ImB]
    add_obj("<< /Type /Catalog /Pages 2 0 R >>");
    add_obj("<< /Type /Pages /Count 1 /Kids [5 0 R] >>");
    add_obj("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");
    add_obj("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>");

    std::ostringstream page_dict;
    page_dict.imbue(std::locale::classic());
    page_dict << std::fixed << std::setprecision(2)
              << "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " << pw_pt << " " << ph_pt
              << "] /Resources << /Font << /F1 3 0 R /F2 4 0 R >>";
    if (ready_) {
        page_dict << " /XObject << /ImA 7 0 R /ImB 8 0 R >>";
    }
    page_dict << " >> /Contents 6 0 R >>";
    add_obj(page_dict.str());

    add_obj("<< /Length " + std::to_string(content_stream.size()) + " >>\nstream\n" +
            content_stream + "endstream");

    if (ready_) {
        auto add_img = [&](int iw, int ih, const std::vector<std::uint8_t>& zbytes) {
            std::string body = "<< /Type /XObject /Subtype /Image /Width " + std::to_string(iw) +
                               " /Height " + std::to_string(ih) +
                               " /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /FlateDecode /Length " +
                               std::to_string(zbytes.size()) + " >>\nstream\n";
            body.append(reinterpret_cast<const char*>(zbytes.data()), zbytes.size());
            body += "\nendstream";
            add_obj(body);
        };
        add_img(L.pane_a_w, L.pane_a_h, img_a_z);
        add_img(L.pane_b_w, L.pane_b_h, img_b_z);
    }

    const std::size_t xref_pos = pdf.size();
    const std::size_t count = offsets.size() + 1;
    pdf += "xref\n0 " + std::to_string(count) + "\n0000000000 65535 f \n";
    for (std::size_t off : offsets) {
        const std::string s_off = std::to_string(off);
        pdf += std::string(10 - std::min<std::size_t>(10, s_off.size()), '0') + s_off + " 00000 n \n";
    }
    pdf += "trailer\n<< /Size " + std::to_string(count) + " /Root 1 0 R >>\nstartxref\n" +
           std::to_string(xref_pos) + "\n%%EOF\n";
    return pdf;
}

bool ThermalFigureComposer::export_pdf(const std::string& path, std::string& error,
                                       int width_px, int height_px) const {
    if (!ready_) {
        error = error_.empty() ? "Thermal figure composer is not loaded" : error_;
        return false;
    }
    const fs::path p(path);
    if (inspect::locked(p)) {
        error = inspect::refusal;
        return false;
    }
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    const std::string bytes = export_pdf_bytes(width_px, height_px);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot open PDF output path '" + path + "'";
        return false;
    }
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out.good()) {
        error = "failed writing PDF file '" + path + "'";
        return false;
    }
    return true;
}

bool ThermalFigureComposer::export_by_extension(const std::string& path, std::string& error,
                                                int width_px, int height_px) const {
    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".svg") return export_svg_file(path, error, width_px, height_px);
    if (ext == ".png") return export_png(path, error, width_px, height_px);
    if (ext == ".pdf") return export_pdf(path, error, width_px, height_px);
    error = "unsupported thermal figure output extension '" + ext + "' (use .svg, .png, or .pdf)";
    return false;
}

}  // namespace kr
