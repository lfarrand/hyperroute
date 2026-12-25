// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bus_guidance.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "kr/power_planes.hpp"

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kCoordEpsUm = 1e-4;
constexpr double kMaxQuantizedCost = 1e12;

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

std::string trim_ascii(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

bool starts_with_sv(std::string_view s, std::string_view pre) {
    return s.size() >= pre.size() && s.substr(0, pre.size()) == pre;
}

bool ends_with_sv(std::string_view s, std::string_view suf) {
    return s.size() >= suf.size() && s.substr(s.size() - suf.size()) == suf;
}

std::int64_t round_nm(double um) {
    if (!std::isfinite(um)) return 0;
    return static_cast<std::int64_t>(std::llround(um * 1000.0));
}

std::pair<std::int64_t, std::int64_t> point_key_nm(Vec2 p) {
    return {round_nm(p.x), round_nm(p.y)};
}

// Complete deterministic ordering over vertex sequences (quantized nm first, then exact double).
int compare_point_full(Vec2 a, Vec2 b) {
    const auto ka = point_key_nm(a);
    const auto kb = point_key_nm(b);
    if (ka != kb) return ka < kb ? -1 : 1;
    if (a.x != b.x) return a.x < b.x ? -1 : 1;
    if (a.y != b.y) return a.y < b.y ? -1 : 1;
    return 0;
}

int compare_vertex_sequences(const std::vector<Vec2>& a, const std::vector<Vec2>& b) {
    if (a.empty() || b.empty()) {
        if (a.size() == b.size()) return 0;
        return a.size() < b.size() ? -1 : 1;
    }
    if (const int c = compare_point_full(a.front(), b.front()); c != 0) return c;
    if (const int c = compare_point_full(a.back(), b.back()); c != 0) return c;
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (const int c = compare_point_full(a[i], b[i]); c != 0) return c;
    }
    return 0;
}

double manhattan_dist(Vec2 a, Vec2 b) {
    return std::abs(a.x - b.x) + std::abs(a.y - b.y);
}

// Locale-independent JSON number formatting (never affected by host C/C++ locale).
std::string format_json_number(double v, int decimals = 3) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(decimals) << v;
    std::string s = os.str();
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string json_escape(std::string_view s) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0x0Fu]);
                    out.push_back(kHex[c & 0x0Fu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

// Shared power/ground name-classification helpers matching src/power_planes.cpp.
bool has_power_signal_suffix(std::string_view up) {
    static constexpr std::string_view kSuf[] = {
        "_EN",     "_ENABLE", "_PG",    "_PGOOD", "_OK",    "_FB",    "_DET",   "_SENSE",
        "_SNS",    "_FAULT",  "_FLT",   "_SW",    "_CTL",   "_CTRL",  "_MON",   "_GOOD",
        "_RST",    "_RESET",  "_INT",   "_SDA",   "_SCL",   "_TX",    "_RX",    "_CLK",
        "_CS",     "_PWM",    "_ALERT", "_FLAG",  "_STAT",  "_SHDN",  "_DIS",   "_SEL",
        "_DIV",    "_N",      "_P",
    };
    for (std::string_view suf : kSuf) {
        if (up.size() > suf.size() && ends_with_sv(up, suf)) return true;
    }
    return false;
}

bool is_voltage_rail_token(std::string_view tok) {
    if (tok.empty()) return false;
    if (tok[0] == '+' || tok[0] == '-') {
        if (tok.size() < 2) return false;
        const std::string_view rest = tok.substr(1);
        if (rest[0] == 'V' || starts_with_sv(rest, "BAT") || starts_with_sv(rest, "PWR")) return true;
        if (std::isdigit(static_cast<unsigned char>(rest[0]))) return true;
        return false;
    }
    // Bare voltage rails: 3V3, 3.3V, 5V, 12V, 24V, 1V8, 1.8V, 5V_USB, 3V3_DIG, 3V3A
    if (std::isdigit(static_cast<unsigned char>(tok[0]))) {
        std::size_t p = 0;
        while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
        if (p < tok.size() && tok[p] == '.') {
            ++p;
            const std::size_t d0 = p;
            while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
            if (p == d0) return false;
        }
        if (p < tok.size() && tok[p] == 'V') {
            ++p;
            while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
            if (p == tok.size() || tok[p] == '_' || tok[p] == '-' || tok[p] == 'A' || tok[p] == 'D' ||
                tok[p] == 'P' || tok[p] == 'S') {
                return true;
            }
        }
        return false;
    }
    // V3V3, V3P3, V5P0, V1P8, V12, V5, V33
    if (tok.size() >= 2 && tok[0] == 'V' && std::isdigit(static_cast<unsigned char>(tok[1]))) {
        std::size_t p = 1;
        while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
        if (p == tok.size() || tok[p] == 'V' || tok[p] == 'P' || tok[p] == '_' || tok[p] == '-' ||
            tok[p] == 'A' || tok[p] == 'D') {
            return true;
        }
    }
    return false;
}

bool is_named_power_token(std::string_view tok) {
    static constexpr std::string_view kExactOrPrefix[] = {
        "VCC",   "VDD",   "VBUS",  "VBAT",  "VBATT", "VIN",   "VSYS",  "VOUT",
        "VREF",  "SVREF", "AVCC",  "DVCC",  "AVDD",  "DVDD",  "VDDIO", "VCORE",
        "VCCA",  "VCCD",  "VDDA",  "VDDD",  "VPP",   "VEE",   "VLED",  "VPWR",
        "PWR",   "POWER", "VREG",  "VSUP",  "BATT",
    };
    for (std::string_view pre : kExactOrPrefix) {
        if (tok == pre) return true;
        if (tok.size() > pre.size() && starts_with_sv(tok, pre)) {
            const char next = tok[pre.size()];
            if (next == '_' || next == '-' || std::isdigit(static_cast<unsigned char>(next)) ||
                next == 'A' || next == 'D' || next == 'P' || next == 'I' || next == 'O' ||
                next == 'C' || next == 'M' || next == 'Q') {
                return true;
            }
        }
    }
    return false;
}

bool is_power_pin_type(std::string_view pin_type) {
    const std::string low = to_lower_ascii(trim_ascii(pin_type));
    return low == "power_in" || low == "power_out" || low == "pwr_in" || low == "pwr_out";
}

std::vector<Vec2> approximate_arc_3pt(Vec2 p1, Vec2 pm, Vec2 p2, int segments);

bool is_power_pad(const KiCadPad& pad, std::string_view net_name) {
    return is_power_or_ground_net_name(net_name) || is_power_pin_type(pad.pin_type);
}

std::vector<const KiCadPad*> find_all_pads(const KiCadPcb& pcb, std::string_view ref,
                                           std::string_view pad_num) {
    std::vector<const KiCadPad*> out;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference != ref) continue;
        for (const auto& pad : fp.pads) {
            if (pad.pad_number == pad_num) out.push_back(&pad);
        }
    }
    return out;
}

bool pad_has_attached_copper(const KiCadPcb& pcb, const KiCadPad& pad) {
    if (pad.copper_layers.empty()) return false;
    const Shape pad_shape = pad.copper_shape_world();

    for (const auto& seg : pcb.segments) {
        if (!pad.on_layer(seg.layer)) continue;
        const Shape seg_shape = Shape::capsule(seg.start_um, seg.end_um, std::max(0.0, seg.width_um * 0.5));
        if (dist_shape_shape(pad_shape, seg_shape) <= kCoordEpsUm) return true;
    }

    // Top-level routed copper (arc ...) tracks stay in pcb.root rather than pcb.segments.
    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list || item.head() != "arc") continue;
        const auto* ln = item.find("layer");
        if (!ln || ln->size() < 2 || ln->items[1].is_list || !pad.on_layer(ln->items[1].atom)) continue;
        const auto* st = item.find("start");
        const auto* md = item.find("mid");
        const auto* en = item.find("end");
        if (!st || st->size() < 3 || !md || md->size() < 3 || !en || en->size() < 3) continue;
        double width_um = 0.0;
        if (const auto* w = item.find("width"); w && w->size() >= 2 && !w->items[1].is_list) {
            width_um = std::max(0.0, w->number_at(1) * 1000.0);
        }
        const double half_w = width_um * 0.5;
        const Vec2 p1{st->number_at(1) * 1000.0, st->number_at(2) * 1000.0};
        const Vec2 pm{md->number_at(1) * 1000.0, md->number_at(2) * 1000.0};
        const Vec2 p2{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
        const auto pts = approximate_arc_3pt(p1, pm, p2, 16);
        for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
            const Shape chord = Shape::capsule(pts[k], pts[k + 1], half_w);
            if (dist_shape_shape(pad_shape, chord) <= kCoordEpsUm) return true;
        }
    }

    for (const auto& via : pcb.vias) {
        bool layer_overlap = via.span_layers.empty();
        if (!layer_overlap) {
            for (const auto& pl : pad.copper_layers) {
                if (via.spans_layer(pl)) {
                    layer_overlap = true;
                    break;
                }
            }
        }
        if (!layer_overlap) continue;
        const Shape via_shape = Shape::circle(via.position_um, std::max(0.0, via.size_um * 0.5));
        if (dist_shape_shape(pad_shape, via_shape) <= kCoordEpsUm) return true;
    }

    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout) continue;
        for (const auto& fp : zone.filled_polygons) {
            if (fp.pts_um.size() < 3 || !pad.on_layer(fp.layer)) continue;
            if (point_in_polygon(pad.position_um, fp.pts_um) ||
                dist_shape_shape(pad_shape, Shape::polygon(fp.pts_um)) <= kCoordEpsUm) {
                return true;
            }
        }
    }

    return false;
}

bool any_physical_pad_has_copper(const KiCadPcb& pcb, std::string_view ref, std::string_view pad_num) {
    for (const auto* pad : find_all_pads(pcb, ref, pad_num)) {
        if (pad_has_attached_copper(pcb, *pad)) return true;
    }
    return false;
}

bool any_physical_pad_is_power(const KiCadPcb& pcb, std::string_view ref, std::string_view pad_num,
                               std::string_view net_name) {
    for (const auto* pad : find_all_pads(pcb, ref, pad_num)) {
        if (is_power_pad(*pad, net_name)) return true;
    }
    return false;
}

bool pad_less(const BusEndpointPad& a, const BusEndpointPad& b) {
    return std::make_tuple(a.ref, round_nm(a.pos_um.x), round_nm(a.pos_um.y), a.pin) <
           std::make_tuple(b.ref, round_nm(b.pos_um.x), round_nm(b.pos_um.y), b.pin);
}

// Compute common net prefix for deterministic cluster naming, or fall back to "BUS_<id>".
std::string derive_cluster_name(const std::vector<BusMember>& members, int cluster_id) {
    if (members.empty()) return "BUS_" + std::to_string(cluster_id);
    std::string prefix = members[0].net_name;
    for (std::size_t i = 1; i < members.size(); ++i) {
        const std::string& n = members[i].net_name;
        std::size_t k = 0;
        const std::size_t lim = std::min(prefix.size(), n.size());
        while (k < lim && prefix[k] == n[k]) ++k;
        prefix.resize(k);
    }
    while (!prefix.empty() && (std::isdigit(static_cast<unsigned char>(prefix.back())) ||
                               prefix.back() == '_' || prefix.back() == '-' || prefix.back() == '/')) {
        prefix.pop_back();
    }
    if (prefix.size() >= 2) {
        const std::size_t slash = prefix.find_last_of('/');
        std::string_view leaf = (slash == std::string_view::npos)
                                    ? std::string_view(prefix)
                                    : std::string_view(prefix).substr(slash + 1);
        if (leaf.size() >= 2) return std::string(leaf);
    }
    return "BUS_" + std::to_string(cluster_id);
}

bool strict_segments_cross(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    // Shared endpoints do not count as a planar crossing.
    if (norm(a - c) <= kCoordEpsUm || norm(a - d) <= kCoordEpsUm ||
        norm(b - c) <= kCoordEpsUm || norm(b - d) <= kCoordEpsUm) {
        return false;
    }
    if (norm(b - a) <= kCoordEpsUm || norm(d - c) <= kCoordEpsUm) return false;
    return segments_intersect(a, b, c, d);
}

double polyline_length(const std::vector<Vec2>& pts) {
    double total = 0.0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        total += norm(pts[i + 1] - pts[i]);
    }
    return total;
}

double dist_point_polyline_open(Vec2 p, const std::vector<Vec2>& pts) {
    if (pts.empty()) return 0.0;
    if (pts.size() == 1) return norm(p - pts[0]);
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        best = std::min(best, dist_point_segment(p, pts[i], pts[i + 1]));
    }
    return best;
}

// Compute distance, projection arc-length, and nearest segment along an open or closed polyline.
void project_point_to_polyline(Vec2 p, const std::vector<Vec2>& pts, bool closed,
                               double& out_dist, double& out_along, std::size_t& out_seg) {
    out_dist = 0.0;
    out_along = 0.0;
    out_seg = 0;
    if (pts.empty()) return;
    if (pts.size() == 1) {
        out_dist = norm(p - pts[0]);
        return;
    }

    const std::size_t seg_count = closed ? pts.size() : (pts.size() - 1);
    double best_dist = std::numeric_limits<double>::infinity();
    double best_along = 0.0;
    std::size_t best_seg = 0;
    double accum = 0.0;

    for (std::size_t i = 0; i < seg_count; ++i) {
        const Vec2 a = pts[i];
        const Vec2 b = pts[(i + 1) % pts.size()];
        const Vec2 ab = b - a;
        const double len = norm(ab);
        double t = 0.0;
        if (len > kZeroGap) {
            t = std::clamp(dot(p - a, ab) / (len * len), 0.0, 1.0);
        }
        const Vec2 proj = a + ab * t;
        const double d = norm(p - proj);
        if (d + kZeroGap < best_dist) {
            best_dist = d;
            best_along = accum + t * len;
            best_seg = i;
        }
        accum += len;
    }

    out_dist = best_dist;
    out_along = best_along;
    out_seg = best_seg;
}

double wrap_2pi(double angle) {
    constexpr double kTwoPi = 2.0 * kPi;
    double r = std::fmod(angle, kTwoPi);
    if (r < 0.0) r += kTwoPi;
    return r;
}

std::vector<Vec2> approximate_arc_3pt(Vec2 p1, Vec2 pm, Vec2 p2, int segments) {
    segments = std::max(2, segments);
    const double d = 2.0 * (p1.x * (pm.y - p2.y) + pm.x * (p2.y - p1.y) + p2.x * (p1.y - pm.y));
    if (std::abs(d) < 1e-6) {
        return {p1, pm, p2};
    }
    const double a2 = p1.x * p1.x + p1.y * p1.y;
    const double b2 = pm.x * pm.x + pm.y * pm.y;
    const double c2 = p2.x * p2.x + p2.y * p2.y;
    const Vec2 center{
        (a2 * (pm.y - p2.y) + b2 * (p2.y - p1.y) + c2 * (p1.y - pm.y)) / d,
        (a2 * (p2.x - pm.x) + b2 * (p1.x - p2.x) + c2 * (pm.x - p1.x)) / d,
    };
    const double r = norm(p1 - center);
    if (!(r > kZeroGap) || !std::isfinite(r)) {
        return {p1, pm, p2};
    }
    const double ang1 = std::atan2(p1.y - center.y, p1.x - center.x);
    const double angm = std::atan2(pm.y - center.y, pm.x - center.x);
    const double ang2 = std::atan2(p2.y - center.y, p2.x - center.x);

    const double dm = wrap_2pi(angm - ang1);
    const double d2 = wrap_2pi(ang2 - ang1);
    const double sweep = (dm <= d2) ? d2 : -(2.0 * kPi - d2);

    std::vector<Vec2> out;
    out.reserve(static_cast<std::size_t>(segments) + 1);
    out.push_back(p1);
    for (int k = 1; k < segments; ++k) {
        const double frac = static_cast<double>(k) / static_cast<double>(segments);
        const double ang = ang1 + sweep * frac;
        out.push_back({center.x + r * std::cos(ang), center.y + r * std::sin(ang)});
    }
    out.push_back(p2);
    return out;
}

bool is_bus_tag_prefix(std::string_view tag) {
    const std::string up = to_upper_ascii(trim_ascii(tag));
    return up.rfind("BUS:", 0) == 0;
}

std::string strip_label_prefix(std::string_view tag) {
    const std::string t = trim_ascii(tag);
    const std::string up = to_upper_ascii(t);
    if (up.rfind("NET:", 0) == 0) return trim_ascii(std::string_view(t).substr(4));
    if (up.rfind("BUS:", 0) == 0) return trim_ascii(std::string_view(t).substr(4));
    if (up.rfind("GUIDE:", 0) == 0) return trim_ascii(std::string_view(t).substr(6));
    return t;
}

// Orient an open guide against the nearest canonical pad pair (pads[i], pads[j]) with i < j
// in sorted `pads` order, matching untagged endpoint-pair selection so repeated calls are idempotent.
void orient_guide_to_net_pads(GuidePolyline& g, const std::vector<Vec2>& pads) {
    if (g.closed || g.pts_um.size() < 2 || pads.size() < 2) return;
    double best_score = std::numeric_limits<double>::infinity();
    bool best_rev = false;
    for (std::size_t i = 0; i < pads.size(); ++i) {
        for (std::size_t j = i + 1; j < pads.size(); ++j) {
            const double d_fwd = norm(g.pts_um.front() - pads[i]) + norm(g.pts_um.back() - pads[j]);
            if (d_fwd + kZeroGap < best_score) {
                best_score = d_fwd;
                best_rev = false;
            }
            const double d_rev = norm(g.pts_um.front() - pads[j]) + norm(g.pts_um.back() - pads[i]);
            if (d_rev + kZeroGap < best_score) {
                best_score = d_rev;
                best_rev = true;
            }
        }
    }
    if (best_rev) {
        std::reverse(g.pts_um.begin(), g.pts_um.end());
    }
}

double required_adjacent_lane_pitch_um(const BusMember& a, const BusMember& b) {
    return 0.5 * a.track_width_um + 0.5 * b.track_width_um + std::max(a.clearance_um, b.clearance_um);
}

// Rebuilds lane_waypoints_um and wirelength stats for every member of a cluster using exact
// pairwise spacing 0.5 * w_a + 0.5 * w_b + max(clr_a, clr_b) between adjacent lanes.
void populate_cluster_geometry(BusCluster& cluster, std::size_t corridor_waypoints) {
    corridor_waypoints = std::max<std::size_t>(2, corridor_waypoints);
    const std::size_t m = cluster.members.size();
    if (m == 0) return;

    Vec2 s_sum{0.0, 0.0};
    Vec2 e_sum{0.0, 0.0};
    double max_pitch = 0.0;
    for (const auto& mem : cluster.members) {
        s_sum = s_sum + mem.start_pad.pos_um;
        e_sum = e_sum + mem.end_pad.pos_um;
        max_pitch = std::max(max_pitch, mem.track_width_um + mem.clearance_um);
    }

    // Compute exact cumulative pairwise lane offsets so mixed width/clearance rules never under-space.
    std::vector<double> raw_offsets(m, 0.0);
    for (std::size_t i = 1; i < m; ++i) {
        const double pair_pitch = required_adjacent_lane_pitch_um(cluster.members[i - 1], cluster.members[i]);
        max_pitch = std::max(max_pitch, pair_pitch);
        raw_offsets[i] = raw_offsets[i - 1] + pair_pitch;
    }

    const double inv_m = 1.0 / static_cast<double>(m);
    cluster.start_centroid_um = s_sum * inv_m;
    cluster.end_centroid_um = e_sum * inv_m;
    cluster.lane_pitch_um = (max_pitch > kZeroGap) ? max_pitch : 300.0;

    Vec2 diff = cluster.end_centroid_um - cluster.start_centroid_um;
    const double span = norm(diff);
    if (span > kZeroGap) {
        cluster.axis = diff * (1.0 / span);
    } else {
        cluster.axis = {1.0, 0.0};
    }
    cluster.perp = {-cluster.axis.y, cluster.axis.x};

    cluster.centerline_um.clear();
    cluster.centerline_um.reserve(corridor_waypoints);
    for (std::size_t k = 0; k < corridor_waypoints; ++k) {
        const double t = static_cast<double>(k) / static_cast<double>(corridor_waypoints - 1);
        cluster.centerline_um.push_back(cluster.start_centroid_um + diff * t);
    }

    // Build parallel offset lane waypoints centered around zero offset.
    cluster.total_manhattan_after_um = 0.0;
    cluster.total_euclidean_after_um = 0.0;
    const double mid_offset = 0.5 * (raw_offsets.front() + raw_offsets.back());
    for (std::size_t i = 0; i < m; ++i) {
        auto& mem = cluster.members[i];
        mem.lane_index = static_cast<int>(i);
        mem.lane_offset_um = raw_offsets[i] - mid_offset;
        mem.lane_waypoints_um.clear();
        mem.lane_waypoints_um.reserve(corridor_waypoints + 2);
        mem.lane_waypoints_um.push_back(mem.start_pad.pos_um);
        const std::size_t interior_begin = (corridor_waypoints > 2) ? 1 : 0;
        const std::size_t interior_end = (corridor_waypoints > 2) ? (corridor_waypoints - 1) : corridor_waypoints;
        for (std::size_t k = interior_begin; k < interior_end; ++k) {
            const Vec2 wp = cluster.centerline_um[k] + cluster.perp * mem.lane_offset_um;
            if (norm(wp - mem.lane_waypoints_um.back()) > kCoordEpsUm) {
                mem.lane_waypoints_um.push_back(wp);
            }
        }
        if (norm(mem.end_pad.pos_um - mem.lane_waypoints_um.back()) > kCoordEpsUm) {
            mem.lane_waypoints_um.push_back(mem.end_pad.pos_um);
        }
        for (std::size_t k = 0; k + 1 < mem.lane_waypoints_um.size(); ++k) {
            cluster.total_manhattan_after_um +=
                manhattan_dist(mem.lane_waypoints_um[k], mem.lane_waypoints_um[k + 1]);
            cluster.total_euclidean_after_um +=
                norm(mem.lane_waypoints_um[k + 1] - mem.lane_waypoints_um[k]);
        }
    }

    // Middle-out routing order: mid, mid+1, mid-1, mid+2, mid-2, ...
    cluster.middle_out_order.clear();
    cluster.middle_out_order.reserve(m);
    const int mid = static_cast<int>((m - 1) / 2);
    cluster.middle_out_order.push_back(static_cast<std::size_t>(mid));
    for (int step = 1; cluster.middle_out_order.size() < m; ++step) {
        if (mid + step < static_cast<int>(m)) {
            cluster.middle_out_order.push_back(static_cast<std::size_t>(mid + step));
        }
        if (mid - step >= 0) {
            cluster.middle_out_order.push_back(static_cast<std::size_t>(mid - step));
        }
    }
    for (std::size_t rank = 0; rank < cluster.middle_out_order.size(); ++rank) {
        cluster.members[cluster.middle_out_order[rank]].route_order = static_cast<int>(rank);
    }
}

struct DisjointSet {
    std::vector<int> parent;
    explicit DisjointSet(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    int find(int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] =
                parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a == b) return;
        if (a < b) parent[static_cast<std::size_t>(b)] = a;
        else parent[static_cast<std::size_t>(a)] = b;
    }
};

using PadKey = std::pair<std::string, std::string>;
using WorkingPadNetMap = std::map<PadKey, std::string>;

// Extract external anchor for `net_name` from the live working pad-net map (excluding `excluded_keys`).
std::optional<Vec2> external_net_anchor_working(
    const KiCadPcb& pcb, const WorkingPadNetMap& working_nets, std::string_view net_name,
    const std::set<PadKey>& excluded_keys) {
    if (net_name.empty()) return std::nullopt;
    Vec2 sum{0.0, 0.0};
    int count = 0;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            const PadKey key{fp.reference, pad.pad_number};
            if (excluded_keys.count(key)) continue;
            auto it = working_nets.find(key);
            const std::string& cur_net = (it != working_nets.end()) ? it->second : pad.net_name;
            if (cur_net != net_name) continue;
            sum = sum + pad.position_um;
            ++count;
        }
    }
    if (count == 0) return std::nullopt;
    return sum * (1.0 / static_cast<double>(count));
}

// Compute combined wirelength and exact 2D segment crossings for a set of nets under a pad-net assignment.
// Each 2-pin net contributes its exact segment; multi-pin nets contribute deterministic Prim MST edges.
void compute_combined_net_metrics(const KiCadPcb& pcb, const WorkingPadNetMap& pad_nets,
                                  const std::set<std::string>& active_nets,
                                  double& out_wirelength_um, int& out_crossings) {
    out_wirelength_um = 0.0;
    out_crossings = 0;
    if (active_nets.empty()) return;

    std::map<std::string, std::vector<Vec2>> net_pts;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            const PadKey key{fp.reference, pad.pad_number};
            auto it = pad_nets.find(key);
            const std::string& cur_net = (it != pad_nets.end()) ? it->second : pad.net_name;
            if (active_nets.count(cur_net)) {
                net_pts[cur_net].push_back(pad.position_um);
            }
        }
    }

    std::vector<std::pair<Vec2, Vec2>> segs;
    for (auto& [net_name, pts] : net_pts) {
        (void)net_name;
        if (pts.size() < 2) continue;
        std::sort(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) { return compare_point_full(a, b) < 0; });
        if (pts.size() == 2) {
            segs.push_back({pts[0], pts[1]});
            out_wirelength_um += norm(pts[1] - pts[0]);
            continue;
        }
        // Deterministic Prim MST for >2-pin nets.
        const std::size_t n = pts.size();
        std::vector<bool> in_tree(n, false);
        std::vector<double> best_d(n, std::numeric_limits<double>::infinity());
        std::vector<std::size_t> parent(n, 0);
        in_tree[0] = true;
        for (std::size_t i = 1; i < n; ++i) {
            best_d[i] = norm(pts[i] - pts[0]);
            parent[i] = 0;
        }
        for (std::size_t step = 1; step < n; ++step) {
            std::size_t pick = n;
            double pick_d = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < n; ++i) {
                if (!in_tree[i] && best_d[i] + kZeroGap < pick_d) {
                    pick_d = best_d[i];
                    pick = i;
                }
            }
            if (pick == n) break;
            in_tree[pick] = true;
            segs.push_back({pts[parent[pick]], pts[pick]});
            out_wirelength_um += pick_d;
            for (std::size_t i = 0; i < n; ++i) {
                if (!in_tree[i]) {
                    const double d = norm(pts[i] - pts[pick]);
                    if (d + kZeroGap < best_d[i]) {
                        best_d[i] = d;
                        parent[i] = pick;
                    }
                }
            }
        }
    }

    for (std::size_t i = 0; i < segs.size(); ++i) {
        for (std::size_t j = i + 1; j < segs.size(); ++j) {
            if (strict_segments_cross(segs[i].first, segs[i].second, segs[j].first, segs[j].second)) {
                ++out_crossings;
            }
        }
    }
}

struct GroupPinSlot {
    std::string pad_num;
    Vec2 pos_um;
    std::string initial_net;
    Vec2 initial_target_um;
};

int count_assignment_crossings(const std::vector<GroupPinSlot>& slots,
                               const std::vector<int>& assign) {
    int crossings = 0;
    const std::size_t k = slots.size();
    for (std::size_t i = 0; i < k; ++i) {
        for (std::size_t j = i + 1; j < k; ++j) {
            if (strict_segments_cross(slots[i].pos_um, slots[static_cast<std::size_t>(assign[i])].initial_target_um,
                                      slots[j].pos_um, slots[static_cast<std::size_t>(assign[j])].initial_target_um)) {
                ++crossings;
            }
        }
    }
    return crossings;
}

double assignment_wirelength(const std::vector<GroupPinSlot>& slots,
                             const std::vector<int>& assign) {
    double total = 0.0;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        total += norm(slots[i].pos_um - slots[static_cast<std::size_t>(assign[i])].initial_target_um);
    }
    return total;
}

struct ChannelSlot {
    std::string pad_a;
    std::string pad_b;
    Vec2 pos_a_um;
    Vec2 pos_b_um;
    std::string initial_net_a;
    std::string initial_net_b;
    Vec2 target_a_um;
    Vec2 target_b_um;
};

int count_channel_crossings(const std::vector<ChannelSlot>& channels,
                            const std::vector<int>& assign,
                            const std::vector<bool>& flipped) {
    std::vector<std::pair<Vec2, Vec2>> segs;
    segs.reserve(channels.size() * 2);
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const auto& src = channels[static_cast<std::size_t>(assign[i])];
        if (!flipped[i]) {
            segs.push_back({channels[i].pos_a_um, src.target_a_um});
            segs.push_back({channels[i].pos_b_um, src.target_b_um});
        } else {
            segs.push_back({channels[i].pos_a_um, src.target_b_um});
            segs.push_back({channels[i].pos_b_um, src.target_a_um});
        }
    }
    int crossings = 0;
    for (std::size_t i = 0; i < segs.size(); ++i) {
        for (std::size_t j = i + 1; j < segs.size(); ++j) {
            if (strict_segments_cross(segs[i].first, segs[i].second, segs[j].first, segs[j].second)) {
                ++crossings;
            }
        }
    }
    return crossings;
}

double channel_wirelength(const std::vector<ChannelSlot>& channels,
                          const std::vector<int>& assign,
                          const std::vector<bool>& flipped) {
    double total = 0.0;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const auto& src = channels[static_cast<std::size_t>(assign[i])];
        if (!flipped[i]) {
            total += norm(channels[i].pos_a_um - src.target_a_um) +
                     norm(channels[i].pos_b_um - src.target_b_um);
        } else {
            total += norm(channels[i].pos_a_um - src.target_b_um) +
                     norm(channels[i].pos_b_um - src.target_a_um);
        }
    }
    return total;
}

std::string footprint_reference_from_sexpr(const KiCadSExpr& fp_node) {
    for (const auto* pn : fp_node.find_all("property")) {
        if (pn->size() >= 3 && !pn->items[1].is_list && !pn->items[2].is_list &&
            pn->items[1].atom == "Reference") {
            return pn->items[2].atom;
        }
    }
    for (const auto* ft : fp_node.find_all("fp_text")) {
        if (ft->size() >= 3 && !ft->items[1].is_list && !ft->items[2].is_list &&
            ft->items[1].atom == "reference") {
            return ft->items[2].atom;
        }
    }
    return {};
}

// Portable exact 128-bit signed integer for overflow-free Hungarian dual arithmetic on Clang/GCC/MSVC.
struct Signed128 {
    std::int64_t hi = 0;
    std::uint64_t lo = 0;

    static Signed128 from_i64(std::int64_t v) {
        return {v < 0 ? -1 : 0, static_cast<std::uint64_t>(v)};
    }
    bool fits_i64() const {
        const bool sign_bit = (lo & (std::uint64_t{1} << 63)) != 0;
        if (hi == 0) return !sign_bit;
        if (hi == -1) return sign_bit;
        return false;
    }
    std::int64_t to_i64() const { return static_cast<std::int64_t>(lo); }
};

Signed128 operator+(Signed128 a, Signed128 b) {
    const std::uint64_t lo = a.lo + b.lo;
    const std::int64_t carry = (lo < a.lo) ? 1 : 0;
    return {a.hi + b.hi + carry, lo};
}

Signed128 operator-(Signed128 a, Signed128 b) {
    const std::uint64_t lo = a.lo - b.lo;
    const std::int64_t borrow = (a.lo < b.lo) ? 1 : 0;
    return {a.hi - b.hi - borrow, lo};
}

bool operator<(Signed128 a, Signed128 b) {
    return (a.hi != b.hi) ? (a.hi < b.hi) : (a.lo < b.lo);
}

}  // namespace

// ===========================================================================
// 1. Deterministic Endpoint-Clustered Bus Corridors
// ===========================================================================

bool is_bus_power_pin_type(std::string_view pin_type) {
    return is_power_pin_type(pin_type);
}

bool is_power_or_ground_net_name(std::string_view net_name) {
    std::string_view leaf = net_name;
    const std::size_t slash = leaf.find_last_of('/');
    if (slash != std::string_view::npos && slash + 1 < leaf.size()) {
        leaf = leaf.substr(slash + 1);
    }
    const std::string up = to_upper_ascii(trim_ascii(leaf));
    if (up.empty()) return false;

    if (has_power_signal_suffix(up)) return false;

    // 1. Ground / return rails (matches src/power_planes.cpp)
    static constexpr std::string_view kGroundExact[] = {
        "GND", "AGND", "DGND", "PGND", "GNDA", "GNDD", "GNDP", "SGND", "CGND", "FGND",
        "VSS", "AVSS", "DVSS", "VSSA", "VSSD", "0V",   "EARTH", "PE",  "COM",  "RTN", "RETURN",
    };
    for (std::string_view g : kGroundExact) {
        if (up == g) return true;
    }
    if (up.find("GND") != std::string::npos || up.find("VSS") != std::string::npos) {
        return true;
    }

    // 2. Power supply / voltage-reference rails by canonical naming convention
    return is_voltage_rail_token(up) || is_named_power_token(up);
}

int count_bus_inversions(const std::vector<BusMember>& members, Vec2 start_origin, Vec2 end_origin,
                         Vec2 perp, bool same_layer_only) {
    const std::size_t m = members.size();
    std::vector<double> st(m), et(m);
    for (std::size_t i = 0; i < m; ++i) {
        st[i] = dot(members[i].start_pad.pos_um - start_origin, perp);
        et[i] = dot(members[i].end_pad.pos_um - end_origin, perp);
    }
    int inversions = 0;
    for (std::size_t i = 0; i < m; ++i) {
        for (std::size_t j = i + 1; j < m; ++j) {
            if (same_layer_only && members[i].assigned_layer != members[j].assigned_layer) continue;
            const double ds = st[i] - st[j];
            const double de = et[i] - et[j];
            if (ds * de < -kCoordEpsUm * kCoordEpsUm) {
                ++inversions;
            }
        }
    }
    return inversions;
}

int count_bus_segment_crossings(const std::vector<BusMember>& members, bool same_layer_only) {
    int crossings = 0;
    const std::size_t m = members.size();
    for (std::size_t i = 0; i < m; ++i) {
        for (std::size_t j = i + 1; j < m; ++j) {
            if (same_layer_only && members[i].assigned_layer != members[j].assigned_layer) continue;
            if (strict_segments_cross(members[i].start_pad.pos_um, members[i].end_pad.pos_um,
                                      members[j].start_pad.pos_um, members[j].end_pad.pos_um)) {
                ++crossings;
            }
        }
    }
    return crossings;
}

void optimize_bus_stub_layers(BusCluster& cluster, const std::vector<int>& available_layers) {
    cluster.stub_layer_swaps.clear();
    // Use exact 2D segment crossings on the same layer (handles staggered endpoints accurately).
    cluster.same_layer_crossings_before =
        count_bus_segment_crossings(cluster.members, /*same_layer_only=*/true);
    cluster.same_layer_crossings_after = cluster.same_layer_crossings_before;
    cluster.vias_saved_estimate = 0;

    // Canonical deduplicated layer list.
    std::vector<int> layers = available_layers;
    std::sort(layers.begin(), layers.end());
    layers.erase(std::unique(layers.begin(), layers.end()), layers.end());
    if (layers.size() < 2 || cluster.members.size() < 2) return;

    const std::size_t m = cluster.members.size();
    int cur_crossings = cluster.same_layer_crossings_before;

    // Step 1: deterministic pairwise stub layer swaps between members currently on different layers.
    bool improved = true;
    std::size_t guard = 0;
    const std::size_t max_iters = m * m + m;
    while (improved && cur_crossings > 0 && guard++ < max_iters) {
        improved = false;
        int best_after = cur_crossings;
        std::size_t best_i = 0;
        std::size_t best_j = 0;

        for (std::size_t i = 0; i < m; ++i) {
            for (std::size_t j = i + 1; j < m; ++j) {
                if (cluster.members[i].assigned_layer == cluster.members[j].assigned_layer) continue;
                std::swap(cluster.members[i].assigned_layer, cluster.members[j].assigned_layer);
                const int after = count_bus_segment_crossings(cluster.members, /*same_layer_only=*/true);
                std::swap(cluster.members[i].assigned_layer, cluster.members[j].assigned_layer);
                if (after < best_after) {
                    best_after = after;
                    best_i = i;
                    best_j = j;
                    improved = true;
                }
            }
        }
        if (improved) {
            StubLayerSwap rec;
            rec.net_a = cluster.members[best_i].net_name;
            rec.net_b = cluster.members[best_j].net_name;
            rec.old_layer_a = cluster.members[best_i].assigned_layer;
            rec.old_layer_b = cluster.members[best_j].assigned_layer;
            std::swap(cluster.members[best_i].assigned_layer, cluster.members[best_j].assigned_layer);
            rec.new_layer_a = cluster.members[best_i].assigned_layer;
            rec.new_layer_b = cluster.members[best_j].assigned_layer;
            rec.crossings_before = cur_crossings;
            rec.crossings_after = best_after;
            cluster.stub_layer_swaps.push_back(std::move(rec));
            cur_crossings = best_after;
        }
    }

    // Step 2: deterministic single-stub layer reassignment when same-layer crossings remain.
    improved = true;
    guard = 0;
    while (improved && cur_crossings > 0 && guard++ < max_iters) {
        improved = false;
        int best_after = cur_crossings;
        std::size_t best_idx = 0;
        int best_layer = 0;

        for (std::size_t rank = 0; rank < cluster.middle_out_order.size(); ++rank) {
            const std::size_t idx = cluster.middle_out_order[rank];
            const int old_l = cluster.members[idx].assigned_layer;
            for (int cand_l : layers) {
                if (cand_l == old_l) continue;
                cluster.members[idx].assigned_layer = cand_l;
                const int after = count_bus_segment_crossings(cluster.members, /*same_layer_only=*/true);
                cluster.members[idx].assigned_layer = old_l;
                if (after < best_after) {
                    best_after = after;
                    best_idx = idx;
                    best_layer = cand_l;
                    improved = true;
                }
            }
        }
        if (improved) {
            StubLayerSwap rec;
            rec.net_a = cluster.members[best_idx].net_name;
            rec.old_layer_a = cluster.members[best_idx].assigned_layer;
            cluster.members[best_idx].assigned_layer = best_layer;
            rec.new_layer_a = best_layer;
            rec.old_layer_b = -1;
            rec.new_layer_b = -1;
            rec.crossings_before = cur_crossings;
            rec.crossings_after = best_after;
            cluster.stub_layer_swaps.push_back(std::move(rec));
            cur_crossings = best_after;
        }
    }

    cluster.same_layer_crossings_after = cur_crossings;
    cluster.vias_saved_estimate =
        std::max(0, 2 * (cluster.same_layer_crossings_before - cluster.same_layer_crossings_after));
}

BusPlan cluster_buses(const std::vector<BusNetInput>& nets, const BusClusterOptions& opt) {
    BusPlan plan;
    struct Candidate {
        int net_id = -1;
        std::string net_name;
        BusEndpointPad start_pad;
        BusEndpointPad end_pad;
        std::vector<Vec2> taps;
        double width_um = 150.0;
        double clearance_um = 150.0;
    };

    // Sort inputs canonically by net_name then net_id so output never depends on input order.
    std::vector<BusNetInput> sorted_nets = nets;
    std::sort(sorted_nets.begin(), sorted_nets.end(), [](const BusNetInput& a, const BusNetInput& b) {
        return std::tie(a.net_name, a.net_id) < std::tie(b.net_name, b.net_id);
    });

    std::vector<Candidate> cands;
    for (const auto& net : sorted_nets) {
        if (net.net_name.empty()) continue;
        if (opt.filter_power_nets && is_power_or_ground_net_name(net.net_name)) {
            plan.filtered_power_nets.push_back(net.net_name);
            continue;
        }
        if (net.pads.size() < 2 || net.pads.size() > opt.max_net_pads) {
            plan.unclustered_nets.push_back(net.net_name);
            continue;
        }

        // Canonical pad ordering, then pick the farthest pair as the primary corridor endpoints.
        std::vector<BusEndpointPad> pads = net.pads;
        std::sort(pads.begin(), pads.end(), pad_less);
        std::size_t best_a = 0;
        std::size_t best_b = 1;
        double best_dist = -1.0;
        for (std::size_t i = 0; i < pads.size(); ++i) {
            for (std::size_t j = i + 1; j < pads.size(); ++j) {
                const double d = norm(pads[j].pos_um - pads[i].pos_um);
                if (d > best_dist + kZeroGap) {
                    best_dist = d;
                    best_a = i;
                    best_b = j;
                }
            }
        }
        if (best_dist <= kCoordEpsUm) {
            plan.unclustered_nets.push_back(net.net_name);
            continue;
        }

        Candidate c;
        c.net_id = net.net_id;
        c.net_name = net.net_name;
        c.start_pad = pads[best_a];
        c.end_pad = pads[best_b];
        for (std::size_t i = 0; i < pads.size(); ++i) {
            if (i != best_a && i != best_b) c.taps.push_back(pads[i].pos_um);
        }
        c.width_um = (net.track_width_um > 0.0) ? net.track_width_um : opt.default_track_width_um;
        c.clearance_um = (net.clearance_um > 0.0) ? net.clearance_um : opt.default_clearance_um;
        cands.push_back(std::move(c));
    }

    const std::size_t n = cands.size();
    DisjointSet dsu(n);
    // Track adjacency with parity (false = aligned start~start/end~end, true = reversed start~end).
    std::vector<std::vector<std::pair<std::size_t, bool>>> adj(n);

    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 vi = cands[i].end_pad.pos_um - cands[i].start_pad.pos_um;
        const double li = norm(vi);
        for (std::size_t j = i + 1; j < n; ++j) {
            const Vec2 vj = cands[j].end_pad.pos_um - cands[j].start_pad.pos_um;
            const double lj = norm(vj);

            const double d_direct = std::max(norm(cands[i].start_pad.pos_um - cands[j].start_pad.pos_um),
                                             norm(cands[i].end_pad.pos_um - cands[j].end_pad.pos_um));
            const double d_rev = std::max(norm(cands[i].start_pad.pos_um - cands[j].end_pad.pos_um),
                                          norm(cands[i].end_pad.pos_um - cands[j].start_pad.pos_um));

            bool reversed = false;
            double best_pair_dist = d_direct;
            if (d_rev + kCoordEpsUm < d_direct) {
                reversed = true;
                best_pair_dist = d_rev;
            }
            if (best_pair_dist > opt.endpoint_radius_um + kZeroGap) continue;

            const double cos_ang = dot(vi, reversed ? (vj * -1.0) : vj) / (li * lj);
            if (cos_ang + 1e-9 < opt.min_direction_cosine) continue;

            dsu.unite(static_cast<int>(i), static_cast<int>(j));
            adj[i].push_back({j, reversed});
            adj[j].push_back({i, reversed});
        }
    }

    // Group indices by DSU root.
    std::map<int, std::vector<std::size_t>> comp_map;
    for (std::size_t i = 0; i < n; ++i) {
        comp_map[dsu.find(static_cast<int>(i))].push_back(i);
    }

    int next_cluster_id = 0;
    for (const auto& [root, idxs] : comp_map) {
        (void)root;
        if (idxs.size() < opt.min_cluster_size) {
            for (std::size_t idx : idxs) plan.unclustered_nets.push_back(cands[idx].net_name);
            continue;
        }

        // Consistently orient all members in this cluster via deterministic BFS from idxs[0].
        std::map<std::size_t, bool> flip;
        std::vector<std::size_t> q;
        flip[idxs[0]] = false;
        q.push_back(idxs[0]);
        for (std::size_t head = 0; head < q.size(); ++head) {
            const std::size_t u = q[head];
            const bool fu = flip[u];
            for (const auto& [v, edge_rev] : adj[u]) {
                if (flip.find(v) == flip.end()) {
                    flip[v] = fu ^ edge_rev;
                    q.push_back(v);
                }
            }
        }

        BusCluster cluster;
        cluster.cluster_id = next_cluster_id++;
        cluster.members.reserve(idxs.size());
        for (std::size_t idx : idxs) {
            const auto& c = cands[idx];
            BusMember mem;
            mem.net_id = c.net_id;
            mem.net_name = c.net_name;
            const bool rev = flip[idx];
            mem.start_pad = rev ? c.end_pad : c.start_pad;
            mem.end_pad = rev ? c.start_pad : c.end_pad;
            mem.tap_positions_um = c.taps;
            mem.track_width_um = c.width_um;
            mem.clearance_um = c.clearance_um;
            cluster.members.push_back(std::move(mem));
        }

        // Canonicalize overall cluster direction so start_centroid <= end_centroid.
        Vec2 sc{0.0, 0.0}, ec{0.0, 0.0};
        for (const auto& mem : cluster.members) {
            sc = sc + mem.start_pad.pos_um;
            ec = ec + mem.end_pad.pos_um;
        }
        const double inv = 1.0 / static_cast<double>(cluster.members.size());
        sc = sc * inv;
        ec = ec * inv;
        if (point_key_nm(ec) < point_key_nm(sc)) {
            std::swap(sc, ec);
            for (auto& mem : cluster.members) std::swap(mem.start_pad, mem.end_pad);
        }

        // Derive initial/assigned stub layers AFTER canonical direction reversal so they reflect
        // the final start_pad's copper face.
        for (auto& mem : cluster.members) {
            mem.initial_layer = (mem.start_pad.preferred_layer >= 0) ? mem.start_pad.preferred_layer : 0;
            mem.assigned_layer = mem.initial_layer;
        }

        Vec2 axis = ec - sc;
        const double alen = norm(axis);
        axis = (alen > kZeroGap) ? (axis * (1.0 / alen)) : Vec2{1.0, 0.0};
        const Vec2 perp{-axis.y, axis.x};

        // Record baseline metrics before lane ordering/corridor assignment.
        cluster.endpoint_inversions_before = count_bus_inversions(cluster.members, sc, ec, perp, false);
        cluster.segment_crossings_before = count_bus_segment_crossings(cluster.members, false);
        cluster.same_layer_crossings_before = count_bus_segment_crossings(cluster.members, true);
        cluster.same_layer_crossings_after = cluster.same_layer_crossings_before;
        cluster.total_manhattan_before_um = 0.0;
        cluster.total_euclidean_before_um = 0.0;
        for (const auto& mem : cluster.members) {
            cluster.total_manhattan_before_um += manhattan_dist(mem.start_pad.pos_um, mem.end_pad.pos_um);
            cluster.total_euclidean_before_um += norm(mem.end_pad.pos_um - mem.start_pad.pos_um);
        }

        // Sort members deterministically across the perpendicular corridor axis (mean transverse coord).
        std::sort(cluster.members.begin(), cluster.members.end(), [&](const BusMember& a, const BusMember& b) {
            const double as = dot(a.start_pad.pos_um - sc, perp);
            const double ae = dot(a.end_pad.pos_um - ec, perp);
            const double bs = dot(b.start_pad.pos_um - sc, perp);
            const double be = dot(b.end_pad.pos_um - ec, perp);
            const std::int64_t am = round_nm(0.5 * (as + ae));
            const std::int64_t bm = round_nm(0.5 * (bs + be));
            if (am != bm) return am < bm;
            if (round_nm(as) != round_nm(bs)) return round_nm(as) < round_nm(bs);
            if (round_nm(ae) != round_nm(be)) return round_nm(ae) < round_nm(be);
            return a.net_name < b.net_name;
        });

        populate_cluster_geometry(cluster, opt.corridor_waypoints);
        cluster.endpoint_inversions_after =
            count_bus_inversions(cluster.members, cluster.start_centroid_um, cluster.end_centroid_um,
                                 cluster.perp, false);
        cluster.name = derive_cluster_name(cluster.members, cluster.cluster_id);
        plan.clusters.push_back(std::move(cluster));
    }

    // Sort clusters canonically by (name, start_centroid, end_centroid) and renumber IDs.
    std::sort(plan.clusters.begin(), plan.clusters.end(), [](const BusCluster& a, const BusCluster& b) {
        return std::make_tuple(a.name, point_key_nm(a.start_centroid_um), point_key_nm(a.end_centroid_um)) <
               std::make_tuple(b.name, point_key_nm(b.start_centroid_um), point_key_nm(b.end_centroid_um));
    });
    for (std::size_t i = 0; i < plan.clusters.size(); ++i) {
        plan.clusters[i].cluster_id = static_cast<int>(i);
    }
    std::sort(plan.unclustered_nets.begin(), plan.unclustered_nets.end());
    std::sort(plan.filtered_power_nets.begin(), plan.filtered_power_nets.end());
    return plan;
}

BusPlan cluster_buses(const Board& board, const BusClusterOptions& opt) {
    std::vector<BusNetInput> inputs;
    inputs.reserve(board.nets.size());
    std::vector<std::string> board_filtered_power;

    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        const Net& net = board.nets[ni];
        if (opt.filter_power_nets &&
            (is_power_or_ground_net_name(net.name) ||
             classify_power_rail(board, static_cast<int>(ni)) != PowerRailKind::None)) {
            board_filtered_power.push_back(net.name);
            continue;
        }
        BusNetInput item;
        item.net_id = static_cast<int>(ni);
        item.net_name = net.name;
        item.track_width_um = (net.width > 0.0) ? net.width : board.default_width;
        item.clearance_um = (net.clearance > 0.0) ? net.clearance : board.default_clearance;
        for (int pi : net.pads) {
            if (pi < 0 || static_cast<std::size_t>(pi) >= board.pads.size()) continue;
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            BusEndpointPad ep;
            ep.ref = pad.ref;
            ep.pin = pad.pin;
            ep.pos_um = pad.pos;
            ep.preferred_layer = pad.copper.empty() ? 0 : pad.copper.front().layer;
            item.pads.push_back(std::move(ep));
        }
        inputs.push_back(std::move(item));
    }

    BusClusterOptions inner_opt = opt;
    inner_opt.filter_power_nets = false;  // already filtered above with classify_power_rail
    BusPlan plan = cluster_buses(inputs, inner_opt);
    plan.filtered_power_nets.insert(plan.filtered_power_nets.end(),
                                    board_filtered_power.begin(), board_filtered_power.end());
    std::sort(plan.filtered_power_nets.begin(), plan.filtered_power_nets.end());
    return plan;
}

BusPlan cluster_buses(const KiCadPcb& pcb, const BusClusterOptions& opt) {
    std::map<std::string, BusNetInput> by_net;
    for (const auto& net : pcb.nets) {
        if (net.name.empty()) continue;
        auto& entry = by_net[net.name];
        entry.net_id = net.id;
        entry.net_name = net.name;
        entry.track_width_um = opt.default_track_width_um;
        entry.clearance_um = opt.default_clearance_um;
    }

    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty()) continue;
            auto& entry = by_net[pad.net_name];
            if (entry.net_name.empty()) {
                entry.net_id = pad.net_id;
                entry.net_name = pad.net_name;
                entry.track_width_um = opt.default_track_width_um;
                entry.clearance_um = opt.default_clearance_um;
            }
            BusEndpointPad ep;
            ep.ref = fp.reference;
            ep.pin = pad.pad_number;
            ep.pos_um = pad.position_um;
            ep.preferred_layer = 0;
            if (!pad.copper_layers.empty()) {
                if (const auto* layer = pcb.find_layer(pad.copper_layers.front()); layer && layer->copper_order >= 0) {
                    ep.preferred_layer = layer->copper_order;
                }
            }
            entry.pads.push_back(std::move(ep));
        }
    }

    std::vector<BusNetInput> inputs;
    inputs.reserve(by_net.size());
    for (auto& [k, v] : by_net) {
        (void)k;
        inputs.push_back(std::move(v));
    }
    return cluster_buses(inputs, opt);
}

double bus_neighbour_attraction_cost(
    Vec2 pos_um, const BusMember& member, const BusCluster& cluster,
    const std::vector<std::vector<Vec2>>& routed_neighbour_paths,
    const BusAttractionParams& params) {
    double cost = 0.0;

    if (!member.lane_waypoints_um.empty()) {
        const double lane_dist = dist_point_polyline_open(pos_um, member.lane_waypoints_um);
        cost += lane_dist * params.lane_deviation_weight;
    }

    const double target_pitch = std::max(cluster.lane_pitch_um, member.track_width_um + member.clearance_um);
    double best_neighbour_dist = std::numeric_limits<double>::infinity();
    for (const auto& path : routed_neighbour_paths) {
        if (path.empty()) continue;
        best_neighbour_dist = std::min(best_neighbour_dist, dist_point_polyline_open(pos_um, path));
    }

    if (std::isfinite(best_neighbour_dist) && best_neighbour_dist <= params.max_neighbour_influence_um) {
        const double pitch_err = std::abs(best_neighbour_dist - target_pitch);
        cost += pitch_err * params.neighbour_spacing_weight;
    }

    return cost;
}

const char* bus_lane_order_name(BusLaneOrder order) {
    switch (order) {
        case BusLaneOrder::Default: return "middle-out";
        case BusLaneOrder::Reversed: return "reversed";
        case BusLaneOrder::OutsideIn: return "outside-in";
        case BusLaneOrder::PadRowPosition: return "pad-row-position";
    }
    return "middle-out";
}

std::vector<std::size_t> compute_bus_lane_order(const BusCluster& cluster, BusLaneOrder order) {
    const std::size_t m = cluster.members.size();
    std::vector<std::size_t> out;
    if (m == 0) return out;
    out.reserve(m);

    switch (order) {
        case BusLaneOrder::Default: {
            if (cluster.middle_out_order.size() == m) return cluster.middle_out_order;
            const int mid = static_cast<int>((m - 1) / 2);
            out.push_back(static_cast<std::size_t>(mid));
            for (int step = 1; out.size() < m; ++step) {
                if (mid + step < static_cast<int>(m)) out.push_back(static_cast<std::size_t>(mid + step));
                if (mid - step >= 0) out.push_back(static_cast<std::size_t>(mid - step));
            }
            return out;
        }
        case BusLaneOrder::Reversed: {
            for (std::size_t i = m; i > 0; --i) out.push_back(i - 1);
            return out;
        }
        case BusLaneOrder::OutsideIn: {
            std::size_t lo = 0;
            std::size_t hi = m - 1;
            while (lo <= hi) {
                out.push_back(lo);
                if (lo < hi) out.push_back(hi);
                ++lo;
                if (hi == 0) break;
                --hi;
            }
            return out;
        }
        case BusLaneOrder::PadRowPosition: {
            out.resize(m);
            std::iota(out.begin(), out.end(), std::size_t{0});
            std::sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) {
                const BusMember& ma = cluster.members[a];
                const BusMember& mb = cluster.members[b];
                const Vec2 da = ma.start_pad.pos_um - cluster.start_centroid_um;
                const Vec2 db = mb.start_pad.pos_um - cluster.start_centroid_um;
                const std::int64_t pa = round_nm(dot(da, cluster.perp));
                const std::int64_t pb = round_nm(dot(db, cluster.perp));
                if (pa != pb) return pa < pb;
                const std::int64_t aa = round_nm(dot(da, cluster.axis));
                const std::int64_t ab = round_nm(dot(db, cluster.axis));
                if (aa != ab) return aa > ab;
                if (ma.net_name != mb.net_name) return ma.net_name < mb.net_name;
                if (ma.net_id != mb.net_id) return ma.net_id < mb.net_id;
                return a < b;
            });
            return out;
        }
    }
    return out;
}

// ===========================================================================
// 2. User-Layer Guide Polylines
// ===========================================================================

std::string canonical_user_layer_name(std::string_view layer) {
    const std::string trimmed = trim_ascii(layer);
    if (trimmed == "Dwgs.User" || trimmed == "User.Drawings") return "User.Drawings";
    if (trimmed == "Cmts.User" || trimmed == "User.Comments") return "User.Comments";
    if (trimmed == "Eco1.User" || trimmed == "User.Eco1") return "User.Eco1";
    if (trimmed == "Eco2.User" || trimmed == "User.Eco2") return "User.Eco2";
    if (trimmed.rfind("User.", 0) == 0 && trimmed.size() == 6 &&
        trimmed[5] >= '1' && trimmed[5] <= '9') {
        return trimmed;
    }
    return {};
}

bool is_user_guide_layer(std::string_view layer) {
    return !canonical_user_layer_name(layer).empty();
}

std::vector<GuidePolyline> parse_user_guide_polylines(std::string_view pcb_text,
                                                      const GuideParseOptions& opt,
                                                      std::vector<std::string>* warnings) {
    std::vector<GuidePolyline> guides;
    if (trim_ascii(pcb_text).empty()) return guides;

    KiCadSExpr root = parse_kicad_sexpr(pcb_text);

    // Build set of allowed canonical user layer names.
    std::set<std::string> allowed_layers;
    if (opt.layers.empty()) {
        allowed_layers = {
            "User.Drawings", "User.Comments", "User.Eco1", "User.Eco2",
            "User.1", "User.2", "User.3", "User.4", "User.5",
            "User.6", "User.7", "User.8", "User.9",
        };
    } else {
        for (const auto& l : opt.layers) {
            const std::string canon = canonical_user_layer_name(l);
            if (!canon.empty()) {
                allowed_layers.insert(canon);
            } else if (warnings) {
                warnings->push_back("ignored non-user guide layer '" + l + "'");
            }
        }
    }

    struct RawChainPiece {
        std::vector<Vec2> pts;
    };
    struct RawLabel {
        std::string layer;
        std::string text;
        Vec2 pos_um;
    };

    std::map<std::string, std::vector<RawChainPiece>> pieces_by_layer;
    std::vector<GuidePolyline> explicit_polys;
    std::vector<RawLabel> labels;

    for (std::size_t idx = 1; idx < root.size(); ++idx) {
        const auto& item = root.items[idx];
        if (!item.is_list) continue;
        const std::string& h = item.head();

        if (h == "gr_line") {
            const auto* ln = item.find("layer");
            if (!ln || ln->size() < 2 || ln->items[1].is_list) continue;
            const std::string layer = canonical_user_layer_name(ln->items[1].atom);
            if (layer.empty() || !allowed_layers.count(layer)) continue;

            const auto* st = item.find("start");
            const auto* en = item.find("end");
            if (!st || st->size() < 3 || !en || en->size() < 3) continue;
            const Vec2 a{st->number_at(1) * 1000.0, st->number_at(2) * 1000.0};
            const Vec2 b{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
            if (norm(b - a) <= kCoordEpsUm) continue;
            pieces_by_layer[layer].push_back({{a, b}});
        } else if (h == "gr_arc") {
            const auto* ln = item.find("layer");
            if (!ln || ln->size() < 2 || ln->items[1].is_list) continue;
            const std::string layer = canonical_user_layer_name(ln->items[1].atom);
            if (layer.empty() || !allowed_layers.count(layer)) continue;

            const auto* st = item.find("start");
            const auto* md = item.find("mid");
            const auto* en = item.find("end");
            if (!st || st->size() < 3 || !md || md->size() < 3 || !en || en->size() < 3) continue;
            const Vec2 p1{st->number_at(1) * 1000.0, st->number_at(2) * 1000.0};
            const Vec2 pm{md->number_at(1) * 1000.0, md->number_at(2) * 1000.0};
            const Vec2 p2{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
            auto pts = approximate_arc_3pt(p1, pm, p2, opt.arc_segments);
            if (pts.size() >= 2) pieces_by_layer[layer].push_back({std::move(pts)});
        } else if (h == "gr_poly") {
            const auto* ln = item.find("layer");
            if (!ln || ln->size() < 2 || ln->items[1].is_list) continue;
            const std::string layer = canonical_user_layer_name(ln->items[1].atom);
            if (layer.empty() || !allowed_layers.count(layer)) continue;

            const auto* pts_node = item.find("pts");
            if (!pts_node) continue;
            std::vector<Vec2> poly;
            for (std::size_t k = 1; k < pts_node->size(); ++k) {
                const auto& sub = pts_node->items[k];
                if (!sub.is_list) continue;
                if (sub.head() == "xy" && sub.size() >= 3) {
                    poly.push_back({sub.number_at(1) * 1000.0, sub.number_at(2) * 1000.0});
                } else if (sub.head() == "arc") {
                    const auto* st = sub.find("start");
                    const auto* md = sub.find("mid");
                    const auto* en = sub.find("end");
                    if (st && st->size() >= 3 && md && md->size() >= 3 && en && en->size() >= 3) {
                        auto arc_pts = approximate_arc_3pt(
                            {st->number_at(1) * 1000.0, st->number_at(2) * 1000.0},
                            {md->number_at(1) * 1000.0, md->number_at(2) * 1000.0},
                            {en->number_at(1) * 1000.0, en->number_at(2) * 1000.0},
                            opt.arc_segments);
                        for (const auto& pt : arc_pts) {
                            if (poly.empty() || norm(pt - poly.back()) > kCoordEpsUm) poly.push_back(pt);
                        }
                    }
                }
            }
            if (poly.size() >= 2) {
                GuidePolyline gp;
                gp.layer = layer;
                gp.closed = (poly.size() >= 3);
                gp.pts_um = std::move(poly);
                gp.total_length_um = polyline_length(gp.pts_um);
                if (gp.closed) gp.total_length_um += norm(gp.pts_um.front() - gp.pts_um.back());
                explicit_polys.push_back(std::move(gp));
            }
        } else if (h == "gr_text") {
            if (item.size() < 2 || item.items[1].is_list) continue;
            const auto* ln = item.find("layer");
            const auto* at = item.find("at");
            if (!ln || ln->size() < 2 || ln->items[1].is_list || !at || at->size() < 3) continue;
            const std::string layer = canonical_user_layer_name(ln->items[1].atom);
            if (layer.empty() || !allowed_layers.count(layer)) continue;
            RawLabel lbl;
            lbl.layer = layer;
            lbl.text = trim_ascii(item.items[1].atom);
            lbl.pos_um = {at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
            if (!lbl.text.empty()) labels.push_back(std::move(lbl));
        }
    }

    // Chain connected line/arc pieces per layer deterministically.
    const double tol = std::max(0.0, opt.endpoint_snap_tol_um);
    for (auto& [layer, pieces] : pieces_by_layer) {
        // Canonicalize each piece orientation and sort by full vertex sequence (deterministic total order).
        for (auto& pc : pieces) {
            if (compare_point_full(pc.pts.back(), pc.pts.front()) < 0) {
                std::reverse(pc.pts.begin(), pc.pts.end());
            }
        }
        std::sort(pieces.begin(), pieces.end(), [](const RawChainPiece& a, const RawChainPiece& b) {
            return compare_vertex_sequences(a.pts, b.pts) < 0;
        });

        // Cluster endpoints within `tol` into canonical vertices.
        std::vector<Vec2> verts;
        auto find_or_add_vertex = [&](Vec2 p) -> std::size_t {
            for (std::size_t vi = 0; vi < verts.size(); ++vi) {
                if (norm(verts[vi] - p) <= tol + kZeroGap) return vi;
            }
            verts.push_back(p);
            return verts.size() - 1;
        };

        struct Edge {
            std::size_t u = 0;
            std::size_t v = 0;
            std::size_t piece_idx = 0;
        };
        std::vector<Edge> edges;
        edges.reserve(pieces.size());
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            const std::size_t u = find_or_add_vertex(pieces[i].pts.front());
            const std::size_t v = find_or_add_vertex(pieces[i].pts.back());
            edges.push_back({u, v, i});
        }

        std::vector<std::vector<std::size_t>> inc(verts.size());
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            inc[edges[ei].u].push_back(ei);
            if (edges[ei].v != edges[ei].u) inc[edges[ei].v].push_back(ei);
        }

        std::vector<bool> used(edges.size(), false);
        auto trace_chain = [&](std::size_t start_v) {
            for (;;) {
                std::size_t first_e = edges.size();
                for (std::size_t ei : inc[start_v]) {
                    if (!used[ei]) {
                        first_e = ei;
                        break;
                    }
                }
                if (first_e == edges.size()) break;

                std::vector<Vec2> chain;
                std::size_t cur_v = start_v;
                std::size_t cur_e = first_e;

                while (cur_e < edges.size()) {
                    used[cur_e] = true;
                    const Edge& ed = edges[cur_e];
                    const auto& pts = pieces[ed.piece_idx].pts;
                    const bool forward = (ed.u == cur_v);
                    const std::size_t next_v = forward ? ed.v : ed.u;

                    if (forward) {
                        for (const auto& pt : pts) {
                            if (chain.empty() || norm(pt - chain.back()) > kCoordEpsUm) chain.push_back(pt);
                        }
                    } else {
                        for (auto it = pts.rbegin(); it != pts.rend(); ++it) {
                            if (chain.empty() || norm(*it - chain.back()) > kCoordEpsUm) chain.push_back(*it);
                        }
                    }
                    cur_v = next_v;
                    if (cur_v == start_v) break;  // closed loop

                    std::size_t next_e = edges.size();
                    std::size_t unused_cnt = 0;
                    for (std::size_t ei : inc[cur_v]) {
                        if (!used[ei]) {
                            if (next_e == edges.size()) next_e = ei;
                            ++unused_cnt;
                        }
                    }
                    if (unused_cnt == 1) {
                        cur_e = next_e;
                    } else {
                        break;
                    }
                }

                if (chain.size() >= 2) {
                    const bool is_closed = (chain.size() >= 3 && norm(chain.front() - chain.back()) <= tol + kZeroGap);
                    if (is_closed) chain.pop_back();
                    if (!is_closed && compare_point_full(chain.back(), chain.front()) < 0) {
                        std::reverse(chain.begin(), chain.end());
                    }
                    GuidePolyline gp;
                    gp.layer = layer;
                    gp.closed = is_closed;
                    gp.pts_um = std::move(chain);
                    gp.total_length_um = polyline_length(gp.pts_um);
                    if (gp.closed) gp.total_length_um += norm(gp.pts_um.front() - gp.pts_um.back());
                    guides.push_back(std::move(gp));
                }
            }
        };

        // Pass 1: start from degree != 2 vertices (open chain ends and junctions).
        std::vector<std::size_t> v_order(verts.size());
        std::iota(v_order.begin(), v_order.end(), 0);
        std::sort(v_order.begin(), v_order.end(), [&](std::size_t a, std::size_t b) {
            return compare_point_full(verts[a], verts[b]) < 0;
        });
        for (std::size_t vi : v_order) {
            if (inc[vi].size() != 2) trace_chain(vi);
        }
        // Pass 2: remaining pure closed loops (every vertex degree 2).
        for (std::size_t vi : v_order) {
            trace_chain(vi);
        }
    }

    for (auto& gp : explicit_polys) guides.push_back(std::move(gp));

    // Sort guides canonically with complete vertex-sequence tie-breaking.
    std::sort(guides.begin(), guides.end(), [](const GuidePolyline& a, const GuidePolyline& b) {
        if (a.layer != b.layer) return a.layer < b.layer;
        if (a.closed != b.closed) return a.closed < b.closed;
        if (const int cmp = compare_vertex_sequences(a.pts_um, b.pts_um); cmp != 0) return cmp < 0;
        return round_nm(a.total_length_um) < round_nm(b.total_length_um);
    });

    for (std::size_t i = 0; i < guides.size(); ++i) {
        guides[i].guide_id = static_cast<int>(i);
    }

    // Sort labels canonically so assignment never depends on source file order.
    std::sort(labels.begin(), labels.end(), [](const RawLabel& a, const RawLabel& b) {
        if (a.layer != b.layer) return a.layer < b.layer;
        if (a.text != b.text) return a.text < b.text;
        return compare_point_full(a.pos_um, b.pos_um) < 0;
    });

    // Assign each non-bus label (e.g. exact `net:D0` or plain label) exclusively to its single
    // nearest guide with deterministic ties so neighbouring unlabelled guides remain eligible
    // for endpoint matching. `bus:` labels may still tag nearby untagged guides on the same layer.
    struct LabelCandidate {
        std::size_t label_idx = 0;
        std::size_t guide_idx = 0;
        double dist_um = 0.0;
        bool is_bus = false;
    };
    std::vector<LabelCandidate> candidates;
    for (std::size_t li = 0; li < labels.size(); ++li) {
        const bool bus_lbl = is_bus_tag_prefix(labels[li].text);
        for (std::size_t gi = 0; gi < guides.size(); ++gi) {
            if (labels[li].layer != guides[gi].layer) continue;
            double d = 0.0, along = 0.0;
            std::size_t seg = 0;
            project_point_to_polyline(labels[li].pos_um, guides[gi].pts_um, guides[gi].closed, d, along, seg);
            if (d <= opt.label_max_dist_um + kZeroGap) {
                candidates.push_back({li, gi, d, bus_lbl});
            }
        }
    }
    std::sort(candidates.begin(), candidates.end(), [&](const LabelCandidate& a, const LabelCandidate& b) {
        const std::int64_t da = round_nm(a.dist_um);
        const std::int64_t db = round_nm(b.dist_um);
        if (da != db) return da < db;
        if (a.is_bus != b.is_bus) return !a.is_bus;  // prefer specific net labels on exact ties
        if (labels[a.label_idx].text != labels[b.label_idx].text) {
            return labels[a.label_idx].text < labels[b.label_idx].text;
        }
        return std::tie(a.guide_idx, a.label_idx) < std::tie(b.guide_idx, b.label_idx);
    });

    std::vector<bool> label_claimed(labels.size(), false);
    std::vector<bool> guide_tagged(guides.size(), false);
    for (const auto& cand : candidates) {
        if (guide_tagged[cand.guide_idx]) continue;
        if (!cand.is_bus && label_claimed[cand.label_idx]) continue;
        guides[cand.guide_idx].tag = labels[cand.label_idx].text;
        guides[cand.guide_idx].matched_net = strip_label_prefix(labels[cand.label_idx].text);
        guide_tagged[cand.guide_idx] = true;
        if (!cand.is_bus) label_claimed[cand.label_idx] = true;
    }

    return guides;
}

void match_guides_to_pcb(std::vector<GuidePolyline>& guides, const KiCadPcb& pcb,
                         double endpoint_match_tol_um) {
    // Collect pad positions per net deterministically.
    std::map<std::string, std::vector<Vec2>> net_pads;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!pad.net_name.empty()) net_pads[pad.net_name].push_back(pad.position_um);
        }
    }
    for (auto& [n, pts] : net_pads) {
        (void)n;
        std::sort(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) { return compare_point_full(a, b) < 0; });
    }

    for (auto& g : guides) {
        if (g.pts_um.size() < 2) continue;

        // 1. Preserve `bus:` tags (e.g. `bus:D*`) before single-net exact/glob resolution so a
        //    bus pattern never collapses to a single matching net (e.g. `D0`).
        //    Otherwise resolve exact or glob match against PCB nets and orient immediately; if the
        //    tag matches no PCB net (e.g. a descriptive comment), clear matched_net and fall through
        //    to endpoint matching.
        if (!g.matched_net.empty()) {
            if (is_bus_tag_prefix(g.tag)) continue;
            auto exact = net_pads.find(g.matched_net);
            if (exact != net_pads.end()) {
                orient_guide_to_net_pads(g, exact->second);
                continue;
            }
            bool matched_glob = false;
            for (const auto& [net_name, pads] : net_pads) {
                if (glob_match(g.matched_net, net_name, false)) {
                    g.matched_net = net_name;
                    orient_guide_to_net_pads(g, pads);
                    matched_glob = true;
                    break;
                }
            }
            if (matched_glob) continue;
            g.matched_net.clear();
        }

        // 2. Untagged (or unresolved-label) open guide: match against nearest net pad-pair endpoints.
        if (g.closed) continue;
        std::string best_net;
        double best_score = std::numeric_limits<double>::infinity();
        bool best_rev = false;

        for (const auto& [net_name, pads] : net_pads) {
            if (pads.size() < 2) continue;
            for (std::size_t i = 0; i < pads.size(); ++i) {
                for (std::size_t j = i + 1; j < pads.size(); ++j) {
                    const double d0a = norm(g.pts_um.front() - pads[i]);
                    const double d1b = norm(g.pts_um.back() - pads[j]);
                    if (d0a <= endpoint_match_tol_um + kZeroGap && d1b <= endpoint_match_tol_um + kZeroGap) {
                        const double sc = d0a + d1b;
                        if (sc + kZeroGap < best_score) {
                            best_score = sc;
                            best_net = net_name;
                            best_rev = false;
                        }
                    }
                    const double d0b = norm(g.pts_um.front() - pads[j]);
                    const double d1a = norm(g.pts_um.back() - pads[i]);
                    if (d0b <= endpoint_match_tol_um + kZeroGap && d1a <= endpoint_match_tol_um + kZeroGap) {
                        const double sc = d0b + d1a;
                        if (sc + kZeroGap < best_score) {
                            best_score = sc;
                            best_net = net_name;
                            best_rev = true;
                        }
                    }
                }
            }
        }
        if (!best_net.empty()) {
            g.matched_net = best_net;
            if (best_rev) std::reverse(g.pts_um.begin(), g.pts_um.end());
        }
    }
}

std::vector<Vec2> sample_guide_waypoints(const GuidePolyline& guide, double spacing_um) {
    if (guide.pts_um.size() <= 1 || !(spacing_um > kZeroGap)) return guide.pts_um;

    std::vector<Vec2> out;
    const std::size_t seg_count = guide.closed ? guide.pts_um.size() : (guide.pts_um.size() - 1);
    out.push_back(guide.pts_um.front());
    for (std::size_t i = 0; i < seg_count; ++i) {
        const Vec2 a = guide.pts_um[i];
        const Vec2 b = guide.pts_um[(i + 1) % guide.pts_um.size()];
        const double len = norm(b - a);
        const int steps = std::max(1, static_cast<int>(std::ceil(len / spacing_um)));
        for (int s = 1; s <= steps; ++s) {
            const double frac = static_cast<double>(s) / static_cast<double>(steps);
            const Vec2 p = (s == steps) ? b : (a + (b - a) * frac);
            if (norm(p - out.back()) > kCoordEpsUm) out.push_back(p);
        }
    }
    return out;
}

GuideCorridorScore evaluate_guide_corridor_cost(Vec2 pos_um, const GuidePolyline& guide,
                                                const GuideCorridorOptions& opt) {
    GuideCorridorScore score;
    if (guide.pts_um.empty()) return score;

    project_point_to_polyline(pos_um, guide.pts_um, guide.closed,
                              score.dist_um, score.along_um, score.nearest_segment);

    const double hw = std::max(0.0, opt.half_width_um);
    const double hard_lim = std::max(hw, opt.hard_limit_um);

    if (score.dist_um <= hw + kZeroGap) {
        score.allowed = true;
        score.penalty = 0.0;
        return score;
    }

    if (opt.mode == GuideCorridorMode::Hard) {
        if (score.dist_um > hard_lim + kZeroGap) {
            score.allowed = false;
            score.penalty = opt.hard_violation_penalty;
            return score;
        }
    }

    score.allowed = true;
    score.penalty = (score.dist_um - hw) * opt.soft_weight_per_um;
    return score;
}

GuideCorridorScore evaluate_guide_step_cost(Vec2 prev_pos_um, Vec2 next_pos_um,
                                            const GuidePolyline& guide,
                                            const GuideCorridorOptions& opt) {
    const GuideCorridorScore prev = evaluate_guide_corridor_cost(prev_pos_um, guide, opt);
    GuideCorridorScore next = evaluate_guide_corridor_cost(next_pos_um, guide, opt);
    if (!next.allowed) return next;

    // Penalize moving backwards along an open guide polyline.
    if (!guide.closed && next.along_um + kCoordEpsUm < prev.along_um) {
        next.penalty += (prev.along_um - next.along_um) * opt.backtrack_weight_per_um;
    }
    return next;
}

// ===========================================================================
// 3. Allow-Listed Hungarian Pin & Target Swapping + ECO Report
// ===========================================================================

std::int64_t quantize_cost_um(double value_um, double scale) {
    if (!std::isfinite(value_um) || !std::isfinite(scale)) return 0;
    const double scaled = std::clamp(value_um * scale, -kMaxQuantizedCost, kMaxQuantizedCost);
    return static_cast<std::int64_t>(std::llround(scaled));
}

namespace {

HungarianResult solve_hungarian_rows_le_cols(const std::vector<std::vector<std::int64_t>>& cost) {
    const std::size_t rows = cost.size();
    const std::size_t cols = rows > 0 ? cost[0].size() : 0;
    HungarianResult res;
    res.assignment.assign(rows, -1);
    if (rows == 0 || cols == 0) return res;

    // 128-bit potentials & slack with explicit initialized flags: handles ANY finite int64_t cost
    // without sentinel collisions or signed overflow.
    std::vector<Signed128> u(rows + 1, Signed128::from_i64(0));
    std::vector<Signed128> v(cols + 1, Signed128::from_i64(0));
    std::vector<int> p(cols + 1, 0);
    std::vector<int> way(cols + 1, 0);

    for (std::size_t i = 1; i <= rows; ++i) {
        p[0] = static_cast<int>(i);
        int j0 = 0;
        std::vector<Signed128> minv(cols + 1, Signed128::from_i64(0));
        std::vector<char> has_minv(cols + 1, 0);
        std::vector<char> used(cols + 1, 0);
        do {
            used[static_cast<std::size_t>(j0)] = 1;
            const int i0 = p[static_cast<std::size_t>(j0)];
            Signed128 delta = Signed128::from_i64(0);
            bool has_delta = false;
            int j1 = 0;
            for (std::size_t j = 1; j <= cols; ++j) {
                if (!used[j]) {
                    const Signed128 cur = Signed128::from_i64(cost[static_cast<std::size_t>(i0 - 1)][j - 1]) -
                                          u[static_cast<std::size_t>(i0)] - v[j];
                    if (!has_minv[j] || cur < minv[j]) {
                        minv[j] = cur;
                        has_minv[j] = 1;
                        way[j] = j0;
                    }
                    if (!has_delta || minv[j] < delta) {
                        delta = minv[j];
                        has_delta = true;
                        j1 = static_cast<int>(j);
                    }
                }
            }
            for (std::size_t j = 0; j <= cols; ++j) {
                if (used[j]) {
                    u[static_cast<std::size_t>(p[j])] = u[static_cast<std::size_t>(p[j])] + delta;
                    v[j] = v[j] - delta;
                } else if (has_minv[j]) {
                    minv[j] = minv[j] - delta;
                }
            }
            j0 = j1;
        } while (p[static_cast<std::size_t>(j0)] != 0);

        do {
            const int j1 = way[static_cast<std::size_t>(j0)];
            p[static_cast<std::size_t>(j0)] = p[static_cast<std::size_t>(j1)];
            j0 = j1;
        } while (j0 != 0);
    }

    Signed128 total = Signed128::from_i64(0);
    for (std::size_t j = 1; j <= cols; ++j) {
        if (p[j] > 0) {
            const std::size_t r = static_cast<std::size_t>(p[j] - 1);
            res.assignment[r] = static_cast<int>(j - 1);
            total = total + Signed128::from_i64(cost[r][j - 1]);
        }
    }
    if (!total.fits_i64()) {
        throw std::overflow_error("solve_hungarian: optimal total_cost exceeds int64_t range");
    }
    res.total_cost = total.to_i64();
    return res;
}

}  // namespace

HungarianResult solve_hungarian(const std::vector<std::vector<std::int64_t>>& cost_matrix) {
    HungarianResult empty;
    if (cost_matrix.empty()) return empty;
    const std::size_t rows = cost_matrix.size();
    const std::size_t cols = cost_matrix[0].size();
    // Validate rectangularity BEFORE checking cols == 0 so jagged inputs like {{}, {1}} throw.
    for (const auto& row : cost_matrix) {
        if (row.size() != cols) {
            throw std::invalid_argument("solve_hungarian: jagged cost matrix");
        }
    }
    if (cols == 0) {
        empty.assignment.assign(rows, -1);
        return empty;
    }
    if (rows <= cols) {
        return solve_hungarian_rows_le_cols(cost_matrix);
    }

    // Transpose when rows > cols so we match all `cols` columns to minimum-cost rows.
    std::vector<std::vector<std::int64_t>> trans(cols, std::vector<std::int64_t>(rows, 0));
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            trans[c][r] = cost_matrix[r][c];
        }
    }
    HungarianResult tr = solve_hungarian_rows_le_cols(trans);
    HungarianResult out;
    out.assignment.assign(rows, -1);
    out.total_cost = tr.total_cost;
    for (std::size_t c = 0; c < cols; ++c) {
        if (tr.assignment[c] >= 0) {
            out.assignment[static_cast<std::size_t>(tr.assignment[c])] = static_cast<int>(c);
        }
    }
    return out;
}

PinSwapPlan optimize_pin_swaps(const KiCadPcb& pcb,
                               const std::vector<SwappablePinGroup>& allow_list,
                               const PinSwapOptions& opt) {
    PinSwapPlan plan;

    // Initialize working pad-net state from `pcb` so sequential swap groups observe earlier
    // groups' committed assignments (preventing double-swaps on two-ended allow-listed buses).
    WorkingPadNetMap initial_pad_nets;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            initial_pad_nets[{fp.reference, pad.pad_number}] = pad.net_name;
        }
    }
    WorkingPadNetMap working_pad_nets = initial_pad_nets;
    std::set<std::string> touched_nets;

    // Canonical order of allow-listed groups by (ref, name).
    std::vector<SwappablePinGroup> groups = allow_list;
    std::sort(groups.begin(), groups.end(), [](const SwappablePinGroup& a, const SwappablePinGroup& b) {
        return std::tie(a.ref, a.name) < std::tie(b.ref, b.name);
    });

    // Build global set of all explicitly allow-listed (ref, pad) keys to check requested candidates.
    std::set<PadKey> all_allowlisted;
    for (const auto& g : groups) {
        for (const auto& p : g.pads) all_allowlisted.insert({g.ref, p});
        for (const auto& ch : g.channel_pairs) {
            all_allowlisted.insert({g.ref, ch.first});
            all_allowlisted.insert({g.ref, ch.second});
        }
    }

    // Explicitly refuse any requested candidate pad not present in the allow-list.
    std::vector<PadKey> reqs = opt.requested_candidate_pads;
    std::sort(reqs.begin(), reqs.end());
    reqs.erase(std::unique(reqs.begin(), reqs.end()), reqs.end());
    for (const auto& [ref, pad] : reqs) {
        if (!all_allowlisted.count({ref, pad})) {
            plan.refusals.push_back({"", ref, pad, "pad is not in any allow-listed swappable pin group"});
        }
    }

    // Track claimed pads across groups so no pad can belong to two swap groups simultaneously.
    std::set<PadKey> claimed_pads;

    for (const auto& group : groups) {
        const auto* fp = pcb.find_footprint(group.ref);
        if (!fp) {
            plan.refusals.push_back({group.name, group.ref, "", "footprint not found on board"});
            continue;
        }

        if (group.kind == SwapGroupKind::ChannelGroup) {
            if (group.channel_pairs.size() < 2) {
                plan.refusals.push_back({group.name, group.ref, "",
                                         "channel group requires at least 2 channels"});
                continue;
            }
            std::set<PadKey> group_keys;
            for (const auto& [pa, pb] : group.channel_pairs) {
                group_keys.insert({group.ref, pa});
                group_keys.insert({group.ref, pb});
            }

            std::vector<ChannelSlot> channels;
            std::set<std::string> seen_in_group;
            for (const auto& [pa_num, pb_num] : group.channel_pairs) {
                if (pa_num == pb_num) {
                    plan.refusals.push_back({group.name, group.ref, pa_num + "/" + pb_num,
                                             "degenerate channel has identical pad numbers"});
                    continue;
                }
                if (seen_in_group.count(pa_num) || seen_in_group.count(pb_num)) {
                    plan.refusals.push_back({group.name, group.ref, pa_num + "/" + pb_num,
                                             "duplicate pad in channel group"});
                    continue;
                }
                if (claimed_pads.count({group.ref, pa_num}) || claimed_pads.count({group.ref, pb_num})) {
                    plan.refusals.push_back({group.name, group.ref, pa_num + "/" + pb_num,
                                             "pad already claimed by another swap group"});
                    continue;
                }
                const auto* pad_a = pcb.find_pad(group.ref, pa_num);
                const auto* pad_b = pcb.find_pad(group.ref, pb_num);
                if (!pad_a || !pad_b) {
                    plan.refusals.push_back({group.name, group.ref, pa_num + "/" + pb_num,
                                             "channel pad not found on footprint"});
                    continue;
                }
                const std::string& net_a = working_pad_nets[{group.ref, pa_num}];
                const std::string& net_b = working_pad_nets[{group.ref, pb_num}];
                if (!opt.allow_power_pins &&
                    (any_physical_pad_is_power(pcb, group.ref, pa_num, net_a) ||
                     any_physical_pad_is_power(pcb, group.ref, pb_num, net_b))) {
                    plan.refusals.push_back({group.name, group.ref, pa_num + "/" + pb_num,
                                             "power/ground pin refused from swapping"});
                    continue;
                }
                if (!opt.allow_routed_pads &&
                    (any_physical_pad_has_copper(pcb, group.ref, pa_num) ||
                     any_physical_pad_has_copper(pcb, group.ref, pb_num))) {
                    plan.refusals.push_back({group.name, group.ref, pa_num + "/" + pb_num,
                                             "pad has attached routed copper; remove or reconcile copper before swapping"});
                    continue;
                }
                auto ext_a = external_net_anchor_working(pcb, working_pad_nets, net_a, group_keys);
                auto ext_b = external_net_anchor_working(pcb, working_pad_nets, net_b, group_keys);
                if (!ext_a || !ext_b) {
                    plan.refusals.push_back({group.name, group.ref, pa_num + "/" + pb_num,
                                             "channel net lacks external endpoint anchor"});
                    continue;
                }
                seen_in_group.insert(pa_num);
                seen_in_group.insert(pb_num);
                channels.push_back({pa_num, pb_num, pad_a->position_um, pad_b->position_um,
                                    net_a, net_b, *ext_a, *ext_b});
            }
            // Commit claims ONLY after confirming at least 2 valid channels exist.
            if (channels.size() < 2) continue;
            for (const auto& ch : channels) {
                claimed_pads.insert({group.ref, ch.pad_a});
                claimed_pads.insert({group.ref, ch.pad_b});
                touched_nets.insert(ch.initial_net_a);
                touched_nets.insert(ch.initial_net_b);
            }

            const std::size_t k = channels.size();
            std::vector<int> identity(k);
            std::iota(identity.begin(), identity.end(), 0);
            std::vector<bool> no_flip(k, false);

            std::vector<std::vector<std::int64_t>> cost(k, std::vector<std::int64_t>(k, 0));
            std::vector<std::vector<bool>> best_flip_choice(k, std::vector<bool>(k, false));
            for (std::size_t i = 0; i < k; ++i) {
                for (std::size_t j = 0; j < k; ++j) {
                    const double d_norm = norm(channels[i].pos_a_um - channels[j].target_a_um) +
                                          norm(channels[i].pos_b_um - channels[j].target_b_um);
                    double chosen = d_norm;
                    bool fl = false;
                    if (group.allow_channel_flip) {
                        const double d_flip = norm(channels[i].pos_a_um - channels[j].target_b_um) +
                                              norm(channels[i].pos_b_um - channels[j].target_a_um);
                        if (d_flip + kCoordEpsUm < d_norm) {
                            chosen = d_flip;
                            fl = true;
                        }
                    }
                    cost[i][j] = quantize_cost_um(chosen);
                    best_flip_choice[i][j] = fl;
                }
            }

            const HungarianResult hung = solve_hungarian(cost);
            std::vector<int> assign = hung.assignment;
            std::vector<bool> flips(k, false);
            for (std::size_t i = 0; i < k; ++i) {
                flips[i] = best_flip_choice[i][static_cast<std::size_t>(assign[i])];
            }

            // 2-opt crossing refinement across channels.
            bool improved = true;
            std::size_t guard = 0;
            while (improved && guard++ < k * k) {
                improved = false;
                const int cur_cr = count_channel_crossings(channels, assign, flips);
                const double cur_wl = channel_wirelength(channels, assign, flips);
                for (std::size_t i = 0; i < k; ++i) {
                    for (std::size_t j = i + 1; j < k; ++j) {
                        std::swap(assign[i], assign[j]);
                        const bool old_fi = flips[i];
                        const bool old_fj = flips[j];
                        flips[i] = best_flip_choice[i][static_cast<std::size_t>(assign[i])];
                        flips[j] = best_flip_choice[j][static_cast<std::size_t>(assign[j])];
                        const int new_cr = count_channel_crossings(channels, assign, flips);
                        const double new_wl = channel_wirelength(channels, assign, flips);
                        const bool better =
                            (new_cr < cur_cr && new_wl <= cur_wl + opt.max_wirelength_increase_for_uncrossing_um) ||
                            (new_cr == cur_cr && new_wl + kCoordEpsUm < cur_wl);
                        if (better) {
                            improved = true;
                            break;
                        }
                        std::swap(assign[i], assign[j]);
                        flips[i] = old_fi;
                        flips[j] = old_fj;
                    }
                    if (improved) break;
                }
            }

            // Validate final acceptance against exact live-board MST wirelength and crossings
            // (handles multi-pin nets where averaged centroid surrogates can diverge from true MST).
            std::set<std::string> group_nets;
            for (const auto& ch : channels) {
                group_nets.insert(ch.initial_net_a);
                group_nets.insert(ch.initial_net_b);
            }
            double exact_wl_before = 0.0;
            int exact_cr_before = 0;
            compute_combined_net_metrics(pcb, working_pad_nets, group_nets, exact_wl_before, exact_cr_before);

            WorkingPadNetMap trial_nets = working_pad_nets;
            for (std::size_t i = 0; i < k; ++i) {
                const auto& src = channels[static_cast<std::size_t>(assign[i])];
                trial_nets[{group.ref, channels[i].pad_a}] = flips[i] ? src.initial_net_b : src.initial_net_a;
                trial_nets[{group.ref, channels[i].pad_b}] = flips[i] ? src.initial_net_a : src.initial_net_b;
            }
            double exact_wl_after = 0.0;
            int exact_cr_after = 0;
            compute_combined_net_metrics(pcb, trial_nets, group_nets, exact_wl_after, exact_cr_after);

            const bool exact_improves =
                (exact_cr_after < exact_cr_before) ||
                (exact_cr_after == exact_cr_before && exact_wl_after + kCoordEpsUm < exact_wl_before);
            if (!exact_improves) {
                assign = identity;
                flips = no_flip;
            }

            // Emit channel transpositions deterministically by replaying permutation into `cur`.
            std::vector<int> cur = identity;
            std::vector<bool> cur_flips = no_flip;
            for (std::size_t i = 0; i < k; ++i) {
                if (cur[i] != assign[i]) {
                    std::size_t j = i + 1;
                    while (j < k && cur[j] != assign[i]) ++j;
                    if (j < k) {
                        const double step_wl_before = channel_wirelength(channels, cur, cur_flips);
                        const int step_cr_before = count_channel_crossings(channels, cur, cur_flips);
                        const std::string old_a_i = channels[static_cast<std::size_t>(cur[i])].initial_net_a;
                        const std::string old_b_i = channels[static_cast<std::size_t>(cur[i])].initial_net_b;
                        const std::string old_a_j = channels[static_cast<std::size_t>(cur[j])].initial_net_a;
                        const std::string old_b_j = channels[static_cast<std::size_t>(cur[j])].initial_net_b;
                        std::swap(cur[i], cur[j]);
                        const double step_wl_after = channel_wirelength(channels, cur, cur_flips);
                        const int step_cr_after = count_channel_crossings(channels, cur, cur_flips);

                        if (old_a_i != old_a_j) {
                            plan.swaps.push_back({group.name, group.ref,
                                                  channels[i].pad_a, old_a_i, old_a_j,
                                                  channels[j].pad_a, old_a_j, old_a_i,
                                                  0.5 * (step_wl_after - step_wl_before),
                                                  step_cr_before, step_cr_after});
                        }
                        if (old_b_i != old_b_j) {
                            plan.swaps.push_back({group.name, group.ref,
                                                  channels[i].pad_b, old_b_i, old_b_j,
                                                  channels[j].pad_b, old_b_j, old_b_i,
                                                  0.5 * (step_wl_after - step_wl_before),
                                                  step_cr_before, step_cr_after});
                        }
                    }
                }
                if (cur_flips[i] != flips[i]) {
                    const double step_wl_before = channel_wirelength(channels, cur, cur_flips);
                    const int step_cr_before = count_channel_crossings(channels, cur, cur_flips);
                    const auto& src = channels[static_cast<std::size_t>(cur[i])];
                    cur_flips[i] = flips[i];
                    const double step_wl_after = channel_wirelength(channels, cur, cur_flips);
                    const int step_cr_after = count_channel_crossings(channels, cur, cur_flips);
                    if (src.initial_net_a != src.initial_net_b) {
                        plan.swaps.push_back({group.name, group.ref,
                                              channels[i].pad_a, src.initial_net_a, src.initial_net_b,
                                              channels[i].pad_b, src.initial_net_b, src.initial_net_a,
                                              step_wl_after - step_wl_before,
                                              step_cr_before, step_cr_after});
                    }
                }
            }

            for (std::size_t i = 0; i < k; ++i) {
                const auto& src = channels[static_cast<std::size_t>(assign[i])];
                const std::string new_a = flips[i] ? src.initial_net_b : src.initial_net_a;
                const std::string new_b = flips[i] ? src.initial_net_a : src.initial_net_b;
                working_pad_nets[{group.ref, channels[i].pad_a}] = new_a;
                working_pad_nets[{group.ref, channels[i].pad_b}] = new_b;
                if (new_a != channels[i].initial_net_a) {
                    plan.final_assignments.push_back({group.ref, channels[i].pad_a,
                                                      channels[i].initial_net_a, new_a});
                }
                if (new_b != channels[i].initial_net_b) {
                    plan.final_assignments.push_back({group.ref, channels[i].pad_b,
                                                      channels[i].initial_net_b, new_b});
                }
            }
            continue;
        }

        // PinGroup or DiffPairPolarity
        if (group.kind == SwapGroupKind::DiffPairPolarity && group.pads.size() != 2) {
            plan.refusals.push_back({group.name, group.ref, "",
                                     "diff-pair polarity group must list exactly 2 pads"});
            continue;
        }
        if (group.pads.size() < 2) {
            plan.refusals.push_back({group.name, group.ref, "",
                                     "swappable pin group requires at least 2 pads"});
            continue;
        }

        std::set<PadKey> group_keys;
        for (const auto& p : group.pads) group_keys.insert({group.ref, p});

        std::vector<GroupPinSlot> slots;
        std::set<std::string> seen_in_group;
        for (const auto& pad_num : group.pads) {
            if (!seen_in_group.insert(pad_num).second) {
                plan.refusals.push_back({group.name, group.ref, pad_num,
                                         "duplicate pad in swap group"});
                continue;
            }
            if (claimed_pads.count({group.ref, pad_num})) {
                plan.refusals.push_back({group.name, group.ref, pad_num,
                                         "pad already claimed by another swap group"});
                continue;
            }
            const auto* pad = pcb.find_pad(group.ref, pad_num);
            if (!pad) {
                plan.refusals.push_back({group.name, group.ref, pad_num, "pad not found on footprint"});
                continue;
            }
            const std::string& cur_net = working_pad_nets[{group.ref, pad_num}];
            if (!opt.allow_power_pins && any_physical_pad_is_power(pcb, group.ref, pad_num, cur_net)) {
                plan.refusals.push_back({group.name, group.ref, pad_num,
                                         "power/ground pin refused from swapping"});
                continue;
            }
            if (!opt.allow_routed_pads && any_physical_pad_has_copper(pcb, group.ref, pad_num)) {
                plan.refusals.push_back({group.name, group.ref, pad_num,
                                         "pad has attached routed copper; remove or reconcile copper before swapping"});
                continue;
            }
            auto ext = external_net_anchor_working(pcb, working_pad_nets, cur_net, group_keys);
            if (!ext) {
                plan.refusals.push_back({group.name, group.ref, pad_num,
                                         "pad net has no external endpoint anchor"});
                continue;
            }
            slots.push_back({pad_num, pad->position_um, cur_net, *ext});
        }

        if (group.kind == SwapGroupKind::DiffPairPolarity && slots.size() != 2) {
            plan.refusals.push_back({group.name, group.ref, "",
                                     "diff-pair polarity swap aborted because both pads must be valid"});
            continue;
        }
        if (slots.size() < 2) continue;

        for (const auto& sl : slots) {
            claimed_pads.insert({group.ref, sl.pad_num});
            touched_nets.insert(sl.initial_net);
        }

        // Sort slots canonically by pad position then pad number.
        std::sort(slots.begin(), slots.end(), [](const GroupPinSlot& a, const GroupPinSlot& b) {
            return std::make_tuple(point_key_nm(a.pos_um), a.pad_num) <
                   std::make_tuple(point_key_nm(b.pos_um), b.pad_num);
        });

        const std::size_t k = slots.size();
        std::vector<int> identity(k);
        std::iota(identity.begin(), identity.end(), 0);
        const double wl_before = assignment_wirelength(slots, identity);
        const int cr_before = count_assignment_crossings(slots, identity);

        std::vector<int> assign = identity;
        if (group.kind == SwapGroupKind::DiffPairPolarity) {
            std::vector<int> swapped = {1, 0};
            const int cr_sw = count_assignment_crossings(slots, swapped);
            const double wl_sw = assignment_wirelength(slots, swapped);
            if (cr_sw < cr_before || (cr_sw == cr_before && wl_sw + kCoordEpsUm < wl_before)) {
                assign = swapped;
            }
        } else {
            std::vector<std::vector<std::int64_t>> cost(k, std::vector<std::int64_t>(k, 0));
            for (std::size_t i = 0; i < k; ++i) {
                for (std::size_t j = 0; j < k; ++j) {
                    const double d = norm(slots[i].pos_um - slots[j].initial_target_um);
                    cost[i][j] = quantize_cost_um(d);
                }
            }
            assign = solve_hungarian(cost).assignment;

            // Deterministic 2-opt planar crossing refinement.
            bool improved = true;
            std::size_t guard = 0;
            while (improved && guard++ < k * k) {
                improved = false;
                const int cur_cr = count_assignment_crossings(slots, assign);
                const double cur_wl = assignment_wirelength(slots, assign);
                const double cur_obj = cur_wl + opt.crossing_penalty_um * static_cast<double>(cur_cr);

                for (std::size_t i = 0; i < k; ++i) {
                    for (std::size_t j = i + 1; j < k; ++j) {
                        std::swap(assign[i], assign[j]);
                        const int new_cr = count_assignment_crossings(slots, assign);
                        const double new_wl = assignment_wirelength(slots, assign);
                        const double new_obj =
                            new_wl + opt.crossing_penalty_um * static_cast<double>(new_cr);

                        const bool better =
                            (new_cr < cur_cr &&
                             new_wl <= cur_wl + opt.max_wirelength_increase_for_uncrossing_um &&
                             new_obj + kCoordEpsUm < cur_obj) ||
                            (new_cr == cur_cr && new_wl + kCoordEpsUm < cur_wl);
                        if (better) {
                            improved = true;
                            break;
                        }
                        std::swap(assign[i], assign[j]);
                    }
                    if (improved) break;
                }
            }
        }

        // Validate final acceptance against exact live-board MST wirelength and crossings
        // (prevents multi-pin centroid surrogates from accepting swaps that worsen true MST).
        std::set<std::string> group_nets;
        for (const auto& sl : slots) group_nets.insert(sl.initial_net);
        double exact_wl_before = 0.0;
        int exact_cr_before = 0;
        compute_combined_net_metrics(pcb, working_pad_nets, group_nets, exact_wl_before, exact_cr_before);

        WorkingPadNetMap trial_nets = working_pad_nets;
        for (std::size_t i = 0; i < k; ++i) {
            trial_nets[{group.ref, slots[i].pad_num}] = slots[static_cast<std::size_t>(assign[i])].initial_net;
        }
        double exact_wl_after = 0.0;
        int exact_cr_after = 0;
        compute_combined_net_metrics(pcb, trial_nets, group_nets, exact_wl_after, exact_cr_after);

        const bool exact_improves =
            (exact_cr_after < exact_cr_before) ||
            (exact_cr_after == exact_cr_before && exact_wl_after + kCoordEpsUm < exact_wl_before);
        if (!exact_improves) {
            assign = identity;
        }

        // Decompose permutation into deterministic transpositions (pad_a, pad_b).
        std::vector<int> cur = identity;
        for (std::size_t i = 0; i < k; ++i) {
            if (cur[i] == assign[i]) continue;
            std::size_t j = i + 1;
            while (j < k && cur[j] != assign[i]) ++j;
            if (j < k) {
                const double step_wl_before = assignment_wirelength(slots, cur);
                const int step_cr_before = count_assignment_crossings(slots, cur);
                const std::string old_a = slots[static_cast<std::size_t>(cur[i])].initial_net;
                const std::string old_b = slots[static_cast<std::size_t>(cur[j])].initial_net;
                std::swap(cur[i], cur[j]);
                const double step_wl_after = assignment_wirelength(slots, cur);
                const int step_cr_after = count_assignment_crossings(slots, cur);

                if (old_a != old_b) {
                    plan.swaps.push_back({group.name, group.ref,
                                          slots[i].pad_num, old_a, old_b,
                                          slots[j].pad_num, old_b, old_a,
                                          step_wl_after - step_wl_before,
                                          step_cr_before, step_cr_after});
                }
            }
        }

        for (std::size_t i = 0; i < k; ++i) {
            const std::string& new_net = slots[static_cast<std::size_t>(assign[i])].initial_net;
            working_pad_nets[{group.ref, slots[i].pad_num}] = new_net;
            if (new_net != slots[i].initial_net) {
                plan.final_assignments.push_back({group.ref, slots[i].pad_num, slots[i].initial_net, new_net});
            }
        }
    }

    // Compute exact combined plan metrics over the initial vs final accumulated board state.
    compute_combined_net_metrics(pcb, initial_pad_nets, touched_nets,
                                 plan.wirelength_before_um, plan.crossings_before);
    compute_combined_net_metrics(pcb, working_pad_nets, touched_nets,
                                 plan.wirelength_after_um, plan.crossings_after);
    plan.wirelength_delta_um = plan.wirelength_after_um - plan.wirelength_before_um;
    return plan;
}

std::string format_pin_swap_eco_json(const PinSwapPlan& plan) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << plan.schema_version << ",\n";
    os << "  \"total_swaps\": " << plan.swaps.size() << ",\n";
    os << "  \"total_refusals\": " << plan.refusals.size() << ",\n";
    os << "  \"wirelength_before_um\": " << format_json_number(plan.wirelength_before_um, 3) << ",\n";
    os << "  \"wirelength_after_um\": " << format_json_number(plan.wirelength_after_um, 3) << ",\n";
    os << "  \"wirelength_delta_um\": " << format_json_number(plan.wirelength_delta_um, 3) << ",\n";
    os << "  \"crossings_before\": " << plan.crossings_before << ",\n";
    os << "  \"crossings_after\": " << plan.crossings_after << ",\n";

    os << "  \"swaps\": [";
    if (!plan.swaps.empty()) os << "\n";
    for (std::size_t i = 0; i < plan.swaps.size(); ++i) {
        const auto& s = plan.swaps[i];
        os << "    {\n";
        os << "      \"group\": " << json_escape(s.group_name) << ",\n";
        os << "      \"ref\": " << json_escape(s.ref) << ",\n";
        os << "      \"pad_a\": " << json_escape(s.pad_a) << ",\n";
        os << "      \"old_net_a\": " << json_escape(s.old_net_a) << ",\n";
        os << "      \"new_net_a\": " << json_escape(s.new_net_a) << ",\n";
        os << "      \"pad_b\": " << json_escape(s.pad_b) << ",\n";
        os << "      \"old_net_b\": " << json_escape(s.old_net_b) << ",\n";
        os << "      \"new_net_b\": " << json_escape(s.new_net_b) << ",\n";
        os << "      \"wirelength_delta_um\": " << format_json_number(s.wirelength_delta_um, 3) << ",\n";
        os << "      \"crossings_before\": " << s.crossings_before << ",\n";
        os << "      \"crossings_after\": " << s.crossings_after << "\n";
        os << "    }" << (i + 1 < plan.swaps.size() ? "," : "") << "\n";
    }
    os << (plan.swaps.empty() ? "],\n" : "  ],\n");

    os << "  \"final_assignments\": [";
    if (!plan.final_assignments.empty()) os << "\n";
    for (std::size_t i = 0; i < plan.final_assignments.size(); ++i) {
        const auto& f = plan.final_assignments[i];
        os << "    {"
           << "\"ref\": " << json_escape(f.ref)
           << ", \"pad\": " << json_escape(f.pad)
           << ", \"old_net\": " << json_escape(f.old_net)
           << ", \"new_net\": " << json_escape(f.new_net)
           << "}" << (i + 1 < plan.final_assignments.size() ? "," : "") << "\n";
    }
    os << (plan.final_assignments.empty() ? "],\n" : "  ],\n");

    os << "  \"refusals\": [";
    if (!plan.refusals.empty()) os << "\n";
    for (std::size_t i = 0; i < plan.refusals.size(); ++i) {
        const auto& r = plan.refusals[i];
        os << "    {"
           << "\"group\": " << json_escape(r.group_name)
           << ", \"ref\": " << json_escape(r.ref)
           << ", \"pad\": " << json_escape(r.pad)
           << ", \"reason\": " << json_escape(r.reason)
           << "}" << (i + 1 < plan.refusals.size() ? "," : "") << "\n";
    }
    os << (plan.refusals.empty() ? "]\n" : "  ]\n");
    os << "}\n";
    return os.str();
}

std::string apply_pin_swaps_to_pcb_text(std::string_view pcb_text, const PinSwapPlan& plan,
                                        std::vector<std::string>* warnings,
                                        bool allow_routed_pads) {
    struct TargetSpec {
        std::string expected_old_net;
        std::string new_net;
    };
    std::map<PadKey, TargetSpec> targets;
    std::vector<std::string> errors;

    if (!plan.final_assignments.empty()) {
        for (const auto& fa : plan.final_assignments) {
            if (fa.old_net == fa.new_net) continue;
            const PadKey key{fa.ref, fa.pad};
            auto it = targets.find(key);
            if (it != targets.end()) {
                errors.push_back("conflicting final_assignments for " + fa.ref + "." + fa.pad);
                continue;
            }
            targets.emplace(key, TargetSpec{fa.old_net, fa.new_net});
        }
    } else if (!plan.swaps.empty()) {
        std::map<PadKey, std::string> init_net;
        std::map<PadKey, std::string> cur_net;
        for (const auto& sw : plan.swaps) {
            auto apply_half = [&](const std::string& pad_num, const std::string& old_n, const std::string& new_n) {
                const PadKey key{sw.ref, pad_num};
                if (init_net.find(key) == init_net.end()) {
                    init_net[key] = old_n;
                    cur_net[key] = new_n;
                } else {
                    if (cur_net[key] != old_n) {
                        errors.push_back("inconsistent swap sequence on " + sw.ref + "." + pad_num +
                                         ": expected '" + cur_net[key] + "', got '" + old_n + "'");
                    }
                    cur_net[key] = new_n;
                }
            };
            apply_half(sw.pad_a, sw.old_net_a, sw.new_net_a);
            apply_half(sw.pad_b, sw.old_net_b, sw.new_net_b);
        }
        for (const auto& [key, final_n] : cur_net) {
            if (init_net[key] != final_n) {
                targets.emplace(key, TargetSpec{init_net[key], final_n});
            }
        }
    }

    if (targets.empty() && errors.empty()) return std::string(pcb_text);

    KiCadSExpr root = parse_kicad_sexpr(pcb_text);
    std::optional<KiCadPcb> parsed_pcb;
    if (!allow_routed_pads) {
        parsed_pcb = read_kicad_pcb(pcb_text);
    }

    // Collect numeric (net <id> "<name>") table if present (KiCad 6-9 format).
    std::map<std::string, int> name_to_id;
    std::map<int, std::string> id_to_name;
    bool has_numeric_net_table = false;
    for (std::size_t idx = 1; idx < root.size(); ++idx) {
        const auto& item = root.items[idx];
        if (!item.is_list || item.head() != "net") continue;
        if (item.size() >= 3 && !item.items[1].is_list && !item.items[2].is_list) {
            double id_num = 0.0;
            if (parse_number(item.items[1].atom, id_num)) {
                has_numeric_net_table = true;
                const int nid = static_cast<int>(std::llround(id_num));
                name_to_id[item.items[2].atom] = nid;
                id_to_name[nid] = item.items[2].atom;
            }
        }
    }

    struct BytePatch {
        std::size_t start = 0;
        std::size_t end = 0;
        std::string replacement;
    };
    std::vector<BytePatch> patches;
    std::set<PadKey> matched_keys;

    // Atomic preflight: verify every pad exists, matches expected old_net, resolves replacement net ID,
    // and (unless allow_routed_pads) has no attached copper before modifying a single byte.
    for (std::size_t idx = 1; idx < root.size(); ++idx) {
        const auto& item = root.items[idx];
        if (!item.is_list) continue;
        const std::string& h = item.head();
        if (h != "footprint" && h != "module") continue;

        const std::string ref = footprint_reference_from_sexpr(item);
        if (ref.empty()) continue;

        for (const auto* padn : item.find_all("pad")) {
            if (padn->size() < 2 || padn->items[1].is_list) continue;
            const std::string& pad_num = padn->items[1].atom;
            const PadKey key{ref, pad_num};
            auto it = targets.find(key);
            if (it == targets.end()) continue;

            matched_keys.insert(key);
            const TargetSpec& spec = it->second;
            const auto* net_node = padn->find("net");

            // Extract current pad net name from the S-expression for stale-plan verification.
            std::string actual_old_net;
            bool pad_uses_numeric_net = false;
            if (net_node) {
                if (net_node->size() >= 3 && !net_node->items[1].is_list && !net_node->items[2].is_list) {
                    double maybe_id = 0.0;
                    if (parse_number(net_node->items[1].atom, maybe_id)) {
                        pad_uses_numeric_net = true;
                        actual_old_net = net_node->items[2].atom;
                        if (actual_old_net.empty()) {
                            auto id_it = id_to_name.find(static_cast<int>(std::llround(maybe_id)));
                            if (id_it != id_to_name.end()) actual_old_net = id_it->second;
                        }
                    }
                } else if (net_node->size() >= 2 && !net_node->items[1].is_list) {
                    double maybe_id = 0.0;
                    if (has_numeric_net_table && parse_number(net_node->items[1].atom, maybe_id)) {
                        pad_uses_numeric_net = true;
                        auto id_it = id_to_name.find(static_cast<int>(std::llround(maybe_id)));
                        if (id_it != id_to_name.end()) actual_old_net = id_it->second;
                    } else {
                        actual_old_net = net_node->items[1].atom;
                    }
                }
            }

            if (actual_old_net != spec.expected_old_net) {
                errors.push_back("stale swap plan on " + ref + "." + pad_num + ": expected old_net '" +
                                 spec.expected_old_net + "', found '" + actual_old_net + "'");
                continue;
            }

            if (!allow_routed_pads && parsed_pcb) {
                if (any_physical_pad_has_copper(*parsed_pcb, ref, pad_num)) {
                    errors.push_back("refused to rewrite routed pad " + ref + "." + pad_num +
                                     " with attached copper");
                    continue;
                }
            }

            if (net_node) {
                std::string repl;
                if (pad_uses_numeric_net) {
                    if (spec.new_net.empty()) {
                        repl = "(net 0 \"\")";
                    } else {
                        auto id_it = name_to_id.find(spec.new_net);
                        if (id_it == name_to_id.end()) {
                            errors.push_back("numeric net id not found for '" + spec.new_net +
                                             "' on " + ref + "." + pad_num);
                            continue;
                        }
                        repl = "(net " + std::to_string(id_it->second) + " " +
                               quote_kicad_string(spec.new_net) + ")";
                    }
                } else {
                    repl = "(net " + quote_kicad_string(spec.new_net) + ")";
                }
                patches.push_back({net_node->byte_start, net_node->byte_end, std::move(repl)});
            } else {
                std::string insert_tok;
                if (has_numeric_net_table) {
                    if (spec.new_net.empty()) {
                        insert_tok = " (net 0 \"\")";
                    } else {
                        auto id_it = name_to_id.find(spec.new_net);
                        if (id_it == name_to_id.end()) {
                            errors.push_back("numeric net id not found for '" + spec.new_net +
                                             "' on " + ref + "." + pad_num);
                            continue;
                        }
                        insert_tok = " (net " + std::to_string(id_it->second) + " " +
                                     quote_kicad_string(spec.new_net) + ")";
                    }
                } else {
                    insert_tok = " (net " + quote_kicad_string(spec.new_net) + ")";
                }
                const std::size_t close_pos = padn->byte_end > 0 ? (padn->byte_end - 1) : 0;
                patches.push_back({close_pos, close_pos, std::move(insert_tok)});
            }
        }
    }

    for (const auto& [key, spec] : targets) {
        (void)spec;
        if (!matched_keys.count(key)) {
            errors.push_back("swap target pad not found in .kicad_pcb text: " +
                             key.first + "." + key.second);
        }
    }

    if (!errors.empty()) {
        if (warnings) {
            warnings->insert(warnings->end(), errors.begin(), errors.end());
        }
        std::ostringstream msg;
        msg << "apply_pin_swaps_to_pcb_text preflight failed (" << errors.size() << " error(s)): ";
        for (std::size_t i = 0; i < errors.size(); ++i) {
            if (i > 0) msg << "; ";
            msg << errors[i];
        }
        throw std::runtime_error(msg.str());
    }

    if (patches.empty()) return std::string(pcb_text);

    std::sort(patches.begin(), patches.end(), [](const BytePatch& a, const BytePatch& b) {
        return std::tie(a.start, a.end) < std::tie(b.start, b.end);
    });

    std::string out;
    out.reserve(pcb_text.size() + patches.size() * 16);
    std::size_t cursor = 0;
    for (const auto& p : patches) {
        if (p.start < cursor) continue;  // defensive non-overlap guard
        out.append(pcb_text.data() + cursor, p.start - cursor);
        out.append(p.replacement);
        cursor = p.end;
    }
    out.append(pcb_text.data() + cursor, pcb_text.size() - cursor);
    return out;
}

}  // namespace kr
