// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/easyeda_reader.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "strict_json.hpp"

namespace kr {
namespace {

using F = InputFact;
using Op = InputOperation;
using S = InputState;
using detail::JsonValue;
using detail::StrictJsonParser;

constexpr double kPi = 3.14159265358979323846;

std::string trim_ascii(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) out.push_back(static_cast<char>(std::toupper(c)));
    return out;
}

std::vector<std::string_view> split_char(std::string_view sv, char delim) {
    std::vector<std::string_view> out;
    std::size_t pos = 0;
    while (pos <= sv.size()) {
        const std::size_t next = sv.find(delim, pos);
        if (next == std::string_view::npos) {
            out.push_back(sv.substr(pos));
            break;
        }
        out.push_back(sv.substr(pos, next - pos));
        pos = next + 1;
    }
    return out;
}

std::vector<std::string_view> split_str(std::string_view sv, std::string_view delim) {
    std::vector<std::string_view> out;
    std::size_t pos = 0;
    while (pos <= sv.size()) {
        const std::size_t next = sv.find(delim, pos);
        if (next == std::string_view::npos) {
            out.push_back(sv.substr(pos));
            break;
        }
        out.push_back(sv.substr(pos, next - pos));
        pos = next + delim.size();
    }
    return out;
}

bool parse_double(std::string_view sv, double& out) {
    const std::string s = trim_ascii(sv);
    if (s.empty()) return false;
    double v = 0.0;
    const auto res = kr::from_chars_double(s.data(), s.data() + s.size(), v, std::chars_format::general);
    if (res.ec != std::errc{} || res.ptr != s.data() + s.size() || !std::isfinite(v)) return false;
    out = (v == 0.0) ? 0.0 : v;
    return true;
}

bool parse_int(std::string_view sv, int& out) {
    const std::string s = trim_ascii(sv);
    if (s.empty()) return false;
    int v = 0;
    const auto res = std::from_chars(s.data(), s.data() + s.size(), v);
    if (res.ec != std::errc{} || res.ptr != s.data() + s.size()) return false;
    out = v;
    return true;
}

bool parse_lock_flag(std::string_view sv) {
    const std::string lo = to_lower_ascii(trim_ascii(sv));
    return lo == "1" || lo == "true" || lo == "yes" || lo == "locked";
}

bool valid_coord_um(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) &&
           valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y));
}

bool valid_positive_um(double v) { return std::isfinite(v) && v > 0.0 && valid_length_um(v); }
bool valid_nonneg_um(double v) { return std::isfinite(v) && v >= 0.0 && valid_length_um(v); }

std::string preview_record(std::string_view raw) {
    constexpr std::size_t kMaxLen = 96;
    if (raw.size() <= kMaxLen) return std::string(raw);
    return std::string(raw.substr(0, kMaxLen)) + "...";
}

std::string json_escape(std::string_view sv) {
    std::string out = "\"";
    for (unsigned char ch : sv) {
        if (ch == '"') out += "\\\"";
        else if (ch == '\\') out += "\\\\";
        else if (ch == '\n') out += "\\n";
        else if (ch == '\r') out += "\\r";
        else if (ch == '\t') out += "\\t";
        else if (ch < 0x20u) {
            char hex[8];
            std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(ch));
            out += hex;
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    out.push_back('"');
    return out;
}

std::string fmt_num(double v) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(12) << v;
    return os.str();
}

std::string canonical_easyeda_layer_name(int id, std::string_view source_name) {
    switch (id) {
        case 1: return "F.Cu";
        case 2: return "B.Cu";
        case 3: return "F.SilkS";
        case 4: return "B.SilkS";
        case 5: return "F.Paste";
        case 6: return "B.Paste";
        case 7: return "F.Mask";
        case 8: return "B.Mask";
        case 9: return "Ratlines";
        case 10: return "Edge.Cuts";
        case 11: return "Multi-Layer";
        case 12: return "Document";
        case 13: return "F.Fab";
        case 14: return "B.Fab";
        case 15: return "Mechanical";
        default: break;
    }
    if (id >= 21 && id <= 52) {
        return "In" + std::to_string(id - 20) + ".Cu";
    }
    return std::string(source_name);
}

bool is_copper_layer_id(int id) {
    return id == 1 || id == 2 || (id >= 21 && id <= 52);
}

bool is_known_non_copper_layer_id(int id) {
    return (id >= 3 && id <= 15) || (id >= 99 && id <= 101);
}

// Parse backtick-separated key`value`key`value pairs from a LIB attribute string.
std::map<std::string, std::string> parse_lib_attributes(std::string_view raw) {
    std::map<std::string, std::string> out;
    if (raw.empty()) return out;
    const auto parts = split_char(raw, '`');
    for (std::size_t i = 0; i + 1 < parts.size(); i += 2) {
        const std::string key = trim_ascii(parts[i]);
        const std::string val = trim_ascii(parts[i + 1]);
        if (!key.empty()) out[key] = val;
    }
    return out;
}

bool looks_like_remote_url(std::string_view s) {
    const std::string lo = to_lower_ascii(trim_ascii(s));
    return lo.rfind("http://", 0) == 0 || lo.rfind("https://", 0) == 0 ||
           lo.find("easyeda.com/") != std::string::npos ||
           lo.find("oshwlab.com/") != std::string::npos ||
           lo.find("lcsc.com/") != std::string::npos;
}

// Parse space- or comma-separated coordinate pairs "x0 y0 x1 y1 ...".
bool parse_point_list_raw(std::string_view text, std::vector<Vec2>& out) {
    out.clear();
    std::vector<double> nums;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (std::isspace(static_cast<unsigned char>(text[i])) || text[i] == ',')) ++i;
        if (i >= text.size()) break;
        std::size_t j = i;
        while (j < text.size() && !std::isspace(static_cast<unsigned char>(text[j])) && text[j] != ',') ++j;
        double v = 0.0;
        if (!parse_double(text.substr(i, j - i), v)) return false;
        nums.push_back(v);
        i = j;
    }
    if (nums.size() < 2 || (nums.size() % 2u) != 0u) return false;
    out.reserve(nums.size() / 2u);
    for (std::size_t k = 0; k < nums.size(); k += 2) {
        out.push_back({nums[k], nums[k + 1]});
    }
    return true;
}

// W3C SVG 1.1 Appendix F.6.5 endpoint-to-center arc conversion in canvas (Y-down) coordinates.
struct SvgArcSample {
    Vec2 start_raw{};
    Vec2 end_raw{};
    Vec2 center_raw{};
    double radius_raw = 0.0;
    std::vector<Vec2> pts_raw;
};

bool discretize_svg_arc_raw(Vec2 p1, double rx_in, double ry_in, double x_rot_deg,
                            bool large_arc, bool sweep, Vec2 p2,
                            SvgArcSample& out, InputBudget& budget) {
    out = {};
    out.start_raw = p1;
    out.end_raw = p2;
    if (norm(p2 - p1) <= 1e-12) return false;

    double rx = std::abs(rx_in);
    double ry = std::abs(ry_in);
    if (!(rx > 1e-12) || !(ry > 1e-12)) {
        out.pts_raw = {p1, p2};
        return true;
    }

    const double phi = x_rot_deg * kPi / 180.0;
    const double cos_phi = std::cos(phi);
    const double sin_phi = std::sin(phi);

    const double dx2 = (p1.x - p2.x) * 0.5;
    const double dy2 = (p1.y - p2.y) * 0.5;
    const double x1p = cos_phi * dx2 + sin_phi * dy2;
    const double y1p = -sin_phi * dx2 + cos_phi * dy2;

    const double rx2_0 = rx * rx;
    const double ry2_0 = ry * ry;
    const double x1p2 = x1p * x1p;
    const double y1p2 = y1p * y1p;

    const double lambda = x1p2 / rx2_0 + y1p2 / ry2_0;
    if (lambda > 1.0) {
        const double s = std::sqrt(lambda);
        rx *= s;
        ry *= s;
    }

    const double rx2 = rx * rx;
    const double ry2 = ry * ry;
    const double num = std::max(0.0, rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2);
    const double den = rx2 * y1p2 + ry2 * x1p2;
    const double coef = (den > 1e-30) ? std::sqrt(num / den) * (large_arc == sweep ? -1.0 : 1.0) : 0.0;
    const double cxp = coef * (rx * y1p / ry);
    const double cyp = coef * (-ry * x1p / rx);

    const double cx = cos_phi * cxp - sin_phi * cyp + (p1.x + p2.x) * 0.5;
    const double cy = sin_phi * cxp + cos_phi * cyp + (p1.y + p2.y) * 0.5;

    auto vec_angle = [](double ux, double uy, double vx, double vy) -> double {
        const double d = ux * vx + uy * vy;
        const double l = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
        if (!(l > 1e-30)) return 0.0;
        double ang = std::acos(std::clamp(d / l, -1.0, 1.0));
        if (ux * vy - uy * vx < 0.0) ang = -ang;
        return ang;
    };

    const double ux = (x1p - cxp) / rx;
    const double uy = (y1p - cyp) / ry;
    const double vx = (-x1p - cxp) / rx;
    const double vy = (-y1p - cyp) / ry;

    const double theta1 = vec_angle(1.0, 0.0, ux, uy);
    double dtheta = vec_angle(ux, uy, vx, vy);
    if (!sweep && dtheta > 0.0) dtheta -= 2.0 * kPi;
    else if (sweep && dtheta < 0.0) dtheta += 2.0 * kPi;

    const double r_max_um = std::max(rx, ry) * kEasyEdaUnitUm;
    const int steps = arc_chord_count(r_max_um, std::abs(dtheta), kArcChordErrorUm, 4);
    budget.expand(static_cast<std::size_t>(steps) + 1u, 1u);

    out.center_raw = {cx, cy};
    out.radius_raw = 0.5 * (rx + ry);
    out.pts_raw.reserve(static_cast<std::size_t>(steps) + 1u);
    out.pts_raw.push_back(p1);
    for (int i = 1; i < steps; ++i) {
        const double t = theta1 + dtheta * (static_cast<double>(i) / static_cast<double>(steps));
        const double ex = rx * std::cos(t);
        const double ey = ry * std::sin(t);
        out.pts_raw.push_back({cos_phi * ex - sin_phi * ey + cx, sin_phi * ex + cos_phi * ey + cy});
    }
    out.pts_raw.push_back(p2);
    return true;
}

// Parse an SVG path containing M/m/L/l/H/h/V/v/A/a/Z/z (or a plain coordinate list)
// into one or more polylines in raw canvas units.
bool parse_svg_path_raw(std::string_view path, std::vector<std::vector<Vec2>>& loops_out, InputBudget& budget) {
    loops_out.clear();
    const std::string trimmed = trim_ascii(path);
    if (trimmed.empty()) return false;

    // Plain numeric point list fallback (no SVG command letters).
    bool has_alpha = false;
    for (char c : trimmed) {
        if (std::isalpha(static_cast<unsigned char>(c)) && c != 'e' && c != 'E') {
            has_alpha = true;
            break;
        }
    }
    if (!has_alpha) {
        std::vector<Vec2> pts;
        if (!parse_point_list_raw(trimmed, pts)) return false;
        budget.expand(pts.size(), 1u);
        loops_out.push_back(std::move(pts));
        return true;
    }

    std::size_t i = 0;
    const std::size_t n = trimmed.size();
    auto skip_sep = [&]() {
        while (i < n && (std::isspace(static_cast<unsigned char>(trimmed[i])) || trimmed[i] == ',')) ++i;
    };
    auto next_is_number = [&]() -> bool {
        skip_sep();
        if (i >= n) return false;
        const char c = trimmed[i];
        return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.';
    };
    auto read_num = [&](double& val) -> bool {
        skip_sep();
        if (i >= n) return false;
        std::size_t start = i;
        if (trimmed[i] == '+' || trimmed[i] == '-') ++i;
        bool has_digits = false;
        while (i < n && trimmed[i] >= '0' && trimmed[i] <= '9') {
            has_digits = true;
            ++i;
        }
        if (i < n && trimmed[i] == '.') {
            ++i;
            while (i < n && trimmed[i] >= '0' && trimmed[i] <= '9') {
                has_digits = true;
                ++i;
            }
        }
        if (!has_digits) return false;
        if (i < n && (trimmed[i] == 'e' || trimmed[i] == 'E')) {
            std::size_t epos = i + 1;
            if (epos < n && (trimmed[epos] == '+' || trimmed[epos] == '-')) ++epos;
            std::size_t dstart = epos;
            while (epos < n && trimmed[epos] >= '0' && trimmed[epos] <= '9') ++epos;
            if (epos > dstart) i = epos;
        }
        return parse_double(std::string_view(trimmed).substr(start, i - start), val);
    };

    char cmd = 0;
    Vec2 cur{0.0, 0.0};
    Vec2 start_pt{0.0, 0.0};
    std::vector<Vec2> current_loop;

    auto flush_loop = [&]() {
        if (!current_loop.empty()) {
            if (current_loop.size() >= 2 && norm(current_loop.front() - current_loop.back()) <= 1e-9) {
                current_loop.pop_back();
            }
            if (!current_loop.empty()) loops_out.push_back(std::move(current_loop));
            current_loop.clear();
        }
    };

    while (true) {
        skip_sep();
        if (i >= n) break;
        if (std::isalpha(static_cast<unsigned char>(trimmed[i]))) {
            cmd = trimmed[i++];
        } else if (cmd == 0) {
            return false;
        }

        switch (cmd) {
            case 'M':
            case 'm': {
                double x = 0.0, y = 0.0;
                if (!read_num(x) || !read_num(y)) return false;
                flush_loop();
                if (cmd == 'm') {
                    cur.x += x;
                    cur.y += y;
                } else {
                    cur = {x, y};
                }
                start_pt = cur;
                budget.expand(1u, 1u);
                current_loop.push_back(cur);
                cmd = (cmd == 'm') ? 'l' : 'L';
                break;
            }
            case 'L':
            case 'l': {
                double x = 0.0, y = 0.0;
                if (!read_num(x) || !read_num(y)) return false;
                if (cmd == 'l') {
                    cur.x += x;
                    cur.y += y;
                } else {
                    cur = {x, y};
                }
                budget.expand(1u, 1u);
                current_loop.push_back(cur);
                break;
            }
            case 'H':
            case 'h': {
                double x = 0.0;
                if (!read_num(x)) return false;
                cur.x = (cmd == 'h') ? (cur.x + x) : x;
                budget.expand(1u, 1u);
                current_loop.push_back(cur);
                break;
            }
            case 'V':
            case 'v': {
                double y = 0.0;
                if (!read_num(y)) return false;
                cur.y = (cmd == 'v') ? (cur.y + y) : y;
                budget.expand(1u, 1u);
                current_loop.push_back(cur);
                break;
            }
            case 'A':
            case 'a': {
                double rx = 0.0, ry = 0.0, rot = 0.0, la = 0.0, sw = 0.0, ex = 0.0, ey = 0.0;
                if (!read_num(rx) || !read_num(ry) || !read_num(rot) || !read_num(la) ||
                    !read_num(sw) || !read_num(ex) || !read_num(ey)) {
                    return false;
                }
                const Vec2 target = (cmd == 'a') ? Vec2{cur.x + ex, cur.y + ey} : Vec2{ex, ey};
                SvgArcSample sample;
                if (!discretize_svg_arc_raw(cur, rx, ry, rot, la != 0.0, sw != 0.0, target, sample, budget)) {
                    return false;
                }
                for (std::size_t k = 1; k < sample.pts_raw.size(); ++k) {
                    current_loop.push_back(sample.pts_raw[k]);
                }
                cur = target;
                break;
            }
            case 'Z':
            case 'z': {
                cur = start_pt;
                flush_loop();
                cmd = 0;
                break;
            }
            default:
                return false;
        }
        if (cmd != 0 && !next_is_number()) cmd = 0;
    }
    flush_loop();
    return !loops_out.empty();
}

// Parse a single SVG arc string "M x0 y0 A rx ry rot largeArc sweep x1 y1".
bool parse_easyeda_arc_svg(std::string_view svg_path, SvgArcSample& out, InputBudget& budget) {
    const std::string trimmed = trim_ascii(svg_path);
    std::size_t i = 0;
    const std::size_t n = trimmed.size();
    auto skip = [&]() {
        while (i < n && (std::isspace(static_cast<unsigned char>(trimmed[i])) || trimmed[i] == ',')) ++i;
    };
    auto read_num = [&](double& val) -> bool {
        skip();
        if (i >= n) return false;
        std::size_t s = i;
        if (trimmed[i] == '+' || trimmed[i] == '-') ++i;
        bool dig = false;
        while (i < n && trimmed[i] >= '0' && trimmed[i] <= '9') {
            dig = true;
            ++i;
        }
        if (i < n && trimmed[i] == '.') {
            ++i;
            while (i < n && trimmed[i] >= '0' && trimmed[i] <= '9') {
                dig = true;
                ++i;
            }
        }
        if (!dig) return false;
        if (i < n && (trimmed[i] == 'e' || trimmed[i] == 'E')) {
            std::size_t epos = i + 1;
            if (epos < n && (trimmed[epos] == '+' || trimmed[epos] == '-')) ++epos;
            std::size_t d0 = epos;
            while (epos < n && trimmed[epos] >= '0' && trimmed[epos] <= '9') ++epos;
            if (epos > d0) i = epos;
        }
        return parse_double(std::string_view(trimmed).substr(s, i - s), val);
    };

    skip();
    if (i >= n || (trimmed[i] != 'M' && trimmed[i] != 'm')) return false;
    ++i;
    double x0 = 0.0, y0 = 0.0;
    if (!read_num(x0) || !read_num(y0)) return false;
    skip();
    if (i >= n || (trimmed[i] != 'A' && trimmed[i] != 'a')) return false;
    const bool rel = (trimmed[i] == 'a');
    ++i;
    double rx = 0.0, ry = 0.0, rot = 0.0, la = 0.0, sw = 0.0, x1 = 0.0, y1 = 0.0;
    if (!read_num(rx) || !read_num(ry) || !read_num(rot) || !read_num(la) ||
        !read_num(sw) || !read_num(x1) || !read_num(y1)) {
        return false;
    }
    const Vec2 p1{x0, y0};
    const Vec2 p2 = rel ? Vec2{x0 + x1, y0 + y1} : Vec2{x1, y1};
    return discretize_svg_arc_raw(p1, rx, ry, rot, la != 0.0, sw != 0.0, p2, out, budget);
}

double polygon_area_abs(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double area2 = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2 a = poly[i];
        const Vec2 b = poly[(i + 1) % poly.size()];
        area2 += a.x * b.y - b.x * a.y;
    }
    return 0.5 * std::abs(area2);
}

Box polygon_bbox(const std::vector<Vec2>& poly) {
    Box bb;
    for (const Vec2& p : poly) bb.add(p);
    return bb;
}

bool boxes_overlap(const Box& a, const Box& b) {
    if (a.empty() || b.empty()) return false;
    return a.x0 <= b.x1 && a.x1 >= b.x0 && a.y0 <= b.y1 && a.y1 >= b.y0;
}

// Parse an EasyEDA rule dimension value (either JSON number in rule_unit or string with unit suffix).
bool parse_rule_length_um(const JsonValue& val, double default_unit_um, double& out_um) {
    if (val.kind == JsonValue::Kind::Number) {
        const double um = val.num_val * default_unit_um;
        if (!valid_positive_um(um)) return false;
        out_um = um;
        return true;
    }
    if (val.kind == JsonValue::Kind::String) {
        const std::string s = trim_ascii(val.str_val);
        if (s.empty()) return false;
        std::size_t pos = 0;
        if (s[pos] == '+' || s[pos] == '-') ++pos;
        bool dig = false;
        while (pos < s.size() && ((s[pos] >= '0' && s[pos] <= '9') || s[pos] == '.')) {
            if (s[pos] != '.') dig = true;
            ++pos;
        }
        if (!dig) return false;
        double num = 0.0;
        if (!parse_double(std::string_view(s).substr(0, pos), num)) return false;
        const std::string unit = to_lower_ascii(trim_ascii(std::string_view(s).substr(pos)));
        double scale = default_unit_um;
        if (unit.empty()) scale = default_unit_um;
        else if (unit == "mm") scale = 1000.0;
        else if (unit == "mil") scale = 25.4;
        else if (unit == "um") scale = 1.0;
        else if (unit == "in" || unit == "inch") scale = 25400.0;
        else if (unit == "10mil") scale = kEasyEdaUnitUm;
        else return false;
        const double um = num * scale;
        if (!valid_positive_um(um)) return false;
        out_um = um;
        return true;
    }
    return false;
}

Shape make_pad_copper_shape(const EasyEdaPad& pad) {
    if (pad.shape == EasyEdaPadShape::Polygon && pad.polygon_um.size() >= 3) {
        return Shape::polygon(pad.polygon_um);
    }
    const double hx = pad.width_um * 0.5;
    const double hy = pad.height_um * 0.5;
    const Transform tf{pad.pos_um, pad.rotation_deg, false};
    if (pad.shape == EasyEdaPadShape::Rect) {
        return tf.apply(Shape::rect(-hx, -hy, hx, hy));
    }
    // Ellipse or Oval: circle if equal axes, else capsule along major axis.
    if (std::abs(hx - hy) <= 1e-6) {
        return Shape::circle(pad.pos_um, hx);
    }
    if (hx > hy) {
        const double span = hx - hy;
        return tf.apply(Shape::capsule({-span, 0.0}, {span, 0.0}, hy));
    }
    const double span = hy - hx;
    return tf.apply(Shape::capsule({0.0, -span}, {0.0, span}, hx));
}

Shape make_pad_hole_shape(const EasyEdaPad& pad) {
    if (pad.is_slot) {
        return Shape::capsule(pad.slot_start_um, pad.slot_end_um, pad.hole_radius_um);
    }
    return Shape::circle(pad.pos_um, pad.hole_radius_um);
}

std::string doc_type_to_string(const JsonValue& v) {
    if (v.kind == JsonValue::Kind::String) return trim_ascii(v.str_val);
    if (v.kind == JsonValue::Kind::Number && v.is_int) return std::to_string(v.int_val);
    if (v.kind == JsonValue::Kind::Number) return fmt_num(v.num_val);
    return {};
}

EasyEdaDocumentCheck classify_root_json(const JsonValue& root) {
    EasyEdaDocumentCheck check;
    if (root.kind != JsonValue::Kind::Object) {
        check.kind = EasyEdaDocumentKind::MalformedJson;
        check.reason = "Expected top-level JSON object for EasyEDA Standard PCB";
        return check;
    }
    const auto& obj = root.obj_val;

    // 1. Check EasyEDA Pro JSON signatures first so Pro documents are never misclassified.
    auto has_pro_key = [&](const char* k) { return obj.find(k) != obj.end(); };
    if (has_pro_key("epro") || has_pro_key("proVersion") || has_pro_key("epcb") ||
        has_pro_key("boards") || has_pro_key("projectUuid")) {
        check.kind = EasyEdaDocumentKind::ProProject;
        check.doc_type = "pro";
        check.reason = "Rejected EasyEDA Pro JSON document; only EasyEDA Standard PCB JSON (docType 3) is supported";
        return check;
    }
    if (auto it = obj.find("editor"); it != obj.end() && it->second.kind == JsonValue::Kind::String) {
        const std::string lo = to_lower_ascii(it->second.str_val);
        if (lo.find("pro") != std::string::npos) {
            check.kind = EasyEdaDocumentKind::ProProject;
            check.doc_type = "pro";
            check.editor_version = it->second.str_val;
            check.reason = "Rejected EasyEDA Pro document ('editor' names Pro); expected EasyEDA Standard PCB (docType 3)";
            return check;
        }
    }
    if (auto it = obj.find("doctype"); it != obj.end() && it->second.kind == JsonValue::Kind::String) {
        const std::string up = to_upper_ascii(trim_ascii(it->second.str_val));
        if (up == "PCB" || up == "PRO" || up == "EPRO" || up == "EPCB") {
            check.kind = EasyEdaDocumentKind::ProProject;
            check.doc_type = it->second.str_val;
            check.reason = "Rejected EasyEDA Pro document (doctype '" + it->second.str_val +
                           "'); expected EasyEDA Standard PCB (docType 3)";
            return check;
        }
        if (up == "SCH" || up == "SCHEMATIC") {
            check.kind = EasyEdaDocumentKind::Schematic;
            check.doc_type = it->second.str_val;
            check.reason = "Rejected schematic document (doctype '" + it->second.str_val +
                           "'); expected EasyEDA Standard PCB (docType 3)";
            return check;
        }
    }

    // 2. Inspect EasyEDA Standard `head` object.
    const auto head_it = obj.find("head");
    if (head_it != obj.end() && head_it->second.kind == JsonValue::Kind::Object) {
        const auto& head = head_it->second.obj_val;
        if (auto ev = head.find("editorVersion"); ev != head.end() && ev->second.kind == JsonValue::Kind::String) {
            check.editor_version = trim_ascii(ev->second.str_val);
        }
        if (auto dt = head.find("docType"); dt != head.end()) {
            check.doc_type = doc_type_to_string(dt->second);
        }
        if (!check.editor_version.empty() &&
            to_lower_ascii(check.editor_version).find("pro") != std::string::npos) {
            check.kind = EasyEdaDocumentKind::ProProject;
            check.reason = "Rejected EasyEDA Pro document (editorVersion '" + check.editor_version +
                           "'); expected EasyEDA Standard PCB (docType 3)";
            return check;
        }
        const std::string dt_up = to_upper_ascii(check.doc_type);
        if (dt_up == "PRO" || dt_up == "EPRO" || dt_up == "PCB" || dt_up == "EPCB") {
            check.kind = EasyEdaDocumentKind::ProProject;
            check.reason = "Rejected EasyEDA Pro document (docType '" + check.doc_type +
                           "'); expected EasyEDA Standard PCB (docType 3)";
            return check;
        }
        if (dt_up == "1" || dt_up == "2" || dt_up == "5" || dt_up == "SCH" || dt_up == "SCHEMATIC") {
            check.kind = EasyEdaDocumentKind::Schematic;
            check.reason = "Rejected EasyEDA schematic document (docType '" + check.doc_type +
                           "'); expected EasyEDA Standard PCB (docType 3)";
            return check;
        }
        if (dt_up == "4" || dt_up == "6") {
            check.kind = EasyEdaDocumentKind::FootprintLibrary;
            check.reason = "Rejected EasyEDA footprint/library document (docType '" + check.doc_type +
                           "'); expected full Standard PCB document (docType 3)";
            return check;
        }
        if (dt_up == "3") {
            check.kind = EasyEdaDocumentKind::StandardPcb;
            return check;
        }
    }

    // 3. Top-level schematic wrapper (EasyEDA multi-sheet schematic export).
    if (obj.find("schematics") != obj.end() || obj.find("sch") != obj.end()) {
        check.kind = EasyEdaDocumentKind::Schematic;
        check.doc_type = "schematics";
        check.reason = "Rejected EasyEDA schematic document; expected EasyEDA Standard PCB (docType 3)";
        return check;
    }

    check.kind = EasyEdaDocumentKind::Unknown;
    check.reason = "Unrecognized EasyEDA document type (missing or unsupported head.docType; expected '3')";
    return check;
}

EasyEdaInput make_refusal_result(std::string_view bytes, std::string source, EasyEdaDocumentCheck check,
                                 InputFact fact, InputState state, std::string message) {
    EasyEdaInput out;
    out.records.doc_check = std::move(check);
    out.records.diagnostics.push_back(message);

    InputFacts facts;
    facts.version = 1;
    facts.source = {std::move(source), input_sha256(bytes), "easyeda-std"};
    facts.unit = "mil";
    facts.precision_um = kEasyEdaPrecisionUm;
    facts.y_down = true;
    facts.states[fact] = state;
    facts.issues.push_back({fact, state, facts.source.name, std::move(message)});
    out.board.input = std::move(facts);
    return out;
}

// Assemble open polylines on layer 10 (BoardOutLine) into closed polygon loops.
void assemble_outline_loops(std::vector<std::vector<Vec2>>& open_chains,
                            std::vector<std::vector<Vec2>>& closed_loops,
                            bool& had_unclosed) {
    constexpr double kSnapUm = 1.0;
    had_unclosed = false;

    // Canonicalize segment orientation and sort chains so outline assembly is order-independent.
    auto pt_less = [](Vec2 a, Vec2 b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    };
    for (auto& ch : open_chains) {
        if (ch.size() >= 2 && pt_less(ch.back(), ch.front())) {
            std::reverse(ch.begin(), ch.end());
        }
    }
    std::sort(open_chains.begin(), open_chains.end(), [&](const auto& a, const auto& b) {
        if (a.empty() || b.empty()) return a.size() < b.size();
        return std::make_tuple(a.front().x, a.front().y, a.back().x, a.back().y, a.size()) <
               std::make_tuple(b.front().x, b.front().y, b.back().x, b.back().y, b.size());
    });

    std::vector<bool> used(open_chains.size(), false);
    for (std::size_t start_i = 0; start_i < open_chains.size(); ++start_i) {
        if (used[start_i] || open_chains[start_i].size() < 2) continue;
        used[start_i] = true;
        std::vector<Vec2> loop = open_chains[start_i];

        bool closed = (loop.size() >= 4 && norm(loop.front() - loop.back()) <= kSnapUm);
        while (!closed) {
            bool extended = false;
            const Vec2 tail = loop.back();
            for (std::size_t j = 0; j < open_chains.size(); ++j) {
                if (used[j] || open_chains[j].size() < 2) continue;
                const auto& cand = open_chains[j];
                if (norm(tail - cand.front()) <= kSnapUm) {
                    loop.insert(loop.end(), cand.begin() + 1, cand.end());
                    used[j] = true;
                    extended = true;
                    break;
                }
                if (norm(tail - cand.back()) <= kSnapUm) {
                    for (std::size_t k = cand.size() - 1; k-- > 0;) loop.push_back(cand[k]);
                    used[j] = true;
                    extended = true;
                    break;
                }
            }
            if (!extended) break;
            if (loop.size() >= 4 && norm(loop.front() - loop.back()) <= kSnapUm) {
                closed = true;
            }
        }

        if (closed) {
            if (norm(loop.front() - loop.back()) <= kSnapUm) loop.pop_back();
            if (loop.size() >= 3) {
                closed_loops.push_back(std::move(loop));
            } else {
                had_unclosed = true;
            }
        } else {
            had_unclosed = true;
        }
    }
}

}  // namespace

const char* easyeda_document_name(EasyEdaDocumentKind kind) {
    switch (kind) {
        case EasyEdaDocumentKind::StandardPcb: return "easyeda_standard_pcb";
        case EasyEdaDocumentKind::ProProject: return "easyeda_pro";
        case EasyEdaDocumentKind::Schematic: return "easyeda_schematic";
        case EasyEdaDocumentKind::FootprintLibrary: return "easyeda_footprint_library";
        case EasyEdaDocumentKind::Unknown: return "unknown";
        case EasyEdaDocumentKind::MalformedJson: return "malformed_json";
    }
    return "unknown";
}

EasyEdaDocumentCheck identify_easyeda_document(std::string_view bytes) {
    EasyEdaDocumentCheck check;
    if (bytes.empty()) {
        check.kind = EasyEdaDocumentKind::MalformedJson;
        check.reason = "Empty input; expected EasyEDA Standard PCB JSON (docType 3)";
        return check;
    }

    // EasyEDA Pro project archives (.epro) are ZIP containers starting with PK\x03\x04.
    if (bytes.size() >= 4 &&
        static_cast<unsigned char>(bytes[0]) == 0x50u &&
        static_cast<unsigned char>(bytes[1]) == 0x4Bu &&
        static_cast<unsigned char>(bytes[2]) == 0x03u &&
        static_cast<unsigned char>(bytes[3]) == 0x04u) {
        check.kind = EasyEdaDocumentKind::ProProject;
        check.doc_type = "epro_zip";
        check.reason = "Rejected EasyEDA Pro archive (.epro); only EasyEDA Standard PCB JSON (docType 3) is supported";
        return check;
    }

    std::string_view text = bytes;
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEFu &&
        static_cast<unsigned char>(text[1]) == 0xBBu &&
        static_cast<unsigned char>(text[2]) == 0xBFu) {
        text.remove_prefix(3);
    }

    JsonValue root;
    std::string err;
    if (!StrictJsonParser(text).parse(root, err)) {
        check.kind = EasyEdaDocumentKind::MalformedJson;
        check.reason = "Malformed JSON: " + err;
        return check;
    }

    return classify_root_json(root);
}

std::vector<InputPad> EasyEdaInput::reference_pads() const {
    std::vector<InputPad> out;
    out.reserve(records.pads.size());
    for (const auto& pad : records.pads) {
        InputPad ip;
        ip.component = pad.component;
        ip.number = pad.number;
        ip.net = pad.net;
        ip.source_id = pad.g_id;
        ip.x_um = pad.pos_src_um.x;
        ip.y_um = pad.pos_src_um.y;
        ip.layers = pad.copper_layers;
        out.push_back(std::move(ip));
    }
    std::sort(out.begin(), out.end());
    return out;
}

EasyEdaInput read_easyeda_input(std::string_view bytes, std::string source, InputBudget budget) {
    // 1. Charge input byte budget before parsing JSON.
    try {
        budget.member(bytes.size(), bytes.size());
    } catch (const std::exception& e) {
        EasyEdaDocumentCheck chk;
        chk.kind = EasyEdaDocumentKind::MalformedJson;
        chk.reason = e.what();
        return make_refusal_result(bytes, std::move(source), std::move(chk), F::Geometry, S::Unsupported, e.what());
    }

    // 2. Identify document type strictly before conversion.
    const EasyEdaDocumentCheck check = identify_easyeda_document(bytes);
    if (check.kind != EasyEdaDocumentKind::StandardPcb) {
        const S st = (check.kind == EasyEdaDocumentKind::MalformedJson) ? S::Unknown : S::Unsupported;
        return make_refusal_result(bytes, std::move(source), check, F::Geometry, st, check.reason);
    }

    // Strip UTF-8 BOM and parse strictly.
    std::string_view text = bytes;
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEFu &&
        static_cast<unsigned char>(text[1]) == 0xBBu &&
        static_cast<unsigned char>(text[2]) == 0xBFu) {
        text.remove_prefix(3);
    }
    JsonValue root;
    std::string parse_err;
    if (!StrictJsonParser(text).parse(root, parse_err)) {
        return make_refusal_result(bytes, std::move(source), check, F::Geometry, S::Unknown,
                                   "Malformed JSON: " + parse_err);
    }

    EasyEdaInput result;
    Board& board = result.board;
    EasyEdaBoard& rec = result.records;
    rec.doc_check = check;

    auto& facts = board.input.emplace();
    facts.version = 1;
    facts.source = {source, input_sha256(bytes), "easyeda-std"};
    facts.unit = "mil";
    facts.precision_um = kEasyEdaPrecisionUm;
    facts.y_down = true;

    board.name = source;
    board.resolution_unit = "um";
    board.resolution_value = 10.0;

    auto add_issue = [&](F fact, S state, std::string obj, std::string msg) {
        rec.diagnostics.push_back(obj + ": " + msg);
        facts.issues.push_back({fact, state, std::move(obj), std::move(msg)});
    };

    const auto& obj = root.obj_val;

    // 3. Extract head metadata (title, fallback origin).
    double head_x = 0.0, head_y = 0.0;
    bool has_head_origin = false;
    if (auto hit = obj.find("head"); hit != obj.end() && hit->second.kind == JsonValue::Kind::Object) {
        const auto& head = hit->second.obj_val;
        if (auto cp = head.find("c_para"); cp != head.end() && cp->second.kind == JsonValue::Kind::Object) {
            if (auto ti = cp->second.obj_val.find("name");
                ti != cp->second.obj_val.end() && ti->second.kind == JsonValue::Kind::String) {
                rec.title = trim_ascii(ti->second.str_val);
            }
        }
        auto hx = head.find("x");
        auto hy = head.find("y");
        if (hx != head.end() && hy != head.end() &&
            hx->second.kind == JsonValue::Kind::Number && hy->second.kind == JsonValue::Kind::Number) {
            head_x = hx->second.num_val;
            head_y = hy->second.num_val;
            has_head_origin = true;
        }
    }

    // 4. Parse canvas string for origin and display unit.
    bool canvas_ok = false;
    if (auto cit = obj.find("canvas"); cit != obj.end() && cit->second.kind == JsonValue::Kind::String) {
        const auto fields = split_char(cit->second.str_val, '~');
        if (!fields.empty() && fields[0] == "CA") {
            canvas_ok = true;
            if (fields.size() > 11) rec.display_unit = trim_ascii(fields[11]);
            double ox = 0.0, oy = 0.0;
            if (fields.size() > 17 && parse_double(fields[16], ox) && parse_double(fields[17], oy)) {
                rec.origin_raw = {ox, oy};
            } else if (has_head_origin) {
                rec.origin_raw = {head_x, head_y};
            }
        } else {
            add_issue(F::Units, S::Unknown, source, "Malformed EasyEDA 'canvas' string (expected 'CA~...')");
        }
    } else {
        add_issue(F::Units, S::Absent, source, "Missing required EasyEDA 'canvas' specification");
    }

    if (!canvas_ok) {
        facts.states[F::Units] = S::Absent;
    } else {
        facts.states[F::Units] = S::Supplied;
    }

    auto to_src_um = [&](double rx, double ry) -> Vec2 {
        return {(rx - rec.origin_raw.x) * kEasyEdaUnitUm, (ry - rec.origin_raw.y) * kEasyEdaUnitUm};
    };
    auto to_board_um = [&](Vec2 src) -> Vec2 {
        return {src.x, -src.y};
    };

    // 5. Parse layer definitions ("layers").
    std::map<int, std::size_t> layer_by_id;
    std::map<int, int> copper_idx_by_id;
    std::map<int, std::string> copper_name_by_id;

    if (auto lit = obj.find("layers"); lit != obj.end() && lit->second.kind == JsonValue::Kind::Array) {
        try {
            budget.expand(lit->second.arr_val.size(), 1u);
        } catch (const std::exception& e) {
            return make_refusal_result(bytes, source, check, F::Geometry, S::Unsupported, e.what());
        }
        std::vector<EasyEdaLayer> active_copper;
        for (const auto& lv : lit->second.arr_val) {
            if (lv.kind != JsonValue::Kind::String) continue;
            const auto f = split_char(lv.str_val, '~');
            int lid = 0;
            if (f.size() < 2 || !parse_int(f[0], lid)) continue;
            EasyEdaLayer layer;
            layer.id = lid;
            layer.source_name = trim_ascii(f[1]);
            layer.canonical_name = canonical_easyeda_layer_name(lid, layer.source_name);
            layer.visible = (f.size() > 3 && to_lower_ascii(trim_ascii(f[3])) == "true");
            // EasyEDA layers[5] is "configure": inner layers are active only when configured == "true".
            if (f.size() > 5 && !trim_ascii(f[5]).empty()) {
                layer.configured = (to_lower_ascii(trim_ascii(f[5])) == "true");
            } else {
                layer.configured = (lid == 1 || lid == 2 || !is_copper_layer_id(lid));
            }
            layer.is_copper = is_copper_layer_id(lid);
            if (f.size() > 6) {
                layer.is_plane = (to_lower_ascii(trim_ascii(f[6])) == "plane");
            }
            if (!layer_by_id.emplace(lid, rec.layers.size()).second) {
                add_issue(F::Layers, S::Unknown, layer.canonical_name,
                          "Duplicate EasyEDA layer ID " + std::to_string(lid));
                continue;
            }
            if (layer.is_copper && layer.configured) {
                active_copper.push_back(layer);
            }
            rec.layers.push_back(std::move(layer));
        }

        // Order copper stackup: F.Cu (id 1), inner layers by id ascending (21..52), B.Cu (id 2).
        auto copper_rank = [](int id) -> int {
            if (id == 1) return 0;
            if (id == 2) return 1000;
            return id;
        };
        std::sort(active_copper.begin(), active_copper.end(), [&](const EasyEdaLayer& a, const EasyEdaLayer& b) {
            return copper_rank(a.id) < copper_rank(b.id);
        });
        for (std::size_t ci = 0; ci < active_copper.size(); ++ci) {
            const int lid = active_copper[ci].id;
            const int cidx = static_cast<int>(ci);
            copper_idx_by_id[lid] = cidx;
            copper_name_by_id[lid] = active_copper[ci].canonical_name;
            rec.layers[layer_by_id[lid]].copper_index = cidx;
            rec.copper_layers.push_back(active_copper[ci].canonical_name);
            board.layers.push_back({active_copper[ci].canonical_name, active_copper[ci].is_plane});
        }
    }

    if (board.layers.empty()) {
        facts.states[F::Layers] = S::Absent;
        add_issue(F::Layers, S::Absent, source, "No configured copper layers declared in EasyEDA 'layers'");
    } else {
        facts.states[F::Layers] = S::Supplied;
    }

    // Default positive states for facts we validate below; issues or explicit overrides tighten them.
    facts.states[F::Geometry] = S::Supplied;
    facts.states[F::Nets] = S::Supplied;
    facts.states[F::Spans] = S::Supplied;
    facts.states[F::Locks] = S::Supplied;
    facts.states[F::Fills] = S::Supplied;
    // EasyEDA Standard JSON does not carry thermal conductivity or full dielectric stackup plies.
    facts.states[F::Materials] = S::Absent;

    // 6. Parse shapes ("shape" array).
    std::vector<std::vector<Vec2>> outline_open_chains;
    std::vector<std::vector<Vec2>> outline_closed_loops;

    auto record_unknown_shape = [&](std::string_view cmd, std::string_view gid,
                                    std::string_view owner_id, std::string_view raw) {
        EasyEdaUnknownShape unk;
        unk.command = std::string(cmd);
        unk.g_id = std::string(gid);
        unk.owner_id = std::string(owner_id);
        unk.raw_preview = preview_record(raw);
        const std::string obj_id = !unk.g_id.empty() ? unk.g_id
                                                     : (!unk.owner_id.empty() ? unk.owner_id : unk.command);
        add_issue(F::Geometry, S::Unsupported, obj_id,
                  "Unknown EasyEDA shape command '" + unk.command + "'");
        rec.unknown_shapes.push_back(std::move(unk));
    };

    auto parse_track_record = [&](const std::vector<std::string_view>& f, std::string_view raw) {
        // TRACK~strokeWidth~layerId~net~points~gId~locked
        if (f.size() < 5) {
            add_issue(F::Geometry, S::Unknown, "TRACK", "Truncated TRACK record: " + preview_record(raw));
            return;
        }
        double width_raw = 0.0;
        int lid = 0;
        if (!parse_double(f[1], width_raw) || !parse_int(f[2], lid)) {
            add_issue(F::Geometry, S::Unknown, "TRACK", "Invalid TRACK width or layer ID");
            return;
        }
        const std::string net = trim_ascii(f[3]);
        const std::string gid = (f.size() > 5) ? trim_ascii(f[5]) : std::string{};
        const bool locked = (f.size() > 6) && parse_lock_flag(f[6]);
        std::vector<Vec2> raw_pts;
        if (!parse_point_list_raw(f[4], raw_pts) || raw_pts.size() < 2) {
            add_issue(F::Geometry, S::Unknown, gid.empty() ? "TRACK" : gid, "Invalid TRACK point list");
            return;
        }
        budget.expand(raw_pts.size(), 1u);
        std::vector<Vec2> board_pts;
        board_pts.reserve(raw_pts.size());
        for (const Vec2& rp : raw_pts) {
            const Vec2 bp = to_board_um(to_src_um(rp.x, rp.y));
            if (!valid_coord_um(bp)) {
                add_issue(F::Geometry, S::Unknown, gid.empty() ? "TRACK" : gid,
                          "TRACK coordinate out of valid range");
                return;
            }
            board_pts.push_back(bp);
        }

        if (lid == 10) {
            outline_open_chains.push_back(std::move(board_pts));
            return;
        }
        auto cit = copper_idx_by_id.find(lid);
        if (cit != copper_idx_by_id.end()) {
            const double w_um = width_raw * kEasyEdaUnitUm;
            if (!valid_positive_um(w_um)) {
                add_issue(F::Geometry, S::Unknown, gid.empty() ? "TRACK" : gid, "Invalid copper TRACK width");
                return;
            }
            EasyEdaTrack tr;
            tr.net = net;
            tr.g_id = gid;
            tr.layer_id = lid;
            tr.layer = copper_name_by_id[lid];
            tr.width_um = w_um;
            tr.pts_um = std::move(board_pts);
            tr.locked = locked;
            rec.tracks.push_back(std::move(tr));
            return;
        }
        if (is_known_non_copper_layer_id(lid)) {
            ++rec.non_copper_primitives;
            return;
        }
        add_issue(F::Layers, S::Unknown, gid.empty() ? "TRACK" : gid,
                  "TRACK references unconfigured layer ID " + std::to_string(lid));
    };

    auto parse_arc_record = [&](const std::vector<std::string_view>& f, std::string_view raw) {
        // ARC~strokeWidth~layerId~net~svgPath~helperDots~gId~locked
        if (f.size() < 5) {
            add_issue(F::Geometry, S::Unknown, "ARC", "Truncated ARC record: " + preview_record(raw));
            return;
        }
        double width_raw = 0.0;
        int lid = 0;
        if (!parse_double(f[1], width_raw) || !parse_int(f[2], lid)) {
            add_issue(F::Geometry, S::Unknown, "ARC", "Invalid ARC width or layer ID");
            return;
        }
        const std::string net = trim_ascii(f[3]);
        const std::string gid = (f.size() > 6) ? trim_ascii(f[6]) : std::string{};
        const bool locked = (f.size() > 7) && parse_lock_flag(f[7]);

        SvgArcSample sample;
        if (!parse_easyeda_arc_svg(f[4], sample, budget)) {
            add_issue(F::Geometry, S::Unknown, gid.empty() ? "ARC" : gid, "Invalid ARC SVG path");
            return;
        }
        std::vector<Vec2> board_pts;
        board_pts.reserve(sample.pts_raw.size());
        for (const Vec2& rp : sample.pts_raw) {
            const Vec2 bp = to_board_um(to_src_um(rp.x, rp.y));
            if (!valid_coord_um(bp)) {
                add_issue(F::Geometry, S::Unknown, gid.empty() ? "ARC" : gid, "ARC coordinate out of range");
                return;
            }
            board_pts.push_back(bp);
        }

        if (lid == 10) {
            outline_open_chains.push_back(std::move(board_pts));
            return;
        }
        auto cit = copper_idx_by_id.find(lid);
        if (cit != copper_idx_by_id.end()) {
            const double w_um = width_raw * kEasyEdaUnitUm;
            if (!valid_positive_um(w_um)) {
                add_issue(F::Geometry, S::Unknown, gid.empty() ? "ARC" : gid, "Invalid copper ARC width");
                return;
            }
            EasyEdaArc arc;
            arc.net = net;
            arc.g_id = gid;
            arc.layer_id = lid;
            arc.layer = copper_name_by_id[lid];
            arc.width_um = w_um;
            arc.start_um = to_board_um(to_src_um(sample.start_raw.x, sample.start_raw.y));
            arc.end_um = to_board_um(to_src_um(sample.end_raw.x, sample.end_raw.y));
            arc.center_um = to_board_um(to_src_um(sample.center_raw.x, sample.center_raw.y));
            arc.radius_um = sample.radius_raw * kEasyEdaUnitUm;
            arc.chord_pts_um = std::move(board_pts);
            arc.locked = locked;
            rec.arcs.push_back(std::move(arc));
            return;
        }
        if (is_known_non_copper_layer_id(lid)) {
            ++rec.non_copper_primitives;
            return;
        }
        add_issue(F::Layers, S::Unknown, gid.empty() ? "ARC" : gid,
                  "ARC references unconfigured layer ID " + std::to_string(lid));
    };

    auto parse_via_record = [&](const std::vector<std::string_view>& f, std::string_view raw) {
        // VIA~x~y~diameter~net~holeRadius~gId~locked
        if (f.size() < 6) {
            add_issue(F::Geometry, S::Unknown, "VIA", "Truncated VIA record: " + preview_record(raw));
            return;
        }
        double rx = 0.0, ry = 0.0, dia_raw = 0.0, hr_raw = 0.0;
        if (!parse_double(f[1], rx) || !parse_double(f[2], ry) ||
            !parse_double(f[3], dia_raw) || !parse_double(f[5], hr_raw)) {
            add_issue(F::Geometry, S::Unknown, "VIA", "Invalid numeric field in VIA record");
            return;
        }
        const std::string net = trim_ascii(f[4]);
        const std::string gid = (f.size() > 6) ? trim_ascii(f[6]) : std::string{};
        const bool locked = (f.size() > 7) && parse_lock_flag(f[7]);

        const Vec2 src_um = to_src_um(rx, ry);
        const Vec2 bp = to_board_um(src_um);
        const double dia_um = dia_raw * kEasyEdaUnitUm;
        const double drill_um = 2.0 * hr_raw * kEasyEdaUnitUm;
        const std::string id_label = gid.empty() ? "VIA" : gid;

        if (!valid_coord_um(bp)) {
            add_issue(F::Geometry, S::Unknown, id_label, "VIA coordinate out of range");
            return;
        }
        if (!valid_positive_um(dia_um) || !valid_positive_um(drill_um) || drill_um >= dia_um) {
            add_issue(F::Spans, S::Unknown, id_label, "Invalid VIA diameter or drill size");
            return;
        }

        EasyEdaVia via;
        via.net = net;
        via.g_id = gid;
        via.pos_src_um = src_um;
        via.pos_um = bp;
        via.diameter_um = dia_um;
        via.drill_um = drill_um;
        via.locked = locked;
        rec.vias.push_back(std::move(via));
    };

    auto parse_hole_record = [&](const std::vector<std::string_view>& f, const std::string& owner_comp,
                                 std::string_view raw) -> bool {
        // HOLE~x~y~radius~gId~locked
        if (f.size() < 4) {
            add_issue(F::Geometry, S::Unknown, "HOLE", "Truncated HOLE record: " + preview_record(raw));
            return false;
        }
        double rx = 0.0, ry = 0.0, r_raw = 0.0;
        if (!parse_double(f[1], rx) || !parse_double(f[2], ry) || !parse_double(f[3], r_raw)) {
            add_issue(F::Geometry, S::Unknown, "HOLE", "Invalid numeric field in HOLE record");
            return false;
        }
        const std::string gid = (f.size() > 4) ? trim_ascii(f[4]) : std::string{};
        const bool locked = (f.size() > 5) && parse_lock_flag(f[5]);
        const Vec2 src_um = to_src_um(rx, ry);
        const Vec2 bp = to_board_um(src_um);
        const double r_um = r_raw * kEasyEdaUnitUm;
        if (!valid_coord_um(bp) || !valid_positive_um(r_um)) {
            add_issue(F::Geometry, S::Unknown, gid.empty() ? "HOLE" : gid, "Invalid HOLE coordinate or radius");
            return false;
        }
        EasyEdaHole hole;
        hole.component = owner_comp;
        hole.g_id = gid;
        hole.pos_src_um = src_um;
        hole.pos_um = bp;
        hole.radius_um = r_um;
        hole.locked = locked;
        rec.holes.push_back(std::move(hole));
        return true;
    };

    auto parse_pad_record = [&](const std::vector<std::string_view>& f, const std::string& owner_comp,
                                std::vector<EasyEdaPad>& dest, std::string_view raw) -> bool {
        // PAD~shape~x~y~width~height~layerId~net~number~holeRadius~points~rotation~gId~holeLength~holePoints~plated~locked
        if (f.size() < 10) {
            add_issue(F::Geometry, S::Unknown, "PAD", "Truncated PAD record: " + preview_record(raw));
            return false;
        }
        const std::string shape_up = to_upper_ascii(trim_ascii(f[1]));
        double rx = 0.0, ry = 0.0, w_raw = 0.0, h_raw = 0.0, hr_raw = 0.0;
        int lid = 0;
        if (!parse_double(f[2], rx) || !parse_double(f[3], ry) ||
            !parse_double(f[4], w_raw) || !parse_double(f[5], h_raw) ||
            !parse_int(f[6], lid) || !parse_double(f[9], hr_raw)) {
            add_issue(F::Geometry, S::Unknown, "PAD", "Invalid numeric field in PAD record");
            return false;
        }
        const std::string net = trim_ascii(f[7]);
        const std::string number = trim_ascii(f[8]);
        const std::string gid = (f.size() > 12) ? trim_ascii(f[12]) : std::string{};
        const std::string id_label = gid.empty() ? ("PAD:" + owner_comp + "-" + number) : gid;

        double rot_deg = 0.0;
        if (f.size() > 11 && !trim_ascii(f[11]).empty() && !parse_double(f[11], rot_deg)) {
            add_issue(F::Geometry, S::Unknown, id_label, "Invalid PAD rotation");
            return false;
        }
        double hole_len_raw = 0.0;
        if (f.size() > 13 && !trim_ascii(f[13]).empty() && !parse_double(f[13], hole_len_raw)) {
            add_issue(F::Geometry, S::Unknown, id_label, "Invalid PAD slot length");
            return false;
        }
        bool plated = true;
        if (f.size() > 15 && !trim_ascii(f[15]).empty()) {
            const std::string pl = to_upper_ascii(trim_ascii(f[15]));
            if (pl == "N" || pl == "FALSE" || pl == "0") plated = false;
        }
        const bool locked = (f.size() > 16) && parse_lock_flag(f[16]);

        EasyEdaPad pad;
        pad.component = owner_comp;
        pad.number = number;
        pad.net = net;
        pad.g_id = gid;
        pad.layer_id = lid;
        pad.pos_src_um = to_src_um(rx, ry);
        pad.pos_um = to_board_um(pad.pos_src_um);
        pad.width_um = w_raw * kEasyEdaUnitUm;
        pad.height_um = h_raw * kEasyEdaUnitUm;
        pad.rotation_deg = rot_deg;
        pad.hole_radius_um = hr_raw * kEasyEdaUnitUm;
        pad.hole_length_um = hole_len_raw * kEasyEdaUnitUm;
        pad.plated = plated;
        pad.locked = locked;
        pad.mirrored = (lid == 2);

        if (!valid_coord_um(pad.pos_um) || !valid_positive_um(pad.width_um) || !valid_positive_um(pad.height_um) ||
            !valid_nonneg_um(pad.hole_radius_um) || !valid_nonneg_um(pad.hole_length_um)) {
            add_issue(F::Geometry, S::Unknown, id_label, "PAD coordinates or dimensions out of valid range");
            return false;
        }

        if (shape_up == "ELLIPSE") pad.shape = EasyEdaPadShape::Ellipse;
        else if (shape_up == "RECT") pad.shape = EasyEdaPadShape::Rect;
        else if (shape_up == "OVAL") pad.shape = EasyEdaPadShape::Oval;
        else if (shape_up == "POLYGON") {
            pad.shape = EasyEdaPadShape::Polygon;
            std::vector<Vec2> raw_poly;
            if (f.size() <= 10 || !parse_point_list_raw(f[10], raw_poly) || raw_poly.size() < 3) {
                add_issue(F::Geometry, S::Unknown, id_label, "POLYGON PAD missing valid vertex list");
                return false;
            }
            budget.expand(raw_poly.size(), 1u);
            pad.polygon_um.reserve(raw_poly.size());
            for (const Vec2& rp : raw_poly) {
                const Vec2 bp = to_board_um(to_src_um(rp.x, rp.y));
                if (!valid_coord_um(bp)) {
                    add_issue(F::Geometry, S::Unknown, id_label, "POLYGON PAD vertex out of range");
                    return false;
                }
                pad.polygon_um.push_back(bp);
            }
        } else {
            record_unknown_shape("PAD:" + shape_up, gid, owner_comp, raw);
            return false;
        }

        // Resolve slot geometry when holeLength > 0 or holePoints is present.
        if (pad.hole_radius_um > 0.0) {
            std::vector<Vec2> slot_raw;
            if (f.size() > 14 && !trim_ascii(f[14]).empty() && parse_point_list_raw(f[14], slot_raw) &&
                slot_raw.size() >= 2) {
                pad.is_slot = true;
                pad.slot_start_um = to_board_um(to_src_um(slot_raw.front().x, slot_raw.front().y));
                pad.slot_end_um = to_board_um(to_src_um(slot_raw.back().x, slot_raw.back().y));
                if (!valid_coord_um(pad.slot_start_um) || !valid_coord_um(pad.slot_end_um)) {
                    add_issue(F::Geometry, S::Unknown, id_label, "PAD slot endpoint out of range");
                    return false;
                }
                if (pad.hole_length_um <= 0.0) {
                    pad.hole_length_um = norm(pad.slot_end_um - pad.slot_start_um) + 2.0 * pad.hole_radius_um;
                }
            } else if (pad.hole_length_um > 2.0 * pad.hole_radius_um + kZeroGap) {
                pad.is_slot = true;
                const double half_span = 0.5 * pad.hole_length_um - pad.hole_radius_um;
                const Transform tf{pad.pos_um, pad.rotation_deg, false};
                if (pad.width_um >= pad.height_um) {
                    pad.slot_start_um = tf.apply({-half_span, 0.0});
                    pad.slot_end_um = tf.apply({half_span, 0.0});
                } else {
                    pad.slot_start_um = tf.apply({0.0, -half_span});
                    pad.slot_end_um = tf.apply({0.0, half_span});
                }
            }
        }

        // Resolve copper layer assignment.
        if (lid == 11) {
            if (pad.hole_radius_um <= 0.0) {
                add_issue(F::Spans, S::Unknown, id_label, "Multi-layer through-hole PAD missing drill radius");
            }
            if (pad.plated) {
                pad.copper_layers = rec.copper_layers;
            }
        } else if (auto cit = copper_name_by_id.find(lid); cit != copper_name_by_id.end()) {
            pad.copper_layers.push_back(cit->second);
        } else {
            add_issue(F::Layers, S::Unknown, id_label,
                      "PAD references unconfigured copper layer ID " + std::to_string(lid));
        }

        dest.push_back(std::move(pad));
        return true;
    };

    auto parse_rect_record = [&](const std::vector<std::string_view>& f, std::string_view raw) {
        // RECT~x~y~width~height~layerId~gId~...
        if (f.size() < 6) {
            add_issue(F::Geometry, S::Unknown, "RECT", "Truncated RECT record: " + preview_record(raw));
            return;
        }
        double rx = 0.0, ry = 0.0, w_raw = 0.0, h_raw = 0.0;
        int lid = 0;
        if (!parse_double(f[1], rx) || !parse_double(f[2], ry) ||
            !parse_double(f[3], w_raw) || !parse_double(f[4], h_raw) || !parse_int(f[5], lid)) {
            add_issue(F::Geometry, S::Unknown, "RECT", "Invalid numeric field in RECT record");
            return;
        }
        if (lid == 10) {
            const Vec2 p0 = to_board_um(to_src_um(rx, ry));
            const Vec2 p1 = to_board_um(to_src_um(rx + w_raw, ry));
            const Vec2 p2 = to_board_um(to_src_um(rx + w_raw, ry + h_raw));
            const Vec2 p3 = to_board_um(to_src_um(rx, ry + h_raw));
            if (!valid_coord_um(p0) || !valid_coord_um(p2)) {
                add_issue(F::Outline, S::Unknown, "RECT", "BoardOutLine RECT out of range");
                return;
            }
            outline_closed_loops.push_back({p0, p1, p2, p3});
            return;
        }
        ++rec.non_copper_primitives;
    };

    auto parse_circle_record = [&](const std::vector<std::string_view>& f, std::string_view raw) {
        // CIRCLE~cx~cy~r~strokeWidth~layerId~gId~locked
        if (f.size() < 6) {
            add_issue(F::Geometry, S::Unknown, "CIRCLE", "Truncated CIRCLE record: " + preview_record(raw));
            return;
        }
        double cx = 0.0, cy = 0.0, r_raw = 0.0;
        int lid = 0;
        if (!parse_double(f[1], cx) || !parse_double(f[2], cy) ||
            !parse_double(f[3], r_raw) || !parse_int(f[5], lid)) {
            add_issue(F::Geometry, S::Unknown, "CIRCLE", "Invalid numeric field in CIRCLE record");
            return;
        }
        if (lid == 10) {
            const Vec2 c_um = to_board_um(to_src_um(cx, cy));
            const double r_um = r_raw * kEasyEdaUnitUm;
            if (!valid_coord_um(c_um) || !valid_positive_um(r_um)) {
                add_issue(F::Outline, S::Unknown, "CIRCLE", "BoardOutLine CIRCLE out of range");
                return;
            }
            const int steps = arc_chord_count(r_um, 2.0 * kPi, kArcChordErrorUm, 16);
            budget.expand(static_cast<std::size_t>(steps), 1u);
            std::vector<Vec2> loop;
            loop.reserve(static_cast<std::size_t>(steps));
            for (int k = 0; k < steps; ++k) {
                const double ang = 2.0 * kPi * (static_cast<double>(k) / static_cast<double>(steps));
                loop.push_back({c_um.x + r_um * std::cos(ang), c_um.y + r_um * std::sin(ang)});
            }
            outline_closed_loops.push_back(std::move(loop));
            return;
        }
        ++rec.non_copper_primitives;
    };

    auto parse_solidregion_record = [&](const std::vector<std::string_view>& f, std::string_view raw) {
        // SOLIDREGION~layerId~net~svgPath~type~gId~locked
        if (f.size() < 5) {
            add_issue(F::Geometry, S::Unknown, "SOLIDREGION", "Truncated SOLIDREGION record: " + preview_record(raw));
            return;
        }
        int lid = 0;
        if (!parse_int(f[1], lid)) {
            add_issue(F::Geometry, S::Unknown, "SOLIDREGION", "Invalid SOLIDREGION layer ID");
            return;
        }
        const std::string net = trim_ascii(f[2]);
        const std::string rtype = to_lower_ascii(trim_ascii(f[4]));
        const std::string gid = (f.size() > 5) ? trim_ascii(f[5]) : std::string{};
        const bool locked = (f.size() > 6) && parse_lock_flag(f[6]);
        const std::string id_label = gid.empty() ? "SOLIDREGION" : gid;

        std::vector<std::vector<Vec2>> raw_loops;
        if (!parse_svg_path_raw(f[3], raw_loops, budget) || raw_loops.empty() || raw_loops[0].size() < 3) {
            add_issue(F::Geometry, S::Unknown, id_label, "Invalid SOLIDREGION polygon path");
            return;
        }
        std::vector<Vec2> poly_um;
        poly_um.reserve(raw_loops[0].size());
        for (const Vec2& rp : raw_loops[0]) {
            const Vec2 bp = to_board_um(to_src_um(rp.x, rp.y));
            if (!valid_coord_um(bp)) {
                add_issue(F::Geometry, S::Unknown, id_label, "SOLIDREGION vertex out of range");
                return;
            }
            poly_um.push_back(bp);
        }

        EasyEdaRegion reg;
        reg.net = net;
        reg.g_id = gid;
        reg.layer_id = lid;
        reg.locked = locked;
        reg.outline_um = std::move(poly_um);

        if (rtype == "npth" || rtype == "board_cutout" || rtype == "slot" ||
            (rtype == "cutout" && (lid == 10 || lid == 11))) {
            reg.kind = EasyEdaRegionKind::BoardCutout;
            reg.layer = canonical_easyeda_layer_name(lid, "");
            rec.board_cutouts_um.push_back(reg.outline_um);
            rec.regions.push_back(std::move(reg));
            return;
        }
        if (rtype == "cutout") {
            auto cit = copper_name_by_id.find(lid);
            if (cit == copper_name_by_id.end()) {
                if (is_known_non_copper_layer_id(lid)) {
                    ++rec.non_copper_primitives;
                    return;
                }
                add_issue(F::Layers, S::Unknown, id_label,
                          "SOLIDREGION cutout references unconfigured copper layer ID " + std::to_string(lid));
                return;
            }
            reg.kind = EasyEdaRegionKind::PlaneCutout;
            reg.layer = cit->second;
            rec.regions.push_back(std::move(reg));
            return;
        }
        if (rtype == "keepout") {
            reg.kind = EasyEdaRegionKind::Keepout;
            reg.layer = (lid == 11) ? "Multi-Layer" : canonical_easyeda_layer_name(lid, "");
            if (lid != 11 && copper_name_by_id.find(lid) == copper_name_by_id.end() &&
                !is_known_non_copper_layer_id(lid)) {
                add_issue(F::Layers, S::Unknown, id_label,
                          "SOLIDREGION keepout references unconfigured layer ID " + std::to_string(lid));
                return;
            }
            rec.regions.push_back(std::move(reg));
            return;
        }
        if (rtype == "solid") {
            auto cit = copper_name_by_id.find(lid);
            if (cit == copper_name_by_id.end()) {
                if (is_known_non_copper_layer_id(lid)) {
                    ++rec.non_copper_primitives;
                    return;
                }
                add_issue(F::Layers, S::Unknown, id_label,
                          "SOLIDREGION solid references unconfigured layer ID " + std::to_string(lid));
                return;
            }
            reg.kind = EasyEdaRegionKind::CopperSolid;
            reg.layer = cit->second;
            rec.regions.push_back(std::move(reg));
            return;
        }

        record_unknown_shape("SOLIDREGION:" + rtype, gid, "", raw);
    };

    auto parse_copperarea_record = [&](const std::vector<std::string_view>& f, std::string_view raw) {
        // COPPERAREA~strokeWidth~layerId~net~svgPath~clearanceWidth~fillStyle~gId~spokeStyle~keepIsland~fillData~locked
        if (f.size() < 7) {
            add_issue(F::Geometry, S::Unknown, "COPPERAREA", "Truncated COPPERAREA record: " + preview_record(raw));
            return;
        }
        int lid = 0;
        double clr_raw = 0.0;
        if (!parse_int(f[2], lid) || (!trim_ascii(f[5]).empty() && !parse_double(f[5], clr_raw))) {
            add_issue(F::Geometry, S::Unknown, "COPPERAREA", "Invalid COPPERAREA layer or clearance");
            return;
        }
        const std::string net = trim_ascii(f[3]);
        const std::string fill_style = to_lower_ascii(trim_ascii(f[6]));
        const std::string gid = (f.size() > 7) ? trim_ascii(f[7]) : std::string{};
        const std::string id_label = gid.empty() ? "COPPERAREA" : gid;
        const bool locked = (f.size() > 11) && parse_lock_flag(f[11]);

        auto cit = copper_name_by_id.find(lid);
        if (cit == copper_name_by_id.end()) {
            add_issue(F::Layers, S::Unknown, id_label,
                      "COPPERAREA references unconfigured copper layer ID " + std::to_string(lid));
            return;
        }

        std::vector<std::vector<Vec2>> raw_loops;
        if (!parse_svg_path_raw(f[4], raw_loops, budget) || raw_loops.empty() || raw_loops[0].size() < 3) {
            add_issue(F::Geometry, S::Unknown, id_label, "Invalid COPPERAREA outline polygon");
            return;
        }
        EasyEdaPour pour;
        pour.net = net;
        pour.g_id = gid;
        pour.layer_id = lid;
        pour.layer = cit->second;
        pour.clearance_um = clr_raw * kEasyEdaUnitUm;
        pour.fill_style = fill_style;
        pour.locked = locked;
        pour.outline_um.reserve(raw_loops[0].size());
        for (const Vec2& rp : raw_loops[0]) {
            const Vec2 bp = to_board_um(to_src_um(rp.x, rp.y));
            if (!valid_coord_um(bp)) {
                add_issue(F::Geometry, S::Unknown, id_label, "COPPERAREA outline vertex out of range");
                return;
            }
            pour.outline_um.push_back(bp);
        }

        // Check actual saved fill geometry in field [10] (if provided).
        if (f.size() > 10 && !trim_ascii(f[10]).empty() && fill_style != "none") {
            const std::string fill_str = trim_ascii(f[10]);
            std::vector<std::string> fill_paths;
            if (!fill_str.empty() && fill_str.front() == '[') {
                JsonValue fv;
                std::string ferr;
                if (StrictJsonParser(fill_str).parse(fv, ferr) && fv.kind == JsonValue::Kind::Array) {
                    for (const auto& elem : fv.arr_val) {
                        if (elem.kind == JsonValue::Kind::String) fill_paths.push_back(elem.str_val);
                    }
                }
            } else {
                fill_paths.push_back(fill_str);
            }
            for (const auto& fp_str : fill_paths) {
                std::vector<std::vector<Vec2>> floops;
                if (parse_svg_path_raw(fp_str, floops, budget)) {
                    for (const auto& fl : floops) {
                        if (fl.size() < 3) continue;
                        std::vector<Vec2> poly;
                        poly.reserve(fl.size());
                        bool ok_pts = true;
                        for (const Vec2& rp : fl) {
                            const Vec2 bp = to_board_um(to_src_um(rp.x, rp.y));
                            if (!valid_coord_um(bp)) {
                                ok_pts = false;
                                break;
                            }
                            poly.push_back(bp);
                        }
                        if (ok_pts) pour.filled_polys_um.push_back(std::move(poly));
                    }
                }
            }
        }

        if (!pour.filled_polys_um.empty()) {
            pour.has_actual_fill = true;
        } else {
            pour.has_actual_fill = false;
            add_issue(F::Fills, S::Unknown, id_label, "Copper pour has outline only and no saved fill polygons");
        }
        rec.pours.push_back(std::move(pour));
    };

    auto parse_lib_record = [&](std::string_view raw) {
        // LIB~x~y~attrs~rot~importFlag~gId~uuid~sourceUuid~locked#@$<subshape1>#@$<subshape2>...
        const auto parts = split_str(raw, "#@$");
        if (parts.empty()) return;
        const auto hf = split_char(parts[0], '~');
        if (hf.size() < 4) {
            add_issue(F::Geometry, S::Unknown, "LIB", "Truncated LIB header: " + preview_record(raw));
            return;
        }
        double rx = 0.0, ry = 0.0, rot_deg = 0.0;
        if (!parse_double(hf[1], rx) || !parse_double(hf[2], ry)) {
            add_issue(F::Geometry, S::Unknown, "LIB", "Invalid LIB origin coordinates");
            return;
        }
        if (hf.size() > 4 && !trim_ascii(hf[4]).empty()) {
            (void)parse_double(hf[4], rot_deg);
        }

        EasyEdaComponent comp;
        comp.pos_src_um = to_src_um(rx, ry);
        comp.pos_um = to_board_um(comp.pos_src_um);
        comp.rotation_deg = rot_deg;
        comp.attributes = parse_lib_attributes(hf[3]);
        if (hf.size() > 6) comp.g_id = trim_ascii(hf[6]);
        if (hf.size() > 7) comp.package_uuid = trim_ascii(hf[7]);
        if (hf.size() > 9) comp.locked = parse_lock_flag(hf[9]);

        if (!valid_coord_um(comp.pos_um)) {
            add_issue(F::Geometry, S::Unknown, comp.g_id.empty() ? "LIB" : comp.g_id,
                      "LIB coordinate out of valid range");
            return;
        }

        auto attr_ci = [&](std::initializer_list<const char*> keys) -> std::string {
            for (const char* k : keys) {
                const std::string klo = to_lower_ascii(k);
                for (const auto& [ak, av] : comp.attributes) {
                    if (to_lower_ascii(ak) == klo && !av.empty()) return av;
                }
            }
            return {};
        };

        comp.package = attr_ci({"package", "footprint", "pkg"});
        comp.designator = attr_ci({"designator", "ref", "prefix", "name"});
        comp.value = attr_ci({"value", "comment", "bom_value"});
        if (comp.package_uuid.empty()) comp.package_uuid = attr_ci({"puuid", "uuid", "package_uuid"});

        std::string explicit_remote = attr_ci({"url", "library_url", "remote_url", "remote_ref", "link", "library"});
        if (!explicit_remote.empty() && !looks_like_remote_url(explicit_remote)) {
            // Keep explicit remote_ref/library_url values even if they are UUIDs or library slugs.
            if (attr_ci({"remote_ref", "library_url", "remote_url"}).empty()) explicit_remote.clear();
        }
        const bool flagged_remote =
            to_lower_ascii(attr_ci({"remote", "unresolved", "fetch_remote"})) == "true" ||
            to_lower_ascii(attr_ci({"local_geometry"})) == "false";

        std::vector<EasyEdaPad> local_pads;
        std::size_t local_holes_before = rec.holes.size();
        int prefix_text_layer = 0;

        for (std::size_t si = 1; si < parts.size(); ++si) {
            const std::string_view sub = parts[si];
            if (sub.empty()) continue;
            budget.expand(1u, 1u);
            const auto sf = split_char(sub, '~');
            if (sf.empty() || sf[0].empty()) continue;
            const std::string cmd = to_upper_ascii(trim_ascii(sf[0]));
            if (cmd == "PAD") {
                parse_pad_record(sf, comp.designator, local_pads, sub);
            } else if (cmd == "HOLE") {
                parse_hole_record(sf, comp.designator, sub);
            } else if (cmd == "TRACK") {
                parse_track_record(sf, sub);
            } else if (cmd == "ARC") {
                parse_arc_record(sf, sub);
            } else if (cmd == "CIRCLE") {
                parse_circle_record(sf, sub);
            } else if (cmd == "RECT") {
                parse_rect_record(sf, sub);
            } else if (cmd == "SOLIDREGION") {
                parse_solidregion_record(sf, sub);
            } else if (cmd == "TEXT") {
                // TEXT~type~x~y~strokeWidth~rot~mirror~layerId~net~fontSize~text~...
                if (sf.size() > 10) {
                    const std::string ttype = to_upper_ascii(trim_ascii(sf[1]));
                    const std::string tval = trim_ascii(sf[10]);
                    int tlid = 0;
                    (void)parse_int(sf[7], tlid);
                    if (ttype == "P" && !tval.empty()) {
                        comp.designator = tval;
                        prefix_text_layer = tlid;
                    } else if (ttype == "N" && !tval.empty()) {
                        comp.value = tval;
                    }
                }
                ++rec.non_copper_primitives;
            } else if (cmd == "SVGNODE" || cmd == "IMAGE" || cmd == "DIMENSION" || cmd == "PROTRACTOR") {
                ++rec.non_copper_primitives;
            } else {
                const std::string sgid = (sf.size() > 6) ? trim_ascii(sf[6]) : std::string{};
                record_unknown_shape(cmd, sgid, comp.g_id.empty() ? comp.designator : comp.g_id, sub);
            }
        }

        if (comp.designator.empty()) {
            comp.designator = !comp.g_id.empty() ? comp.g_id
                                                 : ("LIB_" + std::to_string(rec.components.size() + 1));
        }

        // Backfill resolved designator onto pads and holes owned by this LIB.
        for (auto& p : local_pads) p.component = comp.designator;
        for (std::size_t hi = local_holes_before; hi < rec.holes.size(); ++hi) {
            rec.holes[hi].component = comp.designator;
        }

        // Determine front vs back side from SMD pads, then prefix silkscreen layer, then attribute.
        bool has_top_smd = false;
        bool has_bot_smd = false;
        for (const auto& p : local_pads) {
            if (p.layer_id == 1) has_top_smd = true;
            else if (p.layer_id == 2) has_bot_smd = true;
        }
        if (has_bot_smd && !has_top_smd) {
            comp.mirrored = true;
            comp.layer = "B.Cu";
        } else if (has_top_smd) {
            comp.mirrored = false;
            comp.layer = "F.Cu";
        } else if (prefix_text_layer == 4) {
            comp.mirrored = true;
            comp.layer = "B.Cu";
        } else {
            const std::string lattr = to_lower_ascii(attr_ci({"layer", "side"}));
            if (lattr == "2" || lattr == "bottom" || lattr == "bottomlayer" || lattr == "b.cu") {
                comp.mirrored = true;
                comp.layer = "B.Cu";
            } else {
                comp.mirrored = false;
                comp.layer = "F.Cu";
            }
        }

        for (auto& p : local_pads) {
            if (p.layer_id == 2) p.mirrored = true;
            else if (p.layer_id == 11) p.mirrored = comp.mirrored;
        }

        // Detect unresolved remote library reference: NEVER fetch and NEVER let the part vanish!
        const std::size_t local_hole_count = rec.holes.size() - local_holes_before;
        const bool has_local_geom = !local_pads.empty() || local_hole_count > 0;
        const std::string remote_ref = !explicit_remote.empty() ? explicit_remote : comp.package_uuid;
        const bool is_unresolved =
            flagged_remote || (!has_local_geom && (!remote_ref.empty() || parts.size() <= 1));

        if (is_unresolved) {
            comp.resolved = false;
            comp.remote_reference = remote_ref.empty() ? "missing-local-geometry" : remote_ref;
            EasyEdaUnresolvedPart up;
            up.designator = comp.designator;
            up.g_id = comp.g_id;
            up.package = comp.package;
            up.remote_reference = comp.remote_reference;
            up.reason = "Remote library reference without local package geometry; offline reader does not fetch libraries";
            add_issue(F::Geometry, S::Absent, comp.designator,
                      "Unresolved remote library part '" + comp.designator + "' (" + comp.remote_reference +
                          "); offline reader does not fetch remote libraries");
            rec.unresolved_parts.push_back(std::move(up));
        } else {
            comp.resolved = true;
        }

        for (auto& p : local_pads) rec.pads.push_back(std::move(p));
        rec.components.push_back(std::move(comp));
    };

    if (auto sit = obj.find("shape"); sit != obj.end() && sit->second.kind == JsonValue::Kind::Array) {
        try {
            budget.expand(sit->second.arr_val.size(), 1u);
            for (const auto& sv : sit->second.arr_val) {
                if (sv.kind != JsonValue::Kind::String) {
                    record_unknown_shape("NON_STRING_SHAPE", "", "", "<non-string>");
                    continue;
                }
                const std::string_view raw = sv.str_val;
                if (raw.empty()) continue;
                const std::size_t tilde = raw.find('~');
                const std::string cmd = to_upper_ascii(trim_ascii(tilde == std::string_view::npos ? raw : raw.substr(0, tilde)));
                if (cmd == "LIB") {
                    parse_lib_record(raw);
                } else {
                    const auto f = split_char(raw, '~');
                    if (cmd == "TRACK") parse_track_record(f, raw);
                    else if (cmd == "ARC") parse_arc_record(f, raw);
                    else if (cmd == "VIA") parse_via_record(f, raw);
                    else if (cmd == "PAD") parse_pad_record(f, "", rec.pads, raw);
                    else if (cmd == "HOLE") parse_hole_record(f, "", raw);
                    else if (cmd == "RECT") parse_rect_record(f, raw);
                    else if (cmd == "CIRCLE") parse_circle_record(f, raw);
                    else if (cmd == "SOLIDREGION") parse_solidregion_record(f, raw);
                    else if (cmd == "COPPERAREA") parse_copperarea_record(f, raw);
                    else if (cmd == "TEXT" || cmd == "SVGNODE" || cmd == "IMAGE" ||
                             cmd == "DIMENSION" || cmd == "PROTRACTOR") {
                        ++rec.non_copper_primitives;
                    } else {
                        const std::string gid = (f.size() > 6) ? trim_ascii(f[6]) : std::string{};
                        record_unknown_shape(cmd, gid, "", raw);
                    }
                }
            }
        } catch (const std::exception& e) {
            return make_refusal_result(bytes, source, check, F::Geometry, S::Unsupported, e.what());
        }
    } else {
        add_issue(F::Geometry, S::Absent, source, "Missing EasyEDA 'shape' array");
        facts.states[F::Geometry] = S::Absent;
    }

    // 7. Assemble closed BoardOutLine contours (layer 10).
    bool had_unclosed_outline = false;
    assemble_outline_loops(outline_open_chains, outline_closed_loops, had_unclosed_outline);
    if (had_unclosed_outline) {
        add_issue(F::Outline, S::Unknown, source, "Unclosed BoardOutLine contour on layer 10");
    }
    if (outline_closed_loops.empty()) {
        facts.states[F::Outline] = S::Absent;
        add_issue(F::Outline, S::Absent, source, "Missing closed BoardOutLine (layer 10)");
    } else {
        facts.states[F::Outline] = S::Supplied;
        // Sort loops largest area first; loops strictly inside an outer loop become board cutouts.
        std::sort(outline_closed_loops.begin(), outline_closed_loops.end(),
                  [](const auto& a, const auto& b) { return polygon_area_abs(a) > polygon_area_abs(b); });
        for (std::size_t i = 0; i < outline_closed_loops.size(); ++i) {
            bool inside_outer = false;
            for (const auto& outer : rec.outlines_um) {
                if (point_in_polygon(outline_closed_loops[i].front(), outer)) {
                    inside_outer = true;
                    break;
                }
            }
            if (inside_outer) {
                rec.board_cutouts_um.push_back(outline_closed_loops[i]);
            } else {
                rec.outlines_um.push_back(outline_closed_loops[i]);
            }
        }
    }

    // 8. Parse optional EasyEDA design rules ("DRCRULE" or "rules").
    // Inspection-only until all required routing rules are explicitly supplied and supported.
    const JsonValue* rule_obj = nullptr;
    if (auto it = obj.find("DRCRULE"); it != obj.end() && it->second.kind == JsonValue::Kind::Object) {
        rule_obj = &it->second;
    } else if (auto it2 = obj.find("rules"); it2 != obj.end() && it2->second.kind == JsonValue::Kind::Object) {
        rule_obj = &it2->second;
    }

    if (!rule_obj) {
        rec.rules.present = false;
        rec.rules.missing_rules = {"trackWidth", "clearance", "viaDiameter", "viaHoleDiameter"};
        facts.states[F::Rules] = S::Absent;
        add_issue(F::Rules, S::Absent, source,
                  "Missing EasyEDA design rules (DRCRULE); inspection-only until routing rules are supplied");
    } else {
        rec.rules.present = true;
        double rule_unit_um = kEasyEdaUnitUm;
        if (auto uit = rule_obj->obj_val.find("unit");
            uit != rule_obj->obj_val.end() && uit->second.kind == JsonValue::Kind::String) {
            const std::string u = to_lower_ascii(trim_ascii(uit->second.str_val));
            if (u == "mm") rule_unit_um = 1000.0;
            else if (u == "mil") rule_unit_um = 25.4;
            else if (u == "um") rule_unit_um = 1.0;
            else if (u == "10mil") rule_unit_um = kEasyEdaUnitUm;
            else {
                rec.rules.unsupported_rules.push_back("unit:" + u);
                add_issue(F::Rules, S::Unsupported, "unit", "Unsupported DRCRULE unit '" + u + "'");
            }
        }

        for (const auto& [k, v] : rule_obj->obj_val) {
            if (k == "unit" || k == "default" || k == "name") continue;
            const std::string klo = to_lower_ascii(k);
            double parsed_um = 0.0;
            if (klo == "trackwidth" || klo == "mintrackwidth" || klo == "width") {
                if (parse_rule_length_um(v, rule_unit_um, parsed_um)) rec.rules.track_width_um = parsed_um;
                else add_issue(F::Rules, S::Unknown, k, "Invalid DRCRULE trackWidth value");
            } else if (klo == "clearance" || klo == "minclearance" || klo == "tracktotrack") {
                if (parse_rule_length_um(v, rule_unit_um, parsed_um)) rec.rules.clearance_um = parsed_um;
                else add_issue(F::Rules, S::Unknown, k, "Invalid DRCRULE clearance value");
            } else if (klo == "viadiameter" || klo == "minviadiameter" || klo == "viaouter") {
                if (parse_rule_length_um(v, rule_unit_um, parsed_um)) rec.rules.via_diameter_um = parsed_um;
                else add_issue(F::Rules, S::Unknown, k, "Invalid DRCRULE viaDiameter value");
            } else if (klo == "viaholediameter" || klo == "minviaholediameter" || klo == "viadrill") {
                if (parse_rule_length_um(v, rule_unit_um, parsed_um)) rec.rules.via_drill_um = parsed_um;
                else add_issue(F::Rules, S::Unknown, k, "Invalid DRCRULE viaHoleDiameter value");
            } else {
                rec.rules.unsupported_rules.push_back(k);
                add_issue(F::Rules, S::Unsupported, k, "Unsupported EasyEDA design constraint '" + k + "'");
            }
        }

        if (!rec.rules.track_width_um) rec.rules.missing_rules.push_back("trackWidth");
        if (!rec.rules.clearance_um) rec.rules.missing_rules.push_back("clearance");
        if (!rec.rules.via_diameter_um) rec.rules.missing_rules.push_back("viaDiameter");
        if (!rec.rules.via_drill_um) rec.rules.missing_rules.push_back("viaHoleDiameter");

        if (rec.rules.via_diameter_um && rec.rules.via_drill_um &&
            *rec.rules.via_drill_um >= *rec.rules.via_diameter_um) {
            add_issue(F::Rules, S::Unknown, "viaHoleDiameter",
                      "DRCRULE viaHoleDiameter must be strictly smaller than viaDiameter");
            rec.rules.missing_rules.push_back("viaHoleDiameter");
        }

        if (!rec.rules.unsupported_rules.empty()) {
            facts.states[F::Rules] = S::Unsupported;
        } else if (!rec.rules.missing_rules.empty()) {
            facts.states[F::Rules] = S::Absent;
            for (const auto& mr : rec.rules.missing_rules) {
                add_issue(F::Rules, S::Absent, mr, "Missing required EasyEDA design rule '" + mr + "'");
            }
        } else {
            facts.states[F::Rules] = S::Supplied;
        }
    }

    // 9. Canonicalize native record ordering for declaration-order independence.
    std::sort(rec.components.begin(), rec.components.end(), [](const EasyEdaComponent& a, const EasyEdaComponent& b) {
        return std::tie(a.designator, a.g_id, a.pos_um.x, a.pos_um.y) <
               std::tie(b.designator, b.g_id, b.pos_um.x, b.pos_um.y);
    });
    std::sort(rec.pads.begin(), rec.pads.end(), [](const EasyEdaPad& a, const EasyEdaPad& b) {
        return std::tie(a.component, a.number, a.g_id, a.pos_um.x, a.pos_um.y) <
               std::tie(b.component, b.number, b.g_id, b.pos_um.x, b.pos_um.y);
    });
    std::sort(rec.holes.begin(), rec.holes.end(), [](const EasyEdaHole& a, const EasyEdaHole& b) {
        return std::tie(a.component, a.g_id, a.pos_um.x, a.pos_um.y) <
               std::tie(b.component, b.g_id, b.pos_um.x, b.pos_um.y);
    });
    std::sort(rec.tracks.begin(), rec.tracks.end(), [](const EasyEdaTrack& a, const EasyEdaTrack& b) {
        return std::tie(a.net, a.layer_id, a.g_id, a.width_um) <
               std::tie(b.net, b.layer_id, b.g_id, b.width_um);
    });
    std::sort(rec.arcs.begin(), rec.arcs.end(), [](const EasyEdaArc& a, const EasyEdaArc& b) {
        return std::tie(a.net, a.layer_id, a.g_id, a.width_um) <
               std::tie(b.net, b.layer_id, b.g_id, b.width_um);
    });
    std::sort(rec.vias.begin(), rec.vias.end(), [](const EasyEdaVia& a, const EasyEdaVia& b) {
        return std::tie(a.net, a.g_id, a.pos_um.x, a.pos_um.y) <
               std::tie(b.net, b.g_id, b.pos_um.x, b.pos_um.y);
    });
    std::sort(rec.pours.begin(), rec.pours.end(), [](const EasyEdaPour& a, const EasyEdaPour& b) {
        return std::tie(a.layer_id, a.net, a.g_id) < std::tie(b.layer_id, b.net, b.g_id);
    });
    std::sort(rec.regions.begin(), rec.regions.end(), [](const EasyEdaRegion& a, const EasyEdaRegion& b) {
        return std::tie(a.kind, a.layer_id, a.g_id) < std::tie(b.kind, b.layer_id, b.g_id);
    });
    std::sort(rec.unknown_shapes.begin(), rec.unknown_shapes.end(),
              [](const EasyEdaUnknownShape& a, const EasyEdaUnknownShape& b) {
                  return std::tie(a.command, a.owner_id, a.g_id, a.raw_preview) <
                         std::tie(b.command, b.owner_id, b.g_id, b.raw_preview);
              });
    std::sort(rec.unresolved_parts.begin(), rec.unresolved_parts.end(),
              [](const EasyEdaUnresolvedPart& a, const EasyEdaUnresolvedPart& b) {
                  return std::tie(a.designator, a.g_id, a.remote_reference) <
                         std::tie(b.designator, b.g_id, b.remote_reference);
              });

    // Attach PlaneCutout regions to overlapping/enclosing copper pours on the same layer.
    for (const auto& reg : rec.regions) {
        if (reg.kind != EasyEdaRegionKind::PlaneCutout) continue;
        const Box rbox = polygon_bbox(reg.outline_um);
        for (auto& pour : rec.pours) {
            if (pour.layer_id != reg.layer_id) continue;
            if (boxes_overlap(polygon_bbox(pour.outline_um), rbox)) {
                pour.cutouts_um.push_back(reg.outline_um);
            }
        }
    }

    // 10. Build kr::Board projection (only canonical, deterministic data).
    board.boundaries = rec.outlines_um;
    for (const auto& cut : rec.board_cutouts_um) {
        board.cutouts.push_back(Shape::polygon(cut));
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = -1;
        ko.shape = Shape::polygon(cut);
        board.keepouts.push_back(std::move(ko));
    }

    // Collect canonical sorted net table.
    std::set<std::string> net_names;
    for (const auto& p : rec.pads) if (!p.net.empty()) net_names.insert(p.net);
    for (const auto& t : rec.tracks) if (!t.net.empty()) net_names.insert(t.net);
    for (const auto& a : rec.arcs) if (!a.net.empty()) net_names.insert(a.net);
    for (const auto& v : rec.vias) if (!v.net.empty()) net_names.insert(v.net);
    for (const auto& pr : rec.pours) if (!pr.net.empty()) net_names.insert(pr.net);
    for (const auto& rg : rec.regions) {
        if (rg.kind == EasyEdaRegionKind::CopperSolid && !rg.net.empty()) net_names.insert(rg.net);
    }

    if (rec.rules.track_width_um) board.default_width = *rec.rules.track_width_um;
    if (rec.rules.clearance_um) board.default_clearance = *rec.rules.clearance_um;

    auto find_or_add_via_ps = [&](double dia_um, double drill_um) -> int {
        const int bot = board.layers.empty() ? 0 : static_cast<int>(board.layers.size()) - 1;
        for (std::size_t i = 0; i < board.vias.size(); ++i) {
            if (std::abs(board.vias[i].diameter - dia_um) <= 1e-3 &&
                std::abs(board.vias[i].drill - drill_um) <= 1e-3 &&
                board.vias[i].top == 0 && board.vias[i].bot == bot) {
                return static_cast<int>(i);
            }
        }
        ViaPadstack vp;
        vp.diameter = dia_um;
        vp.drill = drill_um;
        vp.top = 0;
        vp.bot = bot;
        vp.layer_from = 0;
        vp.layer_to = bot;
        vp.kind = ViaKind::Through;
        vp.name = "Via[0-" + std::to_string(bot) + "]_" +
                  std::to_string(static_cast<int>(std::llround(dia_um))) + ":" +
                  std::to_string(static_cast<int>(std::llround(drill_um))) + "_um";
        board.vias.push_back(std::move(vp));
        return static_cast<int>(board.vias.size()) - 1;
    };

    int default_via_idx = -1;
    if (rec.rules.via_diameter_um && rec.rules.via_drill_um && !board.layers.empty() &&
        *rec.rules.via_drill_um < *rec.rules.via_diameter_um) {
        default_via_idx = find_or_add_via_ps(*rec.rules.via_diameter_um, *rec.rules.via_drill_um);
    }

    std::map<std::string, int> net_index_by_name;
    for (const auto& nname : net_names) {
        Net net;
        net.name = nname;
        net.width = board.default_width;
        net.clearance = board.default_clearance;
        net.via = default_via_idx;
        net_index_by_name[nname] = static_cast<int>(board.nets.size());
        board.nets.push_back(std::move(net));
    }

    // Project pads and detect conflicting net assignments on the same (component, number).
    std::map<std::pair<std::string, std::string>, std::string> pad_net_check;
    for (const auto& ep : rec.pads) {
        const int ni = (!ep.net.empty() && net_index_by_name.count(ep.net)) ? net_index_by_name[ep.net] : -1;
        if (!ep.component.empty() && !ep.number.empty() && !ep.net.empty()) {
            auto [it, inserted] = pad_net_check.emplace(std::make_pair(ep.component, ep.number), ep.net);
            if (!inserted && it->second != ep.net) {
                add_issue(F::Nets, S::Unknown, ep.component + "-" + ep.number,
                          "Conflicting net assignment on pad " + ep.component + "-" + ep.number);
            }
        }

        if (!ep.plated && ep.hole_radius_um > 0.0) {
            // Non-plated hole / slot pad: obstacle only, no electrical net.
            PadClearance pc;
            pc.uuid = ep.g_id;
            pc.net = -1;
            pc.holes.push_back(make_pad_hole_shape(ep));
            board.pad_clearances.push_back(std::move(pc));

            Keepout ko;
            ko.kind = Keepout::Kind::All;
            ko.layer = -1;
            ko.is_hole = true;
            ko.shape = make_pad_hole_shape(ep);
            board.keepouts.push_back(std::move(ko));
            continue;
        }

        Pad bpad;
        bpad.ref = ep.component;
        bpad.pin = ep.number;
        bpad.net = ni;
        bpad.pos = ep.pos_um;
        const Shape copper_shape = make_pad_copper_shape(ep);
        if (ep.layer_id == 11) {
            bpad.copper.push_back({-1, copper_shape});
        } else if (auto cit = copper_idx_by_id.find(ep.layer_id); cit != copper_idx_by_id.end()) {
            bpad.copper.push_back({cit->second, copper_shape});
        }
        const int pad_idx = static_cast<int>(board.pads.size());
        board.pads.push_back(std::move(bpad));
        if (ni >= 0) board.nets[static_cast<std::size_t>(ni)].pads.push_back(pad_idx);

        // Preserve slotted pad holes explicitly in Board::pad_clearances.
        if (ep.is_slot && ep.hole_radius_um > 0.0) {
            PadClearance pc;
            pc.uuid = ep.g_id;
            pc.net = ni;
            pc.holes.push_back(make_pad_hole_shape(ep));
            board.pad_clearances.push_back(std::move(pc));
        }
    }

    // Project non-plated mounting holes.
    for (const auto& h : rec.holes) {
        const Shape hole_shape = Shape::circle(h.pos_um, h.radius_um);
        PadClearance pc;
        pc.uuid = h.g_id;
        pc.net = -1;
        pc.holes.push_back(hole_shape);
        board.pad_clearances.push_back(std::move(pc));

        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = -1;
        ko.is_hole = true;
        ko.shape = hole_shape;
        board.keepouts.push_back(std::move(ko));
    }

    // Project copper tracks and arcs into FixedWire.
    for (const auto& tr : rec.tracks) {
        auto cit = copper_idx_by_id.find(tr.layer_id);
        if (cit == copper_idx_by_id.end()) continue;
        FixedWire fw;
        fw.net = (!tr.net.empty() && net_index_by_name.count(tr.net)) ? net_index_by_name[tr.net] : -1;
        fw.layer = cit->second;
        fw.width = tr.width_um;
        fw.pts = tr.pts_um;
        fw.locked = tr.locked;
        board.fixed_wires.push_back(std::move(fw));
    }
    for (const auto& arc : rec.arcs) {
        auto cit = copper_idx_by_id.find(arc.layer_id);
        if (cit == copper_idx_by_id.end()) continue;
        FixedWire fw;
        fw.net = (!arc.net.empty() && net_index_by_name.count(arc.net)) ? net_index_by_name[arc.net] : -1;
        fw.layer = cit->second;
        fw.width = arc.width_um;
        fw.pts = arc.chord_pts_um;
        fw.locked = arc.locked;
        board.fixed_wires.push_back(std::move(fw));
    }

    // Project vias into FixedVia.
    for (const auto& v : rec.vias) {
        if (board.layers.empty()) continue;
        const int ps_idx = find_or_add_via_ps(v.diameter_um, v.drill_um);
        FixedVia fv;
        fv.net = (!v.net.empty() && net_index_by_name.count(v.net)) ? net_index_by_name[v.net] : -1;
        fv.padstack = ps_idx;
        fv.pos = v.pos_um;
        fv.kind = ViaKind::Through;
        fv.layer_from = 0;
        fv.layer_to = static_cast<int>(board.layers.size()) - 1;
        fv.locked = v.locked;
        board.fixed_vias.push_back(std::move(fv));
    }

    // Project pours and solid regions into Plane / Keepout.
    for (const auto& pr : rec.pours) {
        auto cit = copper_idx_by_id.find(pr.layer_id);
        if (cit == copper_idx_by_id.end()) continue;
        Plane pl;
        pl.net = (!pr.net.empty() && net_index_by_name.count(pr.net)) ? net_index_by_name[pr.net] : -1;
        pl.layer = cit->second;
        pl.outline = pr.outline_um;
        pl.windows = pr.cutouts_um;
        board.planes.push_back(std::move(pl));
    }
    for (const auto& rg : rec.regions) {
        if (rg.kind == EasyEdaRegionKind::PlaneCutout || rg.kind == EasyEdaRegionKind::Keepout) {
            Keepout ko;
            ko.kind = Keepout::Kind::All;
            if (rg.layer_id == 11) ko.layer = -1;
            else if (auto cit = copper_idx_by_id.find(rg.layer_id); cit != copper_idx_by_id.end()) ko.layer = cit->second;
            else continue;
            ko.shape = Shape::polygon(rg.outline_um);
            ko.name = rg.g_id;
            board.keepouts.push_back(std::move(ko));
        } else if (rg.kind == EasyEdaRegionKind::CopperSolid) {
            auto cit = copper_idx_by_id.find(rg.layer_id);
            if (cit == copper_idx_by_id.end()) continue;
            Plane pl;
            pl.net = (!rg.net.empty() && net_index_by_name.count(rg.net)) ? net_index_by_name[rg.net] : -1;
            pl.layer = cit->second;
            pl.outline = rg.outline_um;
            board.planes.push_back(std::move(pl));
        }
    }

    return result;
}

EasyEdaInput read_easyeda_file(const std::filesystem::path& path, InputBudget budget) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        EasyEdaDocumentCheck chk;
        chk.kind = EasyEdaDocumentKind::Unknown;
        chk.reason = "Cannot open EasyEDA file '" + path.string() + "'";
        return make_refusal_result({}, path.filename().string(), std::move(chk), F::Geometry, S::Absent, chk.reason);
    }
    std::string data;
    char buf[16384];
    while (ifs.read(buf, sizeof(buf)) || ifs.gcount() > 0) {
        const auto got = static_cast<std::size_t>(ifs.gcount());
        if (got > budget.bytes - data.size()) {
            EasyEdaDocumentCheck chk;
            chk.kind = EasyEdaDocumentKind::MalformedJson;
            chk.reason = "input.limit: file exceeds budget";
            return make_refusal_result({}, path.filename().string(), std::move(chk), F::Geometry, S::Unsupported,
                                       chk.reason);
        }
        data.append(buf, got);
    }
    return read_easyeda_input(data, path.filename().string(), budget);
}

std::string format_easyeda_inspection_json(const EasyEdaInput& input) {
    const auto& rec = input.records;
    const auto& board = input.board;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": 1,\n";
    os << "  \"document_kind\": " << json_escape(easyeda_document_name(rec.doc_check.kind)) << ",\n";
    os << "  \"doc_type\": " << json_escape(rec.doc_check.doc_type) << ",\n";
    os << "  \"editor_version\": " << json_escape(rec.doc_check.editor_version) << ",\n";
    os << "  \"unit_scale_um\": " << fmt_num(kEasyEdaUnitUm) << ",\n";
    os << "  \"origin_raw\": [" << fmt_num(rec.origin_raw.x) << ", " << fmt_num(rec.origin_raw.y) << "],\n";
    os << "  \"copper_layers\": [";
    for (std::size_t i = 0; i < rec.copper_layers.size(); ++i) {
        os << (i ? ", " : "") << json_escape(rec.copper_layers[i]);
    }
    os << "],\n";
    os << "  \"counts\": {\"components\": " << rec.components.size()
       << ", \"resolved_components\": " << (rec.components.size() - rec.unresolved_parts.size())
       << ", \"unresolved_parts\": " << rec.unresolved_parts.size()
       << ", \"pads\": " << rec.pads.size()
       << ", \"holes\": " << rec.holes.size()
       << ", \"tracks\": " << rec.tracks.size()
       << ", \"arcs\": " << rec.arcs.size()
       << ", \"vias\": " << rec.vias.size()
       << ", \"pours\": " << rec.pours.size()
       << ", \"regions\": " << rec.regions.size()
       << ", \"unknown_shapes\": " << rec.unknown_shapes.size() << "},\n";

    os << "  \"unknown_shapes\": [";
    for (std::size_t i = 0; i < rec.unknown_shapes.size(); ++i) {
        const auto& u = rec.unknown_shapes[i];
        os << (i ? ", " : "") << "{\"command\": " << json_escape(u.command)
           << ", \"g_id\": " << json_escape(u.g_id)
           << ", \"owner_id\": " << json_escape(u.owner_id) << "}";
    }
    os << "],\n";

    os << "  \"unresolved_parts\": [";
    for (std::size_t i = 0; i < rec.unresolved_parts.size(); ++i) {
        const auto& p = rec.unresolved_parts[i];
        os << (i ? ", " : "") << "{\"designator\": " << json_escape(p.designator)
           << ", \"g_id\": " << json_escape(p.g_id)
           << ", \"remote_reference\": " << json_escape(p.remote_reference)
           << ", \"reason\": " << json_escape(p.reason) << "}";
    }
    os << "],\n";

    os << "  \"missing_rules\": [";
    for (std::size_t i = 0; i < rec.rules.missing_rules.size(); ++i) {
        os << (i ? ", " : "") << json_escape(rec.rules.missing_rules[i]);
    }
    os << "],\n";

    os << "  \"unsupported_rules\": [";
    for (std::size_t i = 0; i < rec.rules.unsupported_rules.size(); ++i) {
        os << (i ? ", " : "") << json_escape(rec.rules.unsupported_rules[i]);
    }
    os << "],\n";

    const bool can_inspect = board.input ? eligibility(*board.input, Op::Inspect).allowed() : false;
    const bool can_conn = board.input ? eligibility(*board.input, Op::Connectivity).allowed() : false;
    const bool can_thermal = board.input ? eligibility(*board.input, Op::Thermal).allowed() : false;
    const bool can_route = board.input ? eligibility(*board.input, Op::Route).allowed() : false;
    os << "  \"operation_allowed\": {\"inspect\": " << (can_inspect ? "true" : "false")
       << ", \"connectivity\": " << (can_conn ? "true" : "false")
       << ", \"thermal\": " << (can_thermal ? "true" : "false")
       << ", \"route\": " << (can_route ? "true" : "false") << "}\n";
    os << "}\n";
    return os.str();
}

}  // namespace kr
