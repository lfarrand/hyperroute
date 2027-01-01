// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/altium_reader.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/board_input.hpp"

namespace kr {
namespace {

constexpr std::array<std::uint8_t, 8> kCfbMagic = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
constexpr std::uint32_t kCfbMaxRegSect = 0xFFFFFFFAu;
constexpr std::uint32_t kCfbDifSect = 0xFFFFFFFCu;
constexpr std::uint32_t kCfbFatSect = 0xFFFFFFFDu;
constexpr std::uint32_t kCfbEndOfChain = 0xFFFFFFFEu;
constexpr std::uint32_t kCfbFreeSect = 0xFFFFFFFFu;
constexpr std::uint32_t kCfbNoStream = 0xFFFFFFFFu;
constexpr double kAltiumInternalToUm = 0.00254;  // 10,000 internal units = 1 mil = 25.4 um
constexpr double kPi = 3.14159265358979323846;

std::uint8_t rd_u8(std::string_view data, std::size_t off) {
    if (off + 1 > data.size()) throw std::invalid_argument("input.size: unexpected end of binary data");
    return static_cast<std::uint8_t>(data[off]);
}

std::uint16_t rd_u16(std::string_view data, std::size_t off) {
    if (off + 2 > data.size()) throw std::invalid_argument("input.size: unexpected end of binary data");
    const auto b0 = static_cast<std::uint16_t>(static_cast<std::uint8_t>(data[off]));
    const auto b1 = static_cast<std::uint16_t>(static_cast<std::uint8_t>(data[off + 1]));
    return static_cast<std::uint16_t>(b0 | (b1 << 8u));
}

std::int16_t rd_i16(std::string_view data, std::size_t off) {
    return static_cast<std::int16_t>(rd_u16(data, off));
}

std::uint32_t rd_u32(std::string_view data, std::size_t off) {
    if (off + 4 > data.size()) throw std::invalid_argument("input.size: unexpected end of binary data");
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[off + i])) << (8u * i);
    }
    return v;
}

std::int32_t rd_i32(std::string_view data, std::size_t off) {
    return static_cast<std::int32_t>(rd_u32(data, off));
}

std::uint64_t rd_u64(std::string_view data, std::size_t off) {
    if (off + 8 > data.size()) throw std::invalid_argument("input.size: unexpected end of binary data");
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        v |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(data[off + i])) << (8u * i);
    }
    return v;
}

double rd_f64(std::string_view data, std::size_t off) {
    const std::uint64_t bits = rd_u64(data, off);
    double v = 0.0;
    static_assert(sizeof(double) == sizeof(std::uint64_t));
    std::memcpy(&v, &bits, sizeof(double));
    return v;
}

std::string trim_ws(std::string_view s) {
    std::size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    std::size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::string to_upper_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return out;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

bool equals_icase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool ends_with_icase(std::string_view s, std::string_view suffix) {
    if (suffix.size() > s.size()) return false;
    return equals_icase(s.substr(s.size() - suffix.size()), suffix);
}

bool parse_bool_token(std::string_view token, bool fallback = false) {
    const std::string up = to_upper_ascii(trim_ws(token));
    if (up == "TRUE" || up == "1" || up == "YES") return true;
    if (up == "FALSE" || up == "0" || up == "NO") return false;
    return fallback;
}

double parse_finite_double(std::string_view token, const char* context) {
    const std::string s = trim_ws(token);
    if (s.empty()) throw std::invalid_argument(std::string("input.geometry: empty number in ") + context);
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(v)) {
        throw std::invalid_argument(std::string("input.geometry: non-finite or invalid number in ") + context);
    }
    return v;
}

int parse_strict_int(std::string_view token, const char* context) {
    const std::string s = trim_ws(token);
    if (s.empty()) throw std::invalid_argument(std::string("input.geometry: empty integer in ") + context);
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (end != s.c_str() + s.size() || v < std::numeric_limits<int>::min() ||
        v > std::numeric_limits<int>::max()) {
        throw std::invalid_argument(std::string("input.geometry: invalid integer in ") + context);
    }
    return static_cast<int>(v);
}

double check_coord_um(double um, bool allow_negative, const char* context) {
    if (!std::isfinite(um)) {
        throw std::out_of_range(std::string("input.geometry: non-finite length in ") + context);
    }
    if (!allow_negative && um < 0.0) {
        throw std::out_of_range(std::string("input.geometry: negative length in ") + context);
    }
    if (std::abs(um) > kMaxLengthUm) {
        throw std::out_of_range(std::string("input.geometry: length out of range in ") + context);
    }
    return um;
}

double parse_altium_length_um(std::string_view token, bool allow_negative, const char* context) {
    const std::string s = trim_ws(token);
    if (s.empty()) {
        throw std::invalid_argument(std::string("input.units: empty length token in ") + context);
    }
    char* end = nullptr;
    const double val = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(val)) {
        throw std::invalid_argument(std::string("input.geometry: invalid length value in ") + context);
    }
    const std::string unit = to_lower_ascii(trim_ws(std::string_view(end, s.size() - static_cast<std::size_t>(end - s.c_str()))));
    double factor = 0.0;
    if (unit == "mil") factor = 25.4;
    else if (unit == "mm") factor = 1000.0;
    else if (unit == "um") factor = 1.0;
    else if (unit == "in") factor = 25400.0;
    else {
        throw std::invalid_argument(std::string("input.units: unknown or missing unit '") + unit + "' in " + context);
    }
    return check_coord_um(val * factor, allow_negative, context);
}

double internal_i32_to_um(std::int32_t raw, bool allow_negative, const char* context) {
    return check_coord_um(static_cast<double>(raw) * kAltiumInternalToUm, allow_negative, context);
}

double internal_f64_to_um(double raw, bool allow_negative, const char* context) {
    if (!std::isfinite(raw)) {
        throw std::out_of_range(std::string("input.geometry: non-finite binary coordinate in ") + context);
    }
    return check_coord_um(raw * kAltiumInternalToUm, allow_negative, context);
}

std::string altium_layer_name(std::uint8_t id) {
    if (id == 1) return "TopLayer";
    if (id >= 2 && id <= 31) return "MidLayer" + std::to_string(id - 1);
    if (id == 32) return "BottomLayer";
    if (id >= 39 && id <= 54) return "InternalPlane" + std::to_string(id - 38);
    if (id == 55) return "KeepOutLayer";
    if (id >= 57 && id <= 72) return "Mechanical" + std::to_string(id - 56);
    if (id == 74) return "MultiLayer";
    return "Layer" + std::to_string(id);
}

std::string canonicalize_altium_layer(std::string_view raw) {
    const std::string s = trim_ws(raw);
    if (s.empty()) return {};
    const std::string lo = to_lower_ascii(s);
    if (lo == "top" || lo == "toplayer" || lo == "top layer") return "TopLayer";
    if (lo == "bottom" || lo == "bottomlayer" || lo == "bottom layer") return "BottomLayer";
    if (lo == "multilayer" || lo == "multi-layer" || lo == "multi layer") return "MultiLayer";
    if (lo == "keepout" || lo == "keepoutlayer" || lo == "keep-out layer") return "KeepOutLayer";
    if (lo.rfind("midlayer", 0) == 0 && lo.size() > 8) return "MidLayer" + s.substr(8);
    if (lo.rfind("mid layer ", 0) == 0 && lo.size() > 10) return "MidLayer" + trim_ws(s.substr(10));
    if (lo.rfind("internalplane", 0) == 0 && lo.size() > 13) return "InternalPlane" + s.substr(13);
    if (lo.rfind("internal plane ", 0) == 0 && lo.size() > 15) return "InternalPlane" + trim_ws(s.substr(15));
    if (lo.rfind("mechanical", 0) == 0 && lo.size() > 10) return "Mechanical" + trim_ws(s.substr(10));
    return s;
}

bool is_altium_copper_layer_name(std::string_view name) {
    return name == "TopLayer" || name == "BottomLayer" ||
           name.rfind("MidLayer", 0) == 0 || name.rfind("InternalPlane", 0) == 0;
}

bool is_altium_plane_layer_name(std::string_view name) {
    return name.rfind("InternalPlane", 0) == 0;
}

// Parse pipe-delimited |KEY=VALUE|...| records. Keys are uppercased.
std::map<std::string, std::string> parse_pipe_params(std::string_view rec) {
    while (!rec.empty() && rec.back() == '\0') rec.remove_suffix(1);
    std::map<std::string, std::string> out;
    std::size_t pos = 0;
    while (pos < rec.size()) {
        std::size_t next = rec.find('|', pos);
        if (next == std::string_view::npos) next = rec.size();
        const std::string_view part = rec.substr(pos, next - pos);
        const std::size_t eq = part.find('=');
        if (eq != std::string_view::npos) {
            const std::string key = to_upper_ascii(trim_ws(part.substr(0, eq)));
            if (!key.empty()) out[key] = trim_ws(part.substr(eq + 1));
        }
        pos = next + 1;
    }
    return out;
}

// Decode a stream of [uint32_t len][len bytes] pipe-delimited records.
std::vector<std::map<std::string, std::string>> read_pipe_stream(std::string_view data,
                                                                 InputBudget& budget,
                                                                 bool allow_rule_u16_prefix = false) {
    std::vector<std::map<std::string, std::string>> records;
    std::size_t off = 0;
    while (off < data.size()) {
        if (allow_rule_u16_prefix && off + 6 <= data.size()) {
            const std::uint32_t as_u32 = rd_u32(data, off);
            const std::uint32_t after_u16 = rd_u32(data, off + 2);
            const bool direct_valid = (as_u32 > 0 && as_u32 <= data.size() - (off + 4) && data[off + 4] == '|');
            const bool prefixed_valid = (after_u16 > 0 && after_u16 <= data.size() - (off + 6) && data[off + 6] == '|');
            if (!direct_valid && prefixed_valid) off += 2;
        }
        if (off + 4 > data.size()) {
            throw std::invalid_argument("input.size: truncated length prefix in Altium stream");
        }
        const std::uint32_t len = rd_u32(data, off);
        off += 4;
        if (len > data.size() - off) {
            throw std::invalid_argument("input.size: Altium record length exceeds stream size");
        }
        budget.expand(1, 1);
        records.push_back(parse_pipe_params(data.substr(off, len)));
        off += len;
    }
    return records;
}

void validate_section_header_count(const AltiumCfbArchive& cfb, const std::string& section,
                                   std::size_t decoded_count) {
    const std::string* hdr = cfb.find_stream(section + "/Header");
    if (!hdr) return;
    if (hdr->size() < 4) {
        throw std::invalid_argument("input.size: truncated Header stream in " + section);
    }
    const std::uint32_t expected = rd_u32(*hdr, 0);
    if (expected != decoded_count) {
        throw std::invalid_argument("input.size: record count mismatch in " + section +
                                    " (header=" + std::to_string(expected) +
                                    ", decoded=" + std::to_string(decoded_count) + ")");
    }
}

std::string decode_utf16le_name(std::string_view raw, std::uint16_t byte_len) {
    if (byte_len == 0) return {};
    if (byte_len > 64 || (byte_len % 2u) != 0 || byte_len > raw.size()) {
        throw std::invalid_argument("input.size: invalid CFB directory entry name length");
    }
    std::string out;
    const std::size_t units = byte_len / 2u;
    for (std::size_t i = 0; i < units; ++i) {
        const std::uint16_t ch = rd_u16(raw, i * 2u);
        if (ch == 0) break;
        if (ch < 0x80u) {
            out.push_back(static_cast<char>(ch));
        } else if (ch < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (ch >> 6u)));
            out.push_back(static_cast<char>(0x80u | (ch & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xE0u | (ch >> 12u)));
            out.push_back(static_cast<char>(0x80u | ((ch >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (ch & 0x3Fu)));
        }
    }
    return out;
}

AltiumPadShapeKind decode_pad_shape(std::uint8_t code) {
    switch (code) {
        case 1: return AltiumPadShapeKind::Round;
        case 2: return AltiumPadShapeKind::Rectangular;
        case 3: return AltiumPadShapeKind::Octagonal;
        case 9: return AltiumPadShapeKind::RoundedRectangle;
        default: return AltiumPadShapeKind::Round;
    }
}

AltiumPadShapeKind parse_pad_shape_name(std::string_view s) {
    const std::string up = to_upper_ascii(trim_ws(s));
    if (up == "RECTANGULAR" || up == "RECT" || up == "2") return AltiumPadShapeKind::Rectangular;
    if (up == "OCTAGONAL" || up == "OCTAGON" || up == "3") return AltiumPadShapeKind::Octagonal;
    if (up == "ROUNDEDRECTANGLE" || up == "ROUNDRECT" || up == "9") return AltiumPadShapeKind::RoundedRectangle;
    if (up == "CUSTOM") return AltiumPadShapeKind::Custom;
    return AltiumPadShapeKind::Round;
}

std::vector<Vec2> extract_indexed_polygon(const std::map<std::string, std::string>& params,
                                          const std::string& prefix,
                                          Vec2 origin_um,
                                          bool subtract_origin,
                                          const char* context) {
    std::vector<Vec2> pts;
    for (int i = 0;; ++i) {
        const std::string kx = prefix + "VX" + std::to_string(i);
        const std::string ky = prefix + "VY" + std::to_string(i);
        const auto ix = params.find(kx);
        const auto iy = params.find(ky);
        if (ix == params.end() && iy == params.end()) {
            if (i == 0) {
                // Some Altium records start at VX1/VY1 instead of VX0/VY0.
                const auto ix1 = params.find(prefix + "VX1");
                const auto iy1 = params.find(prefix + "VY1");
                if (ix1 != params.end() && iy1 != params.end()) continue;
            }
            break;
        }
        if (ix == params.end() || iy == params.end()) {
            throw std::invalid_argument(std::string("input.geometry: unpaired polygon vertex in ") + context);
        }
        Vec2 p{parse_altium_length_um(ix->second, true, context),
               parse_altium_length_um(iy->second, true, context)};
        if (subtract_origin) p = p - origin_um;
        check_coord_um(p.x, true, context);
        check_coord_um(p.y, true, context);
        pts.push_back(p);
    }
    return pts;
}

Shape make_pad_layer_shape(const AltiumPad& pad, const AltiumPadLayerGeom& g) {
    if (g.shape == AltiumPadShapeKind::Custom && g.custom_outline_um.size() >= 3) {
        Shape s = Shape::polygon(g.custom_outline_um);
        for (const auto& h : g.custom_holes_um) {
            if (h.size() >= 3) s.holes.push_back(Shape::polygon(h));
        }
        return s;
    }
    const Transform tf{pad.pos_um, pad.rotation_deg, pad.mirrored};
    const double hx = g.x_size_um * 0.5;
    const double hy = g.y_size_um * 0.5;
    const Vec2 off = g.offset_um;
    switch (g.shape) {
        case AltiumPadShapeKind::Round: {
            if (std::abs(hx - hy) <= 1e-6) {
                return Shape::circle(tf.apply(off), hx);
            }
            if (hx > hy) {
                const double span = hx - hy;
                return tf.apply(Shape::capsule({off.x - span, off.y}, {off.x + span, off.y}, hy));
            }
            const double span = hy - hx;
            return tf.apply(Shape::capsule({off.x, off.y - span}, {off.x, off.y + span}, hx));
        }
        case AltiumPadShapeKind::Rectangular:
            return tf.apply(Shape::rect(off.x - hx, off.y - hy, off.x + hx, off.y + hy));
        case AltiumPadShapeKind::Octagonal: {
            const double ch = std::min(hx, hy) * 0.41421356237309505;
            std::vector<Vec2> pts = {
                {off.x - hx + ch, off.y - hy}, {off.x + hx - ch, off.y - hy},
                {off.x + hx, off.y - hy + ch}, {off.x + hx, off.y + hy - ch},
                {off.x + hx - ch, off.y + hy}, {off.x - hx + ch, off.y + hy},
                {off.x - hx, off.y + hy - ch}, {off.x - hx, off.y - hy + ch},
            };
            return tf.apply(Shape::polygon(std::move(pts)));
        }
        case AltiumPadShapeKind::RoundedRectangle: {
            const double pct = std::clamp(g.corner_radius_pct, 0.0, 100.0) * 0.01;
            const double cr = std::min(hx, hy) * pct;
            if (cr <= 1e-6) {
                return tf.apply(Shape::rect(off.x - hx, off.y - hy, off.x + hx, off.y + hy));
            }
            std::vector<Vec2> pts;
            // Each chord touches the corner at its middle. The polygon thus covers the pad.
            const int steps = arc_chord_count(cr, kPi * 0.5, kArcChordErrorUm, 4);
            const double step = kPi * 0.5 / steps;
            const double vr = cr / std::cos(step * 0.5);
            const std::array<Vec2, 4> centers = {{
                {off.x + hx - cr, off.y + hy - cr},
                {off.x - hx + cr, off.y + hy - cr},
                {off.x - hx + cr, off.y - hy + cr},
                {off.x + hx - cr, off.y - hy + cr},
            }};
            for (int q = 0; q < 4; ++q) {
                const double a0 = q * (kPi * 0.5);
                for (int s = 0; s < steps; ++s) {
                    const double ang = a0 + step * (s + 0.5);
                    pts.push_back({centers[static_cast<std::size_t>(q)].x + vr * std::cos(ang),
                                   centers[static_cast<std::size_t>(q)].y + vr * std::sin(ang)});
                }
            }
            return tf.apply(Shape::polygon(std::move(pts)));
        }
        case AltiumPadShapeKind::Custom:
            break;
    }
    return Shape::circle(tf.apply(off), std::max(hx, hy));
}

std::vector<Vec2> discretize_arc(const AltiumArc& arc, double& error_um) {
    const double a0 = std::fmod(arc.start_angle_deg, 360.0);
    const double a1 = std::fmod(arc.end_angle_deg, 360.0);
    double sweep = std::fmod(a1 - a0, 360.0);
    if (!std::isfinite(sweep)) sweep = 360.0;
    if (sweep <= 0.0) sweep += 360.0;
    if (sweep <= 1e-6) sweep = 360.0;
    const double sweep_rad = sweep * kPi / 180.0;
    const int steps = arc_chord_count(arc.radius_um, sweep_rad, kArcChordErrorUm, 4);
    error_um = arc_chord_error(arc.radius_um, sweep_rad, steps);
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(steps) + 1u);
    for (int i = 0; i <= steps; ++i) {
        const double deg = a0 + sweep * (static_cast<double>(i) / steps);
        const double rad = deg * kPi / 180.0;
        pts.push_back({arc.center_um.x + arc.radius_um * std::cos(rad),
                       arc.center_um.y + arc.radius_um * std::sin(rad)});
    }
    return pts;
}

// Parsed representation of a single Altium rule scope expression.
struct ParsedScope {
    enum class Kind { All, InNet, InNetClass, Unsupported };
    Kind kind = Kind::Unsupported;
    std::string arg;
};

ParsedScope parse_rule_scope(std::string_view expr) {
    const std::string s = trim_ws(expr);
    if (s.empty() || equals_icase(s, "All")) return {ParsedScope::Kind::All, {}};
    auto extract_call = [&](std::string_view fn) -> std::optional<std::string> {
        if (s.size() < fn.size() + 4u) return std::nullopt;
        if (!equals_icase(std::string_view(s).substr(0, fn.size()), fn)) return std::nullopt;
        std::string rest = trim_ws(std::string_view(s).substr(fn.size()));
        if (rest.size() < 4u || rest.front() != '(' || rest.back() != ')') return std::nullopt;
        rest = trim_ws(std::string_view(rest).substr(1, rest.size() - 2));
        if (rest.size() < 2u) return std::nullopt;
        const char q = rest.front();
        if ((q != '\'' && q != '"') || rest.back() != q) return std::nullopt;
        const std::string inner = rest.substr(1, rest.size() - 2);
        if (inner.find(q) != std::string::npos) return std::nullopt;
        return inner;
    };
    if (auto net = extract_call("InNet")) return {ParsedScope::Kind::InNet, *net};
    if (auto cls = extract_call("InNetClass")) return {ParsedScope::Kind::InNetClass, *cls};
    return {ParsedScope::Kind::Unsupported, s};
}

bool scope_matches_net(const ParsedScope& sc, const AltiumNet& net) {
    switch (sc.kind) {
        case ParsedScope::Kind::All: return true;
        case ParsedScope::Kind::InNet: return equals_icase(sc.arg, net.name);
        case ParsedScope::Kind::InNetClass:
            return std::any_of(net.classes.begin(), net.classes.end(),
                               [&](const std::string& c) { return equals_icase(c, sc.arg); });
        case ParsedScope::Kind::Unsupported: return false;
    }
    return false;
}

std::string stem_name(std::string_view source) {
    const std::size_t slash = source.find_last_of("/\\");
    std::string base(slash == std::string_view::npos ? source : source.substr(slash + 1));
    const std::size_t dot = base.find_last_of('.');
    if (dot != std::string::npos && dot > 0) base.resize(dot);
    return base.empty() ? "altium_board" : base;
}

// Parse Variation key-value payload: "Designator=R2|UniqueId=...|Kind=1|AlternatePart=..."
AltiumVariation parse_variation_value(std::string_view value) {
    const auto kv = parse_pipe_params(value);
    AltiumVariation v;
    if (auto it = kv.find("DESIGNATOR"); it != kv.end()) v.designator = it->second;
    if (auto it = kv.find("UNIQUEID"); it != kv.end()) v.unique_id = it->second;
    if (auto it = kv.find("KIND"); it != kv.end()) v.kind = parse_strict_int(it->second, "PrjPcb Variation Kind");
    if (auto it = kv.find("ALTERNATEPART"); it != kv.end()) v.alternate_part = it->second;
    if (auto it = kv.find("PARAMETERNAME"); it != kv.end()) {
        auto iv = kv.find("VARIANTVALUE");
        if (iv != kv.end()) v.param_overrides[it->second] = iv->second;
    }
    return v;
}

void decode_altium_streams(const AltiumCfbArchive& cfb, AltiumBoard& ab, InputFacts& facts, InputBudget& budget) {
    using F = InputFact;
    using S = InputState;

    auto add_issue = [&](F fact, S state, const std::string& obj, const std::string& msg) {
        facts.issues.push_back({fact, state, obj, msg});
        ab.diagnostics.push_back(obj + ": " + msg);
    };

    // 1. Check required FileHeader stream and version before decoding board data.
    const std::string* file_header = cfb.find_stream("FileHeader");
    if (!file_header) {
        add_issue(F::Geometry, S::Absent, "FileHeader", "Missing required CFB stream");
        facts.states[F::Geometry] = S::Absent;
        facts.states[F::Layers] = S::Absent;
        facts.states[F::Outline] = S::Absent;
        return;
    }
    if (file_header->size() < 4) {
        throw std::invalid_argument("input.size: FileHeader stream too short");
    }
    {
        const std::uint32_t block_len = rd_u32(*file_header, 0);
        if (block_len > file_header->size() - 4) {
            throw std::invalid_argument("input.size: FileHeader block length exceeds stream size");
        }
        const std::string_view payload(file_header->data() + 4, block_len);
        if (!payload.empty() && payload.front() == '|') {
            const auto kv = parse_pipe_params(payload);
            if (auto it = kv.find("HEADER"); it != kv.end()) ab.file_header = it->second;
        } else if (!payload.empty()) {
            const std::uint8_t slen = static_cast<std::uint8_t>(payload[0]);
            if (1u + slen <= payload.size()) {
                ab.file_header = std::string(payload.substr(1, slen));
            } else {
                ab.file_header = trim_ws(payload);
            }
        }
    }
    if (ab.file_header.rfind("PCB 6.0 Binary File", 0) != 0) {
        add_issue(F::Geometry, S::Unsupported, "FileHeader",
                  "Unsupported Altium FileHeader version: " + ab.file_header);
        facts.states[F::Geometry] = S::Unsupported;
        facts.states[F::Layers] = S::Unknown;
        facts.states[F::Outline] = S::Unknown;
        return;
    }

    if (const std::string* ver_stream = cfb.find_stream("FileVersionInfo/Data")) {
        const auto recs = read_pipe_stream(*ver_stream, budget);
        if (!recs.empty()) {
            auto it_v = recs[0].find("VERSION");
            auto it_m = recs[0].find("MINORVERSION");
            if (it_v != recs[0].end()) {
                ab.file_version = it_v->second;
                if (it_m != recs[0].end() && !it_m->second.empty()) {
                    ab.file_version += "." + it_m->second;
                }
            }
        }
    }

    // 2. Check required Board6/Data stream before decoding primitives.
    const std::string* board_stream = cfb.find_stream("Board6/Data");
    if (!board_stream) {
        add_issue(F::Layers, S::Absent, "Board6/Data", "Missing required CFB stream");
        add_issue(F::Outline, S::Absent, "Board6/Data", "Missing required CFB stream");
        facts.states[F::Layers] = S::Absent;
        facts.states[F::Outline] = S::Absent;
        facts.states[F::Geometry] = S::Absent;
        return;
    }

    facts.states[F::Units] = S::Supplied;
    facts.states[F::Geometry] = S::Supplied;
    facts.states[F::Nets] = S::Supplied;
    facts.states[F::Spans] = S::Supplied;
    facts.states[F::Locks] = S::Supplied;
    facts.states[F::Fills] = S::Supplied;

    const auto board_recs = read_pipe_stream(*board_stream, budget);
    if (board_recs.empty()) {
        add_issue(F::Outline, S::Absent, "Board6/Data", "Board6/Data contains no board record");
        facts.states[F::Layers] = S::Absent;
        facts.states[F::Outline] = S::Absent;
        return;
    }
    const auto& bp = board_recs[0];

    // Board sheet origin: applied once to every sheet-frame coordinate.
    if (auto it = bp.find("ORIGINX"); it != bp.end()) {
        ab.origin_um.x = parse_altium_length_um(it->second, true, "Board6 ORIGINX");
    }
    if (auto it = bp.find("ORIGINY"); it != bp.end()) {
        ab.origin_um.y = parse_altium_length_um(it->second, true, "Board6 ORIGINY");
    }

    // Board outline polygon(s) and explicit cutouts in Board6/Data.
    {
        auto main_outline = extract_indexed_polygon(bp, "", ab.origin_um, true, "Board6 outline");
        if (main_outline.size() >= 3) ab.outlines_um.push_back(std::move(main_outline));
        for (int k = 0;; ++k) {
            auto loop = extract_indexed_polygon(bp, "OUTLINE" + std::to_string(k) + "_", ab.origin_um, true,
                                                "Board6 outline");
            if (loop.empty()) break;
            if (loop.size() >= 3) ab.outlines_um.push_back(std::move(loop));
        }
        for (int k = 0;; ++k) {
            auto cut = extract_indexed_polygon(bp, "CUTOUT" + std::to_string(k) + "_", ab.origin_um, true,
                                               "Board6 cutout");
            if (cut.empty()) break;
            if (cut.size() >= 3) ab.cutouts_um.push_back(std::move(cut));
        }
    }

    // Stackup plies: support explicit STACKPLY{i}_* or classic LAYER{i}* keys.
    {
        auto parse_ply_kind = [](std::string_view raw, std::string_view name) {
            const std::string up = to_upper_ascii(trim_ws(raw));
            if (up == "INTERNALPLANE" || up == "PLANE" || is_altium_plane_layer_name(name)) {
                return AltiumStackPlyKind::InternalPlane;
            }
            if (up == "CORE") return AltiumStackPlyKind::Core;
            if (up == "PREPREG") return AltiumStackPlyKind::Prepreg;
            if (up == "DIELECTRIC") return AltiumStackPlyKind::Dielectric;
            if (up == "SOLDERMASK" || up == "MASK") return AltiumStackPlyKind::SolderMask;
            return AltiumStackPlyKind::Copper;
        };

        for (int i = 0;; ++i) {
            const std::string pfx = "STACKPLY" + std::to_string(i) + "_";
            const auto iname = bp.find(pfx + "NAME");
            if (iname == bp.end()) {
                if (i == 0 && bp.find("STACKPLY1_NAME") != bp.end()) continue;
                break;
            }
            AltiumStackPly ply;
            ply.name = canonicalize_altium_layer(iname->second);
            const std::string type_str = bp.count(pfx + "TYPE") ? bp.at(pfx + "TYPE") : "";
            ply.kind = parse_ply_kind(type_str, ply.name);
            if (auto it = bp.find(pfx + "THICKNESS"); it != bp.end() && !it->second.empty()) {
                ply.thickness_um = parse_altium_length_um(it->second, false, "Board6 stack ply thickness");
            }
            if (auto it = bp.find(pfx + "MATERIAL"); it != bp.end()) ply.material = it->second;
            if (auto it = bp.find(pfx + "ER"); it != bp.end() && !it->second.empty()) {
                ply.epsilon_r = parse_finite_double(it->second, "Board6 stack Er");
            }
            if (auto it = bp.find(pfx + "DF"); it != bp.end() && !it->second.empty()) {
                ply.loss_tangent = parse_finite_double(it->second, "Board6 stack Df");
            }
            if (auto it = bp.find(pfx + "THERMALCOND"); it != bp.end() && !it->second.empty()) {
                const double k = parse_finite_double(it->second, "Board6 stack thermal conductivity");
                if (k <= 0.0) throw std::out_of_range("input.materials: non-positive thermal conductivity");
                ply.thermal_conductivity_w_mk = k;
            }
            if (ply.kind == AltiumStackPlyKind::Copper || ply.kind == AltiumStackPlyKind::InternalPlane) {
                ply.copper_order = static_cast<int>(ab.copper_layers.size());
                ab.copper_layers.push_back(ply.name);
            }
            ab.stack_plies.push_back(std::move(ply));
        }

        // Classic Altium LAYER1NAME / LAYER1COPTHICK / LAYER1DIELHEIGHT fallback.
        if (ab.stack_plies.empty()) {
            for (int i = 1; i <= 64; ++i) {
                const std::string pfx = "LAYER" + std::to_string(i);
                const auto iname = bp.find(pfx + "NAME");
                if (iname == bp.end()) continue;
                AltiumStackPly cu;
                cu.name = canonicalize_altium_layer(iname->second);
                cu.kind = is_altium_plane_layer_name(cu.name) ? AltiumStackPlyKind::InternalPlane
                                                              : AltiumStackPlyKind::Copper;
                cu.copper_order = static_cast<int>(ab.copper_layers.size());
                if (auto it = bp.find(pfx + "COPTHICK"); it != bp.end() && !it->second.empty()) {
                    cu.thickness_um = parse_altium_length_um(it->second, false, "Board6 copper thickness");
                }
                if (auto it = bp.find(pfx + "MATERIAL"); it != bp.end()) cu.material = it->second;
                if (auto it = bp.find(pfx + "THERMALCOND"); it != bp.end() && !it->second.empty()) {
                    cu.thermal_conductivity_w_mk = parse_finite_double(it->second, "Board6 copper k");
                }
                ab.copper_layers.push_back(cu.name);
                ab.stack_plies.push_back(std::move(cu));

                if (auto idh = bp.find(pfx + "DIELHEIGHT"); idh != bp.end() && !idh->second.empty()) {
                    AltiumStackPly diel;
                    diel.name = "Dielectric" + std::to_string(i);
                    const std::string dt = bp.count(pfx + "DIELTYPE") ? bp.at(pfx + "DIELTYPE") : "Core";
                    diel.kind = parse_ply_kind(dt, diel.name);
                    diel.thickness_um = parse_altium_length_um(idh->second, false, "Board6 dielectric thickness");
                    if (auto it = bp.find(pfx + "DIELMATERIAL"); it != bp.end()) diel.material = it->second;
                    if (auto it = bp.find(pfx + "DIELCONST"); it != bp.end() && !it->second.empty()) {
                        diel.epsilon_r = parse_finite_double(it->second, "Board6 dielectric Er");
                    }
                    if (auto it = bp.find(pfx + "DIELTHERMALCOND"); it != bp.end() && !it->second.empty()) {
                        diel.thermal_conductivity_w_mk = parse_finite_double(it->second, "Board6 dielectric k");
                    }
                    ab.stack_plies.push_back(std::move(diel));
                }
            }
        }
    }

    if (ab.copper_layers.empty()) {
        facts.states[F::Layers] = S::Absent;
        add_issue(F::Layers, S::Absent, "Board6/Data", "No copper layers declared in Board6 stack");
    } else {
        facts.states[F::Layers] = S::Supplied;
        std::set<std::string> seen_layers;
        for (const auto& l : ab.copper_layers) {
            if (!seen_layers.insert(l).second) {
                add_issue(F::Layers, S::Unknown, l, "Duplicate copper layer in stack");
            }
        }
    }

    // Material completeness for Thermal analysis.
    if (ab.stack_plies.empty()) {
        facts.states[F::Materials] = S::Absent;
    } else {
        bool has_cu_or_diel = false;
        bool all_thermal_complete = true;
        for (const auto& ply : ab.stack_plies) {
            if (ply.kind == AltiumStackPlyKind::SolderMask) continue;
            has_cu_or_diel = true;
            if (!ply.thickness_um.has_value() || *ply.thickness_um <= 0.0 ||
                !ply.thermal_conductivity_w_mk.has_value() || *ply.thermal_conductivity_w_mk <= 0.0) {
                all_thermal_complete = false;
            }
        }
        facts.states[F::Materials] = (has_cu_or_diel && all_thermal_complete) ? S::Supplied : S::Unknown;
    }

    // 3. UniqueIDPrimitiveInformation/Data (optional mapping (object_id, index) -> UniqueID).
    std::map<std::pair<std::string, int>, std::string> unique_ids;
    if (const std::string* uid_stream = cfb.find_stream("UniqueIDPrimitiveInformation/Data")) {
        const auto recs = read_pipe_stream(*uid_stream, budget);
        for (const auto& r : recs) {
            auto io = r.find("PRIMITIVEOBJECTID");
            auto ii = r.find("PRIMITIVEINDEX");
            auto iu = r.find("UNIQUEID");
            if (io != r.end() && ii != r.end() && iu != r.end()) {
                unique_ids[{to_upper_ascii(io->second), parse_strict_int(ii->second, "UniqueID index")}] = iu->second;
            }
        }
    }
    auto lookup_uid = [&](const std::string& obj_kind, int idx, const std::string& existing) -> std::string {
        if (!existing.empty()) return existing;
        auto it = unique_ids.find({obj_kind, idx});
        return it != unique_ids.end() ? it->second : std::string{};
    };

    // 4. Nets6/Data
    std::map<std::string, int> net_by_upper;
    if (const std::string* nets_stream = cfb.find_stream("Nets6/Data")) {
        const auto recs = read_pipe_stream(*nets_stream, budget);
        validate_section_header_count(cfb, "Nets6", recs.size());
        for (std::size_t i = 0; i < recs.size(); ++i) {
            AltiumNet net;
            net.index = static_cast<int>(i);
            if (auto it = recs[i].find("NAME"); it != recs[i].end()) net.name = it->second;
            if (auto it = recs[i].find("UNIQUEID"); it != recs[i].end()) net.unique_id = it->second;
            net.unique_id = lookup_uid("NET", net.index, net.unique_id);
            const std::string up = to_upper_ascii(net.name);
            if (net.name.empty() || !net_by_upper.emplace(up, net.index).second) {
                add_issue(F::Nets, S::Unknown, net.name.empty() ? ("Net#" + std::to_string(i)) : net.name,
                          "Empty or duplicate net identity");
            }
            ab.nets.push_back(std::move(net));
        }
    }

    auto resolve_net_index = [&](int raw_idx, const std::string& raw_name, const std::string& obj_id) -> std::pair<int, std::string> {
        if (raw_idx >= 0) {
            if (static_cast<std::size_t>(raw_idx) >= ab.nets.size()) {
                add_issue(F::Nets, S::Unknown, obj_id, "Out-of-range net index");
                return {-1, {}};
            }
            return {raw_idx, ab.nets[static_cast<std::size_t>(raw_idx)].name};
        }
        if (!raw_name.empty()) {
            const auto it = net_by_upper.find(to_upper_ascii(raw_name));
            if (it == net_by_upper.end()) {
                add_issue(F::Nets, S::Unknown, obj_id, "Unknown net name: " + raw_name);
                return {-1, raw_name};
            }
            return {it->second, ab.nets[static_cast<std::size_t>(it->second)].name};
        }
        return {-1, {}};
    };

    // 5. Classes6/Data
    if (const std::string* cls_stream = cfb.find_stream("Classes6/Data")) {
        const auto recs = read_pipe_stream(*cls_stream, budget);
        validate_section_header_count(cfb, "Classes6", recs.size());
        for (const auto& r : recs) {
            AltiumClass cls;
            if (auto it = r.find("KIND"); it != r.end()) cls.kind = it->second;
            if (auto it = r.find("NAME"); it != r.end()) cls.name = it->second;
            for (int m = 0;; ++m) {
                const auto im = r.find("M" + std::to_string(m));
                if (im == r.end()) break;
                cls.members.push_back(im->second);
                if (equals_icase(cls.kind, "Net") || cls.kind.empty()) {
                    const auto inet = net_by_upper.find(to_upper_ascii(im->second));
                    if (inet != net_by_upper.end()) {
                        ab.nets[static_cast<std::size_t>(inet->second)].classes.push_back(cls.name);
                    }
                }
            }
            ab.classes.push_back(std::move(cls));
        }
    }

    // 6. Components6/Data
    if (const std::string* comp_stream = cfb.find_stream("Components6/Data")) {
        const auto recs = read_pipe_stream(*comp_stream, budget);
        validate_section_header_count(cfb, "Components6", recs.size());
        for (std::size_t i = 0; i < recs.size(); ++i) {
            const auto& r = recs[i];
            AltiumComponent c;
            c.index = static_cast<int>(i);
            if (auto it = r.find("SOURCEDESIGNATOR"); it != r.end()) c.designator = it->second;
            else if (auto it2 = r.find("DESIGNATOR"); it2 != r.end()) c.designator = it2->second;
            if (auto it = r.find("PATTERN"); it != r.end()) c.pattern = it->second;
            if (auto it = r.find("COMMENT"); it != r.end()) c.comment = it->second;
            if (auto it = r.find("UNIQUEID"); it != r.end()) c.unique_id = it->second;
            c.unique_id = lookup_uid("COMPONENT", c.index, c.unique_id);
            if (auto it = r.find("LAYER"); it != r.end()) c.layer = canonicalize_altium_layer(it->second);
            if (c.layer.empty()) c.layer = "TopLayer";
            if (auto it = r.find("X"); it != r.end()) {
                c.pos_um.x = parse_altium_length_um(it->second, true, "Components6 X") - ab.origin_um.x;
            }
            if (auto it = r.find("Y"); it != r.end()) {
                c.pos_um.y = parse_altium_length_um(it->second, true, "Components6 Y") - ab.origin_um.y;
            }
            check_coord_um(c.pos_um.x, true, "Components6 X");
            check_coord_um(c.pos_um.y, true, "Components6 Y");
            if (auto it = r.find("ROTATION"); it != r.end() && !it->second.empty()) {
                c.rotation_deg = parse_finite_double(it->second, "Components6 ROTATION");
            }
            if (auto it = r.find("LOCKED"); it != r.end()) c.locked = parse_bool_token(it->second, false);
            if (auto it = r.find("FITTED"); it != r.end()) c.fitted = parse_bool_token(it->second, true);
            if (auto it = r.find("DNP"); it != r.end() && parse_bool_token(it->second, false)) c.fitted = false;
            for (const auto& [k, v] : r) c.properties[k] = v;
            ab.components.push_back(std::move(c));
        }
    }

    auto has_copper_layer = [&](std::string_view name) {
        return std::find(ab.copper_layers.begin(), ab.copper_layers.end(), name) != ab.copper_layers.end();
    };

    // 7. Pads6/Data (binary PCB 6.0 6-subrecord format, or pipe-delimited fallback)
    if (const std::string* pads_stream = cfb.find_stream("Pads6/Data")) {
        const bool is_pipe = pads_stream->size() >= 5 && (*pads_stream)[4] == '|';
        if (is_pipe) {
            const auto recs = read_pipe_stream(*pads_stream, budget);
            validate_section_header_count(cfb, "Pads6", recs.size());
            for (std::size_t i = 0; i < recs.size(); ++i) {
                const auto& r = recs[i];
                AltiumPad pad;
                pad.index = static_cast<int>(i);
                if (auto it = r.find("NAME"); it != r.end()) pad.designator = it->second;
                if (auto it = r.find("COMPONENT"); it != r.end()) pad.component_index = parse_strict_int(it->second, "Pads6 COMPONENT");
                if (pad.component_index >= 0 && static_cast<std::size_t>(pad.component_index) < ab.components.size()) {
                    pad.component = ab.components[static_cast<std::size_t>(pad.component_index)].designator;
                }
                if (auto it = r.find("COMPONENTREF"); it != r.end() && pad.component.empty()) pad.component = it->second;
                if (auto it = r.find("LAYER"); it != r.end()) pad.layer = canonicalize_altium_layer(it->second);
                if (pad.layer.empty()) pad.layer = "TopLayer";
                if (auto it = r.find("UNIQUEID"); it != r.end()) pad.unique_id = it->second;
                pad.unique_id = lookup_uid("PAD", pad.index, pad.unique_id);
                const int raw_net = r.count("NETINDEX") ? parse_strict_int(r.at("NETINDEX"), "Pads6 NETINDEX") : -1;
                const std::string raw_net_name = r.count("NET") ? r.at("NET") : "";
                std::tie(pad.net_index, pad.net) = resolve_net_index(raw_net, raw_net_name,
                                                                     pad.unique_id.empty() ? pad.designator : pad.unique_id);
                const auto ix = r.find("X");
                const auto iy = r.find("Y");
                if (ix == r.end() || iy == r.end()) {
                    throw std::invalid_argument("input.geometry: missing required X or Y in Pads6");
                }
                pad.pos_um.x = parse_altium_length_um(ix->second, true, "Pads6 X") - ab.origin_um.x;
                pad.pos_um.y = parse_altium_length_um(iy->second, true, "Pads6 Y") - ab.origin_um.y;
                check_coord_um(pad.pos_um.x, true, "Pads6 X");
                check_coord_um(pad.pos_um.y, true, "Pads6 Y");
                if (auto it = r.find("ROTATION"); it != r.end()) pad.rotation_deg = parse_finite_double(it->second, "Pads6 ROTATION");
                pad.plated = r.count("PLATED") ? parse_bool_token(r.at("PLATED"), true) : true;
                pad.locked = r.count("LOCKED") ? parse_bool_token(r.at("LOCKED"), false) : false;
                const bool comp_bottom = (pad.component_index >= 0 &&
                                          static_cast<std::size_t>(pad.component_index) < ab.components.size() &&
                                          ab.components[static_cast<std::size_t>(pad.component_index)].layer == "BottomLayer");
                pad.mirrored = (pad.layer == "BottomLayer") || comp_bottom;
                const double sx = r.count("XSIZE") ? parse_altium_length_um(r.at("XSIZE"), false, "Pads6 XSIZE") : 0.0;
                const double sy = r.count("YSIZE") ? parse_altium_length_um(r.at("YSIZE"), false, "Pads6 YSIZE") : 0.0;
                if (auto it = r.find("HOLESIZE"); it != r.end()) pad.hole_size_um = parse_altium_length_um(it->second, false, "Pads6 HOLESIZE");
                const AltiumPadShapeKind sk = r.count("SHAPE") ? parse_pad_shape_name(r.at("SHAPE")) : AltiumPadShapeKind::Round;
                if (pad.layer == "MultiLayer") {
                    for (const auto& l : ab.copper_layers) pad.layer_shapes.push_back({l, sk, sx, sy, {}, 0.0, {}, {}});
                } else {
                    pad.layer_shapes.push_back({pad.layer, sk, sx, sy, {}, 0.0, {}, {}});
                }
                ab.pads.push_back(std::move(pad));
            }
        } else {
            std::size_t off = 0;
            int idx = 0;
            while (off < pads_stream->size()) {
                budget.expand(1, 1);
                const std::uint8_t obj_id = rd_u8(*pads_stream, off++);
                if (obj_id != 2u) {
                    throw std::invalid_argument("input.geometry: unexpected object id in Pads6/Data");
                }
                std::array<std::string_view, 6> sub{};
                for (std::size_t s = 0; s < 6; ++s) {
                    if (off + 4 > pads_stream->size()) {
                        throw std::invalid_argument("input.size: truncated Pads6 subrecord length");
                    }
                    const std::uint32_t slen = rd_u32(*pads_stream, off);
                    off += 4;
                    if (slen > pads_stream->size() - off) {
                        throw std::invalid_argument("input.size: Pads6 subrecord length exceeds stream size");
                    }
                    sub[s] = std::string_view(pads_stream->data() + off, slen);
                    off += slen;
                }
                AltiumPad pad;
                pad.index = idx++;
                if (!sub[0].empty()) {
                    const std::uint8_t nlen = static_cast<std::uint8_t>(sub[0][0]);
                    if (1u + nlen <= sub[0].size()) pad.designator = std::string(sub[0].substr(1, nlen));
                    else pad.designator = trim_ws(sub[0]);
                }
                const std::string_view body = sub[4];
                if (body.size() < 62) {
                    throw std::invalid_argument("input.size: Pads6 binary body too short");
                }
                const std::uint8_t layer_id = rd_u8(body, 0);
                const std::uint16_t flags = rd_u16(body, 1);
                const std::int16_t net_idx = rd_i16(body, 3);
                const std::int16_t comp_idx = rd_i16(body, 7);
                pad.layer = altium_layer_name(layer_id);
                pad.locked = (flags & 0x0004u) == 0u;
                pad.component_index = comp_idx;
                if (comp_idx >= 0 && static_cast<std::size_t>(comp_idx) < ab.components.size()) {
                    pad.component = ab.components[static_cast<std::size_t>(comp_idx)].designator;
                }
                pad.unique_id = lookup_uid("PAD", pad.index, {});
                std::tie(pad.net_index, pad.net) = resolve_net_index(
                    net_idx, {}, pad.unique_id.empty() ? (pad.component + "-" + pad.designator) : pad.unique_id);

                pad.pos_um.x = internal_i32_to_um(rd_i32(body, 13), true, "Pads6 x") - ab.origin_um.x;
                pad.pos_um.y = internal_i32_to_um(rd_i32(body, 17), true, "Pads6 y") - ab.origin_um.y;
                check_coord_um(pad.pos_um.x, true, "Pads6 x");
                check_coord_um(pad.pos_um.y, true, "Pads6 y");

                const double top_x = internal_i32_to_um(rd_i32(body, 21), false, "Pads6 top_x");
                const double top_y = internal_i32_to_um(rd_i32(body, 25), false, "Pads6 top_y");
                const double mid_x = internal_i32_to_um(rd_i32(body, 29), false, "Pads6 mid_x");
                const double mid_y = internal_i32_to_um(rd_i32(body, 33), false, "Pads6 mid_y");
                const double bot_x = internal_i32_to_um(rd_i32(body, 37), false, "Pads6 bot_x");
                const double bot_y = internal_i32_to_um(rd_i32(body, 41), false, "Pads6 bot_y");
                pad.hole_size_um = internal_i32_to_um(rd_i32(body, 45), false, "Pads6 hole_size");

                const AltiumPadShapeKind top_sh = decode_pad_shape(rd_u8(body, 49));
                const AltiumPadShapeKind mid_sh = decode_pad_shape(rd_u8(body, 50));
                const AltiumPadShapeKind bot_sh = decode_pad_shape(rd_u8(body, 51));
                pad.rotation_deg = rd_f64(body, 52);
                if (!std::isfinite(pad.rotation_deg)) {
                    throw std::invalid_argument("input.geometry: non-finite pad rotation");
                }
                pad.plated = rd_u8(body, 60) != 0u;
                const std::uint8_t mode_raw = rd_u8(body, 61);
                pad.mode = mode_raw == 1u ? AltiumPadMode::TopMiddleBottom
                         : mode_raw == 2u ? AltiumPadMode::FullStack
                                          : AltiumPadMode::Simple;

                Vec2 pad_off{0.0, 0.0};
                double corner_pct = 0.0;
                if (body.size() >= 66) {
                    const std::int32_t ht = rd_i32(body, 62);
                    pad.hole_kind = ht == 1 ? AltiumHoleKind::Square
                                  : ht == 2 ? AltiumHoleKind::Slot
                                            : AltiumHoleKind::Round;
                }
                if (body.size() >= 70) {
                    pad.slot_length_um = internal_i32_to_um(rd_i32(body, 66), false, "Pads6 slot_length");
                }
                if (body.size() >= 78) {
                    pad.slot_rotation_deg = rd_f64(body, 70);
                    if (!std::isfinite(pad.slot_rotation_deg)) {
                        throw std::invalid_argument("input.geometry: non-finite pad slot rotation");
                    }
                }
                if (body.size() >= 86) {
                    pad_off.x = internal_i32_to_um(rd_i32(body, 78), true, "Pads6 offset_x");
                    pad_off.y = internal_i32_to_um(rd_i32(body, 82), true, "Pads6 offset_y");
                }
                if (body.size() >= 90) {
                    corner_pct = static_cast<double>(rd_i32(body, 86));
                }

                const bool comp_bottom = (pad.component_index >= 0 &&
                                          static_cast<std::size_t>(pad.component_index) < ab.components.size() &&
                                          ab.components[static_cast<std::size_t>(pad.component_index)].layer == "BottomLayer");
                pad.mirrored = (pad.layer == "BottomLayer") || comp_bottom;

                // FullStack subrecord 5 (optional pipe-delimited per-layer sizes or 32-entry binary table).
                std::map<std::string, AltiumPadLayerGeom> full_stack_override;
                if (pad.mode == AltiumPadMode::FullStack && !sub[5].empty()) {
                    if (sub[5].front() == '|') {
                        const auto fs = parse_pipe_params(sub[5]);
                        for (int k = 0;; ++k) {
                            const std::string pfx = "L" + std::to_string(k) + "_";
                            const auto il = fs.find(pfx + "LAYER");
                            if (il == fs.end()) break;
                            AltiumPadLayerGeom g;
                            g.layer = canonicalize_altium_layer(il->second);
                            const auto ixs = fs.find(pfx + "XSIZE");
                            const auto iys = fs.find(pfx + "YSIZE");
                            if (ixs == fs.end() || iys == fs.end()) {
                                throw std::invalid_argument("input.geometry: missing XSIZE or YSIZE in Pads6 FullStack");
                            }
                            g.x_size_um = parse_altium_length_um(ixs->second, false, "Pads6 FullStack XSIZE");
                            g.y_size_um = parse_altium_length_um(iys->second, false, "Pads6 FullStack YSIZE");
                            g.shape = fs.count(pfx + "SHAPE") ? parse_pad_shape_name(fs.at(pfx + "SHAPE")) : top_sh;
                            g.offset_um = pad_off;
                            g.corner_radius_pct = corner_pct;
                            full_stack_override[g.layer] = std::move(g);
                        }
                    } else if (sub[5].size() >= 32u * 9u) {
                        for (std::size_t li = 0; li < 32; ++li) {
                            const double lx = internal_i32_to_um(rd_i32(sub[5], li * 9u), false, "Pads6 FullStack lx");
                            const double ly = internal_i32_to_um(rd_i32(sub[5], li * 9u + 4u), false, "Pads6 FullStack ly");
                            const AltiumPadShapeKind lsh = decode_pad_shape(rd_u8(sub[5], li * 9u + 8u));
                            const std::string lname = altium_layer_name(static_cast<std::uint8_t>(li + 1u));
                            if (lx > 0.0 && ly > 0.0) {
                                full_stack_override[lname] = {lname, lsh, lx, ly, pad_off, corner_pct, {}, {}};
                            }
                        }
                    }
                }

                if (pad.layer == "MultiLayer") {
                    for (std::size_t li = 0; li < ab.copper_layers.size(); ++li) {
                        const std::string& lname = ab.copper_layers[li];
                        if (auto it = full_stack_override.find(lname); it != full_stack_override.end()) {
                            pad.layer_shapes.push_back(it->second);
                        } else if (pad.mode == AltiumPadMode::TopMiddleBottom) {
                            if (li == 0) {
                                pad.layer_shapes.push_back({lname, top_sh, top_x, top_y, pad_off, corner_pct, {}, {}});
                            } else if (li + 1 == ab.copper_layers.size()) {
                                pad.layer_shapes.push_back({lname, bot_sh, bot_x, bot_y, pad_off, corner_pct, {}, {}});
                            } else {
                                pad.layer_shapes.push_back({lname, mid_sh, mid_x, mid_y, pad_off, corner_pct, {}, {}});
                            }
                        } else {
                            pad.layer_shapes.push_back({lname, top_sh, top_x, top_y, pad_off, corner_pct, {}, {}});
                        }
                    }
                } else {
                    if (!has_copper_layer(pad.layer)) {
                        add_issue(F::Layers, S::Unknown,
                                  pad.unique_id.empty() ? (pad.component + "-" + pad.designator) : pad.unique_id,
                                  "Pad references unknown copper layer: " + pad.layer);
                    }
                    const bool is_bot = (pad.layer == "BottomLayer");
                    const double sx = (pad.mode != AltiumPadMode::Simple && is_bot && bot_x > 0.0) ? bot_x : top_x;
                    const double sy = (pad.mode != AltiumPadMode::Simple && is_bot && bot_y > 0.0) ? bot_y : top_y;
                    const AltiumPadShapeKind sh = (pad.mode != AltiumPadMode::Simple && is_bot) ? bot_sh : top_sh;
                    pad.layer_shapes.push_back({pad.layer, sh, sx, sy, pad_off, corner_pct, {}, {}});
                }

                if (pad.layer == "MultiLayer" && pad.hole_size_um <= 0.0) {
                    add_issue(F::Spans, S::Unknown,
                              pad.unique_id.empty() ? (pad.component + "-" + pad.designator) : pad.unique_id,
                              "MultiLayer through-hole pad has zero hole size");
                }
                ab.pads.push_back(std::move(pad));
            }
            validate_section_header_count(cfb, "Pads6", ab.pads.size());
        }
    }

    // 8. ShapeBasedRegions6/Data: custom asymmetric per-layer pad shapes.
    // Transform local custom vertices ONCE with (origin already in pad.pos_um, mirror_x, rotation_deg).
    if (const std::string* sbr_stream = cfb.find_stream("ShapeBasedRegions6/Data")) {
        const auto recs = read_pipe_stream(*sbr_stream, budget);
        for (const auto& r : recs) {
            int pad_idx = -1;
            if (auto it = r.find("PADINDEX"); it != r.end()) {
                pad_idx = parse_strict_int(it->second, "ShapeBasedRegions6 PADINDEX");
            } else if (auto iu = r.find("PADUNIQUEID"); iu != r.end()) {
                for (const auto& p : ab.pads) {
                    if (p.unique_id == iu->second) {
                        pad_idx = p.index;
                        break;
                    }
                }
            }
            if (pad_idx < 0 || static_cast<std::size_t>(pad_idx) >= ab.pads.size()) {
                add_issue(F::Geometry, S::Unknown, "ShapeBasedRegions6", "Custom pad shape references missing pad");
                continue;
            }
            auto& pad = ab.pads[static_cast<std::size_t>(pad_idx)];
            const std::string lname = r.count("LAYER") ? canonicalize_altium_layer(r.at("LAYER")) : pad.layer;
            const bool is_board_coords = r.count("ISBOARDCOORDS") && parse_bool_token(r.at("ISBOARDCOORDS"), false);
            auto raw_outline = extract_indexed_polygon(r, "", ab.origin_um, is_board_coords, "ShapeBasedRegions6 outline");
            if (raw_outline.size() < 3) {
                add_issue(F::Geometry, S::Unknown, pad.unique_id, "Custom pad polygon has fewer than 3 vertices");
                continue;
            }
            const Transform tf{pad.pos_um, pad.rotation_deg, pad.mirrored};
            std::vector<Vec2> board_outline;
            board_outline.reserve(raw_outline.size());
            for (const Vec2& v : raw_outline) {
                Vec2 p = is_board_coords ? v : tf.apply(v);
                check_coord_um(p.x, true, "ShapeBasedRegions6 vertex");
                check_coord_um(p.y, true, "ShapeBasedRegions6 vertex");
                board_outline.push_back(p);
            }
            std::vector<std::vector<Vec2>> board_holes;
            for (int h = 0;; ++h) {
                auto raw_hole = extract_indexed_polygon(r, "HOLE" + std::to_string(h) + "_",
                                                        ab.origin_um, is_board_coords, "ShapeBasedRegions6 hole");
                if (raw_hole.empty()) break;
                if (raw_hole.size() >= 3) {
                    std::vector<Vec2> bh;
                    bh.reserve(raw_hole.size());
                    for (const Vec2& v : raw_hole) bh.push_back(is_board_coords ? v : tf.apply(v));
                    board_holes.push_back(std::move(bh));
                }
            }
            bool replaced = false;
            for (auto& g : pad.layer_shapes) {
                if (g.layer == lname) {
                    g.shape = AltiumPadShapeKind::Custom;
                    g.custom_outline_um = board_outline;
                    g.custom_holes_um = board_holes;
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                AltiumPadLayerGeom g;
                g.layer = lname;
                g.shape = AltiumPadShapeKind::Custom;
                g.custom_outline_um = std::move(board_outline);
                g.custom_holes_um = std::move(board_holes);
                pad.layer_shapes.push_back(std::move(g));
            }
        }
    }

    // 9. Tracks6/Data
    if (const std::string* tracks_stream = cfb.find_stream("Tracks6/Data")) {
        std::size_t off = 0;
        int idx = 0;
        while (off < tracks_stream->size()) {
            budget.expand(1, 1);
            const std::uint8_t obj_id = rd_u8(*tracks_stream, off++);
            if (obj_id != 4u) throw std::invalid_argument("input.geometry: unexpected object id in Tracks6/Data");
            if (off + 4 > tracks_stream->size()) throw std::invalid_argument("input.size: truncated Tracks6 length");
            const std::uint32_t len = rd_u32(*tracks_stream, off);
            off += 4;
            if (len < 33u || len > tracks_stream->size() - off) {
                throw std::invalid_argument("input.size: invalid Tracks6 record length");
            }
            const std::string_view rec(tracks_stream->data() + off, len);
            off += len;

            AltiumTrack tr;
            tr.index = idx++;
            const std::uint8_t layer_id = rd_u8(rec, 0);
            const std::uint16_t flags = rd_u16(rec, 1);
            const std::int16_t net_idx = rd_i16(rec, 3);
            tr.layer = altium_layer_name(layer_id);
            tr.locked = (flags & 0x0004u) == 0u;
            tr.keepout = ((flags & 0x0020u) != 0u) || (tr.layer == "KeepOutLayer");
            tr.unique_id = lookup_uid("TRACK", tr.index, {});
            std::tie(tr.net_index, tr.net) = resolve_net_index(net_idx, {}, tr.unique_id.empty() ? ("Track#" + std::to_string(tr.index)) : tr.unique_id);
            tr.start_um.x = internal_i32_to_um(rd_i32(rec, 13), true, "Tracks6 x1") - ab.origin_um.x;
            tr.start_um.y = internal_i32_to_um(rd_i32(rec, 17), true, "Tracks6 y1") - ab.origin_um.y;
            tr.end_um.x = internal_i32_to_um(rd_i32(rec, 21), true, "Tracks6 x2") - ab.origin_um.x;
            tr.end_um.y = internal_i32_to_um(rd_i32(rec, 25), true, "Tracks6 y2") - ab.origin_um.y;
            tr.width_um = internal_i32_to_um(rd_i32(rec, 29), false, "Tracks6 width");
            check_coord_um(tr.start_um.x, true, "Tracks6 x1");
            check_coord_um(tr.start_um.y, true, "Tracks6 y1");
            check_coord_um(tr.end_um.x, true, "Tracks6 x2");
            check_coord_um(tr.end_um.y, true, "Tracks6 y2");
            if (!tr.keepout && tr.width_um <= 0.0) {
                throw std::out_of_range("input.geometry: zero track width");
            }
            if (!tr.keepout && is_altium_copper_layer_name(tr.layer) && !has_copper_layer(tr.layer)) {
                add_issue(F::Layers, S::Unknown, tr.unique_id, "Track on undeclared copper layer: " + tr.layer);
            }
            ab.tracks.push_back(std::move(tr));
        }
        validate_section_header_count(cfb, "Tracks6", ab.tracks.size());
    }

    // 10. Arcs6/Data
    if (const std::string* arcs_stream = cfb.find_stream("Arcs6/Data")) {
        std::size_t off = 0;
        int idx = 0;
        while (off < arcs_stream->size()) {
            budget.expand(1, 1);
            const std::uint8_t obj_id = rd_u8(*arcs_stream, off++);
            if (obj_id != 1u) throw std::invalid_argument("input.geometry: unexpected object id in Arcs6/Data");
            if (off + 4 > arcs_stream->size()) throw std::invalid_argument("input.size: truncated Arcs6 length");
            const std::uint32_t len = rd_u32(*arcs_stream, off);
            off += 4;
            if (len < 45u || len > arcs_stream->size() - off) {
                throw std::invalid_argument("input.size: invalid Arcs6 record length");
            }
            const std::string_view rec(arcs_stream->data() + off, len);
            off += len;

            AltiumArc arc;
            arc.index = idx++;
            const std::uint8_t layer_id = rd_u8(rec, 0);
            const std::uint16_t flags = rd_u16(rec, 1);
            const std::int16_t net_idx = rd_i16(rec, 3);
            arc.layer = altium_layer_name(layer_id);
            arc.locked = (flags & 0x0004u) == 0u;
            arc.keepout = ((flags & 0x0020u) != 0u) || (arc.layer == "KeepOutLayer");
            arc.unique_id = lookup_uid("ARC", arc.index, {});
            std::tie(arc.net_index, arc.net) = resolve_net_index(net_idx, {}, arc.unique_id.empty() ? ("Arc#" + std::to_string(arc.index)) : arc.unique_id);
            arc.center_um.x = internal_i32_to_um(rd_i32(rec, 13), true, "Arcs6 cx") - ab.origin_um.x;
            arc.center_um.y = internal_i32_to_um(rd_i32(rec, 17), true, "Arcs6 cy") - ab.origin_um.y;
            check_coord_um(arc.center_um.x, true, "Arcs6 cx");
            check_coord_um(arc.center_um.y, true, "Arcs6 cy");
            arc.radius_um = internal_i32_to_um(rd_i32(rec, 21), false, "Arcs6 radius");
            arc.start_angle_deg = rd_f64(rec, 25);
            arc.end_angle_deg = rd_f64(rec, 33);
            arc.width_um = internal_i32_to_um(rd_i32(rec, 41), false, "Arcs6 width");
            if (!std::isfinite(arc.start_angle_deg) || !std::isfinite(arc.end_angle_deg) || arc.radius_um <= 0.0) {
                throw std::out_of_range("input.geometry: invalid arc radius or angles");
            }
            if (!arc.keepout && arc.width_um <= 0.0) {
                throw std::out_of_range("input.geometry: zero arc width");
            }
            ab.arcs.push_back(std::move(arc));
        }
        validate_section_header_count(cfb, "Arcs6", ab.arcs.size());
    }

    // 11. Vias6/Data
    if (const std::string* vias_stream = cfb.find_stream("Vias6/Data")) {
        std::size_t off = 0;
        int idx = 0;
        while (off < vias_stream->size()) {
            budget.expand(1, 1);
            const std::uint8_t obj_id = rd_u8(*vias_stream, off++);
            if (obj_id != 3u) throw std::invalid_argument("input.geometry: unexpected object id in Vias6/Data");
            if (off + 4 > vias_stream->size()) throw std::invalid_argument("input.size: truncated Vias6 length");
            const std::uint32_t len = rd_u32(*vias_stream, off);
            off += 4;
            if (len < 31u || len > vias_stream->size() - off) {
                throw std::invalid_argument("input.size: invalid Vias6 record length");
            }
            const std::string_view rec(vias_stream->data() + off, len);
            off += len;

            AltiumVia via;
            via.index = idx++;
            const std::uint16_t flags = rd_u16(rec, 1);
            const std::int16_t net_idx = rd_i16(rec, 3);
            via.locked = (flags & 0x0004u) == 0u;
            via.unique_id = lookup_uid("VIA", via.index, {});
            std::tie(via.net_index, via.net) = resolve_net_index(net_idx, {}, via.unique_id.empty() ? ("Via#" + std::to_string(via.index)) : via.unique_id);
            via.pos_um.x = internal_i32_to_um(rd_i32(rec, 13), true, "Vias6 x") - ab.origin_um.x;
            via.pos_um.y = internal_i32_to_um(rd_i32(rec, 17), true, "Vias6 y") - ab.origin_um.y;
            via.diameter_um = internal_i32_to_um(rd_i32(rec, 21), false, "Vias6 diameter");
            via.hole_size_um = internal_i32_to_um(rd_i32(rec, 25), false, "Vias6 hole");
            via.from_layer = altium_layer_name(rd_u8(rec, 29));
            via.to_layer = altium_layer_name(rd_u8(rec, 30));
            check_coord_um(via.pos_um.x, true, "Vias6 x");
            check_coord_um(via.pos_um.y, true, "Vias6 y");
            if (via.hole_size_um <= 0.0 || via.diameter_um <= 0.0 || via.hole_size_um > via.diameter_um ||
                !has_copper_layer(via.from_layer) || !has_copper_layer(via.to_layer) ||
                via.from_layer == via.to_layer) {
                add_issue(F::Spans, S::Unknown, via.unique_id.empty() ? ("Via#" + std::to_string(via.index)) : via.unique_id,
                          "Invalid via span or drill");
            }
            ab.vias.push_back(std::move(via));
        }
        validate_section_header_count(cfb, "Vias6", ab.vias.size());
    }

    // 12. Polygons6/Data (pour boundaries ONLY; actual filled copper comes strictly from Regions6).
    if (const std::string* poly_stream = cfb.find_stream("Polygons6/Data")) {
        const auto recs = read_pipe_stream(*poly_stream, budget);
        validate_section_header_count(cfb, "Polygons6", recs.size());
        for (std::size_t i = 0; i < recs.size(); ++i) {
            const auto& r = recs[i];
            AltiumPolygon poly;
            poly.index = static_cast<int>(i);
            if (auto it = r.find("NAME"); it != r.end()) poly.name = it->second;
            if (poly.name.empty()) poly.name = "Polygon#" + std::to_string(i);
            if (auto it = r.find("LAYER"); it != r.end()) poly.layer = canonicalize_altium_layer(it->second);
            if (auto it = r.find("UNIQUEID"); it != r.end()) poly.unique_id = it->second;
            poly.unique_id = lookup_uid("POLYGON", poly.index, poly.unique_id);
            const int raw_net = r.count("NETINDEX") ? parse_strict_int(r.at("NETINDEX"), "Polygons6 NETINDEX") : -1;
            const std::string raw_net_name = r.count("NET") ? r.at("NET") : "";
            std::tie(poly.net_index, poly.net) = resolve_net_index(raw_net, raw_net_name, poly.name);
            if (auto it = r.find("POURORDER"); it != r.end() && !it->second.empty()) {
                poly.pour_order = parse_strict_int(it->second, "Polygons6 POURORDER");
            }
            if (auto it = r.find("LOCKED"); it != r.end()) poly.locked = parse_bool_token(it->second, false);
            if (auto it = r.find("POURED"); it != r.end()) poly.metadata_poured = parse_bool_token(it->second, false);
            poly.has_actual_fill = false;
            poly.boundary_um = extract_indexed_polygon(r, "", ab.origin_um, true, "Polygons6 boundary");
            if (poly.boundary_um.size() < 3) {
                add_issue(F::Geometry, S::Unknown, poly.name, "Polygon boundary has fewer than 3 vertices");
            }
            if (!has_copper_layer(poly.layer)) {
                add_issue(F::Layers, S::Unknown, poly.name, "Polygon on unknown copper layer: " + poly.layer);
            }
            ab.polygons.push_back(std::move(poly));
        }
    }

    // 13. Regions6/Data: actual poured copper regions + voids/holes, split planes, keepouts, board cutouts.
    if (const std::string* reg_stream = cfb.find_stream("Regions6/Data")) {
        std::size_t off = 0;
        int idx = 0;
        while (off < reg_stream->size()) {
            budget.expand(1, 1);
            const std::uint8_t obj_id = rd_u8(*reg_stream, off++);
            if (obj_id != 11u) throw std::invalid_argument("input.geometry: unexpected object id in Regions6/Data");
            if (off + 4 > reg_stream->size()) throw std::invalid_argument("input.size: truncated Regions6 length");
            const std::uint32_t len = rd_u32(*reg_stream, off);
            off += 4;
            if (len < 25u || len > reg_stream->size() - off) {
                throw std::invalid_argument("input.size: invalid Regions6 record length");
            }
            const std::string_view rec(reg_stream->data() + off, len);
            off += len;

            AltiumRegion reg;
            reg.index = idx++;
            const std::uint8_t layer_id = rd_u8(rec, 0);
            const std::uint16_t flags = rd_u16(rec, 1);
            const std::int16_t net_idx = rd_i16(rec, 3);
            const std::int16_t poly_idx = rd_i16(rec, 9);
            reg.layer = altium_layer_name(layer_id);
            reg.locked = (flags & 0x0004u) == 0u;
            reg.polygon_index = poly_idx;
            const std::uint32_t kind_raw = rd_u32(rec, 13);
            const std::uint32_t params_len = rd_u32(rec, 17);
            std::size_t roff = 21;
            if (params_len > rec.size() - roff) {
                throw std::invalid_argument("input.size: Regions6 params length exceeds record");
            }
            const auto rparams = parse_pipe_params(rec.substr(roff, params_len));
            roff += params_len;

            if (auto it = rparams.find("UNIQUEID"); it != rparams.end()) reg.unique_id = it->second;
            for (const char* key : {"ISTEARDROP", "TEARDROP"})
                if (auto flag = rparams.find(key); flag != rparams.end())
                    reg.is_teardrop |= parse_bool_token(flag->second, false);
            reg.unique_id = lookup_uid("REGION", reg.index, reg.unique_id);
            if (auto it = rparams.find("POLYGONINDEX"); it != rparams.end() && reg.polygon_index < 0) {
                reg.polygon_index = parse_strict_int(it->second, "Regions6 POLYGONINDEX");
            }
            const std::string net_name_param = rparams.count("NET") ? rparams.at("NET") : "";
            std::tie(reg.net_index, reg.net) = resolve_net_index(
                net_idx, net_name_param, reg.unique_id.empty() ? ("Region#" + std::to_string(reg.index)) : reg.unique_id);

            const bool is_keepout_param = rparams.count("ISKEEPOUT") && parse_bool_token(rparams.at("ISKEEPOUT"), false);
            if (auto it = rparams.find("KEEPOUTRESTRICTIONS"); it != rparams.end()) {
                reg.keepout_restrictions = it->second;
            }
            if (kind_raw == 3u) reg.kind = AltiumRegionKind::BoardCutout;
            else if (is_keepout_param || (flags & 0x0020u) != 0u || reg.layer == "KeepOutLayer") reg.kind = AltiumRegionKind::Keepout;
            else if (kind_raw == 1u) reg.kind = AltiumRegionKind::Cutout;
            else if (kind_raw == 2u) reg.kind = AltiumRegionKind::Cavity;
            else reg.kind = AltiumRegionKind::Copper;

            reg.is_split_plane = is_altium_plane_layer_name(reg.layer) ||
                                 (rparams.count("SPLITPLANE") && parse_bool_token(rparams.at("SPLITPLANE"), false));

            if (roff + 4 > rec.size()) throw std::invalid_argument("input.size: Regions6 missing outline vertex count");
            const std::uint32_t outline_n = rd_u32(rec, roff);
            roff += 4;
            if (outline_n > (rec.size() - roff) / 16u) {
                throw std::invalid_argument("input.size: Regions6 outline vertices exceed record size");
            }
            budget.expand(outline_n, 1);
            reg.outline_um.reserve(outline_n);
            for (std::uint32_t vi = 0; vi < outline_n; ++vi) {
                const double x = internal_f64_to_um(rd_f64(rec, roff), true, "Regions6 x") - ab.origin_um.x;
                const double y = internal_f64_to_um(rd_f64(rec, roff + 8), true, "Regions6 y") - ab.origin_um.y;
                roff += 16;
                check_coord_um(x, true, "Regions6 x");
                check_coord_um(y, true, "Regions6 y");
                reg.outline_um.push_back({x, y});
            }

            if (roff + 4 <= rec.size()) {
                const std::uint32_t hole_count = rd_u32(rec, roff);
                roff += 4;
                for (std::uint32_t hi = 0; hi < hole_count; ++hi) {
                    if (roff + 4 > rec.size()) {
                        throw std::invalid_argument("input.size: Regions6 truncated hole vertex count");
                    }
                    const std::uint32_t hn = rd_u32(rec, roff);
                    roff += 4;
                    if (hn > (rec.size() - roff) / 16u) {
                        throw std::invalid_argument("input.size: Regions6 hole vertices exceed record size");
                    }
                    budget.expand(hn, 1);
                    std::vector<Vec2> hole;
                    hole.reserve(hn);
                    for (std::uint32_t vi = 0; vi < hn; ++vi) {
                        const double x = internal_f64_to_um(rd_f64(rec, roff), true, "Regions6 hole x") - ab.origin_um.x;
                        const double y = internal_f64_to_um(rd_f64(rec, roff + 8), true, "Regions6 hole y") - ab.origin_um.y;
                        roff += 16;
                        check_coord_um(x, true, "Regions6 hole x");
                        check_coord_um(y, true, "Regions6 hole y");
                        hole.push_back({x, y});
                    }
                    if (hole.size() >= 3) reg.voids_um.push_back(std::move(hole));
                }
            }

            if (reg.kind == AltiumRegionKind::BoardCutout && reg.outline_um.size() >= 3) {
                ab.cutouts_um.push_back(reg.outline_um);
            } else if (reg.kind == AltiumRegionKind::Copper && reg.outline_um.size() >= 3 &&
                       reg.polygon_index >= 0 && static_cast<std::size_t>(reg.polygon_index) < ab.polygons.size()) {
                ab.polygons[static_cast<std::size_t>(reg.polygon_index)].has_actual_fill = true;
            }
            ab.regions.push_back(std::move(reg));
        }
        validate_section_header_count(cfb, "Regions6", ab.regions.size());
    }

    // Verify outline presence.
    if (ab.outlines_um.empty()) {
        facts.states[F::Outline] = S::Absent;
        add_issue(F::Outline, S::Absent, "Board6/Data", "Missing board outline polygon");
    } else {
        facts.states[F::Outline] = S::Supplied;
    }

    // Strictly distinguish polygon boundaries from actual filled copper.
    for (const auto& poly : ab.polygons) {
        if (!poly.has_actual_fill) {
            add_issue(F::Fills, S::Absent, poly.name,
                      "Polygon boundary has no actual poured copper in Regions6");
        }
    }

    // 14. Rules6/Data: parse rules, sort by priority, and fail closed on unsupported scopes.
    if (const std::string* rules_stream = cfb.find_stream("Rules6/Data")) {
        const auto recs = read_pipe_stream(*rules_stream, budget, /*allow_rule_u16_prefix=*/true);
        validate_section_header_count(cfb, "Rules6", recs.size());
        for (std::size_t i = 0; i < recs.size(); ++i) {
            const auto& r = recs[i];
            AltiumRule rule;
            rule.index = static_cast<int>(i);
            if (auto it = r.find("NAME"); it != r.end()) rule.name = it->second;
            if (rule.name.empty()) rule.name = "Rule#" + std::to_string(i);
            if (auto it = r.find("RULEKIND"); it != r.end()) rule.kind = it->second;
            if (auto it = r.find("UNIQUEID"); it != r.end()) rule.unique_id = it->second;
            if (auto it = r.find("PRIORITY"); it != r.end() && !it->second.empty()) {
                rule.priority = parse_strict_int(it->second, "Rules6 PRIORITY");
            }
            if (auto it = r.find("ENABLED"); it != r.end()) rule.enabled = parse_bool_token(it->second, true);
            if (auto it = r.find("SCOPE1EXPRESSION"); it != r.end()) rule.scope1 = it->second;
            if (auto it = r.find("SCOPE2EXPRESSION"); it != r.end()) rule.scope2 = it->second;
            rule.raw_params = r;

            if (equals_icase(rule.kind, "Clearance")) {
                if (auto it = r.find("GAP"); it != r.end()) {
                    rule.gap_um = parse_altium_length_um(it->second, false, "Rules6 GAP");
                }
                const auto s1 = parse_rule_scope(rule.scope1);
                const auto s2 = parse_rule_scope(rule.scope2);
                const bool s1_ok = s1.kind != ParsedScope::Kind::Unsupported;
                const bool s2_ok = s2.kind != ParsedScope::Kind::Unsupported;
                const bool asymmetric_pair = (s1.kind != ParsedScope::Kind::All && s2.kind != ParsedScope::Kind::All);
                if (!s1_ok || !s2_ok || asymmetric_pair || !rule.gap_um.has_value()) {
                    rule.supported = false;
                    rule.unsupported_reason = !rule.gap_um.has_value()
                                                  ? "Clearance rule missing GAP"
                                                  : "Unsupported clearance rule scope: '" + rule.scope1 + "' / '" + rule.scope2 + "'";
                }
            } else if (equals_icase(rule.kind, "Width")) {
                if (auto it = r.find("MINLIMIT"); it != r.end()) {
                    rule.min_width_um = parse_altium_length_um(it->second, false, "Rules6 MINLIMIT");
                }
                if (auto it = r.find("PREFLIMIT"); it != r.end()) {
                    rule.pref_width_um = parse_altium_length_um(it->second, false, "Rules6 PREFLIMIT");
                }
                if (auto it = r.find("MAXLIMIT"); it != r.end()) {
                    rule.max_width_um = parse_altium_length_um(it->second, false, "Rules6 MAXLIMIT");
                }
                const auto s1 = parse_rule_scope(rule.scope1);
                if (s1.kind == ParsedScope::Kind::Unsupported || !rule.pref_width_um.has_value() ||
                    *rule.pref_width_um <= 0.0 ||
                    (rule.min_width_um.has_value() && *rule.min_width_um > *rule.pref_width_um)) {
                    rule.supported = false;
                    rule.unsupported_reason = "Unsupported width rule scope or bounds: '" + rule.scope1 + "'";
                }
            } else if (equals_icase(rule.kind, "RoutingViaStyle")) {
                if (auto it = r.find("WIDTH"); it != r.end()) {
                    rule.via_diameter_um = parse_altium_length_um(it->second, false, "Rules6 via WIDTH");
                }
                if (auto it = r.find("HOLEWIDTH"); it != r.end()) {
                    rule.via_hole_um = parse_altium_length_um(it->second, false, "Rules6 via HOLEWIDTH");
                }
                const auto s1 = parse_rule_scope(rule.scope1);
                if (s1.kind == ParsedScope::Kind::Unsupported || !rule.via_diameter_um.has_value() ||
                    !rule.via_hole_um.has_value() || *rule.via_hole_um <= 0.0 ||
                    *rule.via_hole_um >= *rule.via_diameter_um) {
                    rule.supported = false;
                    rule.unsupported_reason = "Unsupported RoutingViaStyle rule: '" + rule.scope1 + "'";
                }
            } else {
                rule.supported = false;
                rule.unsupported_reason = "Unsupported Altium rule kind: " + rule.kind;
            }

            if (rule.enabled && !rule.supported) {
                add_issue(F::Rules, S::Unsupported, rule.name, rule.unsupported_reason);
            }
            ab.rules.push_back(std::move(rule));
        }
    }

    // Check that enabled clearance and width rules exist.
    const bool has_clearance = std::any_of(ab.rules.begin(), ab.rules.end(), [](const AltiumRule& r) {
        return r.enabled && r.supported && equals_icase(r.kind, "Clearance");
    });
    const bool has_width = std::any_of(ab.rules.begin(), ab.rules.end(), [](const AltiumRule& r) {
        return r.enabled && r.supported && equals_icase(r.kind, "Width");
    });
    if (has_clearance && has_width) {
        facts.states[F::Rules] = S::Supplied;
    } else {
        facts.states[F::Rules] = S::Absent;
        add_issue(F::Rules, S::Absent, "Rules6/Data",
                  "Missing enabled Clearance or Width routing rules");
    }
}

Board build_routing_board(const AltiumBoard& ab, const InputFacts& facts, std::string_view source_name) {
    Board board;
    board.name = stem_name(source_name);
    board.resolution_unit = "um";
    board.resolution_value = 10.0;
    board.input = facts;

    // If core header/board streams are absent or unsupported, do not emit any routing copper.
    if (facts.states.count(InputFact::Layers) && facts.states.at(InputFact::Layers) != InputState::Supplied) {
        return board;
    }
    if (facts.states.count(InputFact::Geometry) && facts.states.at(InputFact::Geometry) != InputState::Supplied) {
        return board;
    }

    // 1. Copper layers
    for (const auto& lname : ab.copper_layers) {
        board.layers.push_back({lname, is_altium_plane_layer_name(lname)});
    }
    auto layer_idx = [&](std::string_view lname) -> int {
        return board.layer_index(std::string(lname));
    };

    // 2. Outlines and board cutouts (canonical bbox order)
    auto poly_bbox_key = [](const std::vector<Vec2>& pts) {
        Box bb;
        for (const Vec2& p : pts) bb.add(p);
        return std::tuple<double, double, double, double, std::size_t>{bb.x0, bb.y0, bb.x1, bb.y1, pts.size()};
    };
    board.boundaries = ab.outlines_um;
    std::sort(board.boundaries.begin(), board.boundaries.end(),
              [&](const auto& a, const auto& b) { return poly_bbox_key(a) < poly_bbox_key(b); });
    for (const auto& cut : ab.cutouts_um) {
        if (cut.size() < 3) continue;
        Shape sh = Shape::polygon(cut);
        board.cutouts.push_back(sh);
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = -1;
        ko.shape = std::move(sh);
        ko.name = "Altium board cutout";
        board.keepouts.push_back(std::move(ko));
    }
    std::sort(board.cutouts.begin(), board.cutouts.end(), [](const Shape& a, const Shape& b) {
        const Box ba = a.bbox(), bb = b.bbox();
        return std::tie(ba.x0, ba.y0, ba.x1, ba.y1) < std::tie(bb.x0, bb.y0, bb.x1, bb.y1);
    });

    // 3. Rules sorted by Altium priority (1 = highest; canonical name tie-break).
    std::vector<const AltiumRule*> sorted_rules;
    for (const auto& r : ab.rules) {
        if (r.enabled && r.supported) sorted_rules.push_back(&r);
    }
    std::sort(sorted_rules.begin(), sorted_rules.end(), [](const AltiumRule* a, const AltiumRule* b) {
        return std::tie(a->priority, a->name, a->kind, a->scope1, a->scope2, a->index) <
               std::tie(b->priority, b->name, b->kind, b->scope1, b->scope2, b->index);
    });

    // Establish board defaults from highest-priority global ("All") rules.
    for (const AltiumRule* r : sorted_rules) {
        const auto s1 = parse_rule_scope(r->scope1);
        const auto s2 = parse_rule_scope(r->scope2);
        if (equals_icase(r->kind, "Clearance") && s1.kind == ParsedScope::Kind::All &&
            s2.kind == ParsedScope::Kind::All && r->gap_um.has_value()) {
            board.default_clearance = *r->gap_um;
            break;
        }
    }
    for (const AltiumRule* r : sorted_rules) {
        const auto s1 = parse_rule_scope(r->scope1);
        if (equals_icase(r->kind, "Width") && s1.kind == ParsedScope::Kind::All && r->pref_width_um.has_value()) {
            board.default_width = *r->pref_width_um;
            break;
        }
    }

    // Via padstacks from RoutingViaStyle rules.
    auto add_via_padstack = [&](const std::string& name, double diam, double drill, int top, int bot) -> int {
        for (std::size_t i = 0; i < board.vias.size(); ++i) {
            const auto& v = board.vias[i];
            if (std::abs(v.diameter - diam) <= 1e-6 && std::abs(v.drill - drill) <= 1e-6 &&
                v.top == top && v.bot == bot) {
                return static_cast<int>(i);
            }
        }
        ViaPadstack vp;
        vp.name = name;
        vp.diameter = diam;
        vp.drill = drill;
        vp.top = top;
        vp.bot = bot;
        const int last_layer = board.layers.empty() ? 0 : static_cast<int>(board.layers.size()) - 1;
        if (top == 0 && bot == last_layer) {
            vp.kind = ViaKind::Through;
        } else if (top == 0 || bot == last_layer) {
            vp.kind = ViaKind::Blind;
            vp.layer_from = top;
            vp.layer_to = bot;
        } else {
            vp.kind = ViaKind::Buried;
            vp.layer_from = top;
            vp.layer_to = bot;
        }
        board.vias.push_back(std::move(vp));
        return static_cast<int>(board.vias.size()) - 1;
    };

    const int last_cu = board.layers.empty() ? 0 : static_cast<int>(board.layers.size()) - 1;
    std::vector<std::pair<const AltiumRule*, int>> via_rule_padstacks;
    for (const AltiumRule* r : sorted_rules) {
        if (equals_icase(r->kind, "RoutingViaStyle") && r->via_diameter_um && r->via_hole_um) {
            const int vi = add_via_padstack("Via_" + r->name, *r->via_diameter_um, *r->via_hole_um, 0, last_cu);
            via_rule_padstacks.push_back({r, vi});
        }
    }

    // 4. Nets in canonical sorted name order, with prioritized Clearance, Width, and RoutingViaStyle rules.
    std::vector<std::size_t> net_order(ab.nets.size());
    for (std::size_t i = 0; i < net_order.size(); ++i) net_order[i] = i;
    std::sort(net_order.begin(), net_order.end(), [&](std::size_t a, std::size_t b) {
        return std::tie(ab.nets[a].name, ab.nets[a].index) < std::tie(ab.nets[b].name, ab.nets[b].index);
    });
    std::vector<int> old_to_new_net(ab.nets.size(), -1);
    auto remap_net = [&](int old_idx) -> int {
        if (old_idx < 0 || static_cast<std::size_t>(old_idx) >= old_to_new_net.size()) return -1;
        return old_to_new_net[static_cast<std::size_t>(old_idx)];
    };

    for (std::size_t oi : net_order) {
        const auto& anet = ab.nets[oi];
        Net n;
        n.name = anet.name;
        n.width = board.default_width;
        n.clearance = board.default_clearance;
        std::vector<std::string> sorted_classes = anet.classes;
        std::sort(sorted_classes.begin(), sorted_classes.end());
        sorted_classes.erase(std::unique(sorted_classes.begin(), sorted_classes.end()), sorted_classes.end());
        for (std::size_t ci = 0; ci < sorted_classes.size(); ++ci) {
            if (ci > 0) n.class_name += ",";
            n.class_name += sorted_classes[ci];
        }
        for (const AltiumRule* r : sorted_rules) {
            if (!equals_icase(r->kind, "Clearance") || !r->gap_um) continue;
            const auto s1 = parse_rule_scope(r->scope1);
            const auto s2 = parse_rule_scope(r->scope2);
            const bool match = (s1.kind == ParsedScope::Kind::All && scope_matches_net(s2, anet)) ||
                               (s2.kind == ParsedScope::Kind::All && scope_matches_net(s1, anet));
            if (match) {
                n.clearance = *r->gap_um;
                break;
            }
        }
        for (const AltiumRule* r : sorted_rules) {
            if (!equals_icase(r->kind, "Width") || !r->pref_width_um) continue;
            const auto s1 = parse_rule_scope(r->scope1);
            if (scope_matches_net(s1, anet)) {
                n.width = *r->pref_width_um;
                if (r->min_width_um) n.min_width = *r->min_width_um;
                break;
            }
        }
        for (const auto& [r, vi] : via_rule_padstacks) {
            const auto s1 = parse_rule_scope(r->scope1);
            if (scope_matches_net(s1, anet)) {
                n.via = vi;
                break;
            }
        }
        old_to_new_net[oi] = static_cast<int>(board.nets.size());
        board.nets.push_back(std::move(n));
    }

    // 5. Pads and per-layer copper / holes in canonical pad order
    std::vector<std::size_t> pad_order(ab.pads.size());
    for (std::size_t i = 0; i < pad_order.size(); ++i) pad_order[i] = i;
    std::sort(pad_order.begin(), pad_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& pa = ab.pads[a];
        const auto& pb = ab.pads[b];
        return std::tie(pa.component, pa.designator, pa.pos_um.x, pa.pos_um.y, pa.layer, pa.unique_id, pa.index) <
               std::tie(pb.component, pb.designator, pb.pos_um.x, pb.pos_um.y, pb.layer, pb.unique_id, pb.index);
    });
    for (std::size_t pi : pad_order) {
        const auto& ap = ab.pads[pi];
        const int new_net = remap_net(ap.net_index);
        Pad p;
        p.ref = ap.component;
        p.pin = ap.designator;
        p.net = new_net;
        p.pos = ap.pos_um;
        for (const auto& lg : ap.layer_shapes) {
            const int li = layer_idx(lg.layer);
            if (li < 0) continue;
            if (lg.shape != AltiumPadShapeKind::Custom && (lg.x_size_um <= 0.0 || lg.y_size_um <= 0.0)) continue;
            p.copper.push_back({li, make_pad_layer_shape(ap, lg)});
        }
        std::sort(p.copper.begin(), p.copper.end(),
                  [](const LayerShape& a, const LayerShape& b) { return a.layer < b.layer; });
        // Unplated hole or slot acts as a keepout / hole clearance on all copper layers.
        if (ap.hole_size_um > 0.0) {
            const Transform tf{ap.pos_um, ap.rotation_deg, ap.mirrored};
            Shape hole_sh = Shape::circle(ap.pos_um, ap.hole_size_um * 0.5);
            if (ap.hole_kind == AltiumHoleKind::Slot && ap.slot_length_um > ap.hole_size_um) {
                const double half_span = (ap.slot_length_um - ap.hole_size_um) * 0.5;
                const Transform slot_tf{ap.pos_um, ap.rotation_deg + ap.slot_rotation_deg, ap.mirrored};
                hole_sh = slot_tf.apply(Shape::capsule({-half_span, 0.0}, {half_span, 0.0}, ap.hole_size_um * 0.5));
            } else if (ap.hole_kind == AltiumHoleKind::Square) {
                const double hr = ap.hole_size_um * 0.5;
                hole_sh = tf.apply(Shape::rect(-hr, -hr, hr, hr));
            }
            if (!ap.plated) {
                Keepout ko;
                ko.kind = Keepout::Kind::All;
                ko.layer = -1;
                ko.shape = hole_sh;
                ko.name = "Altium NPTH " + ap.component + "-" + ap.designator;
                board.keepouts.push_back(std::move(ko));
            }
            PadClearance pc;
            pc.uuid = ap.unique_id;
            pc.net = new_net;
            pc.copper = p.copper;
            pc.holes.push_back(std::move(hole_sh));
            board.pad_clearances.push_back(std::move(pc));
        }
        const int pad_idx = static_cast<int>(board.pads.size());
        board.pads.push_back(std::move(p));
        if (new_net >= 0 && static_cast<std::size_t>(new_net) < board.nets.size() &&
            !board.pads.back().copper.empty()) {
            board.nets[static_cast<std::size_t>(new_net)].pads.push_back(pad_idx);
        }
    }

    // 6. Tracks and arcs in canonical order (locked/existing copper -> FixedWire; keepout tracks/arcs -> Keepout).
    std::vector<std::size_t> track_order(ab.tracks.size());
    for (std::size_t i = 0; i < track_order.size(); ++i) track_order[i] = i;
    std::sort(track_order.begin(), track_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& ta = ab.tracks[a];
        const auto& tb = ab.tracks[b];
        const int na = remap_net(ta.net_index), nb = remap_net(tb.net_index);
        const int la = layer_idx(ta.layer), lb = layer_idx(tb.layer);
        return std::tie(ta.keepout, na, la, ta.start_um.x, ta.start_um.y, ta.end_um.x, ta.end_um.y, ta.width_um,
                        ta.unique_id, ta.index) <
               std::tie(tb.keepout, nb, lb, tb.start_um.x, tb.start_um.y, tb.end_um.x, tb.end_um.y, tb.width_um,
                        tb.unique_id, tb.index);
    });
    for (std::size_t ti : track_order) {
        const auto& tr = ab.tracks[ti];
        if (tr.keepout) {
            Keepout ko;
            ko.kind = Keepout::Kind::All;
            ko.layer = (tr.layer == "KeepOutLayer") ? -1 : layer_idx(tr.layer);
            ko.shape = Shape::capsule(tr.start_um, tr.end_um, std::max(tr.width_um * 0.5, 1.0));
            ko.name = "Altium keepout track";
            board.keepouts.push_back(std::move(ko));
            continue;
        }
        const int li = layer_idx(tr.layer);
        if (li < 0) continue;
        board.fixed_wires.push_back({remap_net(tr.net_index), li, tr.width_um, {tr.start_um, tr.end_um}});
    }

    std::vector<std::size_t> arc_order(ab.arcs.size());
    for (std::size_t i = 0; i < arc_order.size(); ++i) arc_order[i] = i;
    std::sort(arc_order.begin(), arc_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& aa = ab.arcs[a];
        const auto& ab_i = ab.arcs[b];
        const int na = remap_net(aa.net_index), nb = remap_net(ab_i.net_index);
        const int la = layer_idx(aa.layer), lb = layer_idx(ab_i.layer);
        return std::tie(aa.keepout, na, la, aa.center_um.x, aa.center_um.y, aa.radius_um, aa.start_angle_deg,
                        aa.end_angle_deg, aa.width_um, aa.unique_id, aa.index) <
               std::tie(ab_i.keepout, nb, lb, ab_i.center_um.x, ab_i.center_um.y, ab_i.radius_um, ab_i.start_angle_deg,
                        ab_i.end_angle_deg, ab_i.width_um, ab_i.unique_id, ab_i.index);
    });
    for (std::size_t ai : arc_order) {
        const auto& arc = ab.arcs[ai];
        double chord_error_um = 0.0;
        const auto pts = discretize_arc(arc, chord_error_um);
        if (arc.keepout) {
            const int li = (arc.layer == "KeepOutLayer") ? -1 : layer_idx(arc.layer);
            for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
                Keepout ko;
                ko.kind = Keepout::Kind::All;
                ko.layer = li;
                ko.shape = Shape::capsule(pts[i], pts[i + 1], std::max(arc.width_um * 0.5, 1.0) + chord_error_um);
                ko.name = "Altium keepout arc";
                board.keepouts.push_back(std::move(ko));
            }
            continue;
        }
        const int li = layer_idx(arc.layer);
        if (li < 0) continue;
        board.fixed_wires.push_back({remap_net(arc.net_index), li, arc.width_um, pts});
    }

    // 7. Vias in canonical order, with geometry-based deterministic padstack names
    std::vector<std::size_t> via_order(ab.vias.size());
    for (std::size_t i = 0; i < via_order.size(); ++i) via_order[i] = i;
    std::sort(via_order.begin(), via_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& va = ab.vias[a];
        const auto& vb = ab.vias[b];
        int la0 = layer_idx(va.from_layer), la1 = layer_idx(va.to_layer);
        int lb0 = layer_idx(vb.from_layer), lb1 = layer_idx(vb.to_layer);
        if (la0 > la1) std::swap(la0, la1);
        if (lb0 > lb1) std::swap(lb0, lb1);
        const int na = remap_net(va.net_index), nb = remap_net(vb.net_index);
        return std::tie(na, la0, la1, va.pos_um.x, va.pos_um.y, va.diameter_um, va.hole_size_um, va.unique_id,
                        va.index) <
               std::tie(nb, lb0, lb1, vb.pos_um.x, vb.pos_um.y, vb.diameter_um, vb.hole_size_um, vb.unique_id,
                        vb.index);
    });
    for (std::size_t vi : via_order) {
        const auto& via = ab.vias[vi];
        int l0 = layer_idx(via.from_layer);
        int l1 = layer_idx(via.to_layer);
        if (l0 < 0 || l1 < 0) continue;
        if (l0 > l1) std::swap(l0, l1);
        const std::string ps_name = "Via[" + std::to_string(l0) + "-" + std::to_string(l1) + "]_" +
                                    std::to_string(static_cast<int>(std::llround(via.diameter_um))) + ":" +
                                    std::to_string(static_cast<int>(std::llround(via.hole_size_um))) + "_um";
        const int vp_idx = add_via_padstack(ps_name, via.diameter_um, via.hole_size_um, l0, l1);
        FixedVia fv;
        fv.net = remap_net(via.net_index);
        fv.padstack = vp_idx;
        fv.pos = via.pos_um;
        fv.kind = board.vias[static_cast<std::size_t>(vp_idx)].kind;
        fv.layer_from = l0;
        fv.layer_to = l1;
        board.fixed_vias.push_back(std::move(fv));
    }

    // 8. Regions in canonical order (actual poured copper -> Plane + FixedCopper Keepout; keepout regions -> Keepout).
    std::vector<std::size_t> reg_order(ab.regions.size());
    for (std::size_t i = 0; i < reg_order.size(); ++i) reg_order[i] = i;
    std::sort(reg_order.begin(), reg_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& ra = ab.regions[a];
        const auto& rb = ab.regions[b];
        const int na = remap_net(ra.net_index), nb = remap_net(rb.net_index);
        const int la = layer_idx(ra.layer), lb = layer_idx(rb.layer);
        const auto bba = poly_bbox_key(ra.outline_um);
        const auto bbb = poly_bbox_key(rb.outline_um);
        return std::tuple<int, bool, int, int, decltype(bba), const std::string&, int>{
                   static_cast<int>(ra.kind), ra.is_split_plane, la, na, bba, ra.unique_id, ra.index} <
               std::tuple<int, bool, int, int, decltype(bbb), const std::string&, int>{
                   static_cast<int>(rb.kind), rb.is_split_plane, lb, nb, bbb, rb.unique_id, rb.index};
    });
    for (std::size_t ri : reg_order) {
        const auto& reg = ab.regions[ri];
        if (reg.outline_um.size() < 3) continue;
        if (reg.kind == AltiumRegionKind::Keepout) {
            Keepout ko;
            const std::string restr = to_upper_ascii(reg.keepout_restrictions);
            if (restr.find("VIA") != std::string::npos && restr.find("TRACK") == std::string::npos) {
                ko.kind = Keepout::Kind::Via;
            } else if (restr.find("TRACK") != std::string::npos && restr.find("VIA") == std::string::npos) {
                ko.kind = Keepout::Kind::Wire;
            } else {
                ko.kind = Keepout::Kind::All;
            }
            ko.layer = (reg.layer == "KeepOutLayer") ? -1 : layer_idx(reg.layer);
            ko.shape = Shape::polygon(reg.outline_um);
            for (const auto& v : reg.voids_um) {
                if (v.size() >= 3) ko.shape.holes.push_back(Shape::polygon(v));
            }
            ko.name = "Altium keepout region";
            board.keepouts.push_back(std::move(ko));
            continue;
        }
        if (reg.kind == AltiumRegionKind::Copper) {
            const int li = layer_idx(reg.layer);
            if (li < 0) continue;
            const int new_net = remap_net(reg.net_index);
            // A fillet is fixed copper. It cannot supply a reference plane.
            if (!reg.is_teardrop) {
                Plane pl;
                pl.net = new_net;
                pl.layer = li;
                pl.outline = reg.outline_um;
                pl.windows = reg.voids_um;
                board.planes.push_back(std::move(pl));
            }

            // Protect actual filled copper islands from foreign nets while leaving voids open.
            if (!reg.is_split_plane && new_net >= 0) {
                Keepout ko;
                ko.kind = Keepout::Kind::All;
                ko.layer = li;
                ko.allowed_net = new_net;
                ko.shape = Shape::polygon(reg.outline_um);
                for (const auto& v : reg.voids_um) {
                    if (v.size() >= 3) ko.shape.holes.push_back(Shape::polygon(v));
                }
                ko.name = reg.is_teardrop ? "Altium teardrop" : "Altium poured copper";
                board.keepouts.push_back(std::move(ko));
            }
        }
    }

    std::sort(board.keepouts.begin(), board.keepouts.end(), [](const Keepout& a, const Keepout& b) {
        const Box ba = a.shape.bbox(), bb = b.shape.bbox();
        return std::tuple<int, int, int, const std::string&, double, double, double, double>{
                   a.layer, static_cast<int>(a.kind), a.allowed_net, a.name, ba.x0, ba.y0, ba.x1, ba.y1} <
               std::tuple<int, int, int, const std::string&, double, double, double, double>{
                   b.layer, static_cast<int>(b.kind), b.allowed_net, b.name, bb.x0, bb.y0, bb.x1, bb.y1};
    });

    return board;
}

void apply_project_variant(AltiumBoard& ab, const AltiumProject& project,
                           const std::string& selected_board_rel, std::string_view requested_variant) {
    ab.project_name = project.name;
    ab.selected_board_path = selected_board_rel;
    ab.available_variants.clear();
    for (const auto& v : project.variants) ab.available_variants.push_back(v.name);
    if (requested_variant.empty()) return;

    const AltiumProjectVariant* chosen = nullptr;
    for (const auto& v : project.variants) {
        if (v.name == requested_variant || (!v.unique_id.empty() && v.unique_id == requested_variant)) {
            chosen = &v;
            break;
        }
    }
    if (!chosen) {
        throw std::invalid_argument("input.variant: unknown project variant: " + std::string(requested_variant));
    }
    ab.selected_variant = chosen->name;
    for (const auto& var : chosen->variations) {
        for (auto& comp : ab.components) {
            const bool match = (!var.designator.empty() && equals_icase(comp.designator, var.designator)) ||
                               (!var.unique_id.empty() && comp.unique_id == var.unique_id);
            if (!match) continue;
            if (var.kind == 1) {
                comp.fitted = false;
                comp.variant_state = AltiumVariantState::NotFitted;
            } else if (var.kind == 2) {
                comp.fitted = true;
                comp.variant_state = AltiumVariantState::Alternate;
                comp.alternate_part = var.alternate_part;
            } else {
                comp.fitted = true;
                comp.variant_state = AltiumVariantState::Fitted;
                if (!var.alternate_part.empty()) comp.alternate_part = var.alternate_part;
            }
            for (const auto& [k, val] : var.param_overrides) {
                comp.properties[to_upper_ascii(k)] = val;
                if (equals_icase(k, "Comment")) comp.comment = val;
            }
        }
    }
}

}  // namespace

const std::string* AltiumCfbArchive::find_stream(std::string_view path) const {
    const auto exact = streams.find(std::string(path));
    if (exact != streams.end()) return &exact->second;
    for (const auto& [k, v] : streams) {
        if (equals_icase(k, path)) return &v;
    }
    return nullptr;
}

AltiumCfbArchive read_altium_cfb(std::string_view bytes, InputBudget budget) {
    if (bytes.size() < 512u) {
        throw std::invalid_argument("input.size: CFB container smaller than 512-byte header");
    }
    budget.member(bytes.size(), bytes.size());

    for (std::size_t i = 0; i < 8; ++i) {
        if (static_cast<std::uint8_t>(bytes[i]) != kCfbMagic[i]) {
            throw std::invalid_argument("input.geometry: invalid CFB magic signature");
        }
    }

    AltiumCfbArchive archive;
    archive.minor_version = rd_u16(bytes, 24);
    archive.major_version = rd_u16(bytes, 26);
    const std::uint16_t byte_order = rd_u16(bytes, 28);
    const std::uint16_t sector_shift = rd_u16(bytes, 30);
    const std::uint16_t mini_shift = rd_u16(bytes, 32);

    if (byte_order != 0xFFFEu) {
        throw std::invalid_argument("input.geometry: invalid CFB byte order");
    }
    if ((archive.major_version == 3u && sector_shift != 9u) ||
        (archive.major_version == 4u && sector_shift != 12u) ||
        (archive.major_version != 3u && archive.major_version != 4u)) {
        throw std::invalid_argument("input.geometry: unsupported CFB version or sector shift");
    }
    if (mini_shift != 6u) {
        throw std::invalid_argument("input.geometry: unsupported CFB mini-sector shift");
    }

    archive.sector_size = std::size_t{1} << sector_shift;
    archive.mini_sector_size = std::size_t{1} << mini_shift;
    if (bytes.size() < archive.sector_size) {
        throw std::invalid_argument("input.size: CFB container smaller than sector size");
    }
    const std::size_t total_sectors = (bytes.size() - archive.sector_size) / archive.sector_size;

    const std::uint32_t num_fat_sectors = rd_u32(bytes, 44);
    const std::uint32_t first_dir_sector = rd_u32(bytes, 48);
    const std::uint32_t mini_cutoff = rd_u32(bytes, 56);
    const std::uint32_t first_minifat_sector = rd_u32(bytes, 60);
    const std::uint32_t num_minifat_sectors = rd_u32(bytes, 64);
    const std::uint32_t first_difat_sector = rd_u32(bytes, 68);
    const std::uint32_t num_difat_sectors = rd_u32(bytes, 72);

    auto sector_slice = [&](std::uint32_t sec) -> std::string_view {
        if (sec > kCfbMaxRegSect || static_cast<std::size_t>(sec) >= total_sectors) {
            throw std::invalid_argument("input.geometry: CFB sector index out of range");
        }
        const std::size_t off = archive.sector_size + static_cast<std::size_t>(sec) * archive.sector_size;
        return bytes.substr(off, archive.sector_size);
    };

    // Collect FAT sector indices from header DIFAT (109 entries) plus DIFAT chain.
    std::vector<std::uint32_t> fat_sectors;
    for (std::size_t i = 0; i < 109; ++i) {
        const std::uint32_t sec = rd_u32(bytes, 76 + i * 4u);
        if (sec == kCfbFreeSect || sec == kCfbEndOfChain) continue;
        if (sec > kCfbMaxRegSect || static_cast<std::size_t>(sec) >= total_sectors) {
            throw std::invalid_argument("input.geometry: out-of-range FAT sector in CFB header");
        }
        fat_sectors.push_back(sec);
    }

    if (first_difat_sector != kCfbEndOfChain && first_difat_sector != kCfbFreeSect) {
        std::vector<std::uint8_t> visited_difat(total_sectors, 0u);
        std::uint32_t cur = first_difat_sector;
        std::uint32_t steps = 0;
        const std::size_t entries_per_difat = archive.sector_size / 4u - 1u;
        while (cur != kCfbEndOfChain && cur != kCfbFreeSect) {
            if (cur > kCfbMaxRegSect || static_cast<std::size_t>(cur) >= total_sectors) {
                throw std::invalid_argument("input.geometry: out-of-range DIFAT sector");
            }
            if (visited_difat[cur]) throw std::invalid_argument("input.cycle: cyclic CFB DIFAT chain");
            visited_difat[cur] = 1u;
            if (++steps > num_difat_sectors + 1u || steps > total_sectors) {
                throw std::invalid_argument("input.cycle: DIFAT chain exceeds declared sector count");
            }
            const std::string_view slice = sector_slice(cur);
            for (std::size_t i = 0; i < entries_per_difat; ++i) {
                const std::uint32_t fsec = rd_u32(slice, i * 4u);
                if (fsec == kCfbFreeSect || fsec == kCfbEndOfChain) continue;
                if (fsec > kCfbMaxRegSect || static_cast<std::size_t>(fsec) >= total_sectors) {
                    throw std::invalid_argument("input.geometry: out-of-range FAT sector in DIFAT");
                }
                fat_sectors.push_back(fsec);
            }
            cur = rd_u32(slice, entries_per_difat * 4u);
        }
    }

    if (fat_sectors.empty() || (num_fat_sectors > 0 && fat_sectors.size() < num_fat_sectors)) {
        throw std::invalid_argument("input.size: missing FAT sectors in CFB header");
    }
    if (num_fat_sectors > 0 && fat_sectors.size() > num_fat_sectors) {
        fat_sectors.resize(num_fat_sectors);
    }

    const std::size_t fat_per_sec = archive.sector_size / 4u;
    budget.expand(fat_sectors.size(), fat_per_sec);
    std::vector<std::uint32_t> fat;
    fat.reserve(fat_sectors.size() * fat_per_sec);
    for (std::uint32_t fsec : fat_sectors) {
        const std::string_view slice = sector_slice(fsec);
        for (std::size_t i = 0; i < fat_per_sec; ++i) fat.push_back(rd_u32(slice, i * 4u));
    }

    auto read_regular_chain = [&](std::uint32_t start, std::optional<std::uint64_t> expected_size) -> std::string {
        if (expected_size.has_value() && *expected_size == 0u) return {};
        if (start == kCfbEndOfChain || start == kCfbFreeSect) {
            if (expected_size.has_value() && *expected_size > 0u) {
                throw std::invalid_argument("input.size: truncated CFB stream chain");
            }
            return {};
        }
        std::vector<std::uint8_t> visited(std::min(total_sectors, fat.size()), 0u);
        std::vector<std::uint32_t> chain;
        std::uint32_t cur = start;
        while (cur != kCfbEndOfChain) {
            if (cur > kCfbMaxRegSect || static_cast<std::size_t>(cur) >= visited.size()) {
                throw std::invalid_argument("input.geometry: CFB FAT chain points out of range");
            }
            if (visited[cur]) throw std::invalid_argument("input.cycle: cyclic CFB FAT chain");
            visited[cur] = 1u;
            chain.push_back(cur);
            const std::uint32_t next = fat[cur];
            if (next == kCfbFreeSect || next == kCfbFatSect || next == kCfbDifSect) {
                throw std::invalid_argument("input.geometry: invalid next sector in CFB FAT chain");
            }
            cur = next;
        }
        const std::uint64_t chain_bytes = static_cast<std::uint64_t>(chain.size()) * archive.sector_size;
        const std::uint64_t out_len = expected_size.has_value() ? *expected_size : chain_bytes;
        if (out_len > chain_bytes) {
            throw std::invalid_argument("input.size: truncated CFB stream (declared size exceeds FAT chain)");
        }
        if (out_len > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            throw std::length_error("input.limit: stream size overflow");
        }
        const std::size_t alloc_sz = static_cast<std::size_t>(out_len);
        budget.member(alloc_sz, alloc_sz);
        std::string out;
        out.reserve(alloc_sz);
        for (std::uint32_t sec : chain) {
            if (out.size() >= alloc_sz) break;
            const std::size_t take = std::min(archive.sector_size, alloc_sz - out.size());
            out.append(sector_slice(sec).substr(0, take));
        }
        return out;
    };

    // Read directory stream and parse 128-byte entries.
    const std::string dir_bytes = read_regular_chain(first_dir_sector, std::nullopt);
    if (dir_bytes.size() < 128u || (dir_bytes.size() % 128u) != 0u) {
        throw std::invalid_argument("input.size: invalid CFB directory stream size");
    }
    const std::size_t dir_count = dir_bytes.size() / 128u;
    struct DirNode {
        std::string name;
        std::uint8_t obj_type = 0;
        std::uint32_t left = kCfbNoStream;
        std::uint32_t right = kCfbNoStream;
        std::uint32_t child = kCfbNoStream;
        std::uint32_t start_sector = kCfbEndOfChain;
        std::uint64_t stream_size = 0;
    };
    std::vector<DirNode> dirs(dir_count);
    for (std::size_t i = 0; i < dir_count; ++i) {
        const std::string_view e(dir_bytes.data() + i * 128u, 128u);
        const std::uint16_t name_len = rd_u16(e, 64);
        dirs[i].obj_type = rd_u8(e, 66);
        if (dirs[i].obj_type != 0u) {
            dirs[i].name = decode_utf16le_name(e.substr(0, 64), name_len);
        }
        dirs[i].left = rd_u32(e, 68);
        dirs[i].right = rd_u32(e, 72);
        dirs[i].child = rd_u32(e, 76);
        dirs[i].start_sector = rd_u32(e, 116);
        dirs[i].stream_size = (archive.major_version == 3u) ? static_cast<std::uint64_t>(rd_u32(e, 120))
                                                            : rd_u64(e, 120);
    }
    if (dirs[0].obj_type != 5u) {
        throw std::invalid_argument("input.geometry: CFB directory entry 0 is not Root Entry");
    }

    // Validate directory graph for cycles and out-of-bounds references BEFORE expansion.
    {
        std::vector<std::vector<std::size_t>> refs(dir_count);
        for (std::size_t i = 0; i < dir_count; ++i) {
            if (dirs[i].obj_type == 0u) continue;
            auto add_ref = [&](std::uint32_t id) {
                if (id == kCfbNoStream) return;
                if (static_cast<std::size_t>(id) >= dir_count) {
                    throw std::invalid_argument("input.reference: CFB directory reference out of range");
                }
                refs[i].push_back(static_cast<std::size_t>(id));
            };
            add_ref(dirs[i].left);
            add_ref(dirs[i].right);
            if (dirs[i].obj_type == 1u || dirs[i].obj_type == 5u) add_ref(dirs[i].child);
        }
        check_input_references(refs, budget);
    }

    // Load MiniFAT and Mini-stream when present.
    std::string mini_stream;
    std::vector<std::uint32_t> minifat;
    if (dirs[0].stream_size > 0u && dirs[0].start_sector != kCfbEndOfChain && dirs[0].start_sector != kCfbFreeSect) {
        mini_stream = read_regular_chain(dirs[0].start_sector, dirs[0].stream_size);
    }
    if (num_minifat_sectors > 0u && first_minifat_sector != kCfbEndOfChain && first_minifat_sector != kCfbFreeSect) {
        const std::string mf_bytes = read_regular_chain(
            first_minifat_sector, static_cast<std::uint64_t>(num_minifat_sectors) * archive.sector_size);
        const std::size_t mf_entries = mf_bytes.size() / 4u;
        minifat.reserve(mf_entries);
        for (std::size_t i = 0; i < mf_entries; ++i) minifat.push_back(rd_u32(mf_bytes, i * 4u));
    }

    auto read_mini_chain = [&](std::uint32_t start, std::uint64_t expected_size) -> std::string {
        if (expected_size == 0u) return {};
        const std::size_t total_mini = mini_stream.size() / archive.mini_sector_size;
        if (start == kCfbEndOfChain || start == kCfbFreeSect || minifat.empty()) {
            throw std::invalid_argument("input.size: truncated CFB mini-stream chain");
        }
        std::vector<std::uint8_t> visited(std::min(total_mini, minifat.size()), 0u);
        std::vector<std::uint32_t> chain;
        std::uint32_t cur = start;
        while (cur != kCfbEndOfChain) {
            if (cur > kCfbMaxRegSect || static_cast<std::size_t>(cur) >= visited.size()) {
                throw std::invalid_argument("input.geometry: CFB MiniFAT chain points out of range");
            }
            if (visited[cur]) throw std::invalid_argument("input.cycle: cyclic CFB MiniFAT chain");
            visited[cur] = 1u;
            chain.push_back(cur);
            const std::uint32_t next = minifat[cur];
            if (next == kCfbFreeSect) throw std::invalid_argument("input.geometry: invalid CFB MiniFAT link");
            cur = next;
        }
        const std::uint64_t avail = static_cast<std::uint64_t>(chain.size()) * archive.mini_sector_size;
        if (expected_size > avail) {
            throw std::invalid_argument("input.size: truncated CFB mini-stream");
        }
        const std::size_t alloc_sz = static_cast<std::size_t>(expected_size);
        budget.member(alloc_sz, alloc_sz);
        std::string out;
        out.reserve(alloc_sz);
        for (std::uint32_t msec : chain) {
            if (out.size() >= alloc_sz) break;
            const std::size_t take = std::min(archive.mini_sector_size, alloc_sz - out.size());
            out.append(mini_stream.data() + static_cast<std::size_t>(msec) * archive.mini_sector_size, take);
        }
        return out;
    };

    // Walk directory red-black trees iteratively (already verified acyclic) so deep chains never overflow the stack.
    std::vector<std::uint8_t> seen_dir(dir_count, 0u);
    struct WalkFrame {
        std::uint32_t node_id;
        std::string prefix;
        std::uint8_t stage;  // 0 = descend left, 1 = emit node + descend child + right
    };
    std::vector<WalkFrame> stack;
    if (dirs[0].child != kCfbNoStream) stack.push_back({dirs[0].child, {}, 0u});
    while (!stack.empty()) {
        WalkFrame fr = std::move(stack.back());
        stack.pop_back();
        if (fr.node_id == kCfbNoStream || static_cast<std::size_t>(fr.node_id) >= dir_count) continue;
        const DirNode& n = dirs[fr.node_id];
        if (fr.stage == 0u) {
            if (seen_dir[fr.node_id]) throw std::invalid_argument("input.cycle: duplicate CFB directory visit");
            seen_dir[fr.node_id] = 1u;
            std::string pfx = fr.prefix;
            stack.push_back({fr.node_id, std::move(fr.prefix), 1u});
            if (n.left != kCfbNoStream) stack.push_back({n.left, std::move(pfx), 0u});
        } else {
            if (n.right != kCfbNoStream) stack.push_back({n.right, fr.prefix, 0u});
            if (n.obj_type == 1u || n.obj_type == 2u) {
                const std::string full_path = fr.prefix.empty() ? n.name : (fr.prefix + "/" + n.name);
                archive.entries.push_back({full_path, n.stream_size, n.obj_type == 1u});
                if (n.obj_type == 1u) {
                    if (n.child != kCfbNoStream) stack.push_back({n.child, full_path, 0u});
                } else {
                    std::string content;
                    if (n.stream_size == 0u) {
                        content.clear();
                    } else if (n.stream_size < mini_cutoff && !minifat.empty()) {
                        content = read_mini_chain(n.start_sector, n.stream_size);
                    } else {
                        content = read_regular_chain(n.start_sector, n.stream_size);
                    }
                    archive.streams[full_path] = std::move(content);
                }
            }
        }
    }

    return archive;
}

std::string validate_altium_relative_path(std::string_view rel_path) {
    if (rel_path.empty()) {
        throw std::invalid_argument("input.path: empty project-relative path");
    }
    if (rel_path.find('\0') != std::string_view::npos) {
        throw std::invalid_argument("input.path: NUL byte in project path");
    }
    if (rel_path.front() == '/' || rel_path.front() == '\\') {
        throw std::invalid_argument("input.path: absolute path is outside project root");
    }
    if (rel_path.size() >= 2u && std::isalpha(static_cast<unsigned char>(rel_path[0])) && rel_path[1] == ':') {
        throw std::invalid_argument("input.path: drive-qualified path is outside project root");
    }
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (pos < rel_path.size()) {
        std::size_t sep = rel_path.find_first_of("/\\", pos);
        if (sep == std::string_view::npos) sep = rel_path.size();
        const std::string_view seg = rel_path.substr(pos, sep - pos);
        if (seg == "..") {
            throw std::invalid_argument("input.path: path escapes project root via '..'");
        }
        if (!seg.empty() && seg != ".") {
            parts.emplace_back(seg);
        }
        pos = sep + 1;
    }
    if (parts.empty()) {
        throw std::invalid_argument("input.path: project-relative path resolves to project root");
    }
    std::string normalized;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) normalized.push_back('/');
        normalized += parts[i];
    }
    return normalized;
}

std::filesystem::path resolve_altium_confined_path(const std::filesystem::path& project_root,
                                                   std::string_view rel_path) {
    const std::string norm = validate_altium_relative_path(rel_path);
    const std::filesystem::path canon_root = std::filesystem::canonical(project_root);
    const std::filesystem::path joined = canon_root / std::filesystem::path(norm);
    const std::filesystem::path resolved =
        std::filesystem::exists(joined) ? std::filesystem::canonical(joined)
                                        : std::filesystem::weakly_canonical(joined);
    auto r_it = canon_root.begin();
    auto c_it = resolved.begin();
    for (; r_it != canon_root.end(); ++r_it, ++c_it) {
        if (c_it == resolved.end() || *c_it != *r_it) {
            throw std::invalid_argument("input.path: resolved path escapes selected project directory");
        }
    }
    if (c_it == resolved.end()) {
        throw std::invalid_argument("input.path: resolved path equals project root");
    }
    return resolved;
}

AltiumProject parse_altium_project(std::string_view prjpcb_text, std::string name) {
    AltiumProject proj;
    proj.name = std::move(name);

    std::string section;
    AltiumProjectVariant* cur_variant = nullptr;
    AltiumVariation* cur_standalone_var = nullptr;
    auto commit_standalone_var = [&]() {
        if (cur_variant && cur_standalone_var) {
            cur_variant->variations.push_back(*cur_standalone_var);
        }
        cur_standalone_var = nullptr;
    };
    AltiumVariation standalone_buf;

    std::size_t pos = 0;
    while (pos < prjpcb_text.size()) {
        std::size_t nl = prjpcb_text.find('\n', pos);
        if (nl == std::string_view::npos) nl = prjpcb_text.size();
        std::string line = trim_ws(prjpcb_text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line.front() == ';' || line.front() == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            commit_standalone_var();
            section = trim_ws(line.substr(1, line.size() - 2));
            const std::string up = to_upper_ascii(section);
            if (up.rfind("PROJECTVARIANT", 0) == 0) {
                proj.variants.emplace_back();
                cur_variant = &proj.variants.back();
            } else if (up.rfind("VARIATION", 0) == 0 && cur_variant) {
                standalone_buf = AltiumVariation{};
                cur_standalone_var = &standalone_buf;
            } else {
                cur_variant = nullptr;
            }
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim_ws(line.substr(0, eq));
        const std::string val = trim_ws(line.substr(eq + 1));
        const std::string up_sec = to_upper_ascii(section);
        const std::string up_key = to_upper_ascii(key);

        if (up_sec.rfind("DOCUMENT", 0) == 0 && up_key == "DOCUMENTPATH") {
            if (ends_with_icase(val, ".pcbdoc")) {
                proj.pcb_documents.push_back(val);
            }
        } else if (cur_standalone_var) {
            if (up_key == "DESIGNATOR") cur_standalone_var->designator = val;
            else if (up_key == "UNIQUEID") cur_standalone_var->unique_id = val;
            else if (up_key == "KIND") cur_standalone_var->kind = parse_strict_int(val, "PrjPcb Variation Kind");
            else if (up_key == "ALTERNATEPART") cur_standalone_var->alternate_part = val;
            else if (up_key.rfind("PARAM_", 0) == 0) cur_standalone_var->param_overrides[key.substr(6)] = val;
        } else if (cur_variant) {
            if (up_key == "DESCRIPTION") cur_variant->name = val;
            else if (up_key == "UNIQUEID") cur_variant->unique_id = val;
            else if (up_key.rfind("VARIATION", 0) == 0 && up_key != "VARIATIONCOUNT") {
                cur_variant->variations.push_back(parse_variation_value(val));
            } else if (up_key.rfind("PARAMVARIATION", 0) == 0 && up_key != "PARAMVARIATIONCOUNT") {
                const auto kv = parse_pipe_params(val);
                const std::string des = kv.count("DESIGNATOR") ? kv.at("DESIGNATOR") : "";
                const std::string pname = kv.count("PARAMETERNAME") ? kv.at("PARAMETERNAME") : "";
                const std::string pval = kv.count("VARIANTVALUE") ? kv.at("VARIANTVALUE") : "";
                if (!des.empty() && !pname.empty()) {
                    bool attached = false;
                    for (auto& v : cur_variant->variations) {
                        if (equals_icase(v.designator, des)) {
                            v.param_overrides[pname] = pval;
                            attached = true;
                            break;
                        }
                    }
                    if (!attached) {
                        AltiumVariation v;
                        v.designator = des;
                        v.kind = 0;
                        v.param_overrides[pname] = pval;
                        cur_variant->variations.push_back(std::move(v));
                    }
                }
            }
        }
    }
    commit_standalone_var();
    return proj;
}

std::string resolve_altium_project_board(const AltiumProject& project, std::string_view explicit_board_path) {
    if (project.pcb_documents.empty()) {
        throw std::invalid_argument("input.project: project lists no .PcbDoc documents");
    }
    if (explicit_board_path.empty()) {
        if (project.pcb_documents.size() > 1u) {
            throw std::invalid_argument(
                "input.project: ambiguous .PrjPcb lists multiple .PcbDoc boards; explicit board selection required");
        }
        return validate_altium_relative_path(project.pcb_documents.front());
    }
    const std::string wanted = validate_altium_relative_path(explicit_board_path);
    for (const auto& doc : project.pcb_documents) {
        const std::string norm = validate_altium_relative_path(doc);
        if (equals_icase(norm, wanted)) return norm;
    }
    throw std::invalid_argument("input.project: requested board is not listed in .PrjPcb: " + wanted);
}

AltiumBoard read_altium_pcbdoc(std::string_view bytes, InputBudget budget) {
    AltiumCfbArchive cfb = read_altium_cfb(bytes, budget);
    AltiumBoard ab;
    InputFacts facts;
    decode_altium_streams(cfb, ab, facts, budget);
    return ab;
}

BoardInput read_altium_input(std::string_view pcbdoc_bytes, std::string source, InputBudget budget) {
    AltiumCfbArchive cfb = read_altium_cfb(pcbdoc_bytes, budget);
    AltiumBoard ab;
    InputFacts facts;
    facts.source = {source, input_sha256(pcbdoc_bytes), "altium_pcbdoc"};
    facts.unit = "mil";
    facts.y_down = false;
    facts.precision_um = kAltiumInternalToUm;
    decode_altium_streams(cfb, ab, facts, budget);
    Board board = build_routing_board(ab, facts, source);
    return {std::move(board), std::move(ab)};
}

BoardInput read_altium_project_input(std::string_view prjpcb_text, std::string prjpcb_source,
                                     const std::map<std::string, std::string>& project_files,
                                     AltiumProjectOptions options) {
    const AltiumProject proj = parse_altium_project(prjpcb_text, prjpcb_source);
    const std::string rel_board = resolve_altium_project_board(proj, options.board_path);

    const std::string* pcb_bytes = nullptr;
    for (const auto& [k, v] : project_files) {
        const std::string norm_k = validate_altium_relative_path(k);
        if (equals_icase(norm_k, rel_board)) {
            pcb_bytes = &v;
            break;
        }
    }
    if (!pcb_bytes) {
        throw std::invalid_argument("input.project: selected .PcbDoc not found in project files: " + rel_board);
    }

    BoardInput model = read_altium_input(*pcb_bytes, rel_board, options.budget);
    auto& ab = std::get<AltiumBoard>(model.records);
    apply_project_variant(ab, proj, rel_board, options.variant);

    if (model.board.input) {
        const std::string scope = options.variant.empty() ? "prjpcb" : ("prjpcb:variant=" + ab.selected_variant);
        model.board.input->supplements.push_back({std::move(prjpcb_source), input_sha256(prjpcb_text), scope});
    }
    return model;
}

BoardInput read_altium_project_file(const std::filesystem::path& prjpcb_path, AltiumProjectOptions options) {
    auto read_file_bytes = [](const std::filesystem::path& p) -> std::string {
        std::ifstream ifs(p, std::ios::binary);
        if (!ifs) throw std::invalid_argument("input.path: cannot open file: " + p.string());
        std::ostringstream ss;
        ss << ifs.rdbuf();
        return ss.str();
    };

    const std::string prj_text = read_file_bytes(prjpcb_path);
    const AltiumProject proj = parse_altium_project(prj_text, prjpcb_path.filename().string());
    const std::string rel_board = resolve_altium_project_board(proj, options.board_path);
    const std::filesystem::path project_root = prjpcb_path.parent_path().empty()
                                                   ? std::filesystem::current_path()
                                                   : prjpcb_path.parent_path();
    const std::filesystem::path resolved_board = resolve_altium_confined_path(project_root, rel_board);
    const std::string pcb_bytes = read_file_bytes(resolved_board);

    BoardInput model = read_altium_input(pcb_bytes, rel_board, options.budget);
    auto& ab = std::get<AltiumBoard>(model.records);
    apply_project_variant(ab, proj, rel_board, options.variant);
    if (model.board.input) {
        const std::string scope = options.variant.empty() ? "prjpcb" : ("prjpcb:variant=" + ab.selected_variant);
        model.board.input->supplements.push_back({prjpcb_path.filename().string(), input_sha256(prj_text), scope});
    }
    return model;
}

}  // namespace kr
