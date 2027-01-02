// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dru_rules.hpp"
#include "kr/multichannel_rooms.hpp"
#include "dru_condition.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "kr/dsn_reader.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/hole_spacing_scope.hpp"
#include "kr/placement_io.hpp"

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEpsUm = 1e-6;
const std::string kEmptyString;
const std::vector<std::string> kEmptyStringVec;

bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string trim_ascii(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && is_ws(s[a])) ++a;
    std::size_t b = s.size();
    while (b > a && is_ws(s[b - 1])) --b;
    return std::string(s.substr(a, b - a));
}

bool starts_with_ci(std::string_view s, std::string_view pre) {
    if (s.size() < pre.size()) return false;
    for (std::size_t i = 0; i < pre.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(pre[i]))) {
            return false;
        }
    }
    return true;
}

std::string format_clean_double(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string json_escape(std::string_view s) {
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
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

// KiCad board-frame rotation (+X right, +Y down, positive angle CCW on screen: +X -> -Y).
Vec2 kicad_rotate_point(Vec2 p, double deg) {
    double rem = std::fmod(deg, 360.0);
    if (rem < 0.0) rem += 360.0;
    auto near_deg = [&](double target) {
        return std::abs(rem - target) < 1e-9 || std::abs(rem - (target + 360.0)) < 1e-9;
    };
    if (near_deg(0.0)) return p;
    if (near_deg(90.0)) return {p.y, -p.x};
    if (near_deg(180.0)) return {-p.x, -p.y};
    if (near_deg(270.0)) return {-p.y, p.x};
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

bool parse_dru_length_um(std::string_view raw, double& out_um) {
    std::string s = trim_ascii(raw);
    if (s.empty()) return false;
    std::string lower = to_lower_ascii(s);
    struct UnitSuffix {
        const char* suffix;
        double scale;
    };
    static constexpr UnitSuffix kUnits[] = {
        {"mm", 1000.0}, {"um", 1.0}, {"cm", 10000.0}, {"mil", 25.4}, {"th", 25.4}, {"in", 25400.0},
    };
    for (const auto& u : kUnits) {
        std::string_view suf(u.suffix);
        if (lower.size() > suf.size() && lower.substr(lower.size() - suf.size()) == suf) {
            double v = 0.0;
            if (!parse_number(std::string_view(s).substr(0, s.size() - suf.size()), v)) return false;
            out_um = v * u.scale;
            return true;
        }
    }
    double v = 0.0;
    if (!parse_number(s, v)) return false;
    out_um = v * 1000.0;  // KiCad bare numbers are mm
    return true;
}

bool parse_dru_time_ps(std::string_view raw, double& out_ps) {
    std::string s = trim_ascii(raw);
    if (s.empty()) return false;
    std::string lower = to_lower_ascii(s);
    struct UnitSuffix {
        const char* suffix;
        double scale;
    };
    static constexpr UnitSuffix kUnits[] = {
        {"fs", 0.001}, {"ps", 1.0}, {"ns", 1000.0}, {"us", 1e6}, {"ms", 1e9}, {"s", 1e12},
    };
    for (const auto& u : kUnits) {
        std::string_view suf(u.suffix);
        if (lower.size() > suf.size() && lower.substr(lower.size() - suf.size()) == suf) {
            double v = 0.0;
            if (!parse_number(std::string_view(s).substr(0, s.size() - suf.size()), v)) return false;
            out_ps = v * u.scale;
            return true;
        }
    }
    return false;
}

bool boxes_overlap(const Box& a, const Box& b) {
    return !a.empty() && !b.empty() && a.x1 >= b.x0 - kEpsUm && b.x1 >= a.x0 - kEpsUm &&
           a.y1 >= b.y0 - kEpsUm && b.y1 >= a.y0 - kEpsUm;
}

Box segment_bbox(Vec2 a, Vec2 b) {
    Box box;
    box.add(a);
    box.add(b);
    return box;
}

bool point_in_or_on_polygon(Vec2 p, const std::vector<Vec2>& poly, const Box& bbox) {
    if (poly.size() < 3) return false;
    if (p.x < bbox.x0 - kZeroGap || p.x > bbox.x1 + kZeroGap ||
        p.y < bbox.y0 - kZeroGap || p.y > bbox.y1 + kZeroGap) {
        return false;
    }
    if (point_in_polygon(p, poly)) return true;
    return dist_point_polyline_closed(p, poly) <= kZeroGap;
}

bool segment_intersects_polygon(Vec2 a, Vec2 b, const std::vector<Vec2>& poly, const Box& bbox) {
    if (poly.size() < 3) return false;
    if (!boxes_overlap(segment_bbox(a, b), bbox)) return false;
    if (point_in_or_on_polygon(a, poly, bbox) || point_in_or_on_polygon(b, poly, bbox)) return true;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (segments_intersect(a, b, poly[i], poly[(i + 1) % n])) return true;
    }
    return false;
}

bool segment_inside_polygon(Vec2 a, Vec2 b, const std::vector<Vec2>& poly, const Box& bbox) {
    if (poly.size() < 3) return false;
    if (!point_in_or_on_polygon(a, poly, bbox) || !point_in_or_on_polygon(b, poly, bbox)) return false;
    const Vec2 d = b - a;
    const double d2 = dot(d, d);
    if (d2 <= 1e-18) return true;

    std::vector<double> cuts = {0.0, 1.0};
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 p = poly[i];
        const Vec2 q = poly[(i + 1) % n];
        const Vec2 e = q - p;
        const double denom = cross(d, e);
        const Vec2 ap = p - a;
        if (std::abs(denom) > 1e-12) {
            const double t = cross(ap, e) / denom;
            const double u = cross(ap, d) / denom;
            if (t >= -1e-9 && t <= 1.0 + 1e-9 && u >= -1e-9 && u <= 1.0 + 1e-9) {
                cuts.push_back(std::clamp(t, 0.0, 1.0));
            }
        } else if (std::abs(cross(ap, d)) <= 1e-9 * std::sqrt(d2)) {
            const double t0 = dot(p - a, d) / d2;
            const double t1 = dot(q - a, d) / d2;
            if (t0 > 0.0 && t0 < 1.0) cuts.push_back(t0);
            if (t1 > 0.0 && t1 < 1.0) cuts.push_back(t1);
        }
    }
    std::sort(cuts.begin(), cuts.end());
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        if (cuts[i + 1] - cuts[i] <= 1e-9) continue;
        const double mid_t = 0.5 * (cuts[i] + cuts[i + 1]);
        const Vec2 mid = a + d * mid_t;
        if (!point_in_or_on_polygon(mid, poly, bbox)) return false;
    }
    return true;
}

std::uint64_t mix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

void hash_u64(std::uint64_t& h, std::uint64_t v) { h = mix64(h ^ mix64(v)); }

void hash_str(std::uint64_t& h, std::string_view s) {
    hash_u64(h, static_cast<std::uint64_t>(s.size()));
    for (unsigned char c : s) {
        h = mix64(h ^ static_cast<std::uint64_t>(c));
    }
}

void hash_double(std::uint64_t& h, double v) {
    const std::int64_t nm = std::isfinite(v) ? static_cast<std::int64_t>(std::llround(v * 1000.0)) : 0;
    hash_u64(h, static_cast<std::uint64_t>(nm));
}

bool is_supported_disallow_item(std::string_view item) {
    return item == "track" || item == "tracks" || item == "via" || item == "vias" ||
           item == "through_via" || item == "blind_via" || item == "buried_via" ||
           item == "micro_via" || item == "pad" || item == "pads" || item == "zone" ||
           item == "zones" || item == "copperpour" || item == "footprint" ||
           item == "footprints" || item == "hole" || item == "holes" || item == "all";
}

bool is_non_routing_disallow_item(std::string_view item) {
    return item == "text" || item == "graphic";
}

std::string normalize_via_kind(std::string_view kind) {
    std::string k = to_lower_ascii(trim_ascii(kind));
    if (k.ends_with("_via")) k.resize(k.size() - 4);
    return k;
}

bool via_disallow_item_matches(std::string_view item, std::string_view via_kind,
                               std::uint64_t span_layer_mask, std::uint64_t all_layers_mask,
                               int num_layers) {
    if (item == "all" || item == "via" || item == "vias" || item == "hole" || item == "holes") {
        return true;
    }
    if (item != "through_via" && item != "blind_via" && item != "buried_via" && item != "micro_via") {
        return false;
    }
    const std::string vk = normalize_via_kind(via_kind);
    if (!vk.empty()) {
        return (item == "through_via" && vk == "through") ||
               (item == "blind_via" && vk == "blind") ||
               (item == "buried_via" && vk == "buried") ||
               (item == "micro_via" && vk == "micro");
    }
    if (span_layer_mask != 0) {
        if (span_layer_mask == all_layers_mask) return item == "through_via";
        if (num_layers > 2) {
            const std::uint64_t outer_bits =
                std::uint64_t{1} | (std::uint64_t{1} << static_cast<unsigned>(num_layers - 1));
            const bool touches_outer = (span_layer_mask & outer_bits) != 0;
            return touches_outer ? (item == "blind_via") : (item == "buried_via");
        }
        return false;
    }
    // Generic Via query without subtype or span mask represents a standard through-via.
    return item == "through_via";
}

bool disallow_item_matches_type(std::string_view item, DruItemType type,
                                std::string_view footprint_ref, std::string_view via_kind = {},
                                std::uint64_t span_layer_mask = 0, std::uint64_t all_layers_mask = 0,
                                int num_layers = 0) {
    if (item == "all") return true;
    switch (type) {
        case DruItemType::Track:
            return item == "track" || item == "tracks";
        case DruItemType::Via:
            return via_disallow_item_matches(item, via_kind, span_layer_mask, all_layers_mask, num_layers);
        case DruItemType::Pad:
            return item == "pad" || item == "pads";
        case DruItemType::PTH:
        case DruItemType::NPTH:
            return item == "pad" || item == "pads" || item == "hole" || item == "holes";
        case DruItemType::Zone:
            return item == "zone" || item == "zones" || item == "copperpour";
        case DruItemType::Footprint:
            return item == "footprint" || item == "footprints";
        case DruItemType::Hole:
            return item == "hole" || item == "holes";
        case DruItemType::Any:
            if (!footprint_ref.empty() && (item == "footprint" || item == "footprints")) return true;
            return is_supported_disallow_item(item);
        case DruItemType::BoardEdge:
            return false;
    }
    return false;
}

bool disallow_item_matches_keepout_kind(std::string_view item, KeepoutQueryKind kind) {
    if (item == "all") return true;
    switch (kind) {
        case KeepoutQueryKind::Track:
            return item == "track" || item == "tracks";
        case KeepoutQueryKind::Via:
            return item == "via" || item == "vias" || item == "hole" || item == "holes";
        case KeepoutQueryKind::Pad:
            return item == "pad" || item == "pads";
        case KeepoutQueryKind::CopperPour:
            return item == "zone" || item == "zones" || item == "copperpour";
        case KeepoutQueryKind::Footprint:
            return item == "footprint" || item == "footprints";
        case KeepoutQueryKind::Any:
            return is_supported_disallow_item(item);
    }
    return false;
}

DruItemType item_type_for_keepout_kind(KeepoutQueryKind kind) {
    switch (kind) {
        case KeepoutQueryKind::Track: return DruItemType::Track;
        case KeepoutQueryKind::Via: return DruItemType::Via;
        case KeepoutQueryKind::Pad: return DruItemType::Pad;
        case KeepoutQueryKind::CopperPour: return DruItemType::Zone;
        case KeepoutQueryKind::Footprint: return DruItemType::Footprint;
        case KeepoutQueryKind::Any:
            return DruItemType::Any;
    }
    return DruItemType::Any;
}

bool constraint_allows_time_units(std::string_view kind) {
    return kind == "skew" || kind == "length";
}

bool keepout_applies_to_kind(const KeepoutFlags& f, KeepoutQueryKind kind) {
    switch (kind) {
        case KeepoutQueryKind::Track: return f.disallow_tracks;
        case KeepoutQueryKind::Via: return f.disallow_vias;
        case KeepoutQueryKind::Pad: return f.disallow_pads;
        case KeepoutQueryKind::CopperPour: return f.disallow_copperpour;
        case KeepoutQueryKind::Footprint: return f.disallow_footprints;
        case KeepoutQueryKind::Any:
            return f.disallow_tracks || f.disallow_vias || f.disallow_pads ||
                   f.disallow_copperpour || f.disallow_footprints;
    }
    return false;
}

bool item_type_matches(std::string_view pattern, DruItemType type) {
    const std::string p = to_lower_ascii(pattern);
    if (p == "*" || type == DruItemType::Any) return true;
    const std::string t = to_lower_ascii(dru_item_type_name(type));
    if (glob_match(p, t)) return true;
    if (type == DruItemType::NPTH || type == DruItemType::PTH) {
        if (glob_match(p, "pad") || glob_match(p, "hole")) return true;
    }
    if (type == DruItemType::Via && glob_match(p, "hole")) return true;
    return false;
}

// Apply a winning scalar constraint (min/opt/max) and enforce absolute board manufacturing minimum.
void apply_scalar_bounds(ResolvedScalarRule& dst, const DruConstraint& c, double board_min_um,
                         bool prefer_opt, const std::string& rule_name, int priority) {
    double val = dst.effective_um;
    if (c.opt_um && (prefer_opt || !c.min_um)) {
        val = *c.opt_um;
    } else if (c.min_um) {
        val = *c.min_um;
    }
    if (c.min_um && val < *c.min_um - kEpsUm) val = *c.min_um;
    if (c.max_um && val > *c.max_um + kEpsUm) val = *c.max_um;

    dst.min_um = c.min_um;
    dst.opt_um = c.opt_um;
    dst.max_um = c.max_um;
    dst.source_kind = RuleSourceKind::CustomDruRule;
    dst.source_name = rule_name;
    dst.rule_priority = priority;
    dst.conflict = false;
    dst.conflict_reason.clear();

    if (c.min_um && c.max_um && *c.min_um > *c.max_um + kEpsUm) {
        dst.conflict = true;
        dst.conflict_reason = "rule '" + rule_name + "' min (" + format_clean_double(*c.min_um, 1) +
                              " um) exceeds max (" + format_clean_double(*c.max_um, 1) + " um)";
        val = *c.min_um;
    }
    if (board_min_um > 0.0) {
        if (c.max_um && *c.max_um < board_min_um - kEpsUm) {
            dst.conflict = true;
            dst.conflict_reason = "rule '" + rule_name + "' max (" + format_clean_double(*c.max_um, 1) +
                                  " um) is below board minimum (" + format_clean_double(board_min_um, 1) + " um)";
        }
        if (val < board_min_um - kEpsUm) val = board_min_um;
        dst.min_um = std::max(dst.min_um.value_or(0.0), board_min_um);
    }
    dst.effective_um = val;
}

void enforce_board_min_floor(ResolvedScalarRule& dst, double board_min_um) {
    if (board_min_um <= 0.0) return;
    if (dst.max_um && *dst.max_um < board_min_um - kEpsUm) {
        dst.conflict = true;
        if (dst.conflict_reason.empty()) {
            dst.conflict_reason = "maximum (" + format_clean_double(*dst.max_um, 1) +
                                  " um) is below board minimum (" + format_clean_double(board_min_um, 1) + " um)";
        }
    }
    if (dst.effective_um < board_min_um - kEpsUm) {
        dst.effective_um = board_min_um;
    }
    if (!dst.min_um || *dst.min_um < board_min_um - kEpsUm) {
        dst.min_um = board_min_um;
    }
}

// ---------------------------------------------------------------------------
// Compiled .kicad_dru condition AST
// ---------------------------------------------------------------------------

enum class Tri { False, True, Unknown };

Tri tri_not(Tri v) {
    if (v == Tri::True) return Tri::False;
    if (v == Tri::False) return Tri::True;
    return Tri::Unknown;
}

Tri tri_and(Tri a, Tri b) {
    if (a == Tri::False || b == Tri::False) return Tri::False;
    if (a == Tri::True && b == Tri::True) return Tri::True;
    return Tri::Unknown;
}

Tri tri_or(Tri a, Tri b) {
    if (a == Tri::True || b == Tri::True) return Tri::True;
    if (a == Tri::False && b == Tri::False) return Tri::False;
    return Tri::Unknown;
}

enum class DruAttr {
    None,
    ANetClass,
    BNetClass,
    ANetName,
    BNetName,
    ANet,
    BNet,
    AType,
    BType,
    ALayer,
    BLayer,
    AFootprint,
    BFootprint,
    APadType,
    BPadType,
    AFabProperty,
    BFabProperty,
};

DruAttr parse_attr(std::string_view ident) {
    const std::string k = to_lower_ascii(ident);
    if (k == "a.netclass") return DruAttr::ANetClass;
    if (k == "b.netclass") return DruAttr::BNetClass;
    if (k == "a.netname") return DruAttr::ANetName;
    if (k == "b.netname") return DruAttr::BNetName;
    if (k == "a.net") return DruAttr::ANet;
    if (k == "b.net") return DruAttr::BNet;
    if (k == "a.type") return DruAttr::AType;
    if (k == "b.type") return DruAttr::BType;
    if (k == "a.layer") return DruAttr::ALayer;
    if (k == "b.layer") return DruAttr::BLayer;
    if (k == "a.reference") return DruAttr::AFootprint;
    if (k == "b.reference") return DruAttr::BFootprint;
    if (k == "a.pad_type") return DruAttr::APadType;
    if (k == "b.pad_type") return DruAttr::BPadType;
    if (k == "a.fabrication_property") return DruAttr::AFabProperty;
    if (k == "b.fabrication_property") return DruAttr::BFabProperty;
    return DruAttr::None;
}

bool attr_is_b(DruAttr a) {
    return a == DruAttr::BNetClass || a == DruAttr::BNetName || a == DruAttr::BNet || a == DruAttr::BType ||
           a == DruAttr::BLayer || a == DruAttr::BFootprint || a == DruAttr::BPadType || a == DruAttr::BFabProperty;
}

std::string kicad_pad_type_display(std::string_view raw_pad_type) {
    const std::string t = to_lower_ascii(raw_pad_type);
    if (t == "thru_hole") return "Through-hole";
    if (t == "smd") return "SMD";
    if (t == "np_thru_hole") return "NPTH, mechanical";
    if (t == "connect") return "Edge connector";
    return std::string(raw_pad_type);
}

std::string kicad_fab_property_display(std::string_view raw_prop) {
    const std::string p = to_lower_ascii(raw_prop);
    if (p == "pad_prop_castellated") return "Castellated pad";
    if (p == "pad_prop_bga") return "BGA pad";
    if (p == "pad_prop_fiducial_glob") return "Fiducial, global to board";
    if (p == "pad_prop_fiducial_loc") return "Fiducial, local to footprint";
    if (p == "pad_prop_testpoint") return "Test point pad";
    if (p == "pad_prop_heatsink") return "Heatsink pad";
    if (p.empty() || p == "pad_prop_none") return "None";
    return std::string(raw_prop);
}

bool rule_has_routing_constraint(const DruRule& r) {
    for (const auto& c : r.constraints) {
        if (c.kind == "clearance" || c.kind == "track_width" || c.kind == "via_diameter" ||
            c.kind == "via_drill" || c.kind == "hole_size" || c.kind == "via_span" ||
            c.kind == "hole_clearance" || c.kind == "hole_to_hole" || c.kind == "disallow" ||
            c.kind == "diff_pair_gap" || c.kind == "annular_width") {
            return true;
        }
    }
    return false;
}

constexpr int kMaxConditionDepth = 64;
constexpr std::size_t kMaxConditionNodes = 4096;

struct CompiledExpr {
    enum class Op {
        ConstTrue,
        ConstFalse,
        ConstUnknown,
        Not,
        And,
        Or,
        NetMaskMatch,     // pre-compiled net match table (for A or B)
        LayerMaskMatch,   // pre-compiled layer bitmask match (for A or B, honors multi-layer spans)
        TypeMatch,        // item type glob match (for A or B)
        FootprintMatch,   // footprint reference glob match (for A or B)
        AttrCompareAttr,  // e.g. A.NetClass == B.NetClass, A.NetName == B.NetName, A.Layer == B.Layer
        AreaInside,       // A/B/AB insideArea or withinArea (pre-resolved area_ids)
        AreaEnclosed,     // A/B/AB enclosedByArea or InRoom (fully contained, pre-resolved area_ids)
        AreaIntersects,   // A/B/AB intersectsArea (pre-resolved area_ids)
        CourtyardIntersects, // A/B/AB intersectsCourtyard (pre-resolved courtyard indices in area_ids)
        IsPlated,         // A/B isPlated()
        PadTypeMatch,     // A/B.Pad_Type glob match
        FabPropMatch,     // A/B.Fabrication_Property glob match
        PairSameDiffPair, // AB.inDiffPair('pattern')
    };

    Op op = Op::ConstTrue;
    bool negate = false;
    int side = 0;  // 0 = A, 1 = B, 2 = AB
    DruAttr lhs_attr = DruAttr::None;
    DruAttr rhs_attr = DruAttr::None;
    std::string pattern;
    std::uint64_t layer_mask = 0;
    std::vector<std::uint8_t> net_match;  // indexed by net_idx (0..N-1)
    bool match_netless = false;
    bool class_selector = false;  // NetMaskMatch also represents names and differential pairs
    std::vector<int> area_ids;
    std::unique_ptr<CompiledExpr> left;
    std::vector<std::unique_ptr<CompiledExpr>> children;  // N-ary children for And / Or
};

}  // namespace

static bool class_and_layer_only(const CompiledExpr& e) {
    using Op = CompiledExpr::Op;
    switch (e.op) {
        case Op::ConstTrue:
        case Op::ConstFalse:
        case Op::LayerMaskMatch: return true;
        case Op::NetMaskMatch: return e.class_selector;
        case Op::AttrCompareAttr: {
            auto pair = [&](DruAttr a, DruAttr b) {
                return (e.lhs_attr == a && e.rhs_attr == b) || (e.lhs_attr == b && e.rhs_attr == a);
            };
            return pair(DruAttr::ANetClass, DruAttr::BNetClass) || pair(DruAttr::ALayer, DruAttr::BLayer);
        }
        case Op::Not: return class_and_layer_only(*e.left);
        case Op::And:
        case Op::Or:
            return std::all_of(e.children.begin(), e.children.end(),
                               [](const auto& child) { return class_and_layer_only(*child); });
        default: return false;
    }
}

bool compares_two_nets(const CompiledExpr& e) {
    if (e.op == CompiledExpr::Op::AttrCompareAttr)
        return (e.lhs_attr == DruAttr::ANetName && e.rhs_attr == DruAttr::BNetName) ||
               (e.lhs_attr == DruAttr::BNetName && e.rhs_attr == DruAttr::ANetName);
    return (e.left && compares_two_nets(*e.left)) ||
           std::any_of(e.children.begin(), e.children.end(), [](const auto& c) { return compares_two_nets(*c); });
}

std::vector<DruToken> tokenize_condition(std::string_view cond) {
    std::vector<DruToken> toks;
    std::size_t i = 0;
    while (i < cond.size()) {
        const char c = cond[i];
        if (is_ws(c)) {
            ++i;
            continue;
        }
        if (c == '(') {
            toks.push_back({DruToken::Kind::LParen, "("});
            ++i;
        } else if (c == ')') {
            toks.push_back({DruToken::Kind::RParen, ")"});
            ++i;
        } else if (c == ',') {
            toks.push_back({DruToken::Kind::Comma, ","});
            ++i;
        } else if (c == '&') {
            if (i + 1 < cond.size() && cond[i + 1] == '&') {
                toks.push_back({DruToken::Kind::And, "&&"});
                i += 2;
            } else {
                toks.push_back({DruToken::Kind::Invalid, "&"});
                ++i;
            }
        } else if (c == '|') {
            if (i + 1 < cond.size() && cond[i + 1] == '|') {
                toks.push_back({DruToken::Kind::Or, "||"});
                i += 2;
            } else {
                toks.push_back({DruToken::Kind::Invalid, "|"});
                ++i;
            }
        } else if (c == '=') {
            if (i + 1 < cond.size() && cond[i + 1] == '=') {
                toks.push_back({DruToken::Kind::Eq, "=="});
                i += 2;
            } else {
                toks.push_back({DruToken::Kind::Invalid, "="});
                ++i;
            }
        } else if (c == '!') {
            if (i + 1 < cond.size() && cond[i + 1] == '=') {
                toks.push_back({DruToken::Kind::Neq, "!="});
                i += 2;
            } else {
                toks.push_back({DruToken::Kind::Not, "!"});
                ++i;
            }
        } else if (c == '\'' || c == '"') {
            const char q = c;
            ++i;
            std::string val;
            while (i < cond.size() && cond[i] != q) {
                if (cond[i] == '\\' && i + 1 < cond.size()) ++i;
                val.push_back(cond[i++]);
            }
            if (i >= cond.size()) {
                toks.push_back({DruToken::Kind::Invalid, std::string(1, q) + val});
            } else {
                ++i;
                toks.push_back({DruToken::Kind::String, std::move(val)});
            }
        } else {
            const std::size_t start = i;
            while (i < cond.size() && !is_ws(cond[i]) && cond[i] != '(' && cond[i] != ')' &&
                   cond[i] != ',' && cond[i] != '&' && cond[i] != '|' && cond[i] != '=' &&
                   cond[i] != '!' && cond[i] != '\'' && cond[i] != '"') {
                ++i;
            }
            if (i == start) {
                toks.push_back({DruToken::Kind::Invalid, std::string(1, cond[i])});
                ++i;
            } else {
                toks.push_back({DruToken::Kind::Ident, std::string(cond.substr(start, i - start))});
            }
        }
    }
    toks.push_back({DruToken::Kind::End, ""});
    return toks;
}

namespace {

struct CompiledRuleArea {
    bool room = false;
    int id = -1;
    std::string name;
    std::string uuid;
    std::uint64_t layer_mask = 0;
    bool all_layers = false;
    bool is_keepout = false;
    KeepoutFlags keepout;
    int net_filter_idx = -1;   // -1 = applies to all nets
    int allowed_net_idx = -1;  // >= 0 = sole net exempted from keepout (item 359)
    std::vector<Vec2> outline_um;
    Shape polygon_shape;  // with the cutouts as holes
    Box bbox_um;

    bool matches_scope(const std::string& pattern) const {
        if (pattern.starts_with("InRoom(")) return room && pattern == room_scope(name);
        return !name.empty() && glob_match(pattern, name);
    }

    bool contains(Vec2 p) const {
        return point_in_or_on_polygon(p, outline_um, bbox_um) &&
               (polygon_shape.holes.empty() || dist_point_shape(p, polygon_shape) <= kZeroGap);
    }
    bool intersects(Vec2 a, Vec2 b) const {
        return segment_intersects_polygon(a, b, outline_um, bbox_um) &&
               (polygon_shape.holes.empty() || dist_segment_shape(a, b, polygon_shape) <= kZeroGap);
    }
    bool encloses(Vec2 a, Vec2 b) const {
        return segment_inside_polygon(a, b, outline_um, bbox_um) &&
               std::none_of(polygon_shape.holes.begin(), polygon_shape.holes.end(), [&](const Shape& hole) {
                   return segment_intersects_polygon(a, b, hole.pts, hole.bbox());
               });
    }
    double dist_point_boundary(Vec2 p) const {
        double d = dist_point_polyline_closed(p, outline_um);
        for (const auto& hole : polygon_shape.holes) {
            d = std::min(d, dist_point_polyline_closed(p, hole.pts));
        }
        return d;
    }
    double dist_segment_boundary(Vec2 a, Vec2 b) const {
        auto min_poly = [&](const std::vector<Vec2>& poly) {
            double best = 1e300;
            const std::size_t n = poly.size();
            for (std::size_t i = 0; i < n; ++i) {
                best = std::min(best, dist_segment_segment(a, b, poly[i], poly[(i + 1) % n]));
            }
            return best;
        };
        double d = min_poly(outline_um);
        for (const auto& hole : polygon_shape.holes) {
            d = std::min(d, min_poly(hole.pts));
        }
        return d;
    }
    bool encloses_expanded(Vec2 a, Vec2 b, double expand) const {
        if (!encloses(a, b)) return false;
        if (expand <= kZeroGap) return true;
        return dist_segment_boundary(a, b) >= expand - kZeroGap;
    }
    bool contains_expanded(Vec2 p, double expand) const {
        if (!contains(p)) return false;
        if (expand <= kZeroGap) return true;
        return dist_point_boundary(p) >= expand - kZeroGap;
    }
};

struct CompiledRule {
    DruRule raw;
    std::uint64_t layer_mask = 0;
    std::unique_ptr<CompiledExpr> expr;
    bool uses_area = false;
    bool static_clearance = false;
    bool requires_area_overlap = false;  // true ONLY when the AST cannot match outside required_area_bbox
    bool uses_b = false;
    // The router knows the two positions and whether the nets are equal.
    bool hole_pair = false;
    Box required_area_bbox;
};

struct CompiledCourtyard {
    std::string fp_ref;
    Box bbox_um;

    bool intersects_point(Vec2 p, double expand = 0.0) const {
        return !bbox_um.empty() && bbox_um.inflated(expand + kZeroGap).contains(p);
    }
    bool intersects_segment(Vec2 a, Vec2 b, double expand = 0.0) const {
        if (bbox_um.empty()) return false;
        const Shape rect = Shape::rect(bbox_um.x0, bbox_um.y0, bbox_um.x1, bbox_um.y1);
        return dist_segment_shape(a, b, rect) <= expand + kZeroGap;
    }
};

struct PadDruMeta {
    std::string pad_type;      // KiCad display name, e.g. "Through-hole", "SMD", "NPTH, mechanical"
    std::string fab_property;  // KiCad display name, e.g. "Castellated pad", "None"
    bool plated = true;
};

struct EvalEnv {
    int net_a = -1;
    int net_b = -1;
    bool nets_known = false;  // -1 is an item without a net, not a net that the query does not give
    std::optional<bool> same_net;  // for a query that knows only if the two nets are equal
    int layer_a = -1;
    int layer_b = -1;
    std::uint64_t layer_mask_a = 0;
    std::uint64_t layer_mask_b = 0;
    DruItemType type_a = DruItemType::Track;
    DruItemType type_b = DruItemType::Track;
    std::string_view fp_a;
    std::string_view fp_b;
    std::string_view pad_uuid_a;
    std::string_view pad_uuid_b;
    std::optional<Vec2> point_a_um;
    std::optional<std::pair<Vec2, Vec2>> segment_a_um;
    std::optional<Vec2> point_b_um;
    std::optional<std::pair<Vec2, Vec2>> segment_b_um;
    double geom_expand_a_um = 0.0;
    double geom_expand_b_um = 0.0;
    std::uint64_t hole_area_mask = 0;
    const DruRuleEngine::AreaPadHole* pad_a = nullptr;
    const DruRuleEngine::AreaPadHole* pad_b = nullptr;
};

EvalEnv environment(const ClearanceQuery& q) {
    EvalEnv env;
    env.net_a = q.net_a;
    env.net_b = q.net_b;
    env.nets_known = true;
    env.layer_a = q.layer_idx;
    env.layer_b = q.layer_idx;
    env.layer_mask_a = q.layer_mask_a;
    env.layer_mask_b = q.layer_mask_b;
    env.type_a = q.type_a;
    env.type_b = q.type_b;
    env.fp_a = q.footprint_ref_a;
    env.fp_b = q.footprint_ref_b;
    env.pad_uuid_a = q.pad_uuid_a;
    env.pad_uuid_b = q.pad_uuid_b;
    env.point_a_um = q.point_um;
    env.segment_a_um = q.segment_um;
    env.point_b_um = q.point_b_um;
    env.segment_b_um = q.segment_b_um;
    env.geom_expand_a_um = std::max(0.0, q.geom_expand_a_um);
    env.geom_expand_b_um = std::max(0.0, q.geom_expand_b_um);
    return env;
}

EvalEnv environment(const WidthQuery& q) {
    EvalEnv env;
    env.net_a = q.net_idx;
    env.layer_a = q.layer_idx;
    env.layer_b = q.layer_idx;
    env.type_a = q.item_type;
    env.point_a_um = q.point_um;
    env.segment_a_um = q.segment_um;
    env.geom_expand_a_um = std::max(0.0, q.geom_expand_um);
    return env;
}

// Prove whether `e` strictly requires at least one area overlap to evaluate to True.
// Negations (`!A.insideArea(...)`) and disjunctions with non-area branches return false!
bool analyze_required_area_overlap(const CompiledExpr& e,
                                   const std::vector<CompiledRuleArea>& areas,
                                   const std::vector<CompiledCourtyard>& courtyards,
                                   Box& out_bbox) {
    switch (e.op) {
        case CompiledExpr::Op::AreaInside:
        case CompiledExpr::Op::AreaEnclosed:
        case CompiledExpr::Op::AreaIntersects: {
            Box bb;
            for (int aid : e.area_ids) {
                if (aid >= 0 && aid < static_cast<int>(areas.size())) {
                    bb.add(areas[static_cast<std::size_t>(aid)].bbox_um);
                }
            }
            out_bbox = bb;
            return true;
        }
        case CompiledExpr::Op::CourtyardIntersects: {
            Box bb;
            for (int cid : e.area_ids) {
                if (cid >= 0 && cid < static_cast<int>(courtyards.size())) {
                    bb.add(courtyards[static_cast<std::size_t>(cid)].bbox_um);
                }
            }
            out_bbox = bb;
            return true;
        }
        case CompiledExpr::Op::And: {
            bool any_req = false;
            Box combined;
            for (const auto& ch : e.children) {
                Box bc;
                if (analyze_required_area_overlap(*ch, areas, courtyards, bc)) {
                    // Since A and B may hold different geometries in two-item queries,
                    // unioning their required bboxes stays sound for both sides.
                    combined.add(bc);
                    any_req = true;
                }
            }
            if (any_req) {
                out_bbox = combined;
                return true;
            }
            return false;
        }
        case CompiledExpr::Op::Or: {
            if (e.children.empty()) return false;
            Box combined;
            for (const auto& ch : e.children) {
                Box bc;
                if (!analyze_required_area_overlap(*ch, areas, courtyards, bc)) return false;
                combined.add(bc);
            }
            out_bbox = combined;
            return true;
        }
        default:
            return false;
    }
}

// Compute inclusive copper layer bitmask between two layer indices.
std::uint64_t inclusive_span_mask(int from_idx, int to_idx, int num_layers,
                                  std::uint64_t all_layers_mask) {
    if (from_idx < 0 && to_idx < 0) return all_layers_mask;
    if (from_idx < 0) from_idx = to_idx;
    if (to_idx < 0) to_idx = from_idx;
    int lo = std::clamp(std::min(from_idx, to_idx), 0, std::max(0, num_layers - 1));
    int hi = std::clamp(std::max(from_idx, to_idx), 0, std::max(0, num_layers - 1));
    std::uint64_t mask = 0;
    for (int i = lo; i <= hi; ++i) mask |= (std::uint64_t{1} << i);
    return mask;
}

// Minimal depth-bounded JSON parser for reading board.design_settings.rules.solder_mask_to_copper_clearance
// from a companion .kicad_pro file without modifying kicad_pcb.{hpp,cpp}.
std::optional<double> parse_pro_solder_mask_to_copper_um(std::string_view text) {
    constexpr int kMaxDepth = 64;
    struct MiniJson {
        std::string_view s;
        std::size_t pos = 0;
        int depth = 0;

        void skip_ws() {
            while (pos < s.size() && is_ws(s[pos])) ++pos;
        }

        bool parse_string(std::string& out) {
            skip_ws();
            if (pos >= s.size() || s[pos] != '"') return false;
            ++pos;
            out.clear();
            while (pos < s.size()) {
                const char c = s[pos++];
                if (c == '"') return true;
                if (c == '\\' && pos < s.size()) {
                    out.push_back(s[pos++]);
                } else {
                    out.push_back(c);
                }
            }
            return false;
        }

        bool parse_number_val(double& out) {
            skip_ws();
            const std::size_t start = pos;
            while (pos < s.size() && (std::isdigit(static_cast<unsigned char>(s[pos])) ||
                                      s[pos] == '.' || s[pos] == 'e' || s[pos] == 'E' ||
                                      s[pos] == '+' || s[pos] == '-')) {
                ++pos;
            }
            return (pos > start) && parse_number(s.substr(start, pos - start), out);
        }

        bool skip_value() {
            skip_ws();
            if (pos >= s.size() || depth >= kMaxDepth) return false;
            const char c = s[pos];
            if (c == '"') {
                std::string dummy;
                return parse_string(dummy);
            }
            if (c == '{' || c == '[') {
                const char close_ch = (c == '{') ? '}' : ']';
                ++depth;
                ++pos;
                skip_ws();
                if (pos < s.size() && s[pos] == close_ch) {
                    ++pos;
                    --depth;
                    return true;
                }
                while (pos < s.size()) {
                    if (c == '{') {
                        std::string key;
                        if (!parse_string(key)) return false;
                        skip_ws();
                        if (pos >= s.size() || s[pos] != ':') return false;
                        ++pos;
                    }
                    if (!skip_value()) return false;
                    skip_ws();
                    if (pos < s.size() && s[pos] == ',') {
                        ++pos;
                        continue;
                    }
                    if (pos < s.size() && s[pos] == close_ch) {
                        ++pos;
                        --depth;
                        return true;
                    }
                    return false;
                }
                return false;
            }
            if (s.substr(pos, 4) == "true" || s.substr(pos, 4) == "null") { pos += 4; return true; }
            if (s.substr(pos, 5) == "false") { pos += 5; return true; }
            double dummy = 0.0;
            return parse_number_val(dummy);
        }

        bool find_path(const std::vector<std::string_view>& path, std::size_t idx, double& out_mm) {
            skip_ws();
            if (pos >= s.size() || s[pos] != '{' || depth >= kMaxDepth) return false;
            ++depth;
            ++pos;
            skip_ws();
            if (pos < s.size() && s[pos] == '}') {
                ++pos;
                --depth;
                return false;
            }
            while (pos < s.size()) {
                std::string key;
                if (!parse_string(key)) return false;
                skip_ws();
                if (pos >= s.size() || s[pos] != ':') return false;
                ++pos;
                if (key == path[idx]) {
                    if (idx + 1 == path.size()) return parse_number_val(out_mm);
                    return find_path(path, idx + 1, out_mm);
                }
                if (!skip_value()) return false;
                skip_ws();
                if (pos < s.size() && s[pos] == ',') {
                    ++pos;
                    continue;
                }
                if (pos < s.size() && s[pos] == '}') {
                    ++pos;
                    --depth;
                    return false;
                }
                return false;
            }
            return false;
        }
    };

    MiniJson parser{text, 0, 0};
    double mm = 0.0;
    if (parser.find_path({"board", "design_settings", "rules", "solder_mask_to_copper_clearance"}, 0, mm)) {
        if (std::isfinite(mm) && mm >= 0.0) return mm * 1000.0;
    }
    return std::nullopt;
}

std::optional<double> load_companion_pro_mask_clearance_um(const std::string& pcb_path) {
    const auto project = load_companion_project(pcb_path);
    return project ? parse_pro_solder_mask_to_copper_um(*project) : std::nullopt;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public enum string helpers & rule parsers
// ---------------------------------------------------------------------------

const char* dru_item_type_name(DruItemType type) {
    switch (type) {
        case DruItemType::Track: return "Track";
        case DruItemType::Via: return "Via";
        case DruItemType::Pad: return "Pad";
        case DruItemType::Zone: return "Zone";
        case DruItemType::Hole: return "Hole";
        case DruItemType::NPTH: return "NPTH";
        case DruItemType::PTH: return "PTH";
        case DruItemType::BoardEdge: return "BoardEdge";
        case DruItemType::Footprint: return "Footprint";
        case DruItemType::Any: return "Any";
    }
    return "Any";
}

double KeepAwayQuery::soft_penalty_at(double separation_um) const {
    if (!std::isfinite(separation_um)) return 0.0;
    if (!soft_bands.empty()) {
        for (const auto& band : soft_bands) {
            if (separation_um <= band.distance_um + kEpsUm) return band.cost_penalty;
        }
        return 0.0;
    }
    if (soft_distance_um > 0.0 && soft_cost_penalty > 0.0 && separation_um <= soft_distance_um + kEpsUm) {
        return soft_cost_penalty;
    }
    return 0.0;
}

const char* rule_source_kind_name(RuleSourceKind kind) {
    switch (kind) {
        case RuleSourceKind::Default: return "default";
        case RuleSourceKind::BoardMinimum: return "board_minimum";
        case RuleSourceKind::NetClass: return "net_class";
        case RuleSourceKind::LayerConstraint: return "layer_constraint";
        case RuleSourceKind::CustomDruRule: return "custom_dru_rule";
        case RuleSourceKind::FootprintOverride: return "footprint_override";
        case RuleSourceKind::PadOverride: return "pad_override";
        case RuleSourceKind::KeepAwayHard: return "keep_away_hard";
        case RuleSourceKind::FabFloorEscalation: return "fab_floor_escalation";
    }
    return "default";
}

const char* fab_tier_name(FabTier tier) {
    switch (tier) {
        case FabTier::None: return "none";
        case FabTier::Standard: return "standard";
        case FabTier::Advanced: return "advanced";
        case FabTier::Hdi: return "hdi";
        case FabTier::Custom: return "custom";
    }
    return "none";
}

const char* escalation_step_name(EscalationStep step) {
    switch (step) {
        case EscalationStep::None: return "none";
        case EscalationStep::LocalFineGrid: return "local_fine_grid";
        case EscalationStep::TaperedNeckDown: return "tapered_neck_down";
        case EscalationStep::FabFloorStepDown: return "fab_floor_step_down";
    }
    return "none";
}

FabFloorSpec fab_tier_preset(FabTier tier) {
    switch (tier) {
        case FabTier::Standard:
            return {127.0, 127.0, 450.0, 200.0, 254.0};
        case FabTier::Advanced:
            return {90.0, 90.0, 300.0, 150.0, 200.0};
        case FabTier::Hdi:
            return {75.0, 75.0, 200.0, 100.0, 150.0};
        case FabTier::Custom:
        case FabTier::None:
            return {};
    }
    return {};
}

double copper_weight_oz_from_thickness_um(double thickness_um) {
    if (!std::isfinite(thickness_um) || thickness_um <= 0.0) return 0.0;
    return thickness_um / 35.0;
}

FabFloorSpec fab_floor_for_copper_weight(FabFloorSpec base, double copper_oz) {
    if (!std::isfinite(copper_oz) || copper_oz <= 1.0 + 1e-6) return base;
    double weight_floor_um = 0.0;
    if (copper_oz >= 4.0 - 1e-6) {
        weight_floor_um = 300.0;
    } else if (copper_oz >= 3.0 - 1e-6) {
        weight_floor_um = 254.0;
    } else if (copper_oz >= 2.0 - 1e-6) {
        weight_floor_um = 200.0;  // 0.2 mm minimum track and clearance at 2 oz
    } else if (copper_oz >= 1.5 - 1e-6) {
        weight_floor_um = 150.0;
    } else {
        // Linear interpolation between 1 oz (127 um) and 1.5 oz (150 um).
        weight_floor_um = 127.0 + (copper_oz - 1.0) * (150.0 - 127.0) / 0.5;
    }
    base.min_track_width_um = std::max(base.min_track_width_um, weight_floor_um);
    base.min_clearance_um = std::max(base.min_clearance_um, weight_floor_um);
    return base;
}

FabFloorSpec fab_tier_preset_for_copper_weight(FabTier tier, double copper_oz) {
    return fab_floor_for_copper_weight(fab_tier_preset(tier), copper_oz);
}

bool parse_kelvin_group_name(std::string_view group_name, std::string& out_ref, std::string& out_pad) {
    const std::string trimmed = trim_ascii(group_name);
    if (!starts_with_ci(trimmed, "sense:")) return false;
    const std::string body = trim_ascii(std::string_view(trimmed).substr(6));
    const std::size_t dot = body.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= body.size()) return false;
    out_ref = trim_ascii(std::string_view(body).substr(0, dot));
    out_pad = trim_ascii(std::string_view(body).substr(dot + 1));
    return !out_ref.empty() && !out_pad.empty();
}

std::string load_companion_dru_text(const std::string& pcb_path, std::vector<int>* binding_lines) {
    std::string stem = pcb_path;
    const std::size_t dot = stem.rfind('.');
    if (dot != std::string::npos) stem = stem.substr(0, dot);
    const std::string path = stem + ".kicad_dru";
    std::error_code ec;
    const auto type = std::filesystem::status(path, ec).type();
    if (type == std::filesystem::file_type::directory)
        throw std::runtime_error("cannot read '" + path + "': it is a directory");
    std::string result = type == std::filesystem::file_type::not_found ? "" : read_file(path);
    const auto sets = stem + ".kr_cset.json";
    if (binding_lines) binding_lines->clear();
    if (std::filesystem::symlink_status(sets, ec).type() != std::filesystem::file_type::not_found) {
        if (!std::filesystem::is_regular_file(sets)) throw std::runtime_error("cannot read " + sets);
        result += constraint_set_rules(read_file(sets), binding_lines);
    }
    return result;
}

std::uint64_t dru_layer_mask(std::string_view clause, const std::vector<std::string>& copper_layers) {
    const std::string p(clause);
    const bool all = p.empty() || p == "*" || p == "*.Cu";
    const bool outer = p == "outer";
    const bool inner = p == "inner";
    const std::size_t count = std::min<std::size_t>(copper_layers.size(), 64);
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const bool is_outer = i == 0 || i + 1 == count;
        if (all || (outer && is_outer) || (inner && !is_outer) ||
            (!outer && !inner && glob_match(p, copper_layers[i], true)))
            mask |= std::uint64_t{1} << i;
    }
    return mask;
}

std::vector<DruRule> parse_dru_rules(std::string_view dru_text, std::vector<std::string>* warnings,
                                     std::vector<std::string>* errors) {
    std::vector<DruRule> out;
    if (trim_ascii(dru_text).empty()) return out;
    const auto forms = parse_kicad_sexpr_list(dru_text);
    auto report_invalid = [&](const std::string& msg) {
        if (errors) errors->push_back(msg);
        else if (warnings) warnings->push_back(msg);
    };
    int order = 0;
    for (const auto& form : forms) {
        if (!form.is_list || form.head() != "rule" || form.size() < 2) continue;
        DruRule rule;
        rule.name = form.atom_at(1);
        rule.source_line = form.line;
        rule.source_order = order++;
        if (const auto* pr = form.find("priority")) {
            if (pr->size() != 2 || pr->items[1].is_list) {
                report_invalid("rule '" + rule.name + "': invalid priority");
            } else {
                double pv = 0.0;
                constexpr double kMinInt = static_cast<double>(std::numeric_limits<int>::min());
                constexpr double kMaxInt = static_cast<double>(std::numeric_limits<int>::max());
                if (!parse_number(pr->items[1].atom, pv) || !std::isfinite(pv) ||
                    pv < kMinInt || pv > kMaxInt || std::floor(pv) != pv) {
                    report_invalid("rule '" + rule.name + "': invalid priority '" + pr->items[1].atom + "'");
                } else {
                    rule.priority = static_cast<int>(pv);
                }
            }
        }
        if (const auto* lf = form.find("layer"); lf && (lf->size() == 1 ||
            (!lf->items[1].is_list && lf->items[1].atom.empty()))) continue;
        if (const auto* lf = form.find("layer"); lf && lf->size() >= 2 && !lf->items[1].is_list) {
            rule.layer_filter = lf->items[1].atom;
            if (lf->items[1].quoted && (rule.layer_filter == "outer" || rule.layer_filter == "inner")) continue;
        }
        if (const auto* cond = form.find("condition"); cond && cond->size() >= 2 && !cond->items[1].is_list) {
            rule.condition = cond->items[1].atom;
        }
        if (const auto* sev = form.find("severity"); sev && sev->size() >= 2 && !sev->items[1].is_list) {
            rule.severity = to_lower_ascii(sev->items[1].atom);
        }
        for (const auto* con : form.find_all("constraint")) {
            if (con->size() < 2 || con->items[1].is_list) continue;
            DruConstraint c;
            c.kind = to_lower_ascii(con->items[1].atom);
            // Unknown types have no grammar here. A positional argument must not suppress valid siblings.
            if (!find_kicad_rule_support(c.kind)) {
                if (warnings) warnings->push_back("rule '" + rule.name + "': unknown constraint '" + c.kind + "'");
                continue;
            }
            bool constraint_invalid = false;
            if (c.kind == "assertion" || c.kind == "zone_connection") {
                report_invalid("rule '" + rule.name + "': unsupported KiCad constraint '" + c.kind + "'");
                continue;
            }
            if (c.kind == "disallow") {
                for (std::size_t k = 2; k < con->size(); ++k) {
                    if (!con->items[k].is_list) {
                        const std::string item = to_lower_ascii(con->items[k].atom);
                        if (is_supported_disallow_item(item)) {
                            c.disallowed_items.push_back(item);
                        } else if (is_non_routing_disallow_item(item)) {
                            if (warnings) {
                                warnings->push_back("rule '" + rule.name + "': non-routing disallow item '" +
                                                    con->items[k].atom + "' is ignored");
                            }
                        } else {
                            report_invalid("rule '" + rule.name + "': unsupported disallow item '" +
                                           con->items[k].atom + "'");
                            constraint_invalid = true;
                        }
                    }
                }
            } else if (c.kind == "min_resolved_spokes" && con->size() == 3 && !con->items[2].is_list) {
                double count = 0;
                if (parse_number(con->items[2].atom, count) && count >= 0 &&
                    count <= std::numeric_limits<int>::max() && std::floor(count) == count) {
                    c.min_count = static_cast<int>(count);
                } else {
                    report_invalid("rule '" + rule.name + "': invalid spoke count '" + con->items[2].atom + "'");
                    constraint_invalid = true;
                }
            } else if (c.kind == "min_resolved_spokes") {
                for (std::size_t k = 2; k < con->size(); ++k) {
                    const auto& b = con->items[k];
                    if (!b.is_list || b.size() < 2 || b.items[1].is_list) {
                        report_invalid("rule '" + rule.name + "': malformed bound in " + c.kind);
                        constraint_invalid = true;
                        continue;
                    }
                    const std::string bk = to_lower_ascii(b.head());
                    const std::string& bv = b.items[1].atom;
                    if (bk != "min" && bk != "opt" && bk != "max") {
                        report_invalid("rule '" + rule.name + "': unrecognized bound '" + bk + "' in " + c.kind);
                        constraint_invalid = true;
                        continue;
                    }
                    double cnt = 0.0;
                    if (parse_number(bv, cnt) && std::isfinite(cnt) && cnt >= 0.0 &&
                        std::abs(cnt - std::round(cnt)) < 1e-6) {
                        const int iv = static_cast<int>(std::llround(cnt));
                        if (bk == "min") c.min_count = iv;
                        else if (bk == "opt") c.opt_count = iv;
                        else if (bk == "max") c.max_count = iv;
                    } else {
                        report_invalid("rule '" + rule.name + "': invalid spoke count '" + bv + "' in " + c.kind);
                        constraint_invalid = true;
                    }
                }
            } else if (c.kind == "via_span") {
                if (const auto* ls = con->find("layers"); ls && ls->size() == 3 &&
                    !ls->items[1].is_list && !ls->items[2].is_list &&
                    !ls->items[1].atom.empty() && !ls->items[2].atom.empty()) {
                    c.span_start_layer = ls->items[1].atom;
                    c.span_end_layer = ls->items[2].atom;
                } else if (con->size() == 4 && !con->items[2].is_list && !con->items[3].is_list &&
                           !con->items[2].atom.empty() && !con->items[3].atom.empty()) {
                    c.span_start_layer = con->items[2].atom;
                    c.span_end_layer = con->items[3].atom;
                } else {
                    report_invalid("rule '" + rule.name + "': via_span requires two copper layer endpoints");
                    constraint_invalid = true;
                }
            } else {
                for (std::size_t k = 2; k < con->size(); ++k) {
                    const auto& b = con->items[k];
                    if (!b.is_list || b.size() < 2 || b.items[1].is_list) {
                        report_invalid("rule '" + rule.name + "': malformed bound in " + c.kind);
                        constraint_invalid = true;
                        continue;
                    }
                    const std::string bk = to_lower_ascii(b.head());
                    const std::string& bv = b.items[1].atom;
                    if (bk != "min" && bk != "opt" && bk != "max") {
                        report_invalid("rule '" + rule.name + "': unrecognized bound '" + bk + "' in " + c.kind);
                        constraint_invalid = true;
                        continue;
                    }
                    double ps = 0.0;
                    double um = 0.0;
                    if (parse_dru_time_ps(bv, ps)) {
                        if (!constraint_allows_time_units(c.kind)) {
                            report_invalid("rule '" + rule.name + "': time bound '" + bv +
                                           "' is dimensionally incompatible with constraint '" + c.kind + "'");
                            constraint_invalid = true;
                        } else if (std::isfinite(ps) && ps >= 0.0) {
                            if (bk == "min") c.min_ps = ps;
                            else if (bk == "opt") c.opt_ps = ps;
                            else if (bk == "max") c.max_ps = ps;
                        } else {
                            report_invalid("rule '" + rule.name + "': invalid time value '" + bv + "' in " + c.kind);
                            constraint_invalid = true;
                        }
                    } else if (parse_dru_length_um(bv, um) && std::isfinite(um) && um >= 0.0) {
                        if (bk == "min") c.min_um = um;
                        else if (bk == "opt") c.opt_um = um;
                        else if (bk == "max") c.max_um = um;
                    } else {
                        report_invalid("rule '" + rule.name + "': unrecognized value '" + bv + "' in " + c.kind);
                        constraint_invalid = true;
                    }
                }
            }
            if (!constraint_invalid) {
                rule.constraints.push_back(std::move(c));
            }
        }
        out.push_back(std::move(rule));
    }
    return out;
}

std::vector<DruRule> convert_kicad_dru_rules(const std::vector<KiCadDruRule>& rules,
                                             int starting_source_order) {
    std::vector<DruRule> out;
    out.reserve(rules.size());
    int order = starting_source_order;
    for (const auto& r : rules) {
        DruRule dr;
        dr.name = r.name;
        dr.source_line = r.source_line;
        dr.priority = 0;
        dr.source_order = order++;
        dr.layer_filter = r.layer_filter;
        dr.condition = r.condition;
        dr.severity = to_lower_ascii(r.severity.empty() ? std::string("error") : r.severity);
        for (const auto& kc : r.constraints) {
            DruConstraint dc;
            dc.kind = to_lower_ascii(kc.kind);
            dc.min_um = kc.min_um;
            dc.opt_um = kc.opt_um;
            dc.max_um = kc.max_um;
            dc.min_ps = kc.min_ps;
            dc.opt_ps = kc.opt_ps;
            dc.max_ps = kc.max_ps;
            dr.constraints.push_back(std::move(dc));
        }
        out.push_back(std::move(dr));
    }
    return out;
}

// ---------------------------------------------------------------------------
// EscalationReport deterministic JSON serialization
// ---------------------------------------------------------------------------

std::string FabRuleCheck::to_json() const {
    std::ostringstream os;
    auto strings = [&](const char* key, const std::vector<std::string>& values) {
        os << ", \"" << key << "\": [";
        for (std::size_t i = 0; i < values.size(); ++i)
            os << (i ? ", " : "") << json_escape(values[i]);
        os << "]";
    };
    os << "{\"requested_tier\": " << json_escape(fab_tier_name(requested))
       << ", \"routing_rules\": " << json_escape(escalated_nets.empty() ? "strict" : "disclosed")
       << ", \"original_kicad_drc\": "
       << json_escape(!original_kicad_violations ? "unchecked" : *original_kicad_violations ? "failed" : "passed");
    if (requested != FabTier::None) {
        strings("escalated_nets", escalated_nets);
        strings("router_original_findings", original_findings);
        if (!escalated_nets.empty()) strings("router_disclosed_findings", disclosed_findings);
        if (!disclosure_json.empty()) os << ", \"escalation_report\": " << disclosure_json;
    }
    os << "}";
    return os.str();
}

std::string EscalationReport::to_json() const {
    std::ostringstream os;
    os << "{\n";
    os << "  \"schema_version\": " << schema_version << ",\n";
    os << "  \"mode\": " << json_escape(mode == EscalationMode::StrictSizes ? "strict_sizes" : "disclosed") << ",\n";
    os << "  \"fab_tier\": " << json_escape(fab_tier_name(fab_tier)) << ",\n";
    os << "  \"active_fab_floor\": {\n";
    os << "    \"min_track_width_um\": " << format_clean_double(active_fab_floor.min_track_width_um) << ",\n";
    os << "    \"min_clearance_um\": " << format_clean_double(active_fab_floor.min_clearance_um) << ",\n";
    os << "    \"min_via_diameter_um\": " << format_clean_double(active_fab_floor.min_via_diameter_um) << ",\n";
    os << "    \"min_via_drill_um\": " << format_clean_double(active_fab_floor.min_via_drill_um) << ",\n";
    os << "    \"min_hole_clearance_um\": " << format_clean_double(active_fab_floor.min_hole_clearance_um) << "\n";
    os << "  },\n";
    os << "  \"entries\": [";
    if (!entries.empty()) os << "\n";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        os << "    {\n";
        os << "      \"net_name\": " << json_escape(e.net_name) << ",\n";
        os << "      \"net_classes\": [";
        for (std::size_t c = 0; c < e.net_classes.size(); ++c) {
            if (c > 0) os << ", ";
            os << json_escape(e.net_classes[c]);
        }
        os << "],\n";
        os << "      \"step_applied\": " << json_escape(escalation_step_name(e.step_applied)) << ",\n";
        os << "      \"accepted\": " << (e.accepted ? "true" : "false") << ",\n";
        os << "      \"neckdown_protected\": " << (e.neckdown_protected ? "true" : "false") << ",\n";
        os << "      \"original_width_um\": " << format_clean_double(e.original_width_um) << ",\n";
        os << "      \"effective_width_um\": " << format_clean_double(e.effective_width_um) << ",\n";
        os << "      \"original_clearance_um\": " << format_clean_double(e.original_clearance_um) << ",\n";
        os << "      \"effective_clearance_um\": " << format_clean_double(e.effective_clearance_um) << ",\n";
        os << "      \"original_via_diameter_um\": " << format_clean_double(e.original_via_diameter_um) << ",\n";
        os << "      \"effective_via_diameter_um\": " << format_clean_double(e.effective_via_diameter_um) << ",\n";
        os << "      \"original_via_drill_um\": " << format_clean_double(e.original_via_drill_um) << ",\n";
        os << "      \"effective_via_drill_um\": " << format_clean_double(e.effective_via_drill_um) << ",\n";
        os << "      \"reason\": " << json_escape(e.reason) << "\n";
        os << "    }" << (i + 1 < entries.size() ? "," : "") << "\n";
    }
    os << (entries.empty() ? "]\n" : "  ]\n");
    os << "}\n";
    return os.str();
}

// ---------------------------------------------------------------------------
// DruRuleEngine::Impl
// ---------------------------------------------------------------------------

struct DruRuleEngine::Impl {
    std::vector<std::string> errors;
    std::size_t non_fatal_error_count = 0;
    std::vector<std::string> warnings;

    // Interned layers (copper layers in stackup order 0..L-1)
    std::vector<std::string> layers;
    std::map<std::string, int> layer_map;
    std::vector<std::pair<std::string, std::uint64_t>> layer_aliases;
    std::uint64_t all_layers_mask = 0;

    // Interned nets (sorted deterministically by net name)
    std::vector<std::string> nets;
    std::map<std::string, int> net_map;
    std::vector<std::vector<std::string>> net_classes;
    std::vector<std::uint8_t> net_is_diff_pair;
    std::vector<std::string> net_pair_name;

    // Board design rules snapshot
    KiCadBoardRules board_rules;
    std::string source_stem;
    std::map<std::string, int> source_lines;

    int source_line(const std::string& name) const {
        auto i = source_lines.find(name);
        return i == source_lines.end() ? 0 : i->second;
    }
    std::vector<KiCadNetClass> class_defs;
    std::map<std::string, std::size_t> class_def_map;
    std::vector<KiCadLayerConstraint> layer_constraints;
    double fallback_width_um = 0.0;
    double fallback_clearance_um = 0.0;
    double fallback_hole_clearance_um = 0.0;
    double fallback_hole_to_hole_um = 0.0;
    double fallback_mounting_hole_ring_um = 0.0;
    double netless_pad_clearance_floor_um = 0.0;

    // Pad & footprint local clearance overrides
    std::map<std::string, double> pad_clearance_by_uuid;
    std::map<std::pair<std::string, std::string>, double> pad_clearance_by_ref_pin;
    std::map<std::string, double> fp_clearance_by_ref;
    std::map<std::string, PadDruMeta> pad_meta_by_uuid;

    // Spatial rule areas, footprint courtyards & keepouts
    std::vector<CompiledRuleArea> areas;
    std::vector<CompiledCourtyard> courtyards;
    std::vector<Box> area_union_bbox_per_layer;

    // Exact-shape solder-mask openings
    std::vector<SolderMaskOpening> mask_openings;

    // Netless pads & mounting holes
    std::vector<NetlessPadObstacle> netless_obstacles;
    std::vector<AreaPadHole> area_pad_holes;

    // Search index of netless_obstacles. The reach of an obstacle is its box plus the largest
    // clearance that a query can give, so an obstacle that a query misses has no effect.
    struct ObstacleReach {
        Box copper, hole;
    };
    std::vector<ObstacleReach> obstacle_reach;
    Box obstacle_area;
    int obstacle_cells = 0;  // cells for each side of the grid
    double hole_clearance_bound_um = 0.0;
    double hole_to_hole_bound_um = 0.0;
    std::vector<std::vector<int>> obstacle_grid;

    int obstacle_cell(double v, double lo, double hi) const {
        const double f = hi > lo ? (v - lo) / (hi - lo) * obstacle_cells : 0.0;
        // With an infinite area, f is zero or not a number, and each box is in the first cell.
        return f > 0.0 ? static_cast<int>(std::min(f, obstacle_cells - 1.0)) : 0;
    }

    // The obstacles that a query box can touch, in the order of netless_obstacles. A box in
    // one cell uses the list of that cell. A larger box uses the full list, the last one.
    const std::vector<int>& obstacles_near(const Box& q) const {
        const int x = obstacle_cell(q.x0, obstacle_area.x0, obstacle_area.x1);
        const int y = obstacle_cell(q.y0, obstacle_area.y0, obstacle_area.y1);
        const bool one_cell = x == obstacle_cell(q.x1, obstacle_area.x0, obstacle_area.x1) &&
                              y == obstacle_cell(q.y1, obstacle_area.y0, obstacle_area.y1);
        return one_cell ? obstacle_grid[static_cast<std::size_t>(y * obstacle_cells + x)] : obstacle_grid.back();
    }

    // Compiled .kicad_dru custom rules (sorted by priority DESC, source_order DESC)
    std::vector<CompiledRule> compiled_rules;
    DruClearanceTableInfo clearance_info;
    std::shared_ptr<DruClearanceMetrics> metrics;
    std::vector<std::size_t> class_group;
    std::vector<std::size_t> static_winner;  // index in priority order, compiled_rules.size() if none
    std::vector<std::size_t> dynamic_clearances;
    std::size_t group_count = 0;
    std::vector<std::size_t> area_rule_indices;
    bool has_non_bbox_area_rule = false;  // true if any area rule can match outside its bbox (e.g. !insideArea or ||)
    std::vector<Box> active_area_rule_bbox_per_layer;

    // Per-clearance-rule net match tables for tight O(1)/O(R) pairwise clearance bounds.
    struct ClearanceRuleBound {
        std::size_t rule_idx = 0;
        double bound_um = 0.0;
        bool net_pair_dep = false;  // true if condition compares A and B nets/classes directly
        std::vector<std::uint8_t> can_a;  // size N + 1 (index N = netless)
        std::vector<std::uint8_t> can_b;  // size N + 1 (index N = netless)
    };
    std::vector<ClearanceRuleBound> clearance_rule_bounds;
    std::vector<double> net_base_max_clearance;  // size N + 1 (index N = netless)

    // Pre-compiled O(1) lookup tables
    std::vector<ResolvedScalarRule> pre_custom_width_table;
    std::vector<ResolvedScalarRule> base_width_table;
    std::vector<ResolvedScalarRule> base_clearance_table;
    std::vector<ResolvedScalarRule> base_hole_clearance_table;
    // For each layer: the nets are not known, the nets are different, the nets are equal.
    std::array<std::vector<ResolvedScalarRule>, 3> base_hole_to_hole_tables;
    static std::size_t net_case(std::optional<bool> same_net) { return same_net ? (*same_net ? 2 : 1) : 0; }

    // Routing policy controls (pre-compiled O(1))
    std::vector<double> layer_cost;
    std::uint64_t manual_layer_costs = 0;
    std::vector<std::uint64_t> allowed_layers;
    std::vector<std::uint8_t> no_neckdown;

    // Symmetric O(1) pairwise keep-away table via compressed equivalence classes
    std::vector<int> keep_away_group;
    std::vector<int> keep_away_group_size;
    int num_keep_away_groups = 0;
    std::vector<KeepAwayQuery> keep_away_matrix;

    // Kelvin sense star-point rules (supports multiple Kelvin groups on one net!)
    std::vector<KelvinSenseRule> kelvin_rules;
    std::map<int, std::vector<std::size_t>> kelvin_by_net;

    // Escalation policy
    EscalationPolicy escalation;
    FabFloorSpec active_fab_floor;

    std::uint64_t match_layer_mask(std::string_view pattern) const { return dru_layer_mask(pattern, layers); }

    std::uint64_t custom_layer_mask(std::string_view pattern, bool clause) const {
        if (clause && (pattern.empty() || pattern == "inner" || pattern == "outer")) return match_layer_mask(pattern);
        std::uint64_t mask = 0;
        for (std::size_t i = 0; i < layers.size(); ++i)
            if (glob_match(std::string(pattern), layers[i], true)) mask |= std::uint64_t{1} << i;
        for (const auto& [name, bit] : layer_aliases)
            if (glob_match(std::string(pattern), name, true)) mask |= bit;
        return mask;
    }

    const KiCadNetClass* find_net_class(const std::string& name) const {
        auto it = class_def_map.find(name);
        if (it == class_def_map.end()) return nullptr;
        return &class_defs[it->second];
    }

    bool net_has_class(int net_idx, const std::string& pattern) const {
        if (net_idx < 0 || net_idx >= static_cast<int>(net_classes.size())) {
            return class_matches(pattern, "Default");
        }
        for (const auto& cls : net_classes[static_cast<std::size_t>(net_idx)]) {
            if (class_matches(pattern, cls)) return true;
        }
        return false;
    }

    std::size_t table_idx(int net_idx, int layer_idx) const {
        const std::size_t N = nets.size();
        const std::size_t L = layers.size();
        const std::size_t r = (net_idx >= 0 && net_idx < static_cast<int>(N)) ? static_cast<std::size_t>(net_idx) : N;
        const std::size_t c = (layer_idx >= 0 && layer_idx < static_cast<int>(L)) ? static_cast<std::size_t>(layer_idx) : L;
        return r * (L + 1) + c;
    }

    // -----------------------------------------------------------------------
    // AST compiler for .kicad_dru conditions (runs once at compile() time)
    // -----------------------------------------------------------------------
    class ExprCompiler {
    public:
        ExprCompiler(const Impl& impl, const std::vector<DruToken>& toks,
                     const std::string& rule_name, const std::string& raw_cond,
                     bool& uses_area, bool& uses_b, std::vector<std::string>& out_errors,
                     std::size_t& out_non_fatal_errors, bool rule_is_routing_ignored = false)
            : impl_(impl),
              toks_(toks),
              rule_name_(rule_name),
              raw_cond_(raw_cond),
              uses_area_(uses_area),
              uses_b_(uses_b),
              errors_(out_errors),
              non_fatal_errors_(out_non_fatal_errors),
              rule_is_routing_ignored_(rule_is_routing_ignored) {}

        std::unique_ptr<CompiledExpr> compile() {
            if (peek().kind == DruToken::Kind::End) {
                return make_node(CompiledExpr::Op::ConstTrue);
            }
            for (const auto& t : toks_) {
                if (t.kind == DruToken::Kind::Invalid) {
                    report_error("invalid token '" + t.text + "'");
                    return make_node(CompiledExpr::Op::ConstUnknown);
                }
            }
            auto root = parse_or();
            if (limit_exceeded_) {
                auto unk = std::make_unique<CompiledExpr>();
                unk->op = CompiledExpr::Op::ConstUnknown;
                return unk;
            }
            if (peek().kind != DruToken::Kind::End) {
                report_error("unexpected trailing token '" + peek().text + "'");
                auto unk = std::make_unique<CompiledExpr>();
                unk->op = CompiledExpr::Op::ConstUnknown;
                return unk;
            }
            return root;
        }

    private:
        const Impl& impl_;
        const std::vector<DruToken>& toks_;
        const std::string& rule_name_;
        const std::string& raw_cond_;
        std::size_t idx_ = 0;
        int depth_ = 0;
        std::size_t node_count_ = 0;
        bool limit_exceeded_ = false;
        bool& uses_area_;
        bool& uses_b_;
        std::vector<std::string>& errors_;
        std::size_t& non_fatal_errors_;
        bool rule_is_routing_ignored_ = false;

        const DruToken& peek() const { return toks_[idx_]; }
        const DruToken& take() { return toks_[idx_++]; }

        void report_error(const std::string& detail, bool non_fatal = false) {
            errors_.push_back("rule '" + rule_name_ + "' condition \"" + raw_cond_ + "\": " + detail);
            if (non_fatal || rule_is_routing_ignored_) ++non_fatal_errors_;
        }

        std::unique_ptr<CompiledExpr> make_node(CompiledExpr::Op op) {
            auto node = std::make_unique<CompiledExpr>();
            if (limit_exceeded_) {
                node->op = CompiledExpr::Op::ConstUnknown;
                return node;
            }
            if (++node_count_ > kMaxConditionNodes) {
                limit_exceeded_ = true;
                report_error("condition exceeds maximum AST node limit (" +
                             std::to_string(kMaxConditionNodes) + ")");
                node->op = CompiledExpr::Op::ConstUnknown;
                return node;
            }
            node->op = op;
            return node;
        }

        bool is_invalid_attr_ident(const DruToken& tok, DruAttr other_attr) const {
            if (tok.kind != DruToken::Kind::Ident) return false;
            if (parse_attr(tok.text) != DruAttr::None) return false;
            if (starts_with_ci(tok.text, "a.") || starts_with_ci(tok.text, "b.") ||
                starts_with_ci(tok.text, "ab.")) {
                return true;
            }
            if (tok.text.find('.') != std::string::npos) {
                if ((other_attr == DruAttr::ALayer || other_attr == DruAttr::BLayer) &&
                    impl_.match_layer_mask(tok.text) != 0) {
                    return false;
                }
                return true;
            }
            return false;
        }

        std::unique_ptr<CompiledExpr> parse_or() {
            auto first = parse_and();
            if (limit_exceeded_ || peek().kind != DruToken::Kind::Or) return first;
            auto node = make_node(CompiledExpr::Op::Or);
            if (limit_exceeded_) return node;
            node->children.push_back(std::move(first));
            while (!limit_exceeded_ && peek().kind == DruToken::Kind::Or) {
                take();
                node->children.push_back(parse_and());
            }
            return node;
        }

        std::unique_ptr<CompiledExpr> parse_and() {
            auto first = parse_unary();
            if (limit_exceeded_ || peek().kind != DruToken::Kind::And) return first;
            auto node = make_node(CompiledExpr::Op::And);
            if (limit_exceeded_) return node;
            node->children.push_back(std::move(first));
            while (!limit_exceeded_ && peek().kind == DruToken::Kind::And) {
                take();
                node->children.push_back(parse_unary());
            }
            return node;
        }

        std::unique_ptr<CompiledExpr> parse_unary() {
            if (limit_exceeded_) return make_node(CompiledExpr::Op::ConstUnknown);
            if (peek().kind == DruToken::Kind::Not) {
                if (depth_ >= kMaxConditionDepth) {
                    limit_exceeded_ = true;
                    report_error("condition exceeds maximum nesting depth (" +
                                 std::to_string(kMaxConditionDepth) + ")");
                    return make_node(CompiledExpr::Op::ConstUnknown);
                }
                take();
                ++depth_;
                auto child = parse_unary();
                --depth_;
                auto node = make_node(CompiledExpr::Op::Not);
                node->left = std::move(child);
                return node;
            }
            if (peek().kind == DruToken::Kind::LParen) {
                if (depth_ >= kMaxConditionDepth) {
                    limit_exceeded_ = true;
                    report_error("condition exceeds maximum nesting depth (" +
                                 std::to_string(kMaxConditionDepth) + ")");
                    return make_node(CompiledExpr::Op::ConstUnknown);
                }
                take();
                ++depth_;
                auto v = parse_or();
                --depth_;
                if (!limit_exceeded_) {
                    if (peek().kind == DruToken::Kind::RParen) {
                        take();
                    } else {
                        report_error("missing closing ')'");
                    }
                }
                return v;
            }
            return parse_predicate();
        }

        std::unique_ptr<CompiledExpr> build_net_class_match(int side, const std::string& pat, bool negate) {
            if (side == 1) uses_b_ = true;
            auto node = make_node(CompiledExpr::Op::NetMaskMatch);
            node->side = side;
            node->negate = negate;
            node->pattern = pat;
            node->net_match.resize(impl_.nets.size(), 0);
            for (std::size_t i = 0; i < impl_.nets.size(); ++i) {
                node->net_match[i] = impl_.net_has_class(static_cast<int>(i), pat) ? 1 : 0;
            }
            node->class_selector = true;
            node->match_netless = class_matches(pat, "Default");
            return node;
        }

        std::unique_ptr<CompiledExpr> build_net_name_match(int side, const std::string& pat, bool negate) {
            if (side == 1) uses_b_ = true;
            auto node = make_node(CompiledExpr::Op::NetMaskMatch);
            node->side = side;
            node->negate = negate;
            node->pattern = pat;
            node->net_match.resize(impl_.nets.size(), 0);
            for (std::size_t i = 0; i < impl_.nets.size(); ++i) {
                node->net_match[i] = glob_match(pat, impl_.nets[i]) ? 1 : 0;
            }
            node->match_netless = glob_match(pat, "");
            return node;
        }

        std::unique_ptr<CompiledExpr> build_diff_pair_match(int side, const std::string& pat) {
            if (side >= 1) uses_b_ = true;
            auto node = make_node((side == 2) ? CompiledExpr::Op::PairSameDiffPair
                                              : CompiledExpr::Op::NetMaskMatch);
            node->side = side;
            node->pattern = pat;
            node->net_match.resize(impl_.nets.size(), 0);
            for (std::size_t i = 0; i < impl_.nets.size(); ++i) {
                if (!impl_.net_is_diff_pair[i]) continue;
                const bool m = (pat.empty() || pat == "*") ||
                               (!impl_.net_pair_name[i].empty() && glob_match(pat, impl_.net_pair_name[i])) ||
                               glob_match(pat, impl_.nets[i]);
                node->net_match[i] = m ? 1 : 0;
            }
            return node;
        }

        std::unique_ptr<CompiledExpr> build_area_match(int side, CompiledExpr::Op op, const std::string& area_pat,
                                                       bool room = false) {
            uses_area_ = true;
            if (side >= 1) uses_b_ = true;
            auto node = make_node(op);
            node->side = side;
            node->pattern = area_pat;
            for (const auto& area : impl_.areas) {
                if (!area.name.empty() && (room ? area.room && area.name == area_pat
                                               : glob_match(area_pat, area.name))) {
                    node->area_ids.push_back(area.id);
                }
            }
            return node;
        }

        std::unique_ptr<CompiledExpr> build_attr_vs_literal(DruAttr attr, const std::string& lit, bool negate) {
            if (attr_is_b(attr)) uses_b_ = true;
            const int side = attr_is_b(attr) ? 1 : 0;
            switch (attr) {
                case DruAttr::ANetClass:
                case DruAttr::BNetClass:
                    return build_net_class_match(side, lit, negate);
                case DruAttr::ANetName:
                case DruAttr::BNetName:
                    return build_net_name_match(side, lit, negate);
                case DruAttr::ALayer:
                case DruAttr::BLayer: {
                    auto node = make_node(CompiledExpr::Op::LayerMaskMatch);
                    node->side = side;
                    node->negate = negate;
                    node->layer_mask = impl_.custom_layer_mask(lit, false);
                    return node;
                }
                case DruAttr::AType:
                case DruAttr::BType: {
                    auto node = make_node(CompiledExpr::Op::TypeMatch);
                    node->side = side;
                    node->negate = negate;
                    node->pattern = lit;
                    return node;
                }
                case DruAttr::AFootprint:
                case DruAttr::BFootprint: {
                    auto node = make_node(CompiledExpr::Op::FootprintMatch);
                    node->side = side;
                    node->negate = negate;
                    node->pattern = lit;
                    return node;
                }
                case DruAttr::APadType:
                case DruAttr::BPadType: {
                    auto node = make_node(CompiledExpr::Op::PadTypeMatch);
                    node->side = side;
                    node->negate = negate;
                    node->pattern = lit;
                    return node;
                }
                case DruAttr::AFabProperty:
                case DruAttr::BFabProperty: {
                    auto node = make_node(CompiledExpr::Op::FabPropMatch);
                    node->side = side;
                    node->negate = negate;
                    node->pattern = lit;
                    return node;
                }
                case DruAttr::ANet:
                case DruAttr::BNet:
                case DruAttr::None:
                    break;
            }
            report_error("unsupported attribute", true);
            return make_node(CompiledExpr::Op::ConstUnknown);
        }

        std::unique_ptr<CompiledExpr> parse_predicate() {
            if (peek().kind != DruToken::Kind::Ident && peek().kind != DruToken::Kind::String) {
                report_error("expected identifier or string, got '" + peek().text + "'");
                return make_node(CompiledExpr::Op::ConstUnknown);
            }
            DruToken lhs = take();

            if (lhs.kind == DruToken::Kind::Ident && peek().kind == DruToken::Kind::LParen) {
                take();  // '('
                const auto first_arg = idx_;
                std::vector<std::string> args;
                while (peek().kind != DruToken::Kind::RParen && peek().kind != DruToken::Kind::End) {
                    if (peek().kind == DruToken::Kind::String || peek().kind == DruToken::Kind::Ident) {
                        args.push_back(take().text);
                    } else {
                        take();
                    }
                    if (peek().kind == DruToken::Kind::Comma) take();
                }
                if (peek().kind == DruToken::Kind::RParen) {
                    take();
                } else {
                    report_error("unterminated call to '" + lhs.text + "'");
                }

                const std::string fn = to_lower_ascii(lhs.text);
                int side = 0;
                std::string method;
                if (starts_with_ci(fn, "ab.")) {
                    side = 2;
                    method = fn.substr(3);
                } else if (starts_with_ci(fn, "a.")) {
                    side = 0;
                    method = fn.substr(2);
                } else if (starts_with_ci(fn, "b.")) {
                    side = 1;
                    method = fn.substr(2);
                } else {
                    method = fn;
                }

                const std::string arg0 = args.empty() ? std::string("*") : args[0];
                if (method == "inroom") {
                    if (idx_ != first_arg + 2 || toks_[first_arg].kind != DruToken::Kind::String ||
                        toks_[first_arg + 1].kind != DruToken::Kind::RParen) {
                        report_error("InRoom requires one quoted name");
                        return make_node(CompiledExpr::Op::ConstUnknown);
                    }
                    auto node = build_area_match(side, CompiledExpr::Op::AreaEnclosed, arg0, true);
                    if (node->area_ids.empty()) report_error("unknown room " + arg0);
                    return node;
                }
                if (method == "insidearea" || method == "withinarea") {
                    return build_area_match(side, CompiledExpr::Op::AreaInside, arg0);
                }
                if (method == "enclosedbyarea") {
                    return build_area_match(side, CompiledExpr::Op::AreaEnclosed, arg0);
                }
                if (method == "intersectsarea") {
                    return build_area_match(side, CompiledExpr::Op::AreaIntersects, arg0);
                }
                if (method == "indiffpair" || method == "iscoupleddiffpair") {
                    return build_diff_pair_match(side, arg0);
                }
                if (method == "hasnetclass") {
                    return build_net_class_match(side == 2 ? 0 : side, arg0, false);
                }
                if (method == "memberoffootprint") {
                    if (side == 1) uses_b_ = true;
                    auto node = make_node(CompiledExpr::Op::FootprintMatch);
                    node->side = (side == 2) ? 0 : side;
                    node->pattern = arg0;
                    return node;
                }
                if (method == "existsonlayer") {
                    if (side == 1) uses_b_ = true;
                    auto node = make_node(CompiledExpr::Op::LayerMaskMatch);
                    node->side = (side == 2) ? 0 : side;
                    node->layer_mask = impl_.match_layer_mask(arg0);
                    return node;
                }
                if (method == "isplated") {
                    if (side >= 1) uses_b_ = true;
                    auto node = make_node(CompiledExpr::Op::IsPlated);
                    node->side = side;
                    return node;
                }
                if (method == "intersectscourtyard") {
                    uses_area_ = true;
                    if (side >= 1) uses_b_ = true;
                    auto node = make_node(CompiledExpr::Op::CourtyardIntersects);
                    node->side = side;
                    node->pattern = arg0;
                    for (std::size_t ci = 0; ci < impl_.courtyards.size(); ++ci) {
                        if (!impl_.courtyards[ci].fp_ref.empty() && glob_match(arg0, impl_.courtyards[ci].fp_ref)) {
                            node->area_ids.push_back(static_cast<int>(ci));
                        }
                    }
                    return node;
                }
                report_error("unsupported function '" + lhs.text + "'", true);
                return make_node(CompiledExpr::Op::ConstUnknown);
            }

            if (peek().kind == DruToken::Kind::Eq || peek().kind == DruToken::Kind::Neq) {
                const bool negate = (take().kind == DruToken::Kind::Neq);
                if (peek().kind != DruToken::Kind::String && peek().kind != DruToken::Kind::Ident) {
                    report_error("missing right-hand operand in comparison");
                    return make_node(CompiledExpr::Op::ConstUnknown);
                }
                DruToken rhs = take();
                // L is the DRC check layer, not either object's span. Never fold it as literal text.
                if ((lhs.kind == DruToken::Kind::Ident && lhs.text == "L") ||
                    (rhs.kind == DruToken::Kind::Ident && rhs.text == "L")) {
                    report_error("unsupported check layer L; use a layer clause", true);
                    return make_node(CompiledExpr::Op::ConstUnknown);
                }
                DruAttr la = (lhs.kind == DruToken::Kind::Ident) ? parse_attr(lhs.text) : DruAttr::None;
                DruAttr ra = (rhs.kind == DruToken::Kind::Ident) ? parse_attr(rhs.text) : DruAttr::None;
                // Validate attribute-like identifier operands BEFORE attribute-vs-literal shortcuts
                // so typos like `A.NetClass == B.NetClas` or `A.NetClas == B.NetClass` are rejected!
                if (is_invalid_attr_ident(lhs, ra)) {
                    report_error("unrecognized attribute '" + lhs.text + "'", true);
                    return make_node(CompiledExpr::Op::ConstUnknown);
                }
                if (is_invalid_attr_ident(rhs, la)) {
                    report_error("unrecognized attribute '" + rhs.text + "'", true);
                    return make_node(CompiledExpr::Op::ConstUnknown);
                }
                // KiCad gives A.Net as a net code. Two codes compare as two net names do,
                // but a code never equals a name.
                auto is_net_code = [](DruAttr a) { return a == DruAttr::ANet || a == DruAttr::BNet; };
                if (is_net_code(la) || is_net_code(ra)) {
                    if (!is_net_code(la) || !is_net_code(ra) || la == ra) {
                        report_error("KiCad compares A.Net only with B.Net; use A.NetName or B.NetName in '" +
                                     lhs.text + (negate ? " != " : " == ") + rhs.text + "'");
                        return make_node(CompiledExpr::Op::ConstUnknown);
                    }
                    la = DruAttr::ANetName;
                    ra = DruAttr::BNetName;
                }
                if (la != DruAttr::None && ra != DruAttr::None) {
                    if (attr_is_b(la) || attr_is_b(ra)) uses_b_ = true;
                    auto node = make_node(CompiledExpr::Op::AttrCompareAttr);
                    node->lhs_attr = la;
                    node->rhs_attr = ra;
                    node->negate = negate;
                    return node;
                }
                if (la != DruAttr::None) {
                    return build_attr_vs_literal(la, rhs.text, negate);
                }
                if (ra != DruAttr::None) {
                    return build_attr_vs_literal(ra, lhs.text, negate);
                }
                const bool eq = (to_lower_ascii(lhs.text) == to_lower_ascii(rhs.text));
                return make_node((eq != negate) ? CompiledExpr::Op::ConstTrue : CompiledExpr::Op::ConstFalse);
            }

            const std::string low = to_lower_ascii(lhs.text);
            if (low == "true" || low == "yes") {
                return make_node(CompiledExpr::Op::ConstTrue);
            }
            if (low == "false" || low == "no") {
                return make_node(CompiledExpr::Op::ConstFalse);
            }
            report_error("unrecognized condition term '" + lhs.text + "'");
            return make_node(CompiledExpr::Op::ConstUnknown);
        }
    };

    // -----------------------------------------------------------------------
    // Fast pre-compiled AST evaluator (zero string parsing at query time)
    // -----------------------------------------------------------------------
    std::uint64_t effective_side_layer_mask(int side, const EvalEnv& env) const {
        const std::uint64_t explicit_mask = (side == 1) ? env.layer_mask_b : env.layer_mask_a;
        if (explicit_mask != 0) return explicit_mask;
        const int lid = (side == 1) ? env.layer_b : env.layer_a;
        if (lid >= 0 && lid < static_cast<int>(layers.size())) return (std::uint64_t{1} << lid);
        return 0;
    }

    Tri eval_area_for_side(const CompiledExpr& e, int side, const EvalEnv& env) const {
        const bool use_b = (side == 1 && (env.point_b_um || env.segment_b_um));
        const auto& pt = use_b ? env.point_b_um : env.point_a_um;
        const auto& seg = use_b ? env.segment_b_um : env.segment_a_um;
        const double expand = use_b ? env.geom_expand_b_um : env.geom_expand_a_um;
        if (!pt && !seg) return Tri::Unknown;
        if (e.area_ids.empty()) return Tri::False;

        // Test the complete span before applying !, && or || to area predicates.
        const std::uint64_t lmask = env.hole_area_mask ? env.hole_area_mask : effective_side_layer_mask(side, env);
        const auto* pad = use_b ? env.pad_b : env.pad_a;
        const bool is_enclosed = (e.op == CompiledExpr::Op::AreaEnclosed) &&
                                 !(env.type_a == DruItemType::Hole && env.type_b == DruItemType::Hole);
        for (int aid : e.area_ids) {
            const auto& area = areas[static_cast<std::size_t>(aid)];
            if (lmask != 0 && !area.all_layers && (area.layer_mask & lmask) == 0) continue;
            if (pad) {
                if (detail::pad_land_overlaps(*pad, area.polygon_shape)) return Tri::True;
                continue;
            }
            if (seg) {
                if (is_enclosed) {
                    if (area.encloses_expanded(seg->first, seg->second, expand)) return Tri::True;
                } else if (expand > kZeroGap) {
                    if (boxes_overlap(segment_bbox(seg->first, seg->second).inflated(expand), area.bbox_um) &&
                        dist_segment_shape(seg->first, seg->second, area.polygon_shape) < expand - kZeroGap) {
                        return Tri::True;
                    }
                } else if (area.intersects(seg->first, seg->second)) {
                    return Tri::True;
                }
            } else if (pt) {
                if (is_enclosed) {
                    if (area.contains_expanded(*pt, expand)) return Tri::True;
                } else if (expand > kZeroGap) {
                    if (area.bbox_um.inflated(expand).contains(*pt) &&
                        dist_point_shape(*pt, area.polygon_shape) < expand - kZeroGap) {
                        return Tri::True;
                    }
                } else if (area.contains(*pt)) {
                    return Tri::True;
                }
            }
        }
        return Tri::False;
    }

    Tri eval_expr(const CompiledExpr& e, const EvalEnv& env) const {
        switch (e.op) {
            case CompiledExpr::Op::ConstTrue: return Tri::True;
            case CompiledExpr::Op::ConstFalse: return Tri::False;
            case CompiledExpr::Op::ConstUnknown: return Tri::Unknown;
            case CompiledExpr::Op::Not: return tri_not(eval_expr(*e.left, env));
            case CompiledExpr::Op::And: {
                Tri acc = Tri::True;
                for (const auto& ch : e.children) {
                    acc = tri_and(acc, eval_expr(*ch, env));
                    if (acc == Tri::False) return Tri::False;
                }
                return acc;
            }
            case CompiledExpr::Op::Or: {
                Tri acc = Tri::False;
                for (const auto& ch : e.children) {
                    acc = tri_or(acc, eval_expr(*ch, env));
                    if (acc == Tri::True) return Tri::True;
                }
                return acc;
            }
            case CompiledExpr::Op::NetMaskMatch: {
                const int nid = (e.side == 1) ? env.net_b : env.net_a;
                bool matched = false;
                if (nid >= 0 && nid < static_cast<int>(e.net_match.size())) {
                    matched = (e.net_match[static_cast<std::size_t>(nid)] != 0);
                } else {
                    matched = e.match_netless;
                }
                return (matched != e.negate) ? Tri::True : Tri::False;
            }
            case CompiledExpr::Op::PairSameDiffPair: {
                if (env.net_a < 0 || env.net_b < 0 || env.net_a == env.net_b) return Tri::False;
                const std::size_t ia = static_cast<std::size_t>(env.net_a);
                const std::size_t ib = static_cast<std::size_t>(env.net_b);
                if (ia >= e.net_match.size() || ib >= e.net_match.size()) return Tri::False;
                if (!e.net_match[ia] || !e.net_match[ib]) return Tri::False;
                return (!net_pair_name[ia].empty() && net_pair_name[ia] == net_pair_name[ib])
                           ? Tri::True
                           : Tri::False;
            }
            case CompiledExpr::Op::LayerMaskMatch: {
                const std::uint64_t lmask = effective_side_layer_mask(e.side, env);
                if (lmask == 0) return Tri::Unknown;
                const bool m = ((lmask & e.layer_mask) != 0);
                return (m != e.negate) ? Tri::True : Tri::False;
            }
            case CompiledExpr::Op::TypeMatch: {
                const DruItemType t = (e.side == 1) ? env.type_b : env.type_a;
                const bool m = item_type_matches(e.pattern, t);
                return (m != e.negate) ? Tri::True : Tri::False;
            }
            case CompiledExpr::Op::FootprintMatch: {
                const std::string_view fp = (e.side == 1) ? env.fp_b : env.fp_a;
                if (fp.empty()) return e.negate ? Tri::True : Tri::False;
                const bool m = glob_match(e.pattern, std::string(fp));
                return (m != e.negate) ? Tri::True : Tri::False;
            }
            case CompiledExpr::Op::AttrCompareAttr: {
                auto same_pair = [&](DruAttr a, DruAttr b) {
                    return (e.lhs_attr == a && e.rhs_attr == b) || (e.lhs_attr == b && e.rhs_attr == a);
                };
                if (same_pair(DruAttr::ALayer, DruAttr::BLayer)) {
                    const std::uint64_t ma = effective_side_layer_mask(0, env);
                    const std::uint64_t mb = effective_side_layer_mask(1, env);
                    if (ma == 0 || mb == 0) return Tri::Unknown;
                    return (((ma & mb) != 0) != e.negate) ? Tri::True : Tri::False;
                }
                if (same_pair(DruAttr::ANetName, DruAttr::BNetName)) {
                    if (env.same_net) return (*env.same_net != e.negate) ? Tri::True : Tri::False;
                    if (!env.nets_known && (env.net_a < 0 || env.net_b < 0)) return Tri::Unknown;
                    return ((env.net_a == env.net_b) != e.negate) ? Tri::True : Tri::False;
                }
                if (same_pair(DruAttr::ANetClass, DruAttr::BNetClass)) {
                    if (env.net_a < 0 || env.net_b < 0 ||
                        env.net_a >= static_cast<int>(net_classes.size()) ||
                        env.net_b >= static_cast<int>(net_classes.size())) {
                        return Tri::Unknown;
                    }
                    const auto& ca = net_classes[static_cast<std::size_t>(env.net_a)];
                    const auto& cb = net_classes[static_cast<std::size_t>(env.net_b)];
                    bool overlap = false;
                    for (const auto& x : ca) {
                        for (const auto& y : cb) {
                            if (to_lower_ascii(x) == to_lower_ascii(y)) {
                                overlap = true;
                                break;
                            }
                        }
                        if (overlap) break;
                    }
                    return (overlap != e.negate) ? Tri::True : Tri::False;
                }
                if (same_pair(DruAttr::AType, DruAttr::BType)) {
                    return ((env.type_a == env.type_b) != e.negate) ? Tri::True : Tri::False;
                }
                if (same_pair(DruAttr::AFootprint, DruAttr::BFootprint)) {
                    if (env.fp_a.empty() || env.fp_b.empty()) return Tri::Unknown;
                    return ((env.fp_a == env.fp_b) != e.negate) ? Tri::True : Tri::False;
                }
                return Tri::Unknown;
            }
            case CompiledExpr::Op::AreaInside:
            case CompiledExpr::Op::AreaEnclosed:
            case CompiledExpr::Op::AreaIntersects: {
                if (e.side == 2) {
                    return tri_and(eval_area_for_side(e, 0, env), eval_area_for_side(e, 1, env));
                }
                return eval_area_for_side(e, e.side, env);
            }
            case CompiledExpr::Op::CourtyardIntersects: {
                auto eval_cy = [&](int side) -> Tri {
                    const bool use_b = (side == 1 && (env.point_b_um || env.segment_b_um));
                    const auto& pt = use_b ? env.point_b_um : env.point_a_um;
                    const auto& seg = use_b ? env.segment_b_um : env.segment_a_um;
                    const double expand = use_b ? env.geom_expand_b_um : env.geom_expand_a_um;
                    if (!pt && !seg) return Tri::Unknown;
                    if (e.area_ids.empty()) return Tri::False;
                    for (int cid : e.area_ids) {
                        const auto& cy = courtyards[static_cast<std::size_t>(cid)];
                        if (seg ? cy.intersects_segment(seg->first, seg->second, expand)
                                : cy.intersects_point(*pt, expand)) {
                            return Tri::True;
                        }
                    }
                    return Tri::False;
                };
                if (e.side == 2) return tri_and(eval_cy(0), eval_cy(1));
                return eval_cy(e.side);
            }
            case CompiledExpr::Op::IsPlated: {
                auto side_plated = [&](int side) -> Tri {
                    const DruItemType t = (side == 1) ? env.type_b : env.type_a;
                    const std::string_view puuid = (side == 1) ? env.pad_uuid_b : env.pad_uuid_a;
                    if (!puuid.empty()) {
                        auto it = pad_meta_by_uuid.find(std::string(puuid));
                        if (it != pad_meta_by_uuid.end()) return it->second.plated ? Tri::True : Tri::False;
                    }
                    switch (t) {
                        case DruItemType::PTH:
                        case DruItemType::Via: return Tri::True;
                        // As in PadTypeMatch, Pad without a UUID denotes an SMD pad.
                        case DruItemType::Pad:
                        case DruItemType::NPTH:
                        case DruItemType::Track:
                        case DruItemType::Zone:
                        case DruItemType::BoardEdge:
                        case DruItemType::Footprint: return Tri::False;
                        case DruItemType::Hole:
                        case DruItemType::Any: return Tri::Unknown;
                    }
                    return Tri::Unknown;
                };
                if (e.side == 2) return tri_and(side_plated(0), side_plated(1));
                return side_plated(e.side);
            }
            case CompiledExpr::Op::PadTypeMatch: {
                const DruItemType t = (e.side == 1) ? env.type_b : env.type_a;
                const std::string_view puuid = (e.side == 1) ? env.pad_uuid_b : env.pad_uuid_a;
                std::string ptype;
                if (!puuid.empty()) {
                    auto it = pad_meta_by_uuid.find(std::string(puuid));
                    if (it != pad_meta_by_uuid.end()) ptype = it->second.pad_type;
                }
                if (ptype.empty()) {
                    if (t == DruItemType::PTH) ptype = "Through-hole";
                    else if (t == DruItemType::NPTH) ptype = "NPTH, mechanical";
                    else if (t == DruItemType::Pad) ptype = "SMD";
                }
                const bool m = !ptype.empty() && glob_match(e.pattern, ptype);
                return (m != e.negate) ? Tri::True : Tri::False;
            }
            case CompiledExpr::Op::FabPropMatch: {
                const DruItemType t = (e.side == 1) ? env.type_b : env.type_a;
                const std::string_view puuid = (e.side == 1) ? env.pad_uuid_b : env.pad_uuid_a;
                std::string fprop;
                if (!puuid.empty()) {
                    auto it = pad_meta_by_uuid.find(std::string(puuid));
                    if (it != pad_meta_by_uuid.end()) fprop = it->second.fab_property;
                }
                if (fprop.empty() && (t == DruItemType::Pad || t == DruItemType::PTH || t == DruItemType::NPTH)) {
                    fprop = "None";
                }
                const bool m = !fprop.empty() && glob_match(e.pattern, fprop);
                return (m != e.negate) ? Tri::True : Tri::False;
            }
        }
        return Tri::Unknown;
    }

    bool rule_layer_matches(const CompiledRule& r, const EvalEnv& env) const {
        const std::uint64_t lmask = effective_side_layer_mask(0, env) | effective_side_layer_mask(1, env);
        if (lmask == 0) {
            return r.layer_mask == all_layers_mask;
        }
        return (r.layer_mask & lmask) != 0;
    }

    bool geom_hits_bbox(const std::optional<Vec2>& pt,
                        const std::optional<std::pair<Vec2, Vec2>>& seg,
                        const Box& bb, double expand_um = 0.0) const {
        if (bb.empty()) return false;
        const Box inflated = expand_um > 0.0 ? bb.inflated(expand_um + kZeroGap) : bb;
        if (seg) return boxes_overlap(segment_bbox(seg->first, seg->second), inflated);
        if (pt) return inflated.inflated(kZeroGap).contains(*pt);
        return false;
    }

    struct Possibility {
        bool can_be_true = false;
        bool can_be_false = false;
    };

    // Sound conservative AST evaluator for location-free and/or peer-free escalation checks.
    // Returns whether `e` can evaluate to True and/or False across unspecified geometry/peers.
    Possibility expr_possible(const CompiledExpr& e, const EvalEnv& env,
                              bool unknown_geom, bool unknown_side_a, bool unknown_side_b) const {
        auto from_tri = [](Tri t) -> Possibility {
            if (t == Tri::True) return {true, false};
            return {false, true};
        };
        auto side_unknown = [&](int side) -> bool {
            return (side == 0 && unknown_side_a) || (side == 1 && unknown_side_b);
        };
        auto area_exists_on_side = [&](int side) -> bool {
            const std::uint64_t lmask = effective_side_layer_mask(side, env);
            for (int aid : e.area_ids) {
                const auto& area = areas[static_cast<std::size_t>(aid)];
                if (lmask == 0 || area.all_layers || (area.layer_mask & lmask) != 0) return true;
            }
            return false;
        };

        switch (e.op) {
            case CompiledExpr::Op::ConstTrue: return {true, false};
            case CompiledExpr::Op::ConstFalse:
            case CompiledExpr::Op::ConstUnknown: return {false, true};
            case CompiledExpr::Op::Not: {
                const Possibility c = expr_possible(*e.left, env, unknown_geom, unknown_side_a, unknown_side_b);
                return {c.can_be_false, c.can_be_true};
            }
            case CompiledExpr::Op::And: {
                Possibility acc{true, false};
                for (const auto& ch : e.children) {
                    const Possibility c = expr_possible(*ch, env, unknown_geom, unknown_side_a, unknown_side_b);
                    acc.can_be_true = acc.can_be_true && c.can_be_true;
                    acc.can_be_false = acc.can_be_false || c.can_be_false;
                }
                return acc;
            }
            case CompiledExpr::Op::Or: {
                Possibility acc{false, true};
                for (const auto& ch : e.children) {
                    const Possibility c = expr_possible(*ch, env, unknown_geom, unknown_side_a, unknown_side_b);
                    acc.can_be_true = acc.can_be_true || c.can_be_true;
                    acc.can_be_false = acc.can_be_false && c.can_be_false;
                }
                return acc;
            }
            case CompiledExpr::Op::AreaInside:
            case CompiledExpr::Op::AreaEnclosed:
            case CompiledExpr::Op::AreaIntersects: {
                if (!unknown_geom) return from_tri(eval_expr(e, env));
                if (e.area_ids.empty()) return {false, true};
                const bool ok = (e.side == 2)
                                    ? (area_exists_on_side(0) && area_exists_on_side(1))
                                    : area_exists_on_side(e.side);
                return ok ? Possibility{true, true} : Possibility{false, true};
            }
            case CompiledExpr::Op::CourtyardIntersects: {
                if (!unknown_geom) return from_tri(eval_expr(e, env));
                return e.area_ids.empty() ? Possibility{false, true} : Possibility{true, true};
            }
            case CompiledExpr::Op::IsPlated:
            case CompiledExpr::Op::PadTypeMatch:
            case CompiledExpr::Op::FabPropMatch: {
                if (e.side == 2 ? (unknown_side_a || unknown_side_b) : side_unknown(e.side)) return {true, true};
                return from_tri(eval_expr(e, env));
            }
            case CompiledExpr::Op::NetMaskMatch: {
                if (!side_unknown(e.side)) return from_tri(eval_expr(e, env));
                const int known_net = (e.side == 1) ? env.net_a : env.net_b;
                bool any_match = e.match_netless;
                bool any_nomatch = !e.match_netless;
                for (std::size_t i = 0; i < e.net_match.size(); ++i) {
                    if (static_cast<int>(i) == known_net) continue;
                    if (e.net_match[i]) any_match = true;
                    else any_nomatch = true;
                }
                return e.negate ? Possibility{any_nomatch, any_match} : Possibility{any_match, any_nomatch};
            }
            case CompiledExpr::Op::PairSameDiffPair: {
                if (!unknown_side_a && !unknown_side_b) return from_tri(eval_expr(e, env));
                const int known = unknown_side_b ? env.net_a : env.net_b;
                if (known < 0 || known >= static_cast<int>(e.net_match.size()) || !e.net_match[static_cast<std::size_t>(known)]) {
                    return {false, true};
                }
                const std::string& pname = net_pair_name[static_cast<std::size_t>(known)];
                bool has_mate = false;
                if (!pname.empty()) {
                    for (std::size_t i = 0; i < nets.size(); ++i) {
                        if (static_cast<int>(i) != known && e.net_match[i] && net_pair_name[i] == pname) {
                            has_mate = true;
                            break;
                        }
                    }
                }
                return has_mate ? Possibility{true, true} : Possibility{false, true};
            }
            case CompiledExpr::Op::TypeMatch:
            case CompiledExpr::Op::FootprintMatch: {
                if (side_unknown(e.side)) return {true, true};
                return from_tri(eval_expr(e, env));
            }
            case CompiledExpr::Op::LayerMaskMatch:
                return from_tri(eval_expr(e, env));
            case CompiledExpr::Op::AttrCompareAttr: {
                if (!unknown_side_a && !unknown_side_b) return from_tri(eval_expr(e, env));
                auto same_pair = [&](DruAttr a, DruAttr b) {
                    return (e.lhs_attr == a && e.rhs_attr == b) || (e.lhs_attr == b && e.rhs_attr == a);
                };
                if (same_pair(DruAttr::ALayer, DruAttr::BLayer)) return from_tri(eval_expr(e, env));
                if (same_pair(DruAttr::ANetName, DruAttr::BNetName)) {
                    // Opposing net is distinct from the queried net.
                    return e.negate ? Possibility{true, false} : Possibility{false, true};
                }
                return {true, true};
            }
        }
        return {false, true};
    }

    // Sound net-only possibility evaluator: treats layer, type, footprint, pad metadata,
    // and geometry as arbitrary (`{true, true}`), evaluating only net constraints exactly.
    Possibility expr_possible_nets_only(const CompiledExpr& e, int net_a, int net_b,
                                        bool unknown_a, bool unknown_b) const {
        auto side_unknown = [&](int side) -> bool {
            return (side == 0 && unknown_a) || (side == 1 && unknown_b);
        };
        switch (e.op) {
            case CompiledExpr::Op::ConstTrue: return {true, false};
            case CompiledExpr::Op::ConstFalse:
            case CompiledExpr::Op::ConstUnknown: return {false, true};
            case CompiledExpr::Op::Not: {
                const Possibility c = expr_possible_nets_only(*e.left, net_a, net_b, unknown_a, unknown_b);
                return {c.can_be_false, c.can_be_true};
            }
            case CompiledExpr::Op::And: {
                Possibility acc{true, false};
                for (const auto& ch : e.children) {
                    const Possibility c = expr_possible_nets_only(*ch, net_a, net_b, unknown_a, unknown_b);
                    acc.can_be_true = acc.can_be_true && c.can_be_true;
                    acc.can_be_false = acc.can_be_false || c.can_be_false;
                }
                return acc;
            }
            case CompiledExpr::Op::Or: {
                Possibility acc{false, true};
                for (const auto& ch : e.children) {
                    const Possibility c = expr_possible_nets_only(*ch, net_a, net_b, unknown_a, unknown_b);
                    acc.can_be_true = acc.can_be_true || c.can_be_true;
                    acc.can_be_false = acc.can_be_false && c.can_be_false;
                }
                return acc;
            }
            case CompiledExpr::Op::NetMaskMatch: {
                if (side_unknown(e.side)) {
                    bool any_m = e.match_netless;
                    bool any_nm = !e.match_netless;
                    for (std::uint8_t v : e.net_match) {
                        if (v) any_m = true;
                        else any_nm = true;
                    }
                    return e.negate ? Possibility{any_nm, any_m} : Possibility{any_m, any_nm};
                }
                const int nid = (e.side == 1) ? net_b : net_a;
                const bool m = (nid >= 0 && nid < static_cast<int>(e.net_match.size()))
                                   ? (e.net_match[static_cast<std::size_t>(nid)] != 0)
                                   : e.match_netless;
                const bool r = (m != e.negate);
                return {r, !r};
            }
            case CompiledExpr::Op::PairSameDiffPair: {
                if (!unknown_a && !unknown_b) {
                    if (net_a < 0 || net_b < 0 || net_a == net_b) return {false, true};
                    const std::size_t ia = static_cast<std::size_t>(net_a);
                    const std::size_t ib = static_cast<std::size_t>(net_b);
                    if (ia >= e.net_match.size() || ib >= e.net_match.size() || !e.net_match[ia] || !e.net_match[ib])
                        return {false, true};
                    const bool same = (!net_pair_name[ia].empty() && net_pair_name[ia] == net_pair_name[ib]);
                    return {same, !same};
                }
                const int known = unknown_b ? net_a : net_b;
                if (known < 0 || known >= static_cast<int>(e.net_match.size()) ||
                    !e.net_match[static_cast<std::size_t>(known)]) {
                    return {false, true};
                }
                return {true, true};
            }
            case CompiledExpr::Op::AttrCompareAttr: {
                auto same_pair = [&](DruAttr a, DruAttr b) {
                    return (e.lhs_attr == a && e.rhs_attr == b) || (e.lhs_attr == b && e.rhs_attr == a);
                };
                if (same_pair(DruAttr::ANetName, DruAttr::BNetName)) {
                    if (unknown_a || unknown_b) return {true, true};
                    const bool r = ((net_a == net_b) != e.negate);
                    return {r, !r};
                }
                if (same_pair(DruAttr::ANetClass, DruAttr::BNetClass)) {
                    if (unknown_a || unknown_b || net_a < 0 || net_b < 0 ||
                        net_a >= static_cast<int>(net_classes.size()) ||
                        net_b >= static_cast<int>(net_classes.size())) {
                        return {true, true};
                    }
                    const auto& ca = net_classes[static_cast<std::size_t>(net_a)];
                    const auto& cb = net_classes[static_cast<std::size_t>(net_b)];
                    bool overlap = false;
                    for (const auto& x : ca) {
                        for (const auto& y : cb) {
                            if (to_lower_ascii(x) == to_lower_ascii(y)) {
                                overlap = true;
                                break;
                            }
                        }
                        if (overlap) break;
                    }
                    const bool r = (overlap != e.negate);
                    return {r, !r};
                }
                return {true, true};
            }
            case CompiledExpr::Op::AreaInside:
            case CompiledExpr::Op::AreaEnclosed:
            case CompiledExpr::Op::AreaIntersects:
            case CompiledExpr::Op::CourtyardIntersects:
                return e.area_ids.empty() ? Possibility{false, true} : Possibility{true, true};
            case CompiledExpr::Op::LayerMaskMatch:
                return e.layer_mask == 0 ? Possibility{e.negate, !e.negate} : Possibility{true, true};
            case CompiledExpr::Op::TypeMatch:
            case CompiledExpr::Op::FootprintMatch:
            case CompiledExpr::Op::IsPlated:
            case CompiledExpr::Op::PadTypeMatch:
            case CompiledExpr::Op::FabPropMatch:
                return {true, true};
        }
        return {true, true};
    }

    static bool expr_has_net_pair_dep(const CompiledExpr& e) {
        if (e.op == CompiledExpr::Op::PairSameDiffPair) return true;
        if (e.op == CompiledExpr::Op::AttrCompareAttr) {
            auto same_pair = [&](DruAttr a, DruAttr b) {
                return (e.lhs_attr == a && e.rhs_attr == b) || (e.lhs_attr == b && e.rhs_attr == a);
            };
            if (same_pair(DruAttr::ANetName, DruAttr::BNetName) ||
                same_pair(DruAttr::ANetClass, DruAttr::BNetClass)) {
                return true;
            }
        }
        if (e.left && expr_has_net_pair_dep(*e.left)) return true;
        for (const auto& ch : e.children) {
            if (expr_has_net_pair_dep(*ch)) return true;
        }
        return false;
    }

    Possibility rule_possible(const CompiledRule& r, const EvalEnv& env,
                              bool allow_swapped_ab, bool unknown_geom, bool unknown_b) const {
        if (!rule_layer_matches(r, env)) return {false, true};
        Possibility p1 = expr_possible(*r.expr, env, unknown_geom, false, unknown_b);
        if (!allow_swapped_ab) return p1;
        EvalEnv swapped = env;
        if (!swapped.point_b_um && !swapped.segment_b_um) {
            swapped.point_b_um = swapped.point_a_um;
            swapped.segment_b_um = swapped.segment_a_um;
        }
        std::swap(swapped.net_a, swapped.net_b);
        std::swap(swapped.layer_a, swapped.layer_b);
        std::swap(swapped.layer_mask_a, swapped.layer_mask_b);
        std::swap(swapped.type_a, swapped.type_b);
        std::swap(swapped.fp_a, swapped.fp_b);
        std::swap(swapped.pad_uuid_a, swapped.pad_uuid_b);
        std::swap(swapped.point_a_um, swapped.point_b_um);
        std::swap(swapped.segment_a_um, swapped.segment_b_um);
        Possibility p2 = expr_possible(*r.expr, swapped, unknown_geom, unknown_b, false);
        return {p1.can_be_true || p2.can_be_true, p1.can_be_false && p2.can_be_false};
    }

    bool rule_matches(const CompiledRule& r, const EvalEnv& env, bool allow_swapped_ab) const {
        if (!rule_layer_matches(r, env)) return false;
        if (r.requires_area_overlap && !env.pad_b) {
            const bool a_hits = geom_hits_bbox(env.point_a_um, env.segment_a_um, r.required_area_bbox,
                                               env.geom_expand_a_um);
            const bool b_hits = (env.point_b_um || env.segment_b_um)
                                    ? geom_hits_bbox(env.point_b_um, env.segment_b_um, r.required_area_bbox,
                                                     env.geom_expand_b_um)
                                    : a_hits;
            if (!a_hits && !b_hits) return false;
        }
        if (eval_expr(*r.expr, env) == Tri::True) return true;
        if (allow_swapped_ab) {
            EvalEnv swapped = env;
            // Materialize B's documented fallback to A's geometry before swapping so
            // single-sided area rules remain symmetric when B's geometry is omitted.
            if (!swapped.point_b_um && !swapped.segment_b_um) {
                swapped.point_b_um = swapped.point_a_um;
                swapped.segment_b_um = swapped.segment_a_um;
                swapped.geom_expand_b_um = swapped.geom_expand_a_um;
            }
            std::swap(swapped.net_a, swapped.net_b);
            std::swap(swapped.layer_a, swapped.layer_b);
            std::swap(swapped.layer_mask_a, swapped.layer_mask_b);
            std::swap(swapped.type_a, swapped.type_b);
            std::swap(swapped.fp_a, swapped.fp_b);
            std::swap(swapped.pad_uuid_a, swapped.pad_uuid_b);
            std::swap(swapped.point_a_um, swapped.point_b_um);
            std::swap(swapped.segment_a_um, swapped.segment_b_um);
            std::swap(swapped.geom_expand_a_um, swapped.geom_expand_b_um);
            std::swap(swapped.pad_a, swapped.pad_b);
            if (eval_expr(*r.expr, swapped) == Tri::True) return true;
        }
        return false;
    }

    // -----------------------------------------------------------------------
    // Base (non-area) rule resolvers used to populate pre-compiled tables
    // -----------------------------------------------------------------------
    void record_base(RuleExplanation* trace, const ResolvedScalarRule& out) const {
        if (!trace) return;
        const auto file = out.source_kind == RuleSourceKind::Default ? "" : source_stem + ".kicad_pro";
        trace->candidates.push_back({out.source_name, file, source_line(out.source_name), 0, 0,
                                     "overridden", out.min_um, out.opt_um, out.max_um});
    }

    ResolvedScalarRule compute_pre_custom_width(int net_idx, int layer_idx,
                                                RuleExplanation* trace = nullptr) const {
        const double board_min = board_rules.min_track_width_um.value_or(0.0);
        ResolvedScalarRule out;
        if (board_min > 0.0) {
            out.effective_um = board_min;
            out.min_um = board_min;
            out.source_kind = RuleSourceKind::BoardMinimum;
            out.source_name = "board_rules.min_track_width";
        } else if (fallback_width_um > 0.0) {
            out.effective_um = fallback_width_um;
            out.min_um = fallback_width_um;
            out.source_kind = RuleSourceKind::Default;
            out.source_name = "default_track_width";
        }

        if (!out.source_name.empty()) record_base(trace, out);
        if (net_idx >= 0 && net_idx < static_cast<int>(net_classes.size())) {
            bool found_nc = false;
            for (const auto& cname : net_classes[static_cast<std::size_t>(net_idx)]) {
                const auto* nc = find_net_class(cname);
                if (nc && nc->track_width_um && *nc->track_width_um > 0.0) {
                    out.opt_um = *nc->track_width_um;
                    out.effective_um = std::max(*nc->track_width_um, board_min);
                    out.source_kind = RuleSourceKind::NetClass;
                    out.source_name = "net_class:" + cname;
                    record_base(trace, out);
                    found_nc = true;
                    break;
                }
            }
            if (!found_nc) {
                if (const auto* def_nc = find_net_class("Default");
                    def_nc && def_nc->track_width_um && *def_nc->track_width_um > 0.0) {
                    out.opt_um = *def_nc->track_width_um;
                    out.effective_um = std::max(*def_nc->track_width_um, board_min);
                    out.source_kind = RuleSourceKind::NetClass;
                    out.source_name = "net_class:Default";
                    record_base(trace, out);
                }
            }
        }

        const std::string& nname = (net_idx >= 0 && net_idx < static_cast<int>(nets.size()))
                                       ? nets[static_cast<std::size_t>(net_idx)]
                                       : kEmptyString;
        for (const auto& lc : layer_constraints) {
            const std::uint64_t lmask = match_layer_mask(lc.layer_pattern);
            if (layer_idx >= 0) {
                if ((lmask & (std::uint64_t{1} << layer_idx)) == 0) continue;
            } else if (lmask != all_layers_mask) {
                continue;
            }
            if (!lc.net_pattern.empty() && !glob_match(lc.net_pattern, nname)) continue;
            if (!lc.net_class_pattern.empty() && !net_has_class(net_idx, lc.net_class_pattern)) continue;
            if (lc.opt_width_um || lc.min_width_um || lc.max_width_um) {
                DruConstraint tmp;
                tmp.min_um = lc.min_width_um;
                tmp.opt_um = lc.opt_width_um;
                tmp.max_um = lc.max_width_um;
                apply_scalar_bounds(out, tmp, board_min, true,
                                    lc.name.empty() ? ("layer:" + lc.layer_pattern) : lc.name, 0);
                out.source_kind = RuleSourceKind::LayerConstraint;
                record_base(trace, out);
            }
        }
        enforce_board_min_floor(out, board_min);
        return out;
    }

    ResolvedScalarRule compute_base_width(int net_idx, int layer_idx,
                                          RuleExplanation* trace = nullptr) const {
        const double board_min = board_rules.min_track_width_um.value_or(0.0);
        ResolvedScalarRule out = compute_pre_custom_width(net_idx, layer_idx, trace);
        if (trace) return out;  // Custom rules are traced below with the actual geometry.
        EvalEnv env;
        env.net_a = net_idx;
        env.layer_a = layer_idx;
        env.layer_b = layer_idx;
        env.type_a = DruItemType::Track;
        for (const auto& r : compiled_rules) {
            if (r.uses_area || r.uses_b) continue;
            const DruConstraint* matched_c = nullptr;
            for (const auto& c : r.raw.constraints) {
                if (c.kind == "track_width") {
                    matched_c = &c;
                    break;
                }
            }
            if (!matched_c) continue;
            if (!rule_matches(r, env, false)) continue;
            apply_scalar_bounds(out, *matched_c, board_min, true, r.raw.name, r.raw.priority);
            break;
        }
        enforce_board_min_floor(out, board_min);
        return out;
    }

    ResolvedScalarRule compute_base_single_clearance(int net_idx, int layer_idx,
                                                      RuleExplanation* trace = nullptr) const {
        const double board_min = board_rules.min_clearance_um.value_or(0.0);
        ResolvedScalarRule out;
        if (board_min > 0.0) {
            out.effective_um = board_min;
            out.min_um = board_min;
            out.source_kind = RuleSourceKind::BoardMinimum;
            out.source_name = "board_rules.min_clearance";
        } else if (fallback_clearance_um > 0.0) {
            out.effective_um = fallback_clearance_um;
            out.min_um = fallback_clearance_um;
            out.source_kind = RuleSourceKind::Default;
            out.source_name = "default_clearance";
        }

        if (!out.source_name.empty()) record_base(trace, out);
        if (net_idx >= 0 && net_idx < static_cast<int>(net_classes.size())) {
            bool found_nc = false;
            for (const auto& cname : net_classes[static_cast<std::size_t>(net_idx)]) {
                const auto* nc = find_net_class(cname);
                if (nc && nc->clearance_um && *nc->clearance_um > 0.0) {
                    out.min_um = std::max(*nc->clearance_um, board_min);
                    out.effective_um = *out.min_um;
                    out.source_kind = RuleSourceKind::NetClass;
                    out.source_name = "net_class:" + cname;
                    record_base(trace, out);
                    found_nc = true;
                    break;
                }
            }
            if (!found_nc) {
                if (const auto* def_nc = find_net_class("Default");
                    def_nc && def_nc->clearance_um && *def_nc->clearance_um > 0.0) {
                    out.min_um = std::max(*def_nc->clearance_um, board_min);
                    out.effective_um = *out.min_um;
                    out.source_kind = RuleSourceKind::NetClass;
                    out.source_name = "net_class:Default";
                    record_base(trace, out);
                }
            }
        }

        const std::string& nname = (net_idx >= 0 && net_idx < static_cast<int>(nets.size()))
                                       ? nets[static_cast<std::size_t>(net_idx)]
                                       : kEmptyString;
        for (const auto& lc : layer_constraints) {
            const std::uint64_t lmask = match_layer_mask(lc.layer_pattern);
            if (layer_idx >= 0) {
                if ((lmask & (std::uint64_t{1} << layer_idx)) == 0) continue;
            } else if (lmask != all_layers_mask) {
                continue;
            }
            if (!lc.net_pattern.empty() && !glob_match(lc.net_pattern, nname)) continue;
            if (!lc.net_class_pattern.empty() && !net_has_class(net_idx, lc.net_class_pattern)) continue;
            if (lc.min_clearance_um) {
                out.min_um = std::max(*lc.min_clearance_um, board_min);
                out.effective_um = *out.min_um;
                out.source_kind = RuleSourceKind::LayerConstraint;
                out.source_name = lc.name.empty() ? ("layer:" + lc.layer_pattern) : lc.name;
                record_base(trace, out);
            }
        }
        enforce_board_min_floor(out, board_min);
        return out;
    }

    ResolvedScalarRule pre_custom_hole_clearance() const {
        const double board_min = board_rules.min_hole_clearance_um.value_or(0.0);
        ResolvedScalarRule out;
        if (board_min > 0.0) {
            out.effective_um = board_min;
            out.min_um = board_min;
            out.source_kind = RuleSourceKind::BoardMinimum;
            out.source_name = "board_rules.min_hole_clearance";
        } else if (fallback_hole_clearance_um > 0.0) {
            out.effective_um = fallback_hole_clearance_um;
            out.min_um = fallback_hole_clearance_um;
            out.source_kind = RuleSourceKind::Default;
            out.source_name = "default_hole_clearance";
        } else if (board_rules.min_clearance_um && *board_rules.min_clearance_um > 0.0) {
            out.effective_um = *board_rules.min_clearance_um;
            out.min_um = *board_rules.min_clearance_um;
            out.source_kind = RuleSourceKind::BoardMinimum;
            out.source_name = "board_rules.min_clearance";
        }
        return out;
    }

    ResolvedScalarRule compute_base_hole_clearance(int net_idx, int layer_idx) const {
        const double board_min = board_rules.min_hole_clearance_um.value_or(0.0);
        ResolvedScalarRule out = pre_custom_hole_clearance();

        EvalEnv env;
        env.net_a = net_idx;
        env.layer_a = layer_idx;
        env.layer_b = layer_idx;
        env.type_a = DruItemType::Track;
        env.type_b = DruItemType::Hole;
        for (const auto& r : compiled_rules) {
            if (r.uses_area) continue;
            const DruConstraint* matched_c = nullptr;
            for (const auto& c : r.raw.constraints) {
                if (c.kind == "hole_clearance") {
                    matched_c = &c;
                    break;
                }
            }
            if (!matched_c) continue;
            if (!rule_matches(r, env, true)) continue;
            apply_scalar_bounds(out, *matched_c, board_min, false, r.raw.name, r.raw.priority);
            break;
        }
        enforce_board_min_floor(out, board_min);
        return out;
    }

    // Does the result of `e` depend only on the nets of the two holes? A type term is permitted if a via
    // and a pad give the same result, because each distance that the router checks has a via on one side.
    bool compares_only_nets(const CompiledExpr& e) const {
        auto permitted = [](auto&& self, const CompiledExpr& x) -> bool {
            switch (x.op) {
                case CompiledExpr::Op::ConstTrue:
                case CompiledExpr::Op::ConstFalse: return true;
                case CompiledExpr::Op::TypeMatch:
                    return x.pattern == "*" || !glob_match(to_lower_ascii(x.pattern), "hole");  // not a type of KiCad
                case CompiledExpr::Op::AttrCompareAttr:
                    return compares_two_nets(x) || (x.lhs_attr == DruAttr::AType && x.rhs_attr == DruAttr::BType) ||
                           (x.lhs_attr == DruAttr::BType && x.rhs_attr == DruAttr::AType);
                case CompiledExpr::Op::Not: return self(self, *x.left);
                case CompiledExpr::Op::And:
                case CompiledExpr::Op::Or:
                    return std::all_of(x.children.begin(), x.children.end(), [&](const auto& c) { return self(self, *c); });
                default: return false;
            }
        };
        if (!compares_two_nets(e) || !permitted(permitted, e)) return false;
        auto matches = [&](DruItemType other, bool same_net) {
            EvalEnv env;
            env.same_net = same_net;
            env.type_a = DruItemType::Via;
            env.type_b = other;
            if (eval_expr(e, env) == Tri::True) return true;
            std::swap(env.type_a, env.type_b);
            return eval_expr(e, env) == Tri::True;
        };
        return matches(DruItemType::Via, true) == matches(DruItemType::Pad, true) &&
               matches(DruItemType::Via, false) == matches(DruItemType::Pad, false);
    }

    static bool only_hole_geometry(const CompiledExpr& e) {
        using Op = CompiledExpr::Op;
        switch (e.op) {
            case Op::ConstTrue:
            case Op::ConstFalse:
            case Op::AreaInside:
            case Op::AreaEnclosed:
            case Op::AreaIntersects: return true;
            case Op::Not: return only_hole_geometry(*e.left);
            case Op::And:
            case Op::Or:
                return std::all_of(e.children.begin(), e.children.end(), [](const auto& c) { return only_hole_geometry(*c); });
            default: return false;
        }
    }

    static void set_hole_items(EvalEnv& env, const CompiledRule& r, std::optional<bool> same_net) {
        env.same_net = same_net;
        env.type_a = env.type_b = r.uses_area ? DruItemType::Hole : DruItemType::Via;
    }

    ResolvedScalarRule compute_base_hole_to_hole(int layer_idx, std::optional<bool> same_net) const {
        const double board_min = board_rules.min_hole_to_hole_um.value_or(0.0);
        ResolvedScalarRule out;
        if (board_min > 0.0) {
            out.effective_um = board_min;
            out.min_um = board_min;
            out.source_kind = RuleSourceKind::BoardMinimum;
            out.source_name = "board_rules.min_hole_to_hole";
        } else if (fallback_hole_to_hole_um > 0.0) {
            out.effective_um = fallback_hole_to_hole_um;
            out.min_um = fallback_hole_to_hole_um;
            out.source_kind = RuleSourceKind::Default;
            out.source_name = "default_hole_to_hole";
        }

        EvalEnv env;
        env.layer_a = layer_idx;
        env.layer_b = layer_idx;
        for (const auto& r : compiled_rules) {
            if (r.uses_area || !r.hole_pair) continue;
            const DruConstraint* matched_c = nullptr;
            for (const auto& c : r.raw.constraints) {
                if (c.kind == "hole_to_hole") {
                    matched_c = &c;
                    break;
                }
            }
            if (!matched_c) continue;
            set_hole_items(env, r, same_net);
            if (!rule_matches(r, env, true)) continue;
            apply_scalar_bounds(out, *matched_c, board_min, false, r.raw.name, r.raw.priority);
            break;
        }
        enforce_board_min_floor(out, board_min);
        return out;
    }

    KeepAwayQuery lookup_keep_away(int net_a, int net_b) const {
        if (net_a < 0 || net_b < 0 || net_a == net_b || num_keep_away_groups == 0) return {};
        if (net_a >= static_cast<int>(keep_away_group.size()) ||
            net_b >= static_cast<int>(keep_away_group.size())) {
            return {};
        }
        const int ga = keep_away_group[static_cast<std::size_t>(net_a)];
        const int gb = keep_away_group[static_cast<std::size_t>(net_b)];
        if (ga < 0 || gb < 0) return {};
        return keep_away_matrix[static_cast<std::size_t>(ga) * static_cast<std::size_t>(num_keep_away_groups) +
                                static_cast<std::size_t>(gb)];
    }

    static const DruConstraint* clearance_min(const CompiledRule& r) {
        for (const auto& c : r.raw.constraints)
            if (c.kind == "clearance" && c.min_um) return &c;
        return nullptr;
    }

    void prepare_clearances(bool enable) {
        std::vector<std::size_t> fixed;
        for (std::size_t i = 0; i < compiled_rules.size(); ++i) {
            auto& r = compiled_rules[i];
            if (!clearance_min(r)) continue;
            r.static_clearance = class_and_layer_only(*r.expr);
            (r.static_clearance ? fixed : dynamic_clearances).push_back(i);
            if (r.uses_area) ++clearance_info.area_rules;
        }
        clearance_info.static_rules = fixed.size();
        clearance_info.dynamic_rules = dynamic_clearances.size();
        if (!enable || fixed.empty() || layers.empty()) return;

        // Use the full class membership. Netless is distinct even from Default: class
        // comparisons with a missing net yield Unknown. Bound both memory and compile work.
        std::map<std::vector<std::string>, std::size_t> groups;
        std::vector<int> representatives{-1};
        for (std::size_t n = 0; n < nets.size(); ++n) {
            const auto [it, inserted] = groups.emplace(net_classes[n], representatives.size());
            if (inserted) representatives.push_back(static_cast<int>(n));
            class_group.push_back(it->second);
        }
        group_count = representatives.size();
        constexpr std::size_t max_tests = 4'000'000;
        if (group_count > max_tests / group_count / layers.size() / fixed.size()) return;

        static_winner.reserve(group_count * group_count * layers.size());
        EvalEnv env;
        env.nets_known = true;
        for (int a : representatives) {
            env.net_a = a;
            for (int b : representatives) {
                env.net_b = b;
                for (int layer = 0; layer < static_cast<int>(layers.size()); ++layer) {
                    env.layer_a = env.layer_b = layer;
                    std::size_t winner = compiled_rules.size();
                    for (auto i : fixed) {
                        ++clearance_info.precompute_tests;
                        if (rule_matches(compiled_rules[i], env, true)) {
                            winner = i;
                            break;
                        }
                    }
                    static_winner.push_back(winner);
                }
            }
        }
        clearance_info.cells = static_winner.size();
    }

    const CompiledRule* match_clearance(const EvalEnv& env, bool has_b, DruClearanceMetrics* counts) const {
        auto matches = [&](const CompiledRule& r) {
            if (counts) {
                (r.static_clearance ? counts->static_tests : counts->dynamic_tests)
                    .fetch_add(1, std::memory_order_relaxed);
                if (r.uses_area) counts->area_tests.fetch_add(1, std::memory_order_relaxed);
            }
            return rule_matches(r, env, has_b);
        };
        if (!static_winner.empty() && has_b && !env.layer_mask_a && !env.layer_mask_b &&
            env.layer_a >= 0 && static_cast<std::size_t>(env.layer_a) < layers.size()) {
            if (counts) counts->table_lookups.fetch_add(1, std::memory_order_relaxed);
            auto group = [&](int n) -> std::size_t {
                return n >= 0 && static_cast<std::size_t>(n) < class_group.size()
                           ? class_group[static_cast<std::size_t>(n)] : 0;
            };
            const auto pair = group(env.net_a) * group_count + group(env.net_b);
            const auto winner = static_winner[pair * layers.size() + static_cast<std::size_t>(env.layer_a)];
            // Earlier dynamic rules can supersede the first static match, later ones cannot.
            for (auto i : dynamic_clearances) {
                if (i >= winner) break;
                if (matches(compiled_rules[i])) return &compiled_rules[i];
            }
            return winner < compiled_rules.size() ? &compiled_rules[winner] : nullptr;
        }
        for (const auto& r : compiled_rules) {
            if (!has_b && r.uses_b) continue;
            if (clearance_min(r) && matches(r)) return &r;
        }
        return nullptr;
    }

    void trace_custom(RuleExplanation& trace, const EvalEnv& env, bool pair) const {
        const auto& effective = trace.effective;
        bool need_winner = effective.source_kind == RuleSourceKind::CustomDruRule;
        for (const auto& r : compiled_rules) {
            const DruConstraint* limit = nullptr;
            if (trace.constraint == "clearance") {
                limit = clearance_min(r);
            } else {
                for (const auto& c : r.raw.constraints) if (c.kind == trace.constraint) {
                    limit = &c;
                    break;
                }
            }
            if (!limit) continue;
            const auto& raw = r.raw;
            RuleCandidate candidate{raw.name, raw.source_file, raw.source_line, raw.priority, raw.source_order,
                                    "not_matched", limit->min_um, limit->opt_um, limit->max_um,
                                    raw.condition, raw.layer_filter};
            if (!pair && r.uses_b) {
                candidate.status = "requires_pair";
            } else if (rule_matches(r, env, pair)) {
                // Names need not be unique. Only the first match in compiled order can win.
                candidate.status = need_winner ? "winner" : "overridden";
                need_winner = false;
            }
            trace.candidates.push_back(std::move(candidate));
        }
    }

    ResolvedScalarRule resolve_clearance_impl(const ClearanceQuery& q, bool apply_local_overrides,
                                               DruClearanceMetrics* counts = nullptr) const {
        const double board_min = board_rules.min_clearance_um.value_or(0.0);

        // 1. Base clearance from pre-compiled O(1) table (BoardMinimum -> NetClass -> LayerConstraint).
        const ResolvedScalarRule& base_a = base_clearance_table[table_idx(q.net_a, q.layer_idx)];
        const ResolvedScalarRule& base_b = base_clearance_table[table_idx(q.net_b, q.layer_idx)];
        const ResolvedScalarRule& base = (base_b.effective_um > base_a.effective_um + kEpsUm) ? base_b : base_a;

        // 2. Pad / footprint local clearance overrides (highest precedence ahead of custom rules,
        //    while still enforcing board minimum and hard keep-away floors).
        std::optional<double> pad_ov_um;
        RuleSourceKind pad_ov_kind = RuleSourceKind::PadOverride;
        std::string pad_ov_name;
        if (apply_local_overrides) {
            auto check_pad_side = [&](const std::string& puuid, const std::string& fpref, DruItemType t) {
                if (puuid.empty() && fpref.empty() && t != DruItemType::Pad && t != DruItemType::PTH &&
                    t != DruItemType::NPTH) {
                    return;
                }
                if (auto ov = lookup_pad_override(puuid, fpref)) {
                    if (!pad_ov_um || ov->first > *pad_ov_um + kEpsUm) {
                        pad_ov_um = ov->first;
                        pad_ov_kind = ov->second.first;
                        pad_ov_name = ov->second.second;
                    }
                }
            };
            check_pad_side(q.pad_uuid_a, q.footprint_ref_a, q.type_a);
            check_pad_side(q.pad_uuid_b, q.footprint_ref_b, q.type_b);
        }

        ResolvedScalarRule res = base;
        if (pad_ov_um) {
            res.effective_um = *pad_ov_um;
            res.min_um = *pad_ov_um;
            res.opt_um = std::nullopt;
            res.max_um = std::nullopt;
            res.source_kind = pad_ov_kind;
            res.source_name = pad_ov_name;
            res.rule_priority = 0;
            enforce_board_min_floor(res, board_min);
        } else {
            // 3. Evaluate matching .kicad_dru custom rules (priority DESC, source_order DESC),
            //    testing BOTH (A, B) and (B, A) orientations for full symmetry when item B is present.
            const bool has_b_item = !q.single_net;
            const EvalEnv env = environment(q);
            if (const auto* r = match_clearance(env, has_b_item, counts))
                apply_scalar_bounds(res, *clearance_min(*r), board_min, false, r->raw.name, r->raw.priority);
            enforce_board_min_floor(res, board_min);
        }

        // 4. Enforce symmetric hard --keep-away minimum clearance between net groups.
        const KeepAwayQuery ka = lookup_keep_away(q.net_a, q.net_b);
        if (ka.hard_clearance_um > res.effective_um + kEpsUm) {
            res.effective_um = ka.hard_clearance_um;
            res.min_um = std::max(res.min_um.value_or(0.0), ka.hard_clearance_um);
            res.source_kind = RuleSourceKind::KeepAwayHard;
            res.source_name = "keep_away:" + std::to_string(ka.hard_rule_index);
        }
        if (ka.hard_clearance_um > 0.0) {
            if (res.min_um && *res.min_um < ka.hard_clearance_um - kEpsUm) {
                res.min_um = ka.hard_clearance_um;
            }
            if (res.max_um && *res.max_um < std::max(res.effective_um, ka.hard_clearance_um) - kEpsUm) {
                res.conflict = true;
                if (res.conflict_reason.empty()) {
                    res.conflict_reason = "maximum (" + format_clean_double(*res.max_um, 1) +
                                          " um) is below hard keep-away floor (" +
                                          format_clean_double(ka.hard_clearance_um, 1) + " um)";
                }
            }
        }

        return res;
    }

    std::optional<std::pair<double, std::pair<RuleSourceKind, std::string>>> lookup_pad_override(
        const std::string& pad_uuid, const std::string& fp_ref) const {
        if (!pad_uuid.empty()) {
            auto it = pad_clearance_by_uuid.find(pad_uuid);
            if (it != pad_clearance_by_uuid.end()) {
                return std::make_pair(it->second,
                                      std::make_pair(RuleSourceKind::PadOverride, "pad_uuid:" + pad_uuid));
            }
        }
        if (!fp_ref.empty()) {
            auto it = fp_clearance_by_ref.find(fp_ref);
            if (it != fp_clearance_by_ref.end()) {
                return std::make_pair(it->second,
                                      std::make_pair(RuleSourceKind::FootprintOverride, "footprint:" + fp_ref));
            }
        }
        return std::nullopt;
    }
};

std::optional<bool> DruRuleEngine::pair_track_matches(const KiCadPcb& pcb, const KiCadDesignRules& rules,
                                                      const KiCadDruRule& rule, const DiffPairIntent& pair,
                                                      const KiCadSegment& track) {
    // Reuse the condition compiler without the routing tables or a second item.
    Impl d;
    d.layers = pcb.copper_layer_names();
    const auto layer = std::find(d.layers.begin(), d.layers.end(), track.layer);
    if (layer == d.layers.end() || d.layers.size() > 64) return std::nullopt;
    EvalEnv env;
    env.layer_a = static_cast<int>(layer - d.layers.begin());
    env.layer_mask_a = std::uint64_t{1} << env.layer_a;
    for (std::size_t i = 0; i < d.layers.size(); ++i) {
        if (const auto* l = pcb.find_layer(d.layers[i]); l && !l->user_name.empty())
            d.layer_aliases.emplace_back(l->user_name, std::uint64_t{1} << i);
    }
    if (!(d.custom_layer_mask(rule.layer_filter, true) & env.layer_mask_a)) return false;
    if (rule.condition.empty()) return true;
    env.net_a = 0;
    env.nets_known = true;
    d.nets = {track.net_name};
    d.net_pair_name = {pair.name};
    d.net_is_diff_pair = {1};
    d.net_classes = {rules.net_classes_for_net(track.net_name)};
    if (d.net_classes.front().empty()) d.net_classes.front().push_back("Default");
    const auto tokens = tokenize_condition(rule.condition);
    bool area = false, second_item = false;
    Impl::ExprCompiler compiler(d, tokens, rule.name, rule.condition, area, second_item,
                                d.errors, d.non_fatal_error_count);
    const auto expr = compiler.compile();
    if (area || second_item || !d.errors.empty()) return std::nullopt;
    const auto match = d.eval_expr(*expr, env);
    if (match == Tri::Unknown) return std::nullopt;
    return match == Tri::True;
}

// ---------------------------------------------------------------------------
// Extraction helpers for KiCadPcb::root (zones, pad overrides, masks, drills)
// ---------------------------------------------------------------------------

namespace {

void parse_keepout_flags_from_node(const KiCadSExpr& zone_node, bool& is_keepout, KeepoutFlags& flags) {
    const auto* ko = zone_node.find("keepout");
    if (!ko) return;
    is_keepout = true;
    auto is_disallowed = [](const KiCadSExpr* node) -> bool {
        if (!node || node->size() < 2 || node->items[1].is_list) return false;
        const std::string v = to_lower_ascii(node->items[1].atom);
        return v == "not_allowed" || v == "no" || v == "false";
    };
    flags.disallow_tracks = is_disallowed(ko->find("tracks"));
    flags.disallow_vias = is_disallowed(ko->find("vias"));
    flags.disallow_pads = is_disallowed(ko->find("pads"));
    flags.disallow_copperpour = is_disallowed(ko->find("copperpour"));
    flags.disallow_footprints = is_disallowed(ko->find("footprints"));
}

std::vector<std::string> extract_zone_layers(const KiCadSExpr& zone_node) {
    std::vector<std::string> out;
    if (const auto* ln = zone_node.find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
        out.push_back(ln->items[1].atom);
    }
    if (const auto* lns = zone_node.find("layers")) {
        for (std::size_t i = 1; i < lns->size(); ++i) {
            if (!lns->items[i].is_list) out.push_back(lns->items[i].atom);
        }
    }
    return out;
}

std::string read_uuid(const KiCadSExpr& node) {
    if (const auto* u = node.find("uuid"); u && u->size() >= 2 && !u->items[1].is_list) return u->items[1].atom;
    if (const auto* t = node.find("tstamp"); t && t->size() >= 2 && !t->items[1].is_list) return t->items[1].atom;
    return {};
}

bool footprint_allows_soldermask_bridges(const KiCadSExpr& fp_node) {
    if (const auto* attr = fp_node.find("attr")) {
        for (std::size_t i = 1; i < attr->size(); ++i) {
            if (!attr->items[i].is_list &&
                to_lower_ascii(attr->items[i].atom) == "allow_soldermask_bridges") {
                return true;
            }
        }
    }
    if (const auto* asb = fp_node.find("allow_soldermask_bridges")) {
        if (asb->size() == 1) return true;
        if (asb->size() >= 2 && !asb->items[1].is_list) {
            const std::string v = to_lower_ascii(asb->items[1].atom);
            if (v == "yes" || v == "true") return true;
        }
    }
    return false;
}

double read_graphic_stroke_width_um(const KiCadSExpr& node) {
    if (const auto* st = node.find("stroke")) {
        if (const auto* w = st->find("width"); w && w->size() >= 2 && !w->items[1].is_list) {
            double mm = 0.0;
            if (parse_number(w->items[1].atom, mm) && mm > 0.0) return mm * 1000.0;
        }
    }
    if (const auto* w = node.find("width"); w && w->size() >= 2 && !w->items[1].is_list) {
        double mm = 0.0;
        if (parse_number(w->items[1].atom, mm) && mm > 0.0) return mm * 1000.0;
    }
    return 0.0;
}

bool read_graphic_filled(const KiCadSExpr& node, bool default_filled) {
    const auto* f = node.find("fill");
    if (!f || f->size() < 2 || f->items[1].is_list) return default_filled;
    const std::string v = to_lower_ascii(f->items[1].atom);
    if (v == "yes" || v == "solid" || v == "true") return true;
    if (v == "no" || v == "none" || v == "false") return false;
    return default_filled;
}

// Tessellate a 3-point KiCad arc (start, mid, end) into conservative chord capsules.
// Each chord is inflated by its exact arc sagitta r * (1 - cos(dtheta / 2)) so every point
// on the true circular arc is covered and the approximation can never accept an intrusion.
void append_arc_capsules(Vec2 p0, Vec2 pm, Vec2 p1, double half_sw, std::vector<Shape>& out) {
    const double ax = p0.x, ay = p0.y;
    const double bx = pm.x, by = pm.y;
    const double cx = p1.x, cy = p1.y;
    const double det = 2.0 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by));
    if (std::abs(det) < 1e-6) {
        out.push_back(Shape::capsule(p0, p1, half_sw));
        return;
    }
    const double a2 = ax * ax + ay * ay;
    const double b2 = bx * bx + by * by;
    const double c2 = cx * cx + cy * cy;
    const Vec2 center{(a2 * (by - cy) + b2 * (cy - ay) + c2 * (ay - by)) / det,
                      (a2 * (cx - bx) + b2 * (ax - cx) + c2 * (bx - ax)) / det};
    const double r = norm(p0 - center);
    if (r <= 1e-6) {
        out.push_back(Shape::capsule(p0, p1, half_sw));
        return;
    }
    const double a0 = std::atan2(p0.y - center.y, p0.x - center.x);
    const double am = std::atan2(pm.y - center.y, pm.x - center.x);
    const double a1 = std::atan2(p1.y - center.y, p1.x - center.x);
    auto wrap_pos = [](double d) {
        double w = std::fmod(d, 2.0 * kPi);
        if (w < 0.0) w += 2.0 * kPi;
        return w;
    };
    const double dm_ccw = wrap_pos(am - a0);
    const double d1_ccw = wrap_pos(a1 - a0);
    const double sweep = (dm_ccw <= d1_ccw) ? d1_ccw : -(2.0 * kPi - d1_ccw);
    const double target_sag = 0.5;
    const double max_step = (r > target_sag) ? (2.0 * std::acos(std::clamp(1.0 - target_sag / r, -1.0, 1.0))) : 0.25;
    const int segs = std::clamp(static_cast<int>(std::ceil(std::abs(sweep) / std::max(0.005, max_step))), 4, 512);
    const double dtheta = std::abs(sweep) / static_cast<double>(segs);
    const double sagitta = r * (1.0 - std::cos(0.5 * dtheta));
    const double eff_r = half_sw + sagitta;
    Vec2 prev = p0;
    for (int s = 1; s <= segs; ++s) {
        const double ang = a0 + sweep * (static_cast<double>(s) / static_cast<double>(segs));
        const Vec2 cur = (s == segs) ? p1 : Vec2{center.x + r * std::cos(ang), center.y + r * std::sin(ang)};
        out.push_back(Shape::capsule(prev, cur, eff_r));
        prev = cur;
    }
}

std::vector<Shape> extract_graphic_shapes_um(const KiCadSExpr& node, bool is_fp_local,
                                             Vec2 fp_pos_um, double fp_rot_deg) {
    std::vector<Shape> out;
    const std::string& h = node.head();
    const double half_sw = read_graphic_stroke_width_um(node) * 0.5;
    auto xform = [&](Vec2 p) -> Vec2 {
        return is_fp_local ? (fp_pos_um + kicad_rotate_point(p, fp_rot_deg)) : p;
    };

    if (h == "gr_line" || h == "fp_line") {
        const auto* st = node.find("start");
        const auto* en = node.find("end");
        if (!st || !en || st->size() < 3 || en->size() < 3) return out;
        out.push_back(Shape::capsule(xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0}),
                                     xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}), half_sw));
        return out;
    }
    if (h == "gr_arc" || h == "fp_arc") {
        const auto* st = node.find("start");
        const auto* md = node.find("mid");
        const auto* en = node.find("end");
        if (!st || !md || !en || st->size() < 3 || md->size() < 3 || en->size() < 3) return out;
        append_arc_capsules(xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0}),
                            xform({md->number_at(1) * 1000.0, md->number_at(2) * 1000.0}),
                            xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}), half_sw, out);
        return out;
    }
    if (h == "gr_poly" || h == "fp_poly") {
        const auto* pts = node.find("pts");
        if (!pts) return out;
        std::vector<Vec2> poly;
        for (std::size_t i = 1; i < pts->size(); ++i) {
            const auto& pt = pts->items[i];
            if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                poly.push_back(xform({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0}));
            }
        }
        if (poly.size() < 3) return out;
        const bool filled = read_graphic_filled(node, /*default_filled=*/true);
        if (filled) out.push_back(Shape::polygon(poly));
        if (!filled || half_sw > kZeroGap) {
            const std::size_t n = poly.size();
            for (std::size_t i = 0; i < n; ++i) {
                out.push_back(Shape::capsule(poly[i], poly[(i + 1) % n], half_sw));
            }
        }
        return out;
    }
    if (h == "gr_rect" || h == "fp_rect") {
        const auto* st = node.find("start");
        const auto* en = node.find("end");
        if (!st || !en || st->size() < 3 || en->size() < 3) return out;
        const Vec2 p0{st->number_at(1) * 1000.0, st->number_at(2) * 1000.0};
        const Vec2 p1{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
        std::vector<Vec2> corners = {
            xform({p0.x, p0.y}), xform({p1.x, p0.y}), xform({p1.x, p1.y}), xform({p0.x, p1.y}),
        };
        const bool filled = read_graphic_filled(node, /*default_filled=*/false);
        if (filled) out.push_back(Shape::polygon(corners));
        if (!filled || half_sw > kZeroGap) {
            for (std::size_t i = 0; i < 4; ++i) {
                out.push_back(Shape::capsule(corners[i], corners[(i + 1) % 4], half_sw));
            }
        }
        return out;
    }
    if (h == "gr_circle" || h == "fp_circle") {
        const auto* ct = node.find("center");
        const auto* en = node.find("end");
        if (!ct || !en || ct->size() < 3 || en->size() < 3) return out;
        const Vec2 c{ct->number_at(1) * 1000.0, ct->number_at(2) * 1000.0};
        const Vec2 e{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
        const Vec2 wc = xform(c);
        const double r = norm(e - c);
        const bool filled = read_graphic_filled(node, /*default_filled=*/false);
        Shape s = Shape::circle(wc, r + half_sw);
        if (!filled && r > half_sw + kZeroGap) {
            s.holes.push_back(Shape::circle(wc, r - half_sw));
        }
        out.push_back(std::move(s));
        return out;
    }
    return out;
}

struct ParsedPadDrill {
    Vec2 size_um;
    bool is_oval = false;
    double rotation_deg = 0.0;
};

ParsedPadDrill parse_pad_drill_node(const KiCadSExpr* padn) {
    ParsedPadDrill res;
    if (!padn) return res;
    if (const auto* at = padn->find("at"); at && at->size() >= 4 && !at->items[3].is_list) {
        double rot = 0.0;
        if (parse_number(at->items[3].atom, rot)) res.rotation_deg = rot;
    }
    const auto* dr = padn->find("drill");
    if (!dr || dr->size() < 2) return res;
    std::vector<double> nums;
    bool oval_kw = false;
    for (std::size_t k = 1; k < dr->size(); ++k) {
        // KiCad `(drill ... (offset ox oy))` shifts the pad copper shape, not the drill hole;
        // `KiCadPad::copper_shape_world()` applies the copper offset while the drill stays at `(at ...)`.
        if (dr->items[k].is_list) continue;
        if (to_lower_ascii(dr->items[k].atom) == "oval") {
            oval_kw = true;
            continue;
        }
        double v = 0.0;
        if (parse_number(dr->items[k].atom, v)) nums.push_back(v * 1000.0);
    }
    if (nums.size() >= 2) {
        res.size_um = {nums[0], nums[1]};
        res.is_oval = oval_kw || (std::abs(nums[0] - nums[1]) > kZeroGap);
    } else if (nums.size() == 1) {
        res.size_um = {nums[0], nums[0]};
        res.is_oval = false;
    }
    return res;
}

Shape build_drill_shape(Vec2 pad_pos_um, const ParsedPadDrill& dr) {
    const double hx = std::max(0.0, dr.size_um.x * 0.5);
    const double hy = std::max(0.0, dr.size_um.y * 0.5);
    if (!dr.is_oval || std::abs(hx - hy) <= kZeroGap) {
        return Shape::circle(pad_pos_um, std::max(hx, hy));
    }
    const double r = std::min(hx, hy);
    const double half_span = std::max(hx, hy) - r;
    const Vec2 axis = (hx >= hy) ? Vec2{half_span, 0.0} : Vec2{0.0, half_span};
    const Vec2 d = kicad_rotate_point(axis, dr.rotation_deg);
    return Shape::capsule(pad_pos_um - d, pad_pos_um + d, r);
}

double dist_point_shapes(Vec2 p, const std::vector<Shape>& shapes) {
    double best = 1e300;
    for (const auto& s : shapes) {
        best = std::min(best, dist_point_shape(p, s));
    }
    return best;
}

double dist_shape_shapes(const Shape& a, const std::vector<Shape>& shapes) {
    double best = 1e300;
    for (const auto& s : shapes) {
        best = std::min(best, dist_shape_shape(a, s));
    }
    return best;
}

Box shapes_bbox(const std::vector<Shape>& shapes) {
    Box bb;
    for (const auto& s : shapes) bb.add(s.bbox());
    return bb;
}

const KiCadSExpr* find_pad_ast_node(const KiCadPcb& pcb, const KiCadPad& pad) {
    if (!pcb.root.is_list) return nullptr;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference != pad.footprint_ref) continue;
        if (fp.top_level_index == 0 || fp.top_level_index >= pcb.root.size()) continue;
        const auto pad_nodes = pcb.root.items[fp.top_level_index].find_all("pad");
        for (std::size_t pi = 0; pi < fp.pads.size() && pi < pad_nodes.size(); ++pi) {
            const auto& cand = fp.pads[pi];
            if (&cand == &pad) return pad_nodes[pi];
            if (cand.pad_number == pad.pad_number && (pad.uuid.empty() || cand.uuid == pad.uuid)) {
                return pad_nodes[pi];
            }
        }
    }
    return nullptr;
}

std::vector<std::string> pad_effective_copper_layers(const KiCadPcb& pcb, const KiCadPad& pad) {
    if (pad.pad_type == "thru_hole") {
        auto board_cu = pcb.copper_layer_names();
        if (!board_cu.empty()) return board_cu;
    }
    return pad.copper_layers;
}

bool pad_is_on_copper_layer(const KiCadPcb& pcb, const KiCadPad& pad, std::string_view layer) {
    if (pad.pad_type == "thru_hole") {
        const auto board_cu = pcb.copper_layer_names();
        if (!board_cu.empty()) {
            return std::find(board_cu.begin(), board_cu.end(), layer) != board_cu.end();
        }
    }
    return pad.on_layer(layer);
}

// Extract exact board-frame copper geometry for a KiCad pad (circle, oval, rect, roundrect,
// trapezoid, custom). Explicitly refuses unsupported pad shapes or modifiers (padstack, chamfer,
// missing AST for trapezoid/custom, unsupported custom primitives such as gr_arc/arc points).
bool extract_exact_kelvin_pad_shapes(const KiCadPcb& pcb, const KiCadPad& pad,
                                     std::vector<Shape>& out_shapes, std::string& out_error) {
    out_shapes.clear();
    out_error.clear();

    const KiCadSExpr* pad_node = find_pad_ast_node(pcb, pad);
    if (pad_node && pad_node->find("padstack")) {
        out_error = "uses unsupported per-layer padstack";
        return false;
    }
    if (pad_node && (pad_node->find("chamfer") || pad_node->find("chamfer_ratio"))) {
        out_error = "uses unsupported chamfered pad corners";
        return false;
    }

    const Vec2 center = pad.position_um + kicad_rotate_point(pad.drill_offset_um, pad.rotation_deg);

    if (pad.pad_shape == "circle" || pad.pad_shape == "oval" || pad.pad_shape == "rect") {
        out_shapes.push_back(pad.copper_shape_world());
        return true;
    }

    if (pad.pad_shape == "roundrect") {
        double rratio = 0.25;
        if (pad.roundrect_rratio) {
            rratio = *pad.roundrect_rratio;
        } else if (pad_node) {
            if (const auto* rr = pad_node->find("roundrect_rratio"); rr && rr->size() >= 2 && !rr->items[1].is_list) {
                double parsed = 0.0;
                if (!parse_number(rr->items[1].atom, parsed)) {
                    out_error = "has invalid roundrect_rratio";
                    return false;
                }
                rratio = parsed;
            }
        }
        if (!std::isfinite(rratio) || rratio < 0.0 || rratio > 0.5) {
            out_error = "has out-of-range roundrect_rratio";
            return false;
        }
        const double r = rratio * std::min(pad.size_um.x, pad.size_um.y);
        if (r <= kZeroGap) {
            out_shapes.push_back(pad.copper_shape_world());
        } else {
            append_rounded_rect_shapes(center, pad.size_um, r, pad.rotation_deg, out_shapes);
        }
        return !out_shapes.empty();
    }

    if (pad.pad_shape == "trapezoid") {
        if (!pad_node) {
            out_error = "trapezoid pad missing AST node for rect_delta";
            return false;
        }
        double dx = 0.0;
        double dy = 0.0;
        if (const auto* rd = pad_node->find("rect_delta")) {
            if (rd->size() < 3 || rd->items[1].is_list || rd->items[2].is_list) {
                out_error = "trapezoid pad has malformed rect_delta";
                return false;
            }
            double raw_dx = 0.0, raw_dy = 0.0;
            if (!parse_number(rd->items[1].atom, raw_dx) || !parse_number(rd->items[2].atom, raw_dy)) {
                out_error = "trapezoid pad has non-numeric rect_delta";
                return false;
            }
            dx = raw_dx * 500.0;
            dy = raw_dy * 500.0;
        }
        const double hx = std::max(0.0, pad.size_um.x * 0.5);
        const double hy = std::max(0.0, pad.size_um.y * 0.5);
        if (!std::isfinite(dx) || !std::isfinite(dy) || std::abs(dx) >= hy || std::abs(dy) >= hx ||
            (dx != 0.0 && dy != 0.0)) {
            out_error = "trapezoid pad has unsupported or degenerate rect_delta";
            return false;
        }
        std::vector<Vec2> corners = {
            {-hx + dy, -hy - dx},
            {hx - dy, -hy + dx},
            {hx + dy, hy - dx},
            {-hx - dy, hy + dx},
        };
        for (Vec2& corner : corners) {
            corner = center + kicad_rotate_point(corner, pad.rotation_deg);
        }
        out_shapes.push_back(Shape::polygon(std::move(corners)));
        return true;
    }

    if (pad.pad_shape == "custom") {
        if (!pad_node) {
            out_error = "custom pad missing AST node for primitives";
            return false;
        }
        if (pad.size_um.x > 0.0 && pad.size_um.y > 0.0) {
            std::string anchor_kind = "rect";
            if (const auto* opts = pad_node->find("options")) {
                if (const auto* anc = opts->find("anchor"); anc && anc->size() >= 2 && !anc->items[1].is_list) {
                    anchor_kind = to_lower_ascii(anc->items[1].atom);
                }
            }
            if (anchor_kind == "circle") {
                const double hx = pad.size_um.x * 0.5;
                const double hy = pad.size_um.y * 0.5;
                if (std::abs(hx - hy) <= kZeroGap) {
                    out_shapes.push_back(Shape::circle(center, std::max(hx, hy)));
                } else {
                    const double r = std::min(hx, hy);
                    const double half_span = std::max(hx, hy) - r;
                    const Vec2 axis = (hx >= hy) ? Vec2{half_span, 0.0} : Vec2{0.0, half_span};
                    const Vec2 d = kicad_rotate_point(axis, pad.rotation_deg);
                    out_shapes.push_back(Shape::capsule(center - d, center + d, r));
                }
            } else if (anchor_kind == "rect") {
                out_shapes.push_back(pad.copper_shape_world());
            } else {
                out_error = "custom pad has unsupported anchor '" + anchor_kind + "'";
                return false;
            }
        }
        const KiCadSExpr* prims = pad_node->find("primitives");
        if (!prims) {
            out_error = "custom pad missing primitives";
            return false;
        }
        auto xform = [&](Vec2 p_local) -> Vec2 {
            return pad.position_um + kicad_rotate_point(p_local, pad.rotation_deg);
        };
        for (std::size_t i = 1; i < prims->size(); ++i) {
            const auto& item = prims->items[i];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            const double half_sw = read_graphic_stroke_width_um(item) * 0.5;
            if (h == "gr_poly") {
                const auto* pts_node = item.find("pts");
                if (!pts_node || pts_node->find("arc")) {
                    out_error = "custom pad gr_poly has missing points or unsupported arc segments";
                    return false;
                }
                std::vector<Vec2> poly;
                for (std::size_t k = 1; k < pts_node->size(); ++k) {
                    const auto& pt = pts_node->items[k];
                    if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                        poly.push_back(xform({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0}));
                    }
                }
                if (poly.size() < 3) {
                    out_error = "custom pad gr_poly has fewer than 3 vertices";
                    return false;
                }
                const bool filled = read_graphic_filled(item, /*default_filled=*/true);
                if (filled) out_shapes.push_back(Shape::polygon(poly));
                if (!filled || half_sw > kZeroGap) {
                    const std::size_t n = poly.size();
                    for (std::size_t e = 0; e < n; ++e) {
                        out_shapes.push_back(Shape::capsule(poly[e], poly[(e + 1) % n], half_sw));
                    }
                }
            } else if (h == "gr_rect") {
                const auto* st = item.find("start");
                const auto* en = item.find("end");
                if (!st || !en || st->size() < 3 || en->size() < 3) {
                    out_error = "custom pad gr_rect missing start/end";
                    return false;
                }
                const Vec2 p0{st->number_at(1) * 1000.0, st->number_at(2) * 1000.0};
                const Vec2 p1{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
                std::vector<Vec2> corners = {
                    xform({p0.x, p0.y}), xform({p1.x, p0.y}), xform({p1.x, p1.y}), xform({p0.x, p1.y}),
                };
                const bool filled = read_graphic_filled(item, /*default_filled=*/true);
                if (filled) out_shapes.push_back(Shape::polygon(corners));
                if (!filled || half_sw > kZeroGap) {
                    for (std::size_t e = 0; e < 4; ++e) {
                        out_shapes.push_back(Shape::capsule(corners[e], corners[(e + 1) % 4], half_sw));
                    }
                }
            } else if (h == "gr_circle") {
                const auto* ct = item.find("center");
                const auto* en = item.find("end");
                if (!ct || !en || ct->size() < 3 || en->size() < 3) {
                    out_error = "custom pad gr_circle missing center/end";
                    return false;
                }
                const Vec2 c{ct->number_at(1) * 1000.0, ct->number_at(2) * 1000.0};
                const Vec2 e{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
                const Vec2 wc = xform(c);
                const double r = norm(e - c);
                const bool filled = read_graphic_filled(item, /*default_filled=*/true);
                Shape s = Shape::circle(wc, r + half_sw);
                if (!filled && r > half_sw + kZeroGap) {
                    s.holes.push_back(Shape::circle(wc, r - half_sw));
                }
                out_shapes.push_back(std::move(s));
            } else if (h == "gr_line") {
                const auto* st = item.find("start");
                const auto* en = item.find("end");
                if (!st || !en || st->size() < 3 || en->size() < 3) {
                    out_error = "custom pad gr_line missing start/end";
                    return false;
                }
                out_shapes.push_back(Shape::capsule(
                    xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0}),
                    xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}), half_sw));
            } else {
                out_error = "custom pad contains unsupported primitive '" + h + "'";
                return false;
            }
        }
        if (out_shapes.empty()) {
            out_error = "custom pad resolved zero copper shapes";
            return false;
        }
        return true;
    }

    out_error = "has unsupported pad shape '" + pad.pad_shape + "'";
    return false;
}

struct KSeg {
    Vec2 a, b;
};

struct KArc {
    Vec2 c;
    double r = 0.0;
    double a0 = 0.0;
    double a1 = 0.0;  // CCW angular span with 0 <= a1 - a0 <= 2*pi
    bool full = false;
};

double k_wrap_from(double ang, double base) {
    constexpr double kTwoPi = 2.0 * kPi;
    double d = std::fmod(ang - base, kTwoPi);
    if (d < 0.0) d += kTwoPi;
    return base + d;
}

Vec2 k_arc_pt(const KArc& arc, double ang) {
    return {arc.c.x + arc.r * std::cos(ang), arc.c.y + arc.r * std::sin(ang)};
}

void append_shape_boundary(const Shape& s, std::vector<KSeg>& segs, std::vector<KArc>& arcs) {
    switch (s.kind) {
        case Shape::Kind::Circle:
            if (s.r > 0.0) arcs.push_back({s.a, s.r, 0.0, 2.0 * kPi, true});
            break;
        case Shape::Kind::Capsule: {
            if (s.r <= 0.0) {
                segs.push_back({s.a, s.b});
                break;
            }
            const Vec2 ab = s.b - s.a;
            const double len = norm(ab);
            if (len <= 1e-12) {
                arcs.push_back({s.a, s.r, 0.0, 2.0 * kPi, true});
                break;
            }
            const Vec2 n{-ab.y / len, ab.x / len};
            const Vec2 off = n * s.r;
            segs.push_back({s.a + off, s.b + off});
            segs.push_back({s.b - off, s.a - off});
            const double base = std::atan2(ab.y, ab.x);
            arcs.push_back({s.b, s.r, base - 0.5 * kPi, base + 0.5 * kPi, false});
            arcs.push_back({s.a, s.r, base + 0.5 * kPi, base + 1.5 * kPi, false});
            break;
        }
        case Shape::Kind::Polygon: {
            const std::size_t n = s.pts.size();
            for (std::size_t i = 0; i < n; ++i) {
                segs.push_back({s.pts[i], s.pts[(i + 1) % n]});
            }
            break;
        }
    }
    for (const auto& hole : s.holes) {
        append_shape_boundary(hole, segs, arcs);
    }
}

void sort_dedup_params(std::vector<double>& vals, double eps = 1e-9) {
    std::sort(vals.begin(), vals.end());
    std::vector<double> out;
    out.reserve(vals.size());
    for (double v : vals) {
        if (out.empty() || v - out.back() > eps) out.push_back(v);
    }
    vals.swap(out);
}

void collect_seg_splits(const KSeg& seg, const std::vector<KSeg>& o_segs,
                        const std::vector<KArc>& o_arcs, std::vector<double>& ts) {
    const Vec2 d = seg.b - seg.a;
    const double len2 = dot(d, d);
    if (len2 <= 1e-18) return;
    auto push_t = [&](double t) {
        if (t > 1e-9 && t < 1.0 - 1e-9) ts.push_back(t);
    };
    for (const auto& e : o_segs) {
        const Vec2 ev = e.b - e.a;
        const double denom = cross(d, ev);
        const double scale = std::max({std::abs(d.x), std::abs(d.y), std::abs(ev.x), std::abs(ev.y), 1.0});
        if (std::abs(denom) > 1e-12 * scale * scale) {
            const double t = cross(e.a - seg.a, ev) / denom;
            const double u = cross(e.a - seg.a, d) / denom;
            if (u >= -1e-9 && u <= 1.0 + 1e-9) push_t(t);
        }
        // Project endpoints of e onto seg so collinear overlaps and near-tangent contacts are sampled.
        push_t(dot(e.a - seg.a, d) / len2);
        push_t(dot(e.b - seg.a, d) / len2);
    }
    for (const auto& arc : o_arcs) {
        const Vec2 f = seg.a - arc.c;
        const double B = dot(f, d);
        const double C = dot(f, f) - arc.r * arc.r;
        const double disc = B * B - len2 * C;
        if (disc >= 0.0) {
            const double sd = std::sqrt(disc);
            push_t((-B - sd) / len2);
            push_t((-B + sd) / len2);
        }
        // Closest point on seg to arc.c hits exact tangent / near-tangent witnesses.
        push_t(-B / len2);
    }
}

void collect_arc_splits(const KArc& arc, const std::vector<KSeg>& o_segs,
                        const std::vector<KArc>& o_arcs, std::vector<double>& angs) {
    if (arc.r <= 0.0) return;
    auto push_ang = [&](double ang) {
        const double w = k_wrap_from(ang, arc.a0);
        if (w > arc.a0 + 1e-9 && w < arc.a1 - 1e-9) angs.push_back(w);
    };
    for (const auto& e : o_segs) {
        const Vec2 d = e.b - e.a;
        const double A = dot(d, d);
        if (A > 1e-18) {
            const Vec2 f = e.a - arc.c;
            const double B = dot(f, d);
            const double C = dot(f, f) - arc.r * arc.r;
            const double disc = B * B - A * C;
            if (disc >= 0.0) {
                const double sd = std::sqrt(disc);
                for (double t : {(-B - sd) / A, (-B + sd) / A}) {
                    if (t >= -1e-9 && t <= 1.0 + 1e-9) {
                        const Vec2 pt = e.a + d * std::clamp(t, 0.0, 1.0);
                        push_ang(std::atan2(pt.y - arc.c.y, pt.x - arc.c.x));
                    }
                }
            }
            // Normal directions to segment e capture exact tangent and extremal-distance points.
            const double perp = std::atan2(d.x, -d.y);
            push_ang(perp);
            push_ang(perp + kPi);
        }
        if (norm(e.a - arc.c) > 1e-12) push_ang(std::atan2(e.a.y - arc.c.y, e.a.x - arc.c.x));
        if (norm(e.b - arc.c) > 1e-12) push_ang(std::atan2(e.b.y - arc.c.y, e.b.x - arc.c.x));
    }
    for (const auto& oa : o_arcs) {
        const Vec2 dv = oa.c - arc.c;
        const double d = norm(dv);
        if (d <= 1e-12) continue;
        const double base = std::atan2(dv.y, dv.x);
        // Line-of-centers angles hit exact tangent / near-tangent and extremal-distance witnesses.
        push_ang(base);
        push_ang(base + kPi);
        if (d <= arc.r + oa.r + 1e-9 && d >= std::abs(arc.r - oa.r) - 1e-9) {
            const double cos_a =
                std::clamp((d * d + arc.r * arc.r - oa.r * oa.r) / (2.0 * d * arc.r), -1.0, 1.0);
            const double delta = std::acos(cos_a);
            push_ang(base + delta);
            push_ang(base - delta);
        }
    }
}

// Compute exact parameter intervals along segment (a, b) where the centerline lies inside `shapes`.
std::vector<std::pair<double, double>> line_intervals_inside_shapes(Vec2 a, Vec2 b,
                                                                    const std::vector<Shape>& shapes,
                                                                    double tol_um) {
    const Vec2 d = b - a;
    const double d2 = dot(d, d);
    if (d2 <= 1e-18) {
        if (dist_point_shapes(a, shapes) <= tol_um) return {{0.0, 1.0}};
        return {};
    }
    std::vector<KSeg> s_segs;
    std::vector<KArc> s_arcs;
    for (const auto& shp : shapes) append_shape_boundary(shp, s_segs, s_arcs);
    std::vector<double> cuts = {0.0, 1.0};
    collect_seg_splits({a, b}, s_segs, s_arcs, cuts);
    sort_dedup_params(cuts);
    std::vector<std::pair<double, double>> intervals;
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        if (cuts[i + 1] - cuts[i] <= 1e-9) continue;
        const double mid = 0.5 * (cuts[i] + cuts[i + 1]);
        if (dist_point_shapes(a + d * mid, shapes) <= tol_um) {
            if (!intervals.empty() && std::abs(intervals.back().second - cuts[i]) <= 1e-7) {
                intervals.back().second = cuts[i + 1];
            } else {
                intervals.push_back({cuts[i], cuts[i + 1]});
            }
        }
    }
    return intervals;
}

bool segment_covered_by_shapes(Vec2 a, Vec2 b, const std::vector<Shape>& shapes, double tol_um) {
    const auto ivs = line_intervals_inside_shapes(a, b, shapes, tol_um);
    return ivs.size() == 1 && ivs.front().first <= 1e-6 && ivs.front().second >= 1.0 - 1e-6;
}

// Split a segment that passes completely through `star_shapes` (such that its full width fits
// inside `star_shapes` at an interior cross-section) into two exact analytic half-pieces
// sharing only that inside-star cross-section. Zero polygonization of round endcaps.
std::vector<std::vector<Shape>> split_segment_by_star(Vec2 a, Vec2 b, double half_w,
                                                      const std::vector<Shape>& star_shapes,
                                                      double tol_um) {
    const Shape full = Shape::capsule(a, b, half_w);
    const Vec2 d = b - a;
    const double len = norm(d);
    if (len <= 1e-6 || dist_shape_shapes(full, star_shapes) > tol_um) return {{full}};
    if (dist_point_shapes(a, star_shapes) <= tol_um || dist_point_shapes(b, star_shapes) <= tol_um) {
        return {{full}};
    }
    const Vec2 u = d * (1.0 / len);
    const Vec2 n{-u.y, u.x};

    const auto iv_c = line_intervals_inside_shapes(a, b, star_shapes, tol_um);
    const auto iv_p = line_intervals_inside_shapes(a + n * half_w, b + n * half_w, star_shapes, tol_um);
    const auto iv_m = line_intervals_inside_shapes(a - n * half_w, b - n * half_w, star_shapes, tol_um);

    auto intersect_iv = [](const std::vector<std::pair<double, double>>& lhs,
                           const std::vector<std::pair<double, double>>& rhs) {
        std::vector<std::pair<double, double>> res;
        for (const auto& x : lhs) {
            for (const auto& y : rhs) {
                const double lo = std::max(x.first, y.first);
                const double hi = std::min(x.second, y.second);
                if (hi > lo + 1e-7) res.push_back({lo, hi});
            }
        }
        return res;
    };

    const auto common = intersect_iv(intersect_iv(iv_c, iv_p), iv_m);
    for (const auto& iv : common) {
        const double mid = 0.5 * (iv.first + iv.second);
        const Vec2 p_mid = a + d * mid;
        // Require the full cross-section at p_mid to lie inside star_shapes, and both endcaps
        // to stay strictly on their own sides of the cut plane.
        const Vec2 c0 = p_mid - n * half_w;
        const Vec2 c1 = p_mid + n * half_w;
        if (!segment_covered_by_shapes(c0, c1, star_shapes, tol_um)) continue;
        if (norm(p_mid - a) < half_w + kZeroGap || norm(b - p_mid) < half_w + kZeroGap) continue;
        const Shape left_rect = Shape::polygon({a - n * half_w, p_mid - n * half_w,
                                                p_mid + n * half_w, a + n * half_w});
        const Shape right_rect = Shape::polygon({p_mid - n * half_w, b - n * half_w,
                                                 b + n * half_w, p_mid + n * half_w});
        std::vector<Shape> left_piece = {left_rect};
        std::vector<Shape> right_piece = {right_rect};
        if (half_w > kZeroGap) {
            left_piece.push_back(Shape::circle(a, half_w));
            right_piece.push_back(Shape::circle(b, half_w));
        }
        return {std::move(left_piece), std::move(right_piece)};
    }
    return {{full}};
}

// Analytically test whether two copper shapes physically overlap or touch within `tol_um`
// OUTSIDE `star_shapes`. Uses exact curved (arc/segment) boundary intersections and closest-point
// witnesses with zero inscribed-polygon shrinkage, so non-star copper overlap is never hidden.
bool copper_shapes_overlap_outside_star(const Shape& a, const Shape& b,
                                        const std::vector<Shape>& star_shapes, double tol_um) {
    if (dist_shape_shape(a, b) > tol_um) return false;

    auto pt_outside_star = [&](Vec2 p) -> bool {
        return dist_point_shapes(p, star_shapes) > tol_um;
    };

    const bool a_point = (a.kind == Shape::Kind::Circle && a.r <= 1e-12) ||
                         (a.kind == Shape::Kind::Capsule && a.r <= 1e-12 && norm(a.b - a.a) <= 1e-12);
    const bool b_point = (b.kind == Shape::Kind::Circle && b.r <= 1e-12) ||
                         (b.kind == Shape::Kind::Capsule && b.r <= 1e-12 && norm(b.b - b.a) <= 1e-12);
    if (a_point) return pt_outside_star(a.a);
    if (b_point) return pt_outside_star(b.a);

    std::vector<KSeg> segs_a, segs_b, segs_s;
    std::vector<KArc> arcs_a, arcs_b, arcs_s;
    append_shape_boundary(a, segs_a, arcs_a);
    append_shape_boundary(b, segs_b, arcs_b);
    for (const auto& s : star_shapes) append_shape_boundary(s, segs_s, arcs_s);

    auto boundary_has_outside_overlap = [&](const std::vector<KSeg>& s1, const std::vector<KArc>& a1,
                                            const Shape& other, const std::vector<KSeg>& s2,
                                            const std::vector<KArc>& a2) -> bool {
        for (const auto& seg : s1) {
            std::vector<double> ts = {0.0, 1.0};
            collect_seg_splits(seg, s2, a2, ts);
            collect_seg_splits(seg, segs_s, arcs_s, ts);
            sort_dedup_params(ts);
            const Vec2 d = seg.b - seg.a;
            for (double t : ts) {
                const Vec2 p = seg.a + d * t;
                if (dist_point_shape(p, other) <= tol_um && pt_outside_star(p)) return true;
            }
            for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
                const Vec2 mid = seg.a + d * (0.5 * (ts[i] + ts[i + 1]));
                if (dist_point_shape(mid, other) <= tol_um && pt_outside_star(mid)) return true;
            }
        }
        for (const auto& arc : a1) {
            std::vector<double> angs = {arc.a0, arc.a1};
            if (arc.full) {
                angs.push_back(0.5 * kPi);
                angs.push_back(kPi);
                angs.push_back(1.5 * kPi);
            }
            collect_arc_splits(arc, s2, a2, angs);
            collect_arc_splits(arc, segs_s, arcs_s, angs);
            sort_dedup_params(angs);
            for (double ang : angs) {
                const Vec2 p = k_arc_pt(arc, ang);
                if (dist_point_shape(p, other) <= tol_um && pt_outside_star(p)) return true;
            }
            for (std::size_t i = 0; i + 1 < angs.size(); ++i) {
                const Vec2 mid = k_arc_pt(arc, 0.5 * (angs[i] + angs[i + 1]));
                if (dist_point_shape(mid, other) <= tol_um && pt_outside_star(mid)) return true;
            }
        }
        return false;
    };

    if (boundary_has_outside_overlap(segs_a, arcs_a, b, segs_b, arcs_b)) return true;
    if (boundary_has_outside_overlap(segs_b, arcs_b, a, segs_a, arcs_a)) return true;

    // Guard non-convex / holed / multi-shape star pads whose exterior notch or hole could lie
    // strictly inside (a ∩ b) even while ∂(a ∩ b) stays inside star_shapes.
    const double probe = tol_um + 0.5;
    for (const auto& seg : segs_s) {
        const Vec2 d = seg.b - seg.a;
        const double len = norm(d);
        if (len <= 1e-12) continue;
        const Vec2 n{-d.y / len, d.x / len};
        const Vec2 mid = (seg.a + seg.b) * 0.5;
        for (double sgn : {-1.0, 1.0}) {
            const Vec2 q = mid + n * (sgn * probe);
            if (dist_point_shape(q, a) <= tol_um && dist_point_shape(q, b) <= tol_um && pt_outside_star(q)) {
                return true;
            }
        }
    }
    for (const auto& arc : arcs_s) {
        const double mid_ang = 0.5 * (arc.a0 + arc.a1);
        const Vec2 radial{std::cos(mid_ang), std::sin(mid_ang)};
        for (double rr : {arc.r + probe, std::max(0.0, arc.r - probe)}) {
            const Vec2 q = arc.c + radial * rr;
            if (dist_point_shape(q, a) <= tol_um && dist_point_shape(q, b) <= tol_um && pt_outside_star(q)) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// DruRuleEngine lifecycle & compile()
// ---------------------------------------------------------------------------

DruRuleEngine::DruRuleEngine() : impl_(new Impl()) {}
DruRuleEngine::~DruRuleEngine() { delete impl_; }

DruRuleEngine::DruRuleEngine(DruRuleEngine&& other) noexcept : impl_(other.impl_) {
    other.impl_ = nullptr;
}

DruRuleEngine& DruRuleEngine::operator=(DruRuleEngine&& other) noexcept {
    if (this != &other) {
        delete impl_;
        impl_ = other.impl_;
        other.impl_ = nullptr;
    }
    return *this;
}

DruRuleEngine DruRuleEngine::compile_from_files(const std::string& pcb_path,
                                                const DruEngineConfig& config) {
    const KiCadPcb pcb = read_kicad_pcb_file(pcb_path);
    const KiCadDesignRules rules = load_kicad_design_rules(pcb_path);
    DruEngineConfig cfg = config;
    if (cfg.raw_dru_text.empty()) {
        cfg.raw_dru_text = load_companion_dru_text(pcb_path);
    }
    if (const auto pro_mask_clr = load_companion_pro_mask_clearance_um(pcb_path)) {
        cfg.solder_mask_to_copper_clearance_um =
            std::max(cfg.solder_mask_to_copper_clearance_um, *pro_mask_clr);
    }
    return compile(pcb, rules, cfg);
}

DruRuleEngine DruRuleEngine::compile(const KiCadPcb& pcb, const KiCadDesignRules& rules,
                                     const DruEngineConfig& config) {
    DruRuleEngine eng;
    Impl& d = *eng.impl_;

    d.board_rules = rules.board_rules;
    d.source_stem = rules.source_stem;
    d.source_lines.insert(rules.project_lines.begin(), rules.project_lines.end());
    d.class_defs = rules.net_classes;
    for (std::size_t i = 0; i < d.class_defs.size(); ++i) {
        d.class_def_map[d.class_defs[i].name] = i;
    }
    d.layer_constraints = rules.layer_constraints;
    d.fallback_width_um = config.default_track_width_um;
    d.fallback_clearance_um = config.default_clearance_um;
    d.fallback_hole_clearance_um = config.default_hole_clearance_um;
    d.fallback_hole_to_hole_um = config.default_hole_to_hole_um;
    d.fallback_mounting_hole_ring_um = config.default_mounting_hole_ring_um;
    d.netless_pad_clearance_floor_um = config.netless_pad_clearance_floor_um;

    // 1. Intern copper layers in deterministic board stackup order.
    d.layers = pcb.copper_layer_names();
    if (d.layers.empty()) {
        d.layers = {"F.Cu", "B.Cu"};
    }
    if (d.layers.size() > 64) {
        d.errors.push_back("board has more than 64 copper layers, exceeding 64-bit layer bitmask");
        d.layers.resize(64);
    }
    for (int i = 0; i < static_cast<int>(d.layers.size()); ++i) {
        const std::string& lname = d.layers[static_cast<std::size_t>(i)];
        d.layer_map[lname] = i;
        const std::uint64_t bit = (std::uint64_t{1} << i);
        d.all_layers_mask |= bit;
        if (const auto* layer = pcb.find_layer(lname); layer && !layer->user_name.empty())
            d.layer_aliases.emplace_back(layer->user_name, bit);
    }

    // 2. Intern nets deterministically (sorted by net name, skipping empty/netless).
    std::set<std::string> unique_nets;
    for (const auto& n : pcb.nets) {
        if (!n.name.empty()) unique_nets.insert(n.name);
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!pad.net_name.empty()) unique_nets.insert(pad.net_name);
        }
    }
    for (const auto& [net_name, _] : rules.netclass_assignments) {
        if (!net_name.empty()) unique_nets.insert(net_name);
    }
    d.nets.assign(unique_nets.begin(), unique_nets.end());
    for (int i = 0; i < static_cast<int>(d.nets.size()); ++i) {
        d.net_map[d.nets[static_cast<std::size_t>(i)]] = i;
    }

    // 3. Pre-compute net classes and diff-pair membership per net.
    d.net_classes.resize(d.nets.size());
    d.net_is_diff_pair.assign(d.nets.size(), 0);
    d.net_pair_name.resize(d.nets.size());
    for (std::size_t i = 0; i < d.nets.size(); ++i) {
        d.net_classes[i] = rules.net_classes_for_net(d.nets[i]);
        if (d.net_classes[i].empty()) d.net_classes[i].push_back("Default");
    }

    auto register_pair = [&](const DiffPairIntent& dp) {
        auto ip = d.net_map.find(dp.net_p);
        auto in = d.net_map.find(dp.net_n);
        if (ip != d.net_map.end()) {
            d.net_is_diff_pair[static_cast<std::size_t>(ip->second)] = 1;
            d.net_pair_name[static_cast<std::size_t>(ip->second)] = dp.name;
        }
        if (in != d.net_map.end()) {
            d.net_is_diff_pair[static_cast<std::size_t>(in->second)] = 1;
            d.net_pair_name[static_cast<std::size_t>(in->second)] = dp.name;
        }
    };
    for (const auto& dp : discover_diff_pairs_by_name(pcb)) register_pair(dp);
    for (const auto& dp : read_pair_intents_from_pcb(pcb, nullptr)) register_pair(dp);

    // 4. Extract solder_mask_to_copper_clearance (distinct from pad_to_mask_clearance expansion!),
    //    solder_mask_min_width (mask web spacing), board pad_to_mask_clearance (for pad/via mask
    //    aperture expansion), pad/footprint local clearance overrides, oval pad drills, zones/keepouts
    //    (top-level AND footprint-nested), stroked/filled mask openings (poly/rect/circle/line/arc
    //    honoring allow_soldermask_bridges), and Kelvin sense groups from pcb.root.
    double mask_to_copper_clearance_um = std::max(config.solder_mask_to_copper_clearance_um,
                                                  config.default_mask_clearance_um);
    double mask_min_web_um = std::max(0.0, config.solder_mask_min_width_um);
    double board_mask_expansion_um = 0.0;
    if (pcb.root.is_list) {
        if (const auto* setup = pcb.root.find("setup")) {
            if (const auto* smc = setup->find("solder_mask_to_copper_clearance"); smc && smc->size() >= 2) {
                double mm = 0.0;
                if (!smc->items[1].is_list && parse_number(smc->items[1].atom, mm)) {
                    mask_to_copper_clearance_um = std::max(mask_to_copper_clearance_um, std::max(0.0, mm * 1000.0));
                }
            }
            if (const auto* smw = setup->find("solder_mask_min_width"); smw && smw->size() >= 2) {
                double mm = 0.0;
                if (!smw->items[1].is_list && parse_number(smw->items[1].atom, mm)) {
                    mask_min_web_um = std::max(mask_min_web_um, std::max(0.0, mm * 1000.0));
                }
            }
            if (const auto* pmc = setup->find("pad_to_mask_clearance"); pmc && pmc->size() >= 2) {
                double mm = 0.0;
                if (!pmc->items[1].is_list && parse_number(pmc->items[1].atom, mm)) {
                    board_mask_expansion_um = mm * 1000.0;
                }
            }
        }
    }

    auto add_rule_area = [&](std::string name, std::string uuid, const std::vector<std::string>& layer_names,
                             KiCadZoneRings rings, bool is_keepout, const KeepoutFlags& ko_flags,
                             const std::string& net_filter, const std::string& allowed_net = "") {
        if (rings.outline_um.size() < 3) return;
        CompiledRuleArea area;
        area.id = static_cast<int>(d.areas.size());
        area.name = std::move(name);
        area.uuid = std::move(uuid);
        area.is_keepout = is_keepout;
        area.keepout = ko_flags;
        if (layer_names.empty()) {
            area.all_layers = true;
            area.layer_mask = d.all_layers_mask;
        } else {
            for (const auto& ln : layer_names) {
                if (ln == "*.Cu" || ln == "*" || ln == "all") {
                    area.all_layers = true;
                    area.layer_mask = d.all_layers_mask;
                } else {
                    area.layer_mask |= d.match_layer_mask(ln == "F&B.Cu" ? "outer" : ln);
                }
            }
        }
        if (!net_filter.empty()) {
            auto it = d.net_map.find(net_filter);
            if (it != d.net_map.end()) {
                area.net_filter_idx = it->second;
            } else {
                d.errors.push_back("rule area '" + area.name +
                                   "': net_filter references unknown net '" + net_filter + "'");
                area.net_filter_idx = -2;  // never silently widen to all nets
            }
        }
        if (!allowed_net.empty()) {
            auto it = d.net_map.find(allowed_net);
            if (it != d.net_map.end()) {
                area.allowed_net_idx = it->second;
            } else {
                d.errors.push_back("rule area '" + area.name +
                                   "': allowed_net references unknown net '" + allowed_net + "'");
            }
        }
        for (const auto& pt : rings.outline_um) area.bbox_um.add(pt);
        area.polygon_shape = Shape::polygon(rings.outline_um, rings.cutouts_um);
        area.outline_um = std::move(rings.outline_um);
        d.areas.push_back(std::move(area));
    };

    std::vector<KelvinGroupSpec> parsed_kelvin_groups;
    std::map<std::string, ParsedPadDrill> pad_drills_by_uuid;
    std::map<std::pair<std::string, std::string>, ParsedPadDrill> pad_drills_by_ref_pin;
    struct PadMaskMeta {
        bool has_f_mask = false;
        bool has_b_mask = false;
        double expansion_um = 0.0;
    };
    std::map<std::string, PadMaskMeta> pad_mask_by_uuid;
    std::map<std::pair<std::string, std::string>, PadMaskMeta> pad_mask_by_ref_pin;
    std::vector<int> mask_opening_groups;
    std::vector<double> mask_opening_item_exp;
    int next_mask_group_id = 0;

    auto read_graphic_mask_margin_um = [](const KiCadSExpr& node) -> double {
        if (const auto* smm = node.find("solder_mask_margin"); smm && smm->size() >= 2 && !smm->items[1].is_list) {
            double mm = 0.0;
            if (parse_number(smm->items[1].atom, mm)) return mm * 1000.0;
        }
        return 0.0;
    };

    if (pcb.root.is_list) {
        for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
            const auto& item = pcb.root.items[idx];
            if (!item.is_list) continue;
            const std::string& h = item.head();

            if (h == "zone") {
                std::string name;
                if (const auto* nm = item.find("name"); nm && nm->size() >= 2 && !nm->items[1].is_list) {
                    name = nm->items[1].atom;
                }
                bool is_ko = false;
                KeepoutFlags flags;
                parse_keepout_flags_from_node(item, is_ko, flags);
                add_rule_area(std::move(name), read_uuid(item), extract_zone_layers(item),
                              read_zone_rings(item), is_ko, flags, "");
            } else if (h == "footprint" || h == "module") {
                std::string fp_ref;
                Vec2 fp_pos_um;
                double fp_rot_deg = 0.0;
                if (const auto* at = item.find("at"); at && at->size() >= 3) {
                    fp_pos_um = {at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
                    if (at->size() >= 4 && !at->items[3].is_list) {
                        double rot = 0.0;
                        if (parse_number(at->items[3].atom, rot)) fp_rot_deg = rot;
                    }
                }
                for (const auto* pn : item.find_all("property")) {
                    if (pn->size() >= 3 && !pn->items[1].is_list && !pn->items[2].is_list &&
                        pn->items[1].atom == "Reference" && fp_ref.empty()) {
                        fp_ref = pn->items[2].atom;
                    }
                }
                for (const auto* ft : item.find_all("fp_text")) {
                    if (ft->size() >= 3 && !ft->items[1].is_list && !ft->items[2].is_list &&
                        ft->items[1].atom == "reference" && fp_ref.empty()) {
                        fp_ref = ft->items[2].atom;
                    }
                }
                if (const auto* clr = item.find("clearance"); clr && clr->size() >= 2 && !clr->items[1].is_list) {
                    double mm = 0.0;
                    if (parse_number(clr->items[1].atom, mm) && mm > 0.0 && !fp_ref.empty()) {
                        d.fp_clearance_by_ref[fp_ref] = mm * 1000.0;
                        d.source_lines["footprint:" + fp_ref] = clr->line;
                    }
                }
                double fp_mask_exp_um = board_mask_expansion_um;
                if (const auto* fpsm = item.find("solder_mask_margin");
                    fpsm && fpsm->size() >= 2 && !fpsm->items[1].is_list) {
                    double mm = 0.0;
                    if (parse_number(fpsm->items[1].atom, mm)) fp_mask_exp_um = mm * 1000.0;
                }
                // Pad local clearances, mask apertures & exact oval/circular drills
                for (const auto* padn : item.find_all("pad")) {
                    if (padn->size() < 4) continue;
                    const std::string pad_num = padn->atom_at(1);
                    const std::string puuid = read_uuid(*padn);
                    PadMaskMeta pmask;
                    pmask.expansion_um = fp_mask_exp_um;
                    if (const auto* psm = padn->find("solder_mask_margin");
                        psm && psm->size() >= 2 && !psm->items[1].is_list) {
                        double mm = 0.0;
                        if (parse_number(psm->items[1].atom, mm)) pmask.expansion_um = mm * 1000.0;
                    }
                    if (const auto* plns = padn->find("layers")) {
                        for (std::size_t li = 1; li < plns->size(); ++li) {
                            if (plns->items[li].is_list) continue;
                            const std::string& tok = plns->items[li].atom;
                            if (tok == "F.Mask") pmask.has_f_mask = true;
                            else if (tok == "B.Mask") pmask.has_b_mask = true;
                            else if (tok == "*.Mask" || tok == "F&B.Mask") {
                                pmask.has_f_mask = true;
                                pmask.has_b_mask = true;
                            }
                        }
                    }
                    if (!puuid.empty()) pad_mask_by_uuid[puuid] = pmask;
                    if (!fp_ref.empty()) pad_mask_by_ref_pin[{fp_ref, pad_num}] = pmask;
                    if (const auto* clr = padn->find("clearance");
                        clr && clr->size() >= 2 && !clr->items[1].is_list) {
                        double mm = 0.0;
                        if (parse_number(clr->items[1].atom, mm) && mm > 0.0) {
                            const double um = mm * 1000.0;
                            if (!puuid.empty()) {
                                d.pad_clearance_by_uuid[puuid] = um;
                                d.source_lines["pad_uuid:" + puuid] = clr->line;
                            }
                            if (!fp_ref.empty()) d.pad_clearance_by_ref_pin[{fp_ref, pad_num}] = um;
                        }
                    }
                    ParsedPadDrill dr = parse_pad_drill_node(padn);
                    if (dr.size_um.x > 0.0 || dr.size_um.y > 0.0) {
                        if (!puuid.empty()) pad_drills_by_uuid[puuid] = dr;
                        if (!fp_ref.empty()) pad_drills_by_ref_pin[{fp_ref, pad_num}] = dr;
                    }
                    if (!puuid.empty()) {
                        PadDruMeta meta;
                        const std::string raw_ptype = padn->atom_at(2);
                        meta.pad_type = kicad_pad_type_display(raw_ptype);
                        meta.plated = (to_lower_ascii(raw_ptype) == "thru_hole");
                        const auto* prop = padn->find("property");
                        meta.fab_property = (prop && prop->size() >= 2 && !prop->items[1].is_list)
                                                ? kicad_fab_property_display(prop->items[1].atom)
                                                : "None";
                        d.pad_meta_by_uuid[puuid] = std::move(meta);
                    }
                }
                // Footprint courtyard geometry (for A/B/AB.intersectsCourtyard(...))
                if (!fp_ref.empty()) {
                    CompiledCourtyard cy;
                    cy.fp_ref = fp_ref;
                    for (std::size_t k = 1; k < item.size(); ++k) {
                        const auto& sub = item.items[k];
                        if (!sub.is_list) continue;
                        const std::string& sh = sub.head();
                        if (sh != "fp_poly" && sh != "fp_rect" && sh != "fp_circle" &&
                            sh != "fp_line" && sh != "fp_arc") {
                            continue;
                        }
                        const auto* ln = sub.find("layer");
                        if (!ln || ln->size() < 2 || ln->items[1].is_list) continue;
                        const std::string& clayer = ln->items[1].atom;
                        if (clayer != "F.CrtYd" && clayer != "B.CrtYd") continue;
                        auto shapes = extract_graphic_shapes_um(sub, true, fp_pos_um, fp_rot_deg);
                        for (const auto& shp : shapes) cy.bbox_um.add(shp.bbox());
                    }
                    if (!cy.bbox_um.empty()) d.courtyards.push_back(std::move(cy));
                }
                // Footprint-nested zones (KiCad stores polygon pts in board coordinates)
                for (const auto* zn : item.find_all("zone")) {
                    std::string name;
                    if (const auto* nm = zn->find("name"); nm && nm->size() >= 2 && !nm->items[1].is_list) {
                        name = nm->items[1].atom;
                    }
                    if (name.empty() && !fp_ref.empty()) name = fp_ref + ":zone";
                    bool is_ko = false;
                    KeepoutFlags flags;
                    parse_keepout_flags_from_node(*zn, is_ko, flags);
                    add_rule_area(std::move(name), read_uuid(*zn), extract_zone_layers(*zn),
                                  read_zone_rings(*zn), is_ko, flags, "");
                }
                // Footprint solder-mask openings (honoring allow_soldermask_bridges!)
                if (!footprint_allows_soldermask_bridges(item)) {
                    for (std::size_t k = 1; k < item.size(); ++k) {
                        const auto& sub = item.items[k];
                        if (!sub.is_list) continue;
                        const std::string& sh = sub.head();
                        if (sh != "fp_poly" && sh != "fp_rect" && sh != "fp_circle" &&
                            sh != "fp_line" && sh != "fp_arc") {
                            continue;
                        }
                        const auto* ln = sub.find("layer");
                        if (!ln || ln->size() < 2 || ln->items[1].is_list) continue;
                        const std::string& mlayer = ln->items[1].atom;
                        if (mlayer != "F.Mask" && mlayer != "B.Mask") continue;
                        auto shapes = extract_graphic_shapes_um(sub, true, fp_pos_um, fp_rot_deg);
                        const double item_exp = read_graphic_mask_margin_um(sub);
                        const double eff_clr = std::max(0.0, mask_to_copper_clearance_um + item_exp);
                        const int gid = next_mask_group_id++;
                        for (auto& shp : shapes) {
                            SolderMaskOpening mo;
                            mo.name = fp_ref + ":" + mlayer;
                            mo.mask_layer = mlayer;
                            mo.copper_layer = (mlayer == "F.Mask") ? "F.Cu" : "B.Cu";
                            auto lit = d.layer_map.find(mo.copper_layer);
                            mo.copper_layer_idx = (lit != d.layer_map.end()) ? lit->second : -1;
                            mo.bbox_um = shp.bbox();
                            mo.shape = std::move(shp);
                            mo.mask_clearance_um = eff_clr;
                            d.mask_openings.push_back(std::move(mo));
                            mask_opening_groups.push_back(gid);
                            mask_opening_item_exp.push_back(item_exp);
                        }
                    }
                }
            } else if (h == "gr_poly" || h == "gr_rect" || h == "gr_circle" ||
                       h == "gr_line" || h == "gr_arc") {
                const auto* ln = item.find("layer");
                if (!ln || ln->size() < 2 || ln->items[1].is_list) continue;
                const std::string& mlayer = ln->items[1].atom;
                if (mlayer != "F.Mask" && mlayer != "B.Mask") continue;
                auto shapes = extract_graphic_shapes_um(item, false, {}, 0.0);
                const double item_exp = read_graphic_mask_margin_um(item);
                const double eff_clr = std::max(0.0, mask_to_copper_clearance_um + item_exp);
                const int gid = next_mask_group_id++;
                for (auto& shp : shapes) {
                    SolderMaskOpening mo;
                    mo.name = "board:" + mlayer + ":" + read_uuid(item);
                    mo.mask_layer = mlayer;
                    mo.copper_layer = (mlayer == "F.Mask") ? "F.Cu" : "B.Cu";
                    auto lit = d.layer_map.find(mo.copper_layer);
                    mo.copper_layer_idx = (lit != d.layer_map.end()) ? lit->second : -1;
                    mo.bbox_um = shp.bbox();
                    mo.shape = std::move(shp);
                    mo.mask_clearance_um = eff_clr;
                    d.mask_openings.push_back(std::move(mo));
                    mask_opening_groups.push_back(gid);
                    mask_opening_item_exp.push_back(item_exp);
                }
            } else if (h == "group" && item.size() >= 2 && !item.items[1].is_list) {
                std::string gname = item.items[1].atom;
                std::string ref_out, pad_out;
                if (parse_kelvin_group_name(gname, ref_out, pad_out)) {
                    KelvinGroupSpec kg;
                    kg.group_name = std::move(gname);
                    kg.group_uuid = read_uuid(item);
                    if (const auto* mem = item.find("members")) {
                        for (std::size_t m = 1; m < mem->size(); ++m) {
                            if (!mem->items[m].is_list) kg.member_uuids.push_back(mem->items[m].atom);
                        }
                    }
                    parsed_kelvin_groups.push_back(std::move(kg));
                }
            }
        }
    } else {
        for (const auto& z : pcb.zones) {
            KeepoutFlags flags;
            if (z.is_keepout) {
                flags.disallow_tracks = true;
                flags.disallow_vias = true;
            }
            add_rule_area(z.name, z.uuid, z.layers, {z.outline_um, z.cutouts_um}, z.is_keepout, flags, "");
        }
    }

    // Infer sole exposed net (`allowed_net_idx`) for native mask openings extracted from `pcb.root`
    // (mirrors KiCad's single-net aperture exemption including solder_mask_min_width web spacing and
    // adjacent pad/via mask aperture expansion in tools/kicad_roundtrip.py:1435-1465).
    if (!d.mask_openings.empty()) {
        struct LayerCopperRef {
            int net_idx = -1;
            Shape shape;
            Box bbox;
            bool has_mask = false;
            double sm_margin_um = 0.0;
        };
        std::map<int, std::vector<LayerCopperRef>> face_copper;
        auto add_copper = [&](int layer_idx, int net_idx, Shape shp, bool has_mask, double sm_margin_um) {
            if (layer_idx < 0 || net_idx < 0) return;
            Box bb = shp.bbox();
            face_copper[layer_idx].push_back({net_idx, std::move(shp), bb, has_mask, sm_margin_um});
        };
        const int fcu_idx = (d.layer_map.count("F.Cu") != 0) ? d.layer_map["F.Cu"] : -1;
        const int bcu_idx = (d.layer_map.count("B.Cu") != 0) ? d.layer_map["B.Cu"] : -1;
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.net_name.empty()) continue;
                auto nit = d.net_map.find(pad.net_name);
                if (nit == d.net_map.end()) continue;
                PadMaskMeta pmask;
                if (!pad.uuid.empty()) {
                    if (auto mit = pad_mask_by_uuid.find(pad.uuid); mit != pad_mask_by_uuid.end()) {
                        pmask = mit->second;
                    }
                } else if (auto mit = pad_mask_by_ref_pin.find({fp.reference, pad.pad_number});
                           mit != pad_mask_by_ref_pin.end()) {
                    pmask = mit->second;
                }
                if (fcu_idx >= 0 && pad.on_layer("F.Cu")) {
                    add_copper(fcu_idx, nit->second, pad.copper_shape_world(),
                               pmask.has_f_mask, pmask.has_f_mask ? pmask.expansion_um : 0.0);
                }
                if (bcu_idx >= 0 && pad.on_layer("B.Cu")) {
                    add_copper(bcu_idx, nit->second, pad.copper_shape_world(),
                               pmask.has_b_mask, pmask.has_b_mask ? pmask.expansion_um : 0.0);
                }
            }
        }
        for (const auto& seg : pcb.segments) {
            if (seg.net_name.empty()) continue;
            auto nit = d.net_map.find(seg.net_name);
            auto lit = d.layer_map.find(seg.layer);
            if (nit == d.net_map.end() || lit == d.layer_map.end()) continue;
            if (lit->second == fcu_idx || lit->second == bcu_idx) {
                add_copper(lit->second, nit->second,
                           Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5), false, 0.0);
            }
        }
        for (const auto& via : pcb.vias) {
            if (via.net_name.empty()) continue;
            auto nit = d.net_map.find(via.net_name);
            if (nit == d.net_map.end()) continue;
            const ViaProtection vp = pcb.effective_protection(via);
            if (fcu_idx >= 0 && via.spans_layer("F.Cu")) {
                const bool has_mask = (vp.tent_front == ViaFeature::No);
                add_copper(fcu_idx, nit->second, Shape::circle(via.position_um, via.size_um * 0.5),
                           has_mask, has_mask ? board_mask_expansion_um : 0.0);
            }
            if (bcu_idx >= 0 && via.spans_layer("B.Cu")) {
                const bool has_mask = (vp.tent_back == ViaFeature::No);
                add_copper(bcu_idx, nit->second, Shape::circle(via.position_um, via.size_um * 0.5),
                           has_mask, has_mask ? board_mask_expansion_um : 0.0);
            }
        }
        // Include native filled-zone copper polygons before determining aperture ownership!
        for (const auto& zone : pcb.zones) {
            for (const auto& fpoly : zone.filled_polygons) {
                if (fpoly.net_name.empty() || fpoly.pts_um.size() < 3) continue;
                auto nit = d.net_map.find(fpoly.net_name);
                auto lit = d.layer_map.find(fpoly.layer);
                if (nit == d.net_map.end() || lit == d.layer_map.end()) continue;
                if (lit->second == fcu_idx || lit->second == bcu_idx) {
                    add_copper(lit->second, nit->second, Shape::polygon(fpoly.pts_um), false, 0.0);
                }
            }
        }
        // Infer one sole-exposed-net exemption per COMPLETE mask graphic (across all filled +
        // stroked + tessellated pieces sharing a group ID) rather than per tessellated piece.
        std::map<int, std::vector<std::size_t>> by_group;
        for (std::size_t i = 0; i < d.mask_openings.size(); ++i) {
            by_group[mask_opening_groups[i]].push_back(i);
        }
        for (const auto& [gid, indices] : by_group) {
            (void)gid;
            if (indices.empty()) continue;
            const int clayer = d.mask_openings[indices.front()].copper_layer_idx;
            if (clayer < 0) continue;
            auto it = face_copper.find(clayer);
            if (it == face_copper.end()) continue;
            std::set<int> exposed;
            for (std::size_t oi : indices) {
                const auto& mo = d.mask_openings[oi];
                const double item_exp = (oi < mask_opening_item_exp.size()) ? mask_opening_item_exp[oi] : 0.0;
                const double web_base = std::max(mask_to_copper_clearance_um, mask_min_web_um) + item_exp;
                for (const auto& cu : it->second) {
                    double reach = mo.mask_clearance_um;
                    if (cu.has_mask) {
                        reach = std::max(reach, web_base + cu.sm_margin_um);
                    }
                    const Box mbb = mo.bbox_um.inflated(reach + kZeroGap);
                    if (!boxes_overlap(mbb, cu.bbox)) continue;
                    if (dist_shape_shape(mo.shape, cu.shape) <= reach + kZeroGap) {
                        exposed.insert(cu.net_idx);
                        if (exposed.size() > 1) break;
                    }
                }
                if (exposed.size() > 1) break;
            }
            if (exposed.size() == 1) {
                const int sole = *exposed.begin();
                const std::string& sole_name = d.nets[static_cast<std::size_t>(sole)];
                for (std::size_t oi : indices) {
                    if (d.mask_openings[oi].allowed_net_idx < 0) {
                        d.mask_openings[oi].allowed_net_idx = sole;
                        d.mask_openings[oi].allowed_net_name = sole_name;
                    }
                }
            }
        }
    }

    // Merge explicit extra rule areas, protected areas, pad overrides, and mask openings from config.
    for (const auto& ra : config.extra_rule_areas) {
        if (ra.is_room) {
            try {
                BoardRoom{ra.name, ra.name, ra.outline_um}.scope();
            } catch (const std::invalid_argument& error) {
                d.errors.push_back(error.what());
                continue;
            }
            if (std::any_of(d.areas.begin(), d.areas.end(), [&](const auto& a) { return a.room && a.name == ra.name; })) {
                d.errors.push_back("duplicate room " + ra.name);
                continue;
            }
        }
        add_rule_area(ra.name, ra.uuid, ra.layers, {ra.outline_um, {}}, ra.is_keepout, ra.keepout, ra.net_filter,
                      ra.allowed_net);
        if (ra.is_room) d.areas.back().room = true;
    }
    if (!config.protected_areas.empty()) {
        std::map<std::string, int> protected_map;
        for (const auto& pa : config.protected_areas) {
            if (pa.zone.empty()) {
                d.errors.push_back("protected area zone name must not be empty");
                continue;
            }
            if (pa.net.empty()) {
                d.errors.push_back("protected area '" + pa.zone + "': net name must not be empty");
                continue;
            }
            auto nit = d.net_map.find(pa.net);
            if (nit == d.net_map.end()) {
                d.errors.push_back("protected area '" + pa.zone + "': unknown net '" + pa.net + "'");
                continue;
            }
            auto [it, inserted] = protected_map.emplace(pa.zone, nit->second);
            if (!inserted) {
                if (it->second != nit->second) {
                    d.errors.push_back("protected area '" + pa.zone + "' permits conflicting nets '" +
                                       d.nets[static_cast<std::size_t>(it->second)] + "' and '" + pa.net + "'");
                }
                continue;
            }
            bool found = false;
            for (auto& area : d.areas) {
                if (area.name != pa.zone) continue;
                found = true;
                area.is_keepout = true;
                area.keepout.disallow_tracks = true;
                area.keepout.disallow_vias = true;
                area.keepout.disallow_copperpour = true;
                area.allowed_net_idx = nit->second;
            }
            if (!found) {
                d.errors.push_back("protected area: unknown zone '" + pa.zone + "'");
            }
        }
    }
    for (const auto& po : config.extra_pad_overrides) {
        if (po.clearance_um && *po.clearance_um > 0.0) {
            if (!po.pad_uuid.empty()) d.pad_clearance_by_uuid[po.pad_uuid] = *po.clearance_um;
            if (!po.footprint_ref.empty() && !po.pad_number.empty()) {
                d.pad_clearance_by_ref_pin[{po.footprint_ref, po.pad_number}] = *po.clearance_um;
                if (const auto* pad = pcb.find_pad(po.footprint_ref, po.pad_number);
                    pad && !pad->uuid.empty()) {
                    d.pad_clearance_by_uuid[pad->uuid] = *po.clearance_um;
                }
            }
        }
    }
    for (const auto& mo_in : config.extra_mask_openings) {
        SolderMaskOpening mo = mo_in;
        if (mo.copper_layer.empty()) {
            if (mo.mask_layer == "F.Mask") mo.copper_layer = "F.Cu";
            else if (mo.mask_layer == "B.Mask") mo.copper_layer = "B.Cu";
        }
        if (mo.copper_layer_idx < 0 && !mo.copper_layer.empty()) {
            auto lit = d.layer_map.find(mo.copper_layer);
            if (lit != d.layer_map.end()) mo.copper_layer_idx = lit->second;
        }
        if (mo.bbox_um.empty()) mo.bbox_um = mo.shape.bbox();
        if (mo.allowed_net_idx < 0 && !mo.allowed_net_name.empty()) {
            auto nit = d.net_map.find(mo.allowed_net_name);
            if (nit != d.net_map.end()) mo.allowed_net_idx = nit->second;
        }
        d.mask_openings.push_back(std::move(mo));
    }

    // Per-layer rule-area union bboxes
    d.area_union_bbox_per_layer.resize(d.layers.size());
    for (const auto& area : d.areas) {
        for (int li = 0; li < static_cast<int>(d.layers.size()); ++li) {
            if (area.all_layers || (area.layer_mask & (std::uint64_t{1} << li)) != 0) {
                d.area_union_bbox_per_layer[static_cast<std::size_t>(li)].add(area.bbox_um);
            }
        }
    }

    // 5. Merge and compile all .kicad_dru custom rules (priority DESC, source_order DESC).
    //    When raw_dru_text is provided, treat it as the authoritative parse so we preserve
    //    (priority N), disallow, and via_span without duplicating lossy rules.custom_rules!
    std::vector<DruRule> all_dru;
    int next_order = 0;
    if (!config.raw_dru_text.empty()) {
        for (auto& r : parse_dru_rules(config.raw_dru_text, &d.warnings, &d.errors)) {
            r.source_order = next_order++;
            all_dru.push_back(std::move(r));
        }
    } else {
        for (auto& r : convert_kicad_dru_rules(rules.custom_rules, next_order)) {
            next_order = r.source_order + 1;
            all_dru.push_back(std::move(r));
        }
    }
    // The local bindings follow the native declarations. Keep the original JSON source locations.
    for (std::size_t i = 0; i < all_dru.size(); ++i) {
        auto& r = all_dru[i];
        const auto remaining = all_dru.size() - i;
        if (remaining <= rules.constraint_set_lines.size() && r.name.starts_with("set:")) {
            r.source_file = rules.source_stem + ".kr_cset.json";
            r.source_line = rules.constraint_set_lines[rules.constraint_set_lines.size() - remaining];
        } else {
            r.source_file = rules.source_stem + ".kicad_dru";
        }
    }
    for (auto r : config.extra_rules) {
        std::vector<DruConstraint> valid_constraints;
        for (auto& c : r.constraints) {
            c.kind = to_lower_ascii(c.kind);
            bool ok_c = true;
            auto check_opt = [&](const std::optional<double>& v, const char* lbl) {
                if (v && (!std::isfinite(*v) || *v < 0.0)) {
                    d.errors.push_back("rule '" + r.name + "': invalid " + lbl + " value in " + c.kind);
                    ok_c = false;
                }
            };
            check_opt(c.min_um, "min");
            check_opt(c.opt_um, "opt");
            check_opt(c.max_um, "max");
            check_opt(c.min_ps, "min");
            check_opt(c.opt_ps, "opt");
            check_opt(c.max_ps, "max");
            if ((c.min_ps || c.opt_ps || c.max_ps) && !constraint_allows_time_units(c.kind)) {
                d.errors.push_back("rule '" + r.name + "': time bound is dimensionally incompatible with constraint '" +
                                   c.kind + "'");
                ok_c = false;
            }
            if (c.kind == "disallow") {
                std::vector<std::string> routing_items;
                for (auto& item : c.disallowed_items) {
                    item = to_lower_ascii(item);
                    if (is_supported_disallow_item(item)) {
                        routing_items.push_back(item);
                    } else if (is_non_routing_disallow_item(item)) {
                        d.warnings.push_back("rule '" + r.name + "': non-routing disallow item '" + item +
                                             "' is ignored");
                    } else {
                        d.errors.push_back("rule '" + r.name + "': unsupported disallow item '" + item + "'");
                        ok_c = false;
                    }
                }
                c.disallowed_items = std::move(routing_items);
            }
            if (ok_c) valid_constraints.push_back(std::move(c));
        }
        r.constraints = std::move(valid_constraints);
        r.source_order = next_order++;
        all_dru.push_back(std::move(r));
    }

    std::stable_sort(all_dru.begin(), all_dru.end(), [](const DruRule& a, const DruRule& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return a.source_order > b.source_order;
    });

    d.active_area_rule_bbox_per_layer.resize(d.layers.size());
    for (auto& r : all_dru) {
        if (r.severity == "ignore") continue;
        // Normalize KiCad `hole_size` to `via_drill` and validate `via_span` & dimensional bounds.
        std::vector<DruConstraint> normalized;
        normalized.reserve(r.constraints.size());
        for (auto& c : r.constraints) {
            c.kind = to_lower_ascii(c.kind);
            if ((c.min_ps || c.opt_ps || c.max_ps) && !constraint_allows_time_units(c.kind)) {
                d.errors.push_back("rule '" + r.name + "': time bound is dimensionally incompatible with constraint '" +
                                   c.kind + "'");
                continue;
            }
            if (c.kind == "via_span") {
                if (c.span_start_layer.empty() || c.span_end_layer.empty()) {
                    d.errors.push_back("rule '" + r.name + "': via_span requires two copper layer endpoints");
                    continue;
                }
                const std::uint64_t ma = d.match_layer_mask(c.span_start_layer);
                const std::uint64_t mb = d.match_layer_mask(c.span_end_layer);
                if (ma == 0) {
                    d.errors.push_back("rule '" + r.name + "': via_span start layer '" + c.span_start_layer +
                                       "' matches no copper layer on board");
                }
                if (mb == 0) {
                    d.errors.push_back("rule '" + r.name + "': via_span end layer '" + c.span_end_layer +
                                       "' matches no copper layer on board");
                }
                if (ma == 0 || mb == 0) continue;
            }
            if (c.kind == "hole_size") {
                c.kind = "via_drill";
            }
            normalized.push_back(std::move(c));
        }
        r.constraints = std::move(normalized);
        CompiledRule cr;
        cr.layer_mask = d.custom_layer_mask(r.layer_filter, true);
        const auto toks = tokenize_condition(r.condition);
        const bool routing_ignored = !rule_has_routing_constraint(r);
        Impl::ExprCompiler compiler(d, toks, r.name, r.condition, cr.uses_area, cr.uses_b,
                                    d.errors, d.non_fatal_error_count, routing_ignored);
        cr.expr = compiler.compile();
        if (cr.uses_area) {
            cr.requires_area_overlap = analyze_required_area_overlap(*cr.expr, d.areas, d.courtyards, cr.required_area_bbox);
        }
        cr.raw = std::move(r);
        // A clearance query knows the two nets. A hole-to-hole query knows only if they are equal.
        cr.hole_pair = Impl::only_hole_geometry(*cr.expr) || (!cr.uses_area && d.compares_only_nets(*cr.expr));
        for (const auto& c : cr.raw.constraints) {
            if (c.kind != "clearance" && !(c.kind == "hole_to_hole" && cr.hole_pair) && compares_two_nets(*cr.expr))
                d.warnings.push_back("rule '" + cr.raw.name + "': " + c.kind +
                                     " is not applied in full, because its condition compares the nets of two items");
            else if (c.kind == "hole_to_hole" && !cr.hole_pair)
                d.warnings.push_back("rule '" + cr.raw.name + "': hole_to_hole is not applied in full because the router "
                                     "cannot apply this hole condition");
        }
        const std::size_t idx = d.compiled_rules.size();
        if (cr.uses_area) {
            d.area_rule_indices.push_back(idx);
            if (!cr.requires_area_overlap) {
                d.has_non_bbox_area_rule = true;
            } else {
                for (int li = 0; li < static_cast<int>(d.layers.size()); ++li) {
                    if ((cr.layer_mask & (std::uint64_t{1} << li)) != 0) {
                        d.active_area_rule_bbox_per_layer[static_cast<std::size_t>(li)].add(cr.required_area_bbox);
                    }
                }
            }
        }
        d.compiled_rules.push_back(std::move(cr));
    }

    d.metrics = config.clearance_metrics;
    if (config.precompute_pair_clearance || d.metrics) d.prepare_clearances(config.precompute_pair_clearance);

    // 6. Populate pre-compiled base lookup tables (per net x layer).
    const std::size_t N = d.nets.size();
    const std::size_t L = d.layers.size();
    d.pre_custom_width_table.resize((N + 1) * (L + 1));
    d.base_width_table.resize((N + 1) * (L + 1));
    d.base_clearance_table.resize((N + 1) * (L + 1));
    d.base_hole_clearance_table.resize((N + 1) * (L + 1));
    for (auto& table : d.base_hole_to_hole_tables) table.resize(L + 1);

    for (std::size_t l = 0; l <= L; ++l) {
        const int lid = (l < L) ? static_cast<int>(l) : -1;
        for (const std::optional<bool> same_net : {std::optional<bool>{}, std::optional<bool>{false}, std::optional<bool>{true}})
            d.base_hole_to_hole_tables[Impl::net_case(same_net)][l] = d.compute_base_hole_to_hole(lid, same_net);
    }
    for (std::size_t n = 0; n <= N; ++n) {
        const int nid = (n < N) ? static_cast<int>(n) : -1;
        for (std::size_t l = 0; l <= L; ++l) {
            const int lid = (l < L) ? static_cast<int>(l) : -1;
            const std::size_t slot = n * (L + 1) + l;
            d.pre_custom_width_table[slot] = d.compute_pre_custom_width(nid, lid);
            d.base_width_table[slot] = d.compute_base_width(nid, lid);
            d.base_clearance_table[slot] = d.compute_base_single_clearance(nid, lid);
            d.base_hole_clearance_table[slot] = d.compute_base_hole_clearance(nid, lid);
        }
    }
    d.net_base_max_clearance.assign(N + 1, 0.0);
    for (std::size_t n = 0; n <= N; ++n) {
        double mc = 0.0;
        for (std::size_t l = 0; l <= L; ++l) {
            mc = std::max(mc, d.base_clearance_table[n * (L + 1) + l].effective_um);
        }
        d.net_base_max_clearance[n] = mc;
    }
    for (std::size_t ri = 0; ri < d.compiled_rules.size(); ++ri) {
        const auto& r = d.compiled_rules[ri];
        double bound = 0.0;
        bool has_clr = false;
        for (const auto& c : r.raw.constraints) {
            if (c.kind == "clearance") {
                has_clr = true;
                bound = std::max({bound, c.min_um.value_or(0.0), c.opt_um.value_or(0.0), c.max_um.value_or(0.0)});
            }
        }
        if (!has_clr) continue;
        Impl::ClearanceRuleBound rb;
        rb.rule_idx = ri;
        rb.bound_um = bound;
        rb.net_pair_dep = Impl::expr_has_net_pair_dep(*r.expr);
        rb.can_a.assign(N + 1, 0);
        rb.can_b.assign(N + 1, 0);
        for (std::size_t n = 0; n <= N; ++n) {
            const int nid = (n < N) ? static_cast<int>(n) : -1;
            rb.can_a[n] = d.expr_possible_nets_only(*r.expr, nid, -1, false, true).can_be_true ? 1 : 0;
            rb.can_b[n] = d.expr_possible_nets_only(*r.expr, -1, nid, true, false).can_be_true ? 1 : 0;
        }
        d.clearance_rule_bounds.push_back(std::move(rb));
    }

    // 7. Index netless pads & mounting holes from pcb.footprints (preserving oval/slotted drills!).
    const bool area_holes = eng.has_area_hole_rules();
    const bool check_holes = area_holes || eng.net_hole_distances().has_value();
    const double board_hole_clr = d.board_rules.min_hole_clearance_um.value_or(0.0);
    const double board_min_clr = d.base_clearance_table[N * (L + 1) + L].effective_um;
    for (const auto& fp : pcb.footprints) {
        const auto nodes = fp.top_level_index < pcb.root.items.size()
                               ? pcb.root.items[fp.top_level_index].find_all("pad") : std::vector<const KiCadSExpr*>{};
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& pad = fp.pads[i];
            const bool is_netless = (pad.net_id <= 0 && pad.net_name.empty());
            const bool is_npth = (pad.pad_type == "np_thru_hole");
            if (check_holes && pad.drill_um > 0) {
                const auto* node = i < nodes.size() ? nodes[i] : nullptr;
                d.area_pad_holes.push_back(detail::make_pad_hole(
                    pad, node, fp.reference + "." + pad.pad_number, is_npth ? -1 : eng.net_index(pad.net_name),
                    area_holes, d.warnings));
            }
            if (!is_netless && !is_npth) continue;

            NetlessPadObstacle obs;
            obs.footprint_ref = fp.reference;
            obs.pad_number = pad.pad_number;
            obs.uuid = pad.uuid;
            obs.pad_type = pad.pad_type;
            obs.position_um = pad.position_um;
            obs.hole_position_um = pad.position_um;
            obs.drill_um = pad.drill_um;

            ParsedPadDrill dr;
            dr.size_um = {pad.drill_um, pad.drill_um};
            dr.rotation_deg = pad.rotation_deg;
            if (!pad.uuid.empty()) {
                auto it = pad_drills_by_uuid.find(pad.uuid);
                if (it != pad_drills_by_uuid.end()) dr = it->second;
            } else {
                auto it = pad_drills_by_ref_pin.find({fp.reference, pad.pad_number});
                if (it != pad_drills_by_ref_pin.end()) dr = it->second;
            }
            if (dr.size_um.x > 0.0 || dr.size_um.y > 0.0) {
                obs.drill_um = std::max(dr.size_um.x, dr.size_um.y);
                obs.drill_size_um = dr.size_um;
                obs.drill_is_oval = dr.is_oval;
                obs.hole_shape = build_drill_shape(pad.position_um, dr);
                obs.hole_bbox_um = obs.hole_shape.bbox();
            }

            obs.is_mounting_hole = is_npth || (is_netless && pad.pad_type == "thru_hole" && obs.drill_um > 0.0);
            // KiCad gives a plated hole copper on each layer, whatever its layer list says.
            const bool on_each_layer = pad.pad_type == "thru_hole" ||
                                       (!pad.has_layer_list && pad.copper_layers.empty());
            const bool ring = pad.size_um.x > dr.size_um.x || pad.size_um.y > dr.size_um.y;
            obs.has_copper = (!is_npth || ring) && (on_each_layer || !pad.copper_layers.empty()) &&
                             (pad.size_um.x > 0.0 || pad.size_um.y > 0.0);
            // A paste or mask aperture has no copper and no hole: it is not an obstacle.
            if (!obs.has_copper && obs.drill_um <= 0.0) continue;
            if (obs.has_copper) {
                obs.copper_shape = pad.copper_shape_world();
                obs.copper_bbox_um = obs.copper_shape.bbox();
                if (pad.pad_shape == "custom" && i < nodes.size() && nodes[i]->find("primitives")) {
                    bool complete = false;
                    obs.custom_copper = extract_pad_copper_shapes(pad, nodes[i], complete);
                    if (!complete) d.errors.push_back("cannot check all copper of custom pad " + fp.reference + "." +
                                                       pad.pad_number + " without a net");
                    if (!obs.custom_copper.empty()) obs.custom_copper.pop_back();  // anchor already included
                    for (const auto& shape : obs.custom_copper) obs.copper_bbox_um.add(shape.bbox());
                }
                if (!on_each_layer) {
                    for (const auto& cl : pad.copper_layers) obs.layer_mask |= d.match_layer_mask(cl);
                }
                if (obs.layer_mask == 0) obs.layer_mask = d.all_layers_mask;
            } else {
                obs.layer_mask = d.all_layers_mask;
            }

            double pad_clr = std::max(board_min_clr, d.netless_pad_clearance_floor_um);
            if (auto ov = d.lookup_pad_override(pad.uuid, fp.reference)) {
                pad_clr = std::max(pad_clr, ov->first);
            } else {
                auto it = d.pad_clearance_by_ref_pin.find({fp.reference, pad.pad_number});
                if (it != d.pad_clearance_by_ref_pin.end()) pad_clr = std::max(pad_clr, it->second);
            }
            obs.copper_clearance_um = pad_clr;
            obs.hole_clearance_um = obs.is_mounting_hole
                                        ? std::max({board_hole_clr, d.fallback_mounting_hole_ring_um, pad_clr})
                                        : std::max(board_hole_clr, pad_clr);
            d.netless_obstacles.push_back(std::move(obs));
        }
    }

    // 8. Pre-compile per-layer routing cost multipliers (default 1.0).
    d.layer_cost.assign(L, 1.0);
    for (const auto& lc : config.layer_cost_multipliers) {
        if (!std::isfinite(lc.multiplier) || lc.multiplier <= 0.0) {
            d.errors.push_back("invalid layer cost multiplier for '" + lc.layer_name +
                               "': must be finite and > 0");
            continue;
        }
        auto it = d.layer_map.find(lc.layer_name);
        if (it == d.layer_map.end()) {
            d.warnings.push_back("layer cost multiplier references unknown layer '" + lc.layer_name + "'");
            continue;
        }
        d.layer_cost[static_cast<std::size_t>(it->second)] = lc.multiplier;
        d.manual_layer_costs |= std::uint64_t{1} << it->second;
    }

    // 9. Pre-compile per-net allowed-layer bitmasks (reject empty masks with explicit error).
    d.allowed_layers.assign(N, d.all_layers_mask);
    for (const auto& nr : config.net_layer_restrictions) {
        std::uint64_t rmask = 0;
        for (const auto& pat : nr.allowed_layers) {
            const std::uint64_t m = d.match_layer_mask(pat);
            if (m == 0) {
                d.errors.push_back("allowed-layer restriction for '" + nr.pattern +
                                   "' names unknown layer '" + pat + "'");
            }
            rmask |= m;
        }
        if (rmask == 0) {
            d.errors.push_back("allowed-layer restriction for '" + nr.pattern + "' resolves to an empty layer mask");
            continue;
        }
        int matched_nets = 0;
        for (std::size_t i = 0; i < N; ++i) {
            const bool match = (nr.target == NetLayerRestriction::Target::Net)
                                   ? glob_match(nr.pattern, d.nets[i])
                                   : d.net_has_class(static_cast<int>(i), nr.pattern);
            if (!match) continue;
            ++matched_nets;
            d.allowed_layers[i] &= rmask;
            if (d.allowed_layers[i] == 0) {
                d.errors.push_back("net '" + d.nets[i] +
                                   "' has empty allowed-layer mask after intersecting layer restrictions");
            }
        }
        if (matched_nets == 0) {
            d.warnings.push_back("allowed-layer restriction '" + nr.pattern + "' matched no net");
        }
    }

    // 10. Pre-compile --no-neckdown-classes guard per net (O(1)).
    d.no_neckdown.assign(N, 0);
    for (const auto& cls_pat : config.no_neckdown_classes) {
        for (std::size_t i = 0; i < N; ++i) {
            if (d.net_has_class(static_cast<int>(i), cls_pat)) {
                d.no_neckdown[i] = 1;
            }
        }
    }

    // 11. Pre-compile symmetric O(1) pairwise --keep-away table via equivalence-class compression.
    {
        const std::size_t R = config.keep_away_rules.size();
        std::vector<std::uint8_t> ka_valid(R, 1);
        for (std::size_t r = 0; r < R; ++r) {
            const auto& rule = config.keep_away_rules[r];
            auto check_ka = [&](const char* label, double v) {
                if (!std::isfinite(v) || v < 0.0) {
                    d.errors.push_back("keep-away rule '" + rule.name + "': invalid " + label +
                                       " (must be finite and >= 0)");
                    ka_valid[r] = 0;
                }
            };
            check_ka("min_clearance_um", rule.min_clearance_um);
            check_ka("soft_distance_um", rule.soft_distance_um);
            check_ka("soft_cost_penalty", rule.soft_cost_penalty);
        }
        std::vector<std::vector<std::uint8_t>> sigs(N);
        auto selector_matches = [&](const KeepAwaySelector& sel, std::size_t ni) -> bool {
            return (sel.kind == KeepAwaySelector::Kind::Net)
                       ? glob_match(sel.pattern, d.nets[ni])
                       : d.net_has_class(static_cast<int>(ni), sel.pattern);
        };
        for (std::size_t i = 0; i < N; ++i) {
            sigs[i].resize(R, 0);
            for (std::size_t r = 0; r < R; ++r) {
                if (!ka_valid[r]) continue;
                std::uint8_t bits = 0;
                if (selector_matches(config.keep_away_rules[r].group_a, i)) bits |= 1u;
                if (selector_matches(config.keep_away_rules[r].group_b, i)) bits |= 2u;
                sigs[i][r] = bits;
            }
        }
        // Keep byte order explicit. GCC 13 and 14 diagnose an impossible memcmp
        // length in libstdc++'s vector comparison at -O3.
        const auto by_byte = [](const auto& a, const auto& b) {
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                                [](auto x, auto y) { return x < y; });
        };
        std::map<std::vector<std::uint8_t>, int, decltype(by_byte)> sig_to_group(by_byte);
        std::vector<std::vector<std::uint8_t>> group_sigs;
        d.keep_away_group.assign(N, -1);
        for (std::size_t i = 0; i < N; ++i) {
            auto it = sig_to_group.find(sigs[i]);
            if (it == sig_to_group.end()) {
                const int gid = static_cast<int>(group_sigs.size());
                sig_to_group.emplace(sigs[i], gid);
                group_sigs.push_back(sigs[i]);
                d.keep_away_group[i] = gid;
            } else {
                d.keep_away_group[i] = it->second;
            }
        }
        const int G = static_cast<int>(group_sigs.size());
        d.num_keep_away_groups = G;
        d.keep_away_group_size.assign(static_cast<std::size_t>(G), 0);
        for (int g : d.keep_away_group) {
            if (g >= 0 && g < G) ++d.keep_away_group_size[static_cast<std::size_t>(g)];
        }
        d.keep_away_matrix.assign(static_cast<std::size_t>(G) * static_cast<std::size_t>(G), KeepAwayQuery{});
        for (int ga = 0; ga < G; ++ga) {
            for (int gb = ga; gb < G; ++gb) {
                KeepAwayQuery q;
                std::vector<KeepAwaySoftBand> raw_bands;
                for (std::size_t r = 0; r < R; ++r) {
                    if (!ka_valid[r]) continue;
                    const std::uint8_t ba = group_sigs[static_cast<std::size_t>(ga)][r];
                    const std::uint8_t bb = group_sigs[static_cast<std::size_t>(gb)][r];
                    const bool match = ((ba & 1u) && (bb & 2u)) || ((ba & 2u) && (bb & 1u));
                    if (!match) continue;
                    const auto& rule = config.keep_away_rules[r];
                    if (rule.min_clearance_um > q.hard_clearance_um) {
                        q.hard_clearance_um = rule.min_clearance_um;
                        q.hard_rule_index = static_cast<int>(r);
                    }
                    if (rule.soft_distance_um > 0.0 && rule.soft_cost_penalty > 0.0) {
                        raw_bands.push_back({rule.soft_distance_um, rule.soft_cost_penalty, static_cast<int>(r)});
                    }
                }
                if (!raw_bands.empty()) {
                    std::sort(raw_bands.begin(), raw_bands.end(),
                              [](const KeepAwaySoftBand& x, const KeepAwaySoftBand& y) {
                                  if (x.distance_um != y.distance_um) return x.distance_um > y.distance_um;
                                  if (x.cost_penalty != y.cost_penalty) return x.cost_penalty > y.cost_penalty;
                                  return x.rule_index < y.rule_index;
                              });
                    double max_pen = 0.0;
                    for (const auto& b : raw_bands) {
                        if (b.cost_penalty > max_pen + kEpsUm) {
                            q.soft_bands.push_back(b);
                            max_pen = b.cost_penalty;
                        }
                    }
                    std::reverse(q.soft_bands.begin(), q.soft_bands.end());
                    q.soft_distance_um = q.soft_bands.back().distance_um;
                    q.soft_cost_penalty = q.soft_bands.front().cost_penalty;
                    q.soft_rule_index = q.soft_bands.front().rule_index;
                }
                d.keep_away_matrix[static_cast<std::size_t>(ga) * static_cast<std::size_t>(G) +
                                   static_cast<std::size_t>(gb)] = q;
                d.keep_away_matrix[static_cast<std::size_t>(gb) * static_cast<std::size_t>(G) +
                                   static_cast<std::size_t>(ga)] = q;
            }
        }
    }

    // 12. Compile Kelvin sense star-point groups (sense:REF.PAD).
    //     Reject groups with zero valid sense pads; retain ALL groups per net!
    for (const auto& kg : config.extra_kelvin_groups) {
        parsed_kelvin_groups.push_back(kg);
    }
    for (const auto& kg : parsed_kelvin_groups) {
        std::string ref, pad_num;
        if (!parse_kelvin_group_name(kg.group_name, ref, pad_num)) {
            d.errors.push_back("invalid Kelvin sense group name '" + kg.group_name + "' (expected sense:REF.PAD)");
            continue;
        }
        const KiCadPad* star = pcb.find_pad(ref, pad_num);
        if (!star) {
            d.errors.push_back("Kelvin group '" + kg.group_name + "': star pad " + ref + "." + pad_num +
                               " not found on board");
            continue;
        }
        if (star->net_name.empty()) {
            d.errors.push_back("Kelvin group '" + kg.group_name + "': star pad " + ref + "." + pad_num +
                               " has no net");
            continue;
        }
        std::vector<Shape> star_shapes;
        std::string star_shape_err;
        if (!extract_exact_kelvin_pad_shapes(pcb, *star, star_shapes, star_shape_err)) {
            d.errors.push_back("Kelvin group '" + kg.group_name + "': star pad " + ref + "." + pad_num +
                               " " + star_shape_err);
            continue;
        }
        KelvinSenseRule kr_rule;
        kr_rule.group_name = kg.group_name;
        kr_rule.star_footprint_ref = star->footprint_ref;
        kr_rule.star_pad_number = star->pad_number;
        kr_rule.star_pad_uuid = star->uuid;
        kr_rule.net_name = star->net_name;
        auto nit = d.net_map.find(star->net_name);
        kr_rule.net_idx = (nit != d.net_map.end()) ? nit->second : -1;
        kr_rule.star_position_um = star->position_um;
        kr_rule.star_copper_shape = star_shapes.front();
        kr_rule.star_copper_shapes = std::move(star_shapes);
        for (const auto& cl : pad_effective_copper_layers(pcb, *star)) {
            kr_rule.star_layer_mask |= d.match_layer_mask(cl);
        }
        if (kr_rule.star_layer_mask == 0) kr_rule.star_layer_mask = d.all_layers_mask;

        std::set<std::string> sense_uuids;
        std::set<std::pair<std::string, std::string>> sense_ref_pins;
        auto add_sense_pad = [&](const KiCadPad* p) {
            if (!p || p == star) return;
            if (p->footprint_ref == star->footprint_ref && p->pad_number == star->pad_number) return;
            if (p->net_name != star->net_name) return;
            if (!p->uuid.empty() && sense_uuids.insert(p->uuid).second) {
                kr_rule.sense_pad_uuids.push_back(p->uuid);
            }
            if (sense_ref_pins.insert({p->footprint_ref, p->pad_number}).second) {
                kr_rule.sense_ref_pads.push_back({p->footprint_ref, p->pad_number});
            }
        };

        for (const auto& muuid : kg.member_uuids) {
            if (const auto* p = pcb.find_pad_by_uuid(muuid)) {
                add_sense_pad(p);
            } else {
                for (const auto& fp : pcb.footprints) {
                    if (fp.uuid == muuid) {
                        for (const auto& fp_pad : fp.pads) add_sense_pad(&fp_pad);
                    }
                }
            }
        }
        for (const auto& [mref, mpad] : kg.member_ref_pads) {
            add_sense_pad(pcb.find_pad(mref, mpad));
        }

        if (kr_rule.sense_ref_pads.empty()) {
            d.errors.push_back("Kelvin group '" + kg.group_name + "' resolved zero valid sense pads on net '" +
                               star->net_name + "'");
            continue;
        }

        for (const auto* p : pcb.pads_on_net(star->net_name)) {
            if (p == star) continue;
            if (p->footprint_ref == star->footprint_ref && p->pad_number == star->pad_number) continue;
            if (sense_ref_pins.count({p->footprint_ref, p->pad_number}) != 0) continue;
            if (!p->uuid.empty()) kr_rule.power_pad_uuids.push_back(p->uuid);
        }

        if (kr_rule.net_idx >= 0) {
            d.kelvin_by_net[kr_rule.net_idx].push_back(d.kelvin_rules.size());
        }
        d.kelvin_rules.push_back(std::move(kr_rule));
    }

    // 13. Validate and compile escalation policy & active fab floor (reject NaN/Inf/negative!).
    d.escalation = config.escalation;
    auto validate_policy_dim = [&](const char* label, double v) -> bool {
        if (!std::isfinite(v) || v < 0.0) {
            d.errors.push_back(std::string("invalid escalation policy dimension '") + label +
                               "': must be finite and >= 0");
            return false;
        }
        return true;
    };
    validate_policy_dim("neckdown_width_um", d.escalation.neckdown_width_um);
    validate_policy_dim("copper_weight_oz", d.escalation.copper_weight_oz);
    FabFloorSpec floor = fab_tier_preset(d.escalation.fab_tier);
    if (d.escalation.copper_weight_oz > 0.0) {
        floor = fab_floor_for_copper_weight(floor, d.escalation.copper_weight_oz);
    }
    if (d.escalation.overrides.min_track_width_um &&
        validate_policy_dim("min_track_width_um", *d.escalation.overrides.min_track_width_um)) {
        floor.min_track_width_um = *d.escalation.overrides.min_track_width_um;
    }
    if (d.escalation.overrides.min_clearance_um &&
        validate_policy_dim("min_clearance_um", *d.escalation.overrides.min_clearance_um)) {
        floor.min_clearance_um = *d.escalation.overrides.min_clearance_um;
    }
    if (d.escalation.overrides.min_via_diameter_um &&
        validate_policy_dim("min_via_diameter_um", *d.escalation.overrides.min_via_diameter_um)) {
        floor.min_via_diameter_um = *d.escalation.overrides.min_via_diameter_um;
    }
    if (d.escalation.overrides.min_via_drill_um &&
        validate_policy_dim("min_via_drill_um", *d.escalation.overrides.min_via_drill_um)) {
        floor.min_via_drill_um = *d.escalation.overrides.min_via_drill_um;
    }
    if (d.escalation.overrides.min_hole_clearance_um &&
        validate_policy_dim("min_hole_clearance_um", *d.escalation.overrides.min_hole_clearance_um)) {
        floor.min_hole_clearance_um = *d.escalation.overrides.min_hole_clearance_um;
    }
    d.active_fab_floor = floor;

    // 14. Index the netless obstacles. No clearance can be larger than the bounds below.
    auto bound_um = [&](const std::vector<ResolvedScalarRule>& table, std::string_view kind) {
        double bound = 0.0;
        for (const auto& entry : table) bound = std::max(bound, entry.effective_um);
        for (const auto& rule : d.compiled_rules) {
            for (const auto& c : rule.raw.constraints) {
                if (c.kind == kind) bound = std::max({bound, c.min_um.value_or(0.0), c.opt_um.value_or(0.0)});
            }
        }
        return bound;
    };
    const double clearance_bound = std::max(board_min_clr, bound_um(d.base_clearance_table, "clearance"));
    const double hole_bound = std::max(board_hole_clr, bound_um(d.base_hole_clearance_table, "hole_clearance"));
    d.hole_clearance_bound_um = hole_bound;
    d.hole_to_hole_bound_um = d.board_rules.min_hole_to_hole_um.value_or(0.0);
    for (const auto& table : d.base_hole_to_hole_tables)
        d.hole_to_hole_bound_um = std::max(d.hole_to_hole_bound_um, bound_um(table, "hole_to_hole"));
    constexpr double kSlackUm = 1.0;  // more than the rounding of the box tests
    for (const auto& obs : d.netless_obstacles) {
        Impl::ObstacleReach r;
        if (obs.has_copper && !obs.copper_bbox_um.empty())
            r.copper = obs.copper_bbox_um.inflated(std::max(clearance_bound, obs.copper_clearance_um) + kSlackUm);
        const Box hole = obs.hole_bbox_um.empty() ? obs.hole_shape.bbox() : obs.hole_bbox_um;
        if (obs.drill_um > 0.0 && !hole.empty())
            r.hole = hole.inflated(std::max(hole_bound, obs.hole_clearance_um) + kSlackUm);
        d.obstacle_area.add(r.copper);
        d.obstacle_area.add(r.hole);
        d.obstacle_reach.push_back(r);
    }
    const std::size_t obstacle_count = d.obstacle_reach.size();
    d.obstacle_cells = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(obstacle_count))), 1, 64);
    d.obstacle_grid.resize(static_cast<std::size_t>(d.obstacle_cells * d.obstacle_cells) + 1);
    for (std::size_t i = 0; i < obstacle_count; ++i) {
        Box both = d.obstacle_reach[i].copper;
        both.add(d.obstacle_reach[i].hole);
        if (both.empty()) continue;
        const int id = static_cast<int>(i);
        const Box& area = d.obstacle_area;
        for (int y = d.obstacle_cell(both.y0, area.y0, area.y1); y <= d.obstacle_cell(both.y1, area.y0, area.y1); ++y) {
            for (int x = d.obstacle_cell(both.x0, area.x0, area.x1); x <= d.obstacle_cell(both.x1, area.x0, area.x1); ++x)
                d.obstacle_grid[static_cast<std::size_t>(y * d.obstacle_cells + x)].push_back(id);
        }
        d.obstacle_grid.back().push_back(id);
    }

    return eng;
}

// ---------------------------------------------------------------------------
// Accessors
// ---------------------------------------------------------------------------

bool DruRuleEngine::ok() const { return impl_->errors.empty(); }
bool DruRuleEngine::has_fatal_errors() const { return impl_->errors.size() > impl_->non_fatal_error_count; }
const std::vector<std::string>& DruRuleEngine::errors() const { return impl_->errors; }
const std::vector<std::string>& DruRuleEngine::warnings() const { return impl_->warnings; }
int DruRuleEngine::num_layers() const { return static_cast<int>(impl_->layers.size()); }
int DruRuleEngine::num_nets() const { return static_cast<int>(impl_->nets.size()); }

int DruRuleEngine::layer_index(std::string_view canonical_name) const {
    auto it = impl_->layer_map.find(std::string(canonical_name));
    return (it == impl_->layer_map.end()) ? -1 : it->second;
}

const std::string& DruRuleEngine::layer_name(int layer_idx) const {
    if (layer_idx < 0 || layer_idx >= static_cast<int>(impl_->layers.size())) return kEmptyString;
    return impl_->layers[static_cast<std::size_t>(layer_idx)];
}

int DruRuleEngine::net_index(std::string_view net_name) const {
    auto it = impl_->net_map.find(std::string(net_name));
    return (it == impl_->net_map.end()) ? -1 : it->second;
}

const std::string& DruRuleEngine::net_name(int net_idx) const {
    if (net_idx < 0 || net_idx >= static_cast<int>(impl_->nets.size())) return kEmptyString;
    return impl_->nets[static_cast<std::size_t>(net_idx)];
}

const std::vector<std::string>& DruRuleEngine::net_classes_for(int net_idx) const {
    if (net_idx < 0 || net_idx >= static_cast<int>(impl_->net_classes.size())) return kEmptyStringVec;
    return impl_->net_classes[static_cast<std::size_t>(net_idx)];
}

bool DruRuleEngine::is_diff_pair_net(int net_idx) const {
    if (net_idx < 0 || net_idx >= static_cast<int>(impl_->net_is_diff_pair.size())) return false;
    return impl_->net_is_diff_pair[static_cast<std::size_t>(net_idx)] != 0;
}

// ---------------------------------------------------------------------------
// Hot-loop rule resolution queries
// ---------------------------------------------------------------------------

ResolvedScalarRule DruRuleEngine::query_track_width(const WidthQuery& q) const {
    const Impl& d = *impl_;
    const double board_min = d.board_rules.min_track_width_um.value_or(0.0);
    const std::size_t slot = d.table_idx(q.net_idx, q.layer_idx);

    // Fast path: only skip area-rule scan when no rule can match without an area overlap!
    const bool has_geom = q.point_um.has_value() || q.segment_um.has_value();
    if (!d.has_non_bbox_area_rule && q.item_type == DruItemType::Track) {
        if (d.area_rule_indices.empty() || !has_geom) return d.base_width_table[slot];
        if (q.layer_idx >= 0 && q.layer_idx < static_cast<int>(d.layers.size())) {
            const Box& layer_bb = d.active_area_rule_bbox_per_layer[static_cast<std::size_t>(q.layer_idx)];
            if (!d.geom_hits_bbox(q.point_um, q.segment_um, layer_bb, std::max(0.0, q.geom_expand_um))) {
                return d.base_width_table[slot];
            }
        }
    }

    ResolvedScalarRule out = d.pre_custom_width_table[slot];
    const EvalEnv env = environment(q);
    for (const auto& r : d.compiled_rules) {
        if (r.uses_b) continue;
        const DruConstraint* matched_c = nullptr;
        for (const auto& c : r.raw.constraints) {
            if (c.kind == "track_width") {
                matched_c = &c;
                break;
            }
        }
        if (!matched_c) continue;
        if (!d.rule_matches(r, env, false)) continue;
        apply_scalar_bounds(out, *matched_c, board_min, true, r.raw.name, r.raw.priority);
        break;
    }
    enforce_board_min_floor(out, board_min);
    return out;
}

DruClearanceMetrics* DruRuleEngine::clearance_metrics() const { return impl_->metrics.get(); }

DruClearanceTableInfo DruRuleEngine::clearance_table_info() const { return impl_->clearance_info; }

ResolvedScalarRule DruRuleEngine::query_clearance(const ClearanceQuery& q) const {
    return impl_->resolve_clearance_impl(q, true);
}

namespace {

void mark_base_winner(RuleExplanation& trace, std::size_t end) {
    const auto& result = trace.effective;
    if (result.source_kind == RuleSourceKind::CustomDruRule) return;
    if (end) {
        trace.candidates[end - 1].status = "winner";
    } else {
        trace.candidates.push_back({result.source_name, "", 0, 0, 0, "winner",
                                    result.min_um, result.opt_um, result.max_um});
    }
}

}  // namespace

RuleExplanation DruRuleEngine::explain_rule(const ClearanceQuery& q) const {
    RuleExplanation trace{"clearance", query_clearance(q), {}};
    const auto& d = *impl_;
    const int layer = q.layer_idx < num_layers() ? q.layer_idx : -1;
    const auto a = d.compute_base_single_clearance(q.net_a, layer, &trace);
    auto end = trace.candidates.size();
    if (q.net_b != q.net_a) {
        const auto b = d.compute_base_single_clearance(q.net_b, layer, &trace);
        if (b.effective_um > a.effective_um + kEpsUm) end = trace.candidates.size();
    }
    for (const auto& local : {d.lookup_pad_override(q.pad_uuid_a, q.footprint_ref_a),
                              d.lookup_pad_override(q.pad_uuid_b, q.footprint_ref_b)}) {
        if (!local) continue;
        trace.candidates.push_back({local->second.second, d.source_stem + ".kicad_pcb",
                                    d.source_line(local->second.second), 0, 0,
                                    "overridden", local->first, {}, {}});
        if (trace.effective.source_name == local->second.second) end = trace.candidates.size();
    }
    d.trace_custom(trace, environment(q), !q.single_net);
    const auto ka = d.lookup_keep_away(q.net_a, q.net_b);
    if (ka.hard_clearance_um > 0) {
        trace.candidates.push_back({"keep_away:" + std::to_string(ka.hard_rule_index), "", 0, 0, 0,
                                    "overridden", ka.hard_clearance_um, {}, {}});
        if (trace.effective.source_kind == RuleSourceKind::KeepAwayHard) end = trace.candidates.size();
    }
    mark_base_winner(trace, end);
    return trace;
}

RuleExplanation DruRuleEngine::explain_rule(const WidthQuery& q) const {
    RuleExplanation trace{"track_width", query_track_width(q), {}};
    impl_->compute_base_width(q.net_idx, q.layer_idx < num_layers() ? q.layer_idx : -1, &trace);
    mark_base_winner(trace, trace.candidates.size());
    impl_->trace_custom(trace, environment(q), false);
    return trace;
}

std::string RuleExplanation::to_json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "{\"schema_version\":1,\"constraint\":" << json_escape(constraint)
        << ",\"effective_um\":" << effective.effective_um << ",\"winner\":" << json_escape(effective.source_name)
        << ",\"source_kind\":" << json_escape(rule_source_kind_name(effective.source_kind))
        << ",\"conflict\":" << (effective.conflict ? "true" : "false")
        << ",\"conflict_reason\":" << json_escape(effective.conflict_reason) << ",\"candidates\":[";
    bool comma = false;
    for (const auto& c : candidates) {
        out << (comma ? "," : "") << "{\"name\":" << json_escape(c.name)
            << ",\"source_file\":" << json_escape(c.source_file) << ",\"line\":" << c.line
            << ",\"priority\":" << c.priority << ",\"source_order\":" << c.source_order
            << ",\"status\":" << json_escape(c.status);
        if (!c.condition.empty()) out << ",\"condition\":" << json_escape(c.condition);
        if (!c.layer.empty()) out << ",\"layer\":" << json_escape(c.layer);
        if (c.min_um) out << ",\"min_um\":" << *c.min_um;
        if (c.opt_um) out << ",\"opt_um\":" << *c.opt_um;
        if (c.max_um) out << ",\"max_um\":" << *c.max_um;
        out << "}";
        comma = true;
    }
    out << "],\"overridden\":[";
    comma = false;
    for (const auto& c : candidates) if (c.status == "overridden") {
        out << (comma ? "," : "") << json_escape(c.name);
        comma = true;
    }
    return out.str() + "]}";
}

ResolvedScalarRule DruRuleEngine::query_edge_clearance(const ClearanceQuery& q) const {
    auto* metrics = clearance_metrics();
    if (!metrics) return query_clearance(q);
    const auto start = std::chrono::steady_clock::now();
    auto result = impl_->resolve_clearance_impl(q, true, metrics);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
    metrics->query_ns.fetch_add(static_cast<std::uint64_t>(ns), std::memory_order_relaxed);
    metrics->queries.fetch_add(1, std::memory_order_relaxed);
    return result;
}

double DruRuleEngine::pair_clearance_bound_um() const {
    double bound = 0;
    for (const auto& entry : impl_->base_clearance_table) bound = std::max(bound, entry.effective_um);
    for (const auto& pair : impl_->keep_away_matrix) bound = std::max(bound, pair.hard_clearance_um);
    for (const auto& rule : impl_->compiled_rules) {
        for (const auto& c : rule.raw.constraints)
            if (c.kind == "clearance")
                bound = std::max({bound, c.min_um.value_or(0), c.opt_um.value_or(0), c.max_um.value_or(0)});
    }
    return bound;
}

double DruRuleEngine::net_pair_clearance_bound_um(int net_idx) const {
    const Impl& d = *impl_;
    const std::size_t N = d.nets.size();
    const std::size_t slot = (net_idx >= 0 && static_cast<std::size_t>(net_idx) < N)
                                 ? static_cast<std::size_t>(net_idx)
                                 : N;
    double bound = slot < d.net_base_max_clearance.size() ? d.net_base_max_clearance[slot] : 0.0;
    if (net_idx >= 0 && net_idx < static_cast<int>(d.keep_away_group.size()) && d.num_keep_away_groups > 0) {
        const int ga = d.keep_away_group[static_cast<std::size_t>(net_idx)];
        if (ga >= 0) {
            for (int gb = 0; gb < d.num_keep_away_groups; ++gb) {
                const auto& ka =
                    d.keep_away_matrix[static_cast<std::size_t>(ga) * static_cast<std::size_t>(d.num_keep_away_groups) +
                                       static_cast<std::size_t>(gb)];
                bound = std::max(bound, ka.hard_clearance_um);
            }
        }
    }
    for (const auto& rb : d.clearance_rule_bounds) {
        if ((slot < rb.can_a.size() && rb.can_a[slot]) || (slot < rb.can_b.size() && rb.can_b[slot])) {
            bound = std::max(bound, rb.bound_um);
        }
    }
    return bound;
}

double DruRuleEngine::pair_clearance_upper_bound_um(int net_a, int net_b) const {
    const Impl& d = *impl_;
    const std::size_t N = d.nets.size();
    const std::size_t ia = (net_a >= 0 && static_cast<std::size_t>(net_a) < N) ? static_cast<std::size_t>(net_a) : N;
    const std::size_t ib = (net_b >= 0 && static_cast<std::size_t>(net_b) < N) ? static_cast<std::size_t>(net_b) : N;
    double bound = 0.0;
    if (ia < d.net_base_max_clearance.size()) bound = std::max(bound, d.net_base_max_clearance[ia]);
    if (ib < d.net_base_max_clearance.size()) bound = std::max(bound, d.net_base_max_clearance[ib]);
    bound = std::max(bound, d.lookup_keep_away(net_a, net_b).hard_clearance_um);
    for (const auto& rb : d.clearance_rule_bounds) {
        const bool ab = (ia < rb.can_a.size() && rb.can_a[ia]) && (ib < rb.can_b.size() && rb.can_b[ib]);
        const bool ba = (ib < rb.can_a.size() && rb.can_a[ib]) && (ia < rb.can_b.size() && rb.can_b[ia]);
        if (!ab && !ba) continue;
        if (rb.net_pair_dep) {
            const auto& expr = *d.compiled_rules[rb.rule_idx].expr;
            const bool ok_ab = ab && d.expr_possible_nets_only(expr, net_a, net_b, false, false).can_be_true;
            const bool ok_ba = ba && d.expr_possible_nets_only(expr, net_b, net_a, false, false).can_be_true;
            if (!ok_ab && !ok_ba) continue;
        }
        bound = std::max(bound, rb.bound_um);
    }
    return bound;
}

bool DruRuleEngine::pair_may_have_custom_clearance(int net_a, int net_b) const {
    const Impl& d = *impl_;
    const std::size_t N = d.nets.size();
    const std::size_t ia = (net_a >= 0 && static_cast<std::size_t>(net_a) < N) ? static_cast<std::size_t>(net_a) : N;
    const std::size_t ib = (net_b >= 0 && static_cast<std::size_t>(net_b) < N) ? static_cast<std::size_t>(net_b) : N;
    for (const auto& rb : d.clearance_rule_bounds) {
        const bool ab = (ia < rb.can_a.size() && rb.can_a[ia]) && (ib < rb.can_b.size() && rb.can_b[ib]);
        const bool ba = (ib < rb.can_a.size() && rb.can_a[ib]) && (ia < rb.can_b.size() && rb.can_b[ia]);
        if (!ab && !ba) continue;
        if (rb.net_pair_dep) {
            const auto& expr = *d.compiled_rules[rb.rule_idx].expr;
            const bool ok_ab = ab && d.expr_possible_nets_only(expr, net_a, net_b, false, false).can_be_true;
            const bool ok_ba = ba && d.expr_possible_nets_only(expr, net_b, net_a, false, false).can_be_true;
            if (!ok_ab && !ok_ba) continue;
        }
        return true;
    }
    return false;
}

ResolvedScalarRule DruRuleEngine::query_hole_clearance(
    int net_idx, int layer_idx, std::optional<Vec2> pos, DruItemType hole_type,
    std::optional<Vec2> track_pos, std::optional<std::pair<Vec2, Vec2>> track_segment) const {
    const Impl& d = *impl_;
    const double board_min = d.board_rules.min_hole_clearance_um.value_or(0.0);
    if (!pos && !track_pos && !track_segment && hole_type == DruItemType::Hole && !d.has_non_bbox_area_rule) {
        return d.base_hole_clearance_table[d.table_idx(net_idx, layer_idx)];
    }

    ResolvedScalarRule out = d.pre_custom_hole_clearance();
    EvalEnv env;
    env.net_a = net_idx;
    env.layer_a = layer_idx;
    env.layer_b = layer_idx;
    env.type_a = DruItemType::Track;
    env.type_b = hole_type;
    env.segment_a_um = track_segment;
    env.point_a_um = track_pos ? track_pos : (track_segment ? std::nullopt : pos);
    env.point_b_um = pos;

    for (const auto& r : d.compiled_rules) {
        const DruConstraint* matched_c = nullptr;
        for (const auto& c : r.raw.constraints) {
            if (c.kind == "hole_clearance") {
                matched_c = &c;
                break;
            }
        }
        if (!matched_c) continue;
        if (!d.rule_matches(r, env, true)) continue;
        apply_scalar_bounds(out, *matched_c, board_min, false, r.raw.name, r.raw.priority);
        break;
    }
    enforce_board_min_floor(out, board_min);
    return out;
}

const std::vector<DruRuleEngine::AreaPadHole>& DruRuleEngine::area_pad_holes() const {
    return impl_->area_pad_holes;
}

ResolvedScalarRule DruRuleEngine::query_hole_to_hole(int layer_idx, std::optional<Vec2> pos_a,
                                                     std::optional<Vec2> pos_b, std::optional<bool> same_net,
                                                     double radius_a_um, double radius_b_um,
                                                     std::uint64_t area_mask, const AreaPadHole* pad_b) const {
    const Impl& d = *impl_;
    const double board_min = d.board_rules.min_hole_to_hole_um.value_or(0.0);
    const std::size_t col = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                ? static_cast<std::size_t>(layer_idx)
                                : d.layers.size();
    ResolvedScalarRule out = d.base_hole_to_hole_tables[Impl::net_case(same_net)][col];
    if ((!pos_a && !pos_b && !d.has_non_bbox_area_rule) || (pad_b && pad_b->copper.empty())) return out;

    EvalEnv env;
    env.layer_a = layer_idx;
    env.layer_b = layer_idx;
    env.point_a_um = pos_a;
    env.point_b_um = pos_b;
    env.geom_expand_a_um = radius_a_um;
    env.geom_expand_b_um = radius_b_um;
    env.hole_area_mask = area_mask;
    env.pad_b = pad_b;

    for (const auto& r : d.compiled_rules) {
        if (!r.hole_pair) continue;
        const DruConstraint* matched_c = nullptr;
        for (const auto& c : r.raw.constraints) {
            if (c.kind == "hole_to_hole") {
                matched_c = &c;
                break;
            }
        }
        if (!matched_c) continue;
        Impl::set_hole_items(env, r, same_net);
        if (!d.rule_matches(r, env, true)) continue;
        apply_scalar_bounds(out, *matched_c, board_min, false, r.raw.name, r.raw.priority);
        break;
    }
    enforce_board_min_floor(out, board_min);
    return out;
}

ViaRuleResolution DruRuleEngine::query_via_rules(int net_idx, int from_layer_idx, int to_layer_idx,
                                                 std::optional<Vec2> pos) const {
    return resolve_via(net_idx, from_layer_idx, to_layer_idx, pos, nullptr);
}

RuleExplanation DruRuleEngine::explain_via_diameter(int net, int from, int to, Vec2 position_um) const {
    RuleExplanation trace{"via_diameter", {}, {}};
    resolve_via(net, from, to, position_um, &trace);
    return trace;
}

ViaRuleResolution DruRuleEngine::resolve_via(int net_idx, int from_layer_idx, int to_layer_idx,
                                           std::optional<Vec2> pos, RuleExplanation* diameter) const {
    const Impl& d = *impl_;
    const double min_dia = d.board_rules.min_via_diameter_um.value_or(0.0);
    const double min_drl = d.board_rules.min_via_drill_um.value_or(0.0);
    const double min_ann = d.board_rules.min_via_annular_width_um.value_or(0.0);

    ViaRuleResolution out;
    out.allow_through = true;
    out.allow_blind = d.board_rules.allow_blind_buried_vias.value_or(false);
    out.allow_buried = d.board_rules.allow_blind_buried_vias.value_or(false);
    out.allow_micro = d.board_rules.allow_microvias.value_or(false);

    if (min_dia > 0.0) {
        out.diameter.effective_um = min_dia;
        out.diameter.min_um = min_dia;
        out.diameter.source_kind = RuleSourceKind::BoardMinimum;
        out.diameter.source_name = "board_rules.min_via_diameter";
        d.record_base(diameter, out.diameter);
    }
    if (min_drl > 0.0) {
        out.drill.effective_um = min_drl;
        out.drill.min_um = min_drl;
        out.drill.source_kind = RuleSourceKind::BoardMinimum;
        out.drill.source_name = "board_rules.min_via_drill";
    }
    if (min_ann > 0.0) {
        out.annular_width.effective_um = min_ann;
        out.annular_width.min_um = min_ann;
        out.annular_width.source_kind = RuleSourceKind::BoardMinimum;
        out.annular_width.source_name = "board_rules.min_via_annular_width";
    }

    if (net_idx >= 0 && net_idx < static_cast<int>(d.net_classes.size())) {
        for (const auto& cname : d.net_classes[static_cast<std::size_t>(net_idx)]) {
            const auto* nc = d.find_net_class(cname);
            if (!nc) continue;
            if (nc->via_diameter_um && *nc->via_diameter_um > 0.0 &&
                out.diameter.source_kind != RuleSourceKind::NetClass) {
                out.diameter.opt_um = *nc->via_diameter_um;
                out.diameter.effective_um = std::max(*nc->via_diameter_um, min_dia);
                out.diameter.source_kind = RuleSourceKind::NetClass;
                out.diameter.source_name = "net_class:" + cname;
                d.record_base(diameter, out.diameter);
            }
            if (nc->via_drill_um && *nc->via_drill_um > 0.0 &&
                out.drill.source_kind != RuleSourceKind::NetClass) {
                out.drill.opt_um = *nc->via_drill_um;
                out.drill.effective_um = std::max(*nc->via_drill_um, min_drl);
                out.drill.source_kind = RuleSourceKind::NetClass;
                out.drill.source_name = "net_class:" + cname;
            }
        }
        if (const auto* def_nc = d.find_net_class("Default")) {
            if (def_nc->via_diameter_um && *def_nc->via_diameter_um > 0.0 &&
                out.diameter.source_kind != RuleSourceKind::NetClass) {
                out.diameter.opt_um = *def_nc->via_diameter_um;
                out.diameter.effective_um = std::max(*def_nc->via_diameter_um, min_dia);
                out.diameter.source_kind = RuleSourceKind::NetClass;
                out.diameter.source_name = "net_class:Default";
                d.record_base(diameter, out.diameter);
            }
            if (def_nc->via_drill_um && *def_nc->via_drill_um > 0.0 &&
                out.drill.source_kind != RuleSourceKind::NetClass) {
                out.drill.opt_um = *def_nc->via_drill_um;
                out.drill.effective_um = std::max(*def_nc->via_drill_um, min_drl);
                out.drill.source_kind = RuleSourceKind::NetClass;
                out.drill.source_name = "net_class:Default";
            }
        }
    }

    // Carry the FULL inclusive via layer span mask for both existsOnLayer() and rule_layer_matches()!
    const std::uint64_t span_mask =
        inclusive_span_mask(from_layer_idx, to_layer_idx, static_cast<int>(d.layers.size()), d.all_layers_mask);

    EvalEnv env;
    env.net_a = net_idx;
    env.layer_a = from_layer_idx;
    env.layer_b = to_layer_idx;
    env.layer_mask_a = span_mask;
    env.layer_mask_b = span_mask;
    env.type_a = DruItemType::Via;
    env.type_b = DruItemType::Via;
    env.point_a_um = pos;

    bool dia_set = false, drill_set = false, ann_set = false, span_set = false;
    for (const auto& r : d.compiled_rules) {
        if (!d.rule_matches(r, env, false)) continue;
        bool added_span_this_rule = false;
        for (const auto& c : r.raw.constraints) {
            if (c.kind == "via_diameter" && !dia_set) {
                apply_scalar_bounds(out.diameter, c, min_dia, true, r.raw.name, r.raw.priority);
                dia_set = true;
            } else if ((c.kind == "via_drill" || c.kind == "hole_size") && !drill_set) {
                apply_scalar_bounds(out.drill, c, min_drl, true, r.raw.name, r.raw.priority);
                drill_set = true;
            } else if (c.kind == "annular_width" && !ann_set) {
                apply_scalar_bounds(out.annular_width, c, min_ann, false, r.raw.name, r.raw.priority);
                ann_set = true;
            } else if (c.kind == "disallow") {
                for (const auto& item : c.disallowed_items) {
                    if (item == "via" || item == "vias" || item == "hole" || item == "holes" || item == "all") {
                        out.allow_through = out.allow_blind = out.allow_buried = out.allow_micro = false;
                        out.disallow_reason = "disallowed by custom rule '" + r.raw.name + "'";
                    } else if (item == "through_via") {
                        out.allow_through = false;
                        out.disallow_reason = "through_via disallowed by custom rule '" + r.raw.name + "'";
                    } else if (item == "blind_via") {
                        out.allow_blind = false;
                        out.disallow_reason = "blind_via disallowed by custom rule '" + r.raw.name + "'";
                    } else if (item == "buried_via") {
                        out.allow_buried = false;
                        out.disallow_reason = "buried_via disallowed by custom rule '" + r.raw.name + "'";
                    } else if (item == "micro_via") {
                        out.allow_micro = false;
                        out.disallow_reason = "micro_via disallowed by custom rule '" + r.raw.name + "'";
                    }
                }
            } else if (c.kind == "via_span" && !span_set &&
                       !c.span_start_layer.empty() && !c.span_end_layer.empty()) {
                const std::uint64_t ma = d.match_layer_mask(c.span_start_layer);
                const std::uint64_t mb = d.match_layer_mask(c.span_end_layer);
                if (ma != 0 && mb != 0) {
                    out.allowed_spans.push_back({ma, mb});
                    added_span_this_rule = true;
                }
            }
        }
        if (added_span_this_rule) span_set = true;
    }
    enforce_board_min_floor(out.diameter, min_dia);
    enforce_board_min_floor(out.drill, min_drl);
    enforce_board_min_floor(out.annular_width, min_ann);
    if (diameter) {
        diameter->effective = out.diameter;
        mark_base_winner(*diameter, diameter->candidates.size());
        d.trace_custom(*diameter, env, false);
    }
    return out;
}

DisallowCheck DruRuleEngine::query_disallow(DruItemType item_type, int net_idx, int layer_idx,
                                            std::optional<Vec2> point_um,
                                            std::optional<std::pair<Vec2, Vec2>> segment_um,
                                            std::string_view footprint_ref,
                                            std::uint64_t layer_mask, std::string_view via_kind,
                                            double geom_expand_um) const {
    const Impl& d = *impl_;
    DisallowCheck res;
    EvalEnv env;
    env.net_a = net_idx;
    env.layer_a = layer_idx;
    env.layer_b = layer_idx;
    env.layer_mask_a = layer_mask;
    env.layer_mask_b = layer_mask;
    env.type_a = item_type;
    env.type_b = item_type;
    env.fp_a = footprint_ref;
    env.point_a_um = point_um;
    env.segment_a_um = segment_um;
    env.geom_expand_a_um = std::max(0.0, geom_expand_um);

    for (const auto& r : d.compiled_rules) {
        if (r.uses_b) continue;
        for (const auto& c : r.raw.constraints) {
            if (c.kind != "disallow") continue;
            for (const auto& item : c.disallowed_items) {
                if (!disallow_item_matches_type(item, item_type, footprint_ref, via_kind,
                                                layer_mask, d.all_layers_mask,
                                                static_cast<int>(d.layers.size()))) {
                    continue;
                }
                if (d.rule_matches(r, env, false)) {
                    res.disallowed = true;
                    res.rule_name = r.raw.name;
                    res.reason = item + " disallowed by custom rule '" + r.raw.name + "'";
                    return res;
                }
            }
        }
    }
    return res;
}

// ---------------------------------------------------------------------------
// Spatial rule-area, keepout & exact-shape solder-mask opening queries
// ---------------------------------------------------------------------------

std::size_t DruRuleEngine::rule_area_count() const { return impl_->areas.size(); }

bool DruRuleEngine::has_rule_area(const std::string& pattern, int layer_idx) const {
    for (const auto& area : impl_->areas) {
        if (layer_idx >= 0 && !area.all_layers &&
            (layer_idx >= 64 || !(area.layer_mask & (std::uint64_t{1} << layer_idx)))) continue;
        if (area.matches_scope(pattern)) return true;
    }
    return false;
}

bool DruRuleEngine::rule_areas_overlap(const std::string& first, const std::string& second, int layer_idx) const {
    auto matches = [layer_idx](const CompiledRuleArea& area, const std::string& pattern) {
        return (area.all_layers || (layer_idx >= 0 && layer_idx < 64 &&
                (area.layer_mask & (std::uint64_t{1} << layer_idx)))) &&
               area.matches_scope(pattern);
    };
    for (const auto& a : impl_->areas) {
        if (!matches(a, first)) continue;
        for (const auto& b : impl_->areas)
            if (matches(b, second) && dist_shape_shape(a.polygon_shape, b.polygon_shape) <= kZeroGap) return true;
    }
    return false;
}

std::vector<int> DruRuleEngine::rule_areas_containing_point(Vec2 p, int layer_idx) const {
    const Impl& d = *impl_;
    std::vector<int> hits;
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;
    if (lbit != 0) {
        const Box& bb = d.area_union_bbox_per_layer[static_cast<std::size_t>(layer_idx)];
        if (bb.empty() || !bb.inflated(kZeroGap).contains(p)) return hits;
    }
    for (const auto& area : d.areas) {
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        if (area.contains(p)) hits.push_back(area.id);
    }
    return hits;
}

std::vector<int> DruRuleEngine::rule_areas_intersecting_segment(Vec2 a, Vec2 b, int layer_idx) const {
    const Impl& d = *impl_;
    std::vector<int> hits;
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;
    const Box sbb = segment_bbox(a, b);
    if (lbit != 0 && !boxes_overlap(sbb, d.area_union_bbox_per_layer[static_cast<std::size_t>(layer_idx)])) {
        return hits;
    }
    for (const auto& area : d.areas) {
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        if (area.intersects(a, b)) hits.push_back(area.id);
    }
    return hits;
}

bool DruRuleEngine::point_in_rule_area(Vec2 p, std::string_view area_name, int layer_idx) const {
    const Impl& d = *impl_;
    const std::string pat(area_name);
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;
    for (const auto& area : d.areas) {
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        if (!area.name.empty() && glob_match(pat, area.name) &&
            area.contains(p)) {
            return true;
        }
    }
    return false;
}

bool DruRuleEngine::segment_inside_rule_area(Vec2 a, Vec2 b, std::string_view area_name, int layer_idx) const {
    const Impl& d = *impl_;
    const std::string pat(area_name);
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;
    for (const auto& area : d.areas) {
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        if (!area.name.empty() && glob_match(pat, area.name) &&
            area.encloses(a, b)) {
            return true;
        }
    }
    return false;
}

bool DruRuleEngine::segment_intersects_rule_area(Vec2 a, Vec2 b, std::string_view area_name,
                                                 int layer_idx) const {
    const Impl& d = *impl_;
    const std::string pat(area_name);
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;
    for (const auto& area : d.areas) {
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        if (!area.name.empty() && glob_match(pat, area.name) &&
            area.intersects(a, b)) {
            return true;
        }
    }
    return false;
}

bool DruRuleEngine::is_segment_blocked_by_keepout(Vec2 a, Vec2 b, double half_width_um, double clearance_um,
                                                  int layer_idx, KeepoutQueryKind kind, int net_idx,
                                                  std::string* blocking_name) const {
    const Impl& d = *impl_;
    const double req = std::max(0.0, half_width_um) + std::max(0.0, clearance_um);
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;
    const Box qbb = segment_bbox(a, b).inflated(req);
    for (const auto& area : d.areas) {
        if (!area.is_keepout || !keepout_applies_to_kind(area.keepout, kind)) continue;
        if (area.net_filter_idx == -2) continue;
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        if (area.allowed_net_idx >= 0 && net_idx == area.allowed_net_idx) continue;
        if (area.net_filter_idx >= 0 && net_idx >= 0 && area.net_filter_idx != net_idx) continue;
        if (!boxes_overlap(qbb, area.bbox_um)) continue;
        const double dist = dist_segment_shape(a, b, area.polygon_shape);
        if (dist < req - kZeroGap || (req <= kZeroGap && dist <= kZeroGap)) {
            if (blocking_name) *blocking_name = area.name.empty() ? area.uuid : area.name;
            return true;
        }
    }
    // Enforce condition-aware custom .kicad_dru (constraint disallow <item>) rules!
    EvalEnv env;
    env.net_a = net_idx;
    env.layer_a = layer_idx;
    env.layer_b = layer_idx;
    env.type_a = item_type_for_keepout_kind(kind);
    env.type_b = env.type_a;
    env.segment_a_um = std::make_pair(a, b);
    env.geom_expand_a_um = req;
    for (const auto& r : d.compiled_rules) {
        if (r.uses_b) continue;
        for (const auto& c : r.raw.constraints) {
            if (c.kind != "disallow") continue;
            for (const auto& item : c.disallowed_items) {
                if (!disallow_item_matches_keepout_kind(item, kind)) continue;
                if (d.rule_matches(r, env, false)) {
                    if (blocking_name) *blocking_name = r.raw.name;
                    return true;
                }
            }
        }
    }
    return false;
}

bool DruRuleEngine::is_via_blocked_by_keepout(Vec2 pos, double via_radius_um, double clearance_um,
                                              std::uint64_t span_layer_mask, int net_idx,
                                              std::string* blocking_name,
                                              std::string_view via_kind) const {
    const Impl& d = *impl_;
    const double req = std::max(0.0, via_radius_um) + std::max(0.0, clearance_um);
    const std::uint64_t mask = (span_layer_mask != 0) ? span_layer_mask : d.all_layers_mask;
    for (const auto& area : d.areas) {
        if (!area.is_keepout || !area.keepout.disallow_vias) continue;
        if (area.net_filter_idx == -2) continue;
        if (!area.all_layers && (area.layer_mask & mask) == 0) continue;
        if (area.allowed_net_idx >= 0 && net_idx == area.allowed_net_idx) continue;
        if (area.net_filter_idx >= 0 && net_idx >= 0 && area.net_filter_idx != net_idx) continue;
        if (!area.bbox_um.inflated(req).contains(pos)) continue;
        const double dist = dist_point_shape(pos, area.polygon_shape);
        if (dist < req - kZeroGap || (req <= kZeroGap && dist <= kZeroGap)) {
            if (blocking_name) *blocking_name = area.name.empty() ? area.uuid : area.name;
            return true;
        }
    }
    // Enforce condition-aware custom .kicad_dru (constraint disallow via|through_via|blind_via|buried_via|micro_via|hole|all) rules!
    EvalEnv env;
    env.net_a = net_idx;
    env.layer_mask_a = mask;
    env.layer_mask_b = mask;
    env.type_a = DruItemType::Via;
    env.type_b = DruItemType::Via;
    env.point_a_um = pos;
    env.geom_expand_a_um = req;
    for (const auto& r : d.compiled_rules) {
        if (r.uses_b) continue;
        for (const auto& c : r.raw.constraints) {
            if (c.kind != "disallow") continue;
            for (const auto& item : c.disallowed_items) {
                if (!via_disallow_item_matches(item, via_kind, mask, d.all_layers_mask,
                                               static_cast<int>(d.layers.size()))) {
                    continue;
                }
                if (d.rule_matches(r, env, false)) {
                    if (blocking_name) *blocking_name = r.raw.name;
                    return true;
                }
            }
        }
    }
    return false;
}

bool DruRuleEngine::has_pour_restrictions(int layer_idx) const {
    const Impl& d = *impl_;
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;
    for (const auto& area : d.areas) {
        if (!area.is_keepout || !area.keepout.disallow_copperpour) continue;
        if (area.net_filter_idx == -2) continue;
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        return true;
    }
    for (const auto& r : d.compiled_rules) {
        if (r.uses_b) continue;
        if (lbit != 0 && (r.layer_mask & lbit) == 0) continue;
        for (const auto& c : r.raw.constraints) {
            if (c.kind != "disallow") continue;
            for (const auto& item : c.disallowed_items) {
                if (disallow_item_matches_keepout_kind(item, KeepoutQueryKind::CopperPour)) return true;
            }
        }
    }
    return false;
}

bool DruRuleEngine::is_pour_blocked_at(Vec2 point_um, double margin_um, int layer_idx, int net_idx) const {
    const Impl& d = *impl_;
    const double req = std::max(0.0, margin_um);
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;
    for (const auto& area : d.areas) {
        if (!area.is_keepout || !area.keepout.disallow_copperpour) continue;
        if (area.net_filter_idx == -2) continue;
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        if (area.allowed_net_idx >= 0 && net_idx == area.allowed_net_idx) continue;
        if (area.net_filter_idx >= 0 && net_idx >= 0 && area.net_filter_idx != net_idx) continue;
        if (!area.bbox_um.inflated(req).contains(point_um)) continue;
        const double dist = dist_point_shape(point_um, area.polygon_shape);
        if (dist < req - kZeroGap || (req <= kZeroGap && dist <= kZeroGap)) return true;
    }
    EvalEnv env;
    env.net_a = net_idx;
    env.layer_a = layer_idx;
    env.layer_b = layer_idx;
    env.type_a = DruItemType::Zone;
    env.type_b = DruItemType::Zone;
    env.point_a_um = point_um;
    env.geom_expand_a_um = req;
    for (const auto& r : d.compiled_rules) {
        if (r.uses_b) continue;
        for (const auto& c : r.raw.constraints) {
            if (c.kind != "disallow") continue;
            for (const auto& item : c.disallowed_items) {
                if (!disallow_item_matches_keepout_kind(item, KeepoutQueryKind::CopperPour)) continue;
                if (d.rule_matches(r, env, false)) return true;
            }
        }
    }
    return false;
}

std::size_t DruRuleEngine::solder_mask_opening_count() const { return impl_->mask_openings.size(); }

const std::vector<SolderMaskOpening>& DruRuleEngine::solder_mask_openings() const {
    return impl_->mask_openings;
}

MaskClearanceResult DruRuleEngine::check_solder_mask_clearance(Vec2 a, Vec2 b, double track_half_width_um,
                                                               int layer_idx, int net_idx,
                                                               double extra_margin_um) const {
    const Impl& d = *impl_;
    MaskClearanceResult res;
    const double hw = std::max(0.0, track_half_width_um);
    const double margin = std::max(0.0, extra_margin_um);
    const Box sbb = segment_bbox(a, b);

    for (std::size_t i = 0; i < d.mask_openings.size(); ++i) {
        const auto& mo = d.mask_openings[i];
        if (layer_idx >= 0 && mo.copper_layer_idx >= 0 && mo.copper_layer_idx != layer_idx) continue;
        if (net_idx >= 0 && mo.allowed_net_idx == net_idx) continue;

        const double req_clear = std::max(0.0, mo.mask_clearance_um) + margin;
        const double req_center = hw + req_clear;
        if (!boxes_overlap(sbb.inflated(req_center + kEpsUm), mo.bbox_um)) continue;

        const double exact_dist = dist_segment_shape(a, b, mo.shape);
        const double edge_gap = exact_dist - hw;
        if (edge_gap < res.min_gap_um) {
            res.min_gap_um = edge_gap;
        }
        if (edge_gap < req_clear - kZeroGap) {
            res.clear = false;
            res.required_um = req_clear;
            res.blocking_opening_idx = static_cast<int>(i);
            res.blocking_name = mo.name;
            return res;
        }
    }
    return res;
}

// ---------------------------------------------------------------------------
// Netless pads, mounting holes & hole-to-hole spacing checks
// ---------------------------------------------------------------------------

const std::vector<NetlessPadObstacle>& DruRuleEngine::netless_pad_obstacles() const {
    return impl_->netless_obstacles;
}

HoleClearanceCheck DruRuleEngine::check_netless_pad_and_hole_clearance(Vec2 a, Vec2 b,
                                                                       double track_half_width_um,
                                                                       int layer_idx,
                                                                       int net_idx) const {
    const Impl& d = *impl_;
    HoleClearanceCheck res;
    const double hw = std::max(0.0, track_half_width_um);
    const std::uint64_t lbit = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                   ? (std::uint64_t{1} << layer_idx)
                                   : 0;

    if (d.obstacle_reach.empty()) return res;
    const Box query_box = segment_bbox(a, b).inflated(hw + kEpsUm);
    for (const int id : d.obstacles_near(query_box)) {
        const auto& obs = d.netless_obstacles[static_cast<std::size_t>(id)];
        const auto& reach = d.obstacle_reach[static_cast<std::size_t>(id)];
        if (boxes_overlap(query_box, reach.copper) && (lbit == 0 || (obs.layer_mask & lbit) != 0)) {
            // Resolve full custom-rule clearance (retaining footprint_ref_b for condition matching
            // WITHOUT letting either pad or footprint local override suppress a wider HV rule!),
            // then combine with obs.copper_clearance_um: it has the local override and the floor.
            ClearanceQuery cq;
            cq.net_a = net_idx;
            cq.net_b = -1;
            cq.layer_idx = layer_idx;
            cq.type_a = DruItemType::Track;
            cq.type_b = (obs.pad_type == "thru_hole") ? DruItemType::PTH : DruItemType::Pad;
            cq.segment_um = std::make_pair(a, b);
            cq.point_b_um = obs.position_um;
            cq.footprint_ref_b = obs.footprint_ref;
            cq.pad_uuid_b = obs.uuid;
            const double custom_clr = d.resolve_clearance_impl(cq, /*apply_local_overrides=*/false).effective_um;
            ++res.rule_queries;
            const double req = std::max(obs.copper_clearance_um, custom_clr);

            if (boxes_overlap(segment_bbox(a, b).inflated(hw + req + kEpsUm), obs.copper_bbox_um)) {
                double gap = dist_segment_shape(a, b, obs.copper_shape) - hw;
                for (const auto& shape : obs.custom_copper) gap = std::min(gap, dist_segment_shape(a, b, shape) - hw);
                if (gap < res.min_gap_um) res.min_gap_um = gap;
                if (gap < req - kZeroGap) {
                    res.clear = false;
                    res.required_um = req;
                    res.obstacle_label = "netless_pad:" + obs.footprint_ref + "." + obs.pad_number;
                    return res;
                }
            }
        }
        if (boxes_overlap(query_box, reach.hole)) {
            const DruItemType htype = (obs.pad_type == "np_thru_hole") ? DruItemType::NPTH : DruItemType::PTH;
            const double dyn_hole_clr =
                query_hole_clearance(net_idx, layer_idx, obs.hole_position_um, htype,
                                     std::nullopt, std::make_pair(a, b))
                    .effective_um;
            ++res.rule_queries;
            const double req = std::max(obs.hole_clearance_um, dyn_hole_clr);
            const Box hbb = obs.hole_bbox_um.empty() ? obs.hole_shape.bbox() : obs.hole_bbox_um;
            if (boxes_overlap(segment_bbox(a, b).inflated(hw + req + kEpsUm), hbb)) {
                const double gap = dist_segment_shape(a, b, obs.hole_shape) - hw;
                if (gap < res.min_gap_um) res.min_gap_um = gap;
                if (gap < req - kZeroGap) {
                    res.clear = false;
                    res.required_um = req;
                    res.obstacle_label = (obs.is_mounting_hole ? "mounting_hole:" : "drill_hole:") +
                                         obs.footprint_ref + "." + obs.pad_number;
                    return res;
                }
            }
        }
    }
    return res;
}

double DruRuleEngine::hole_clearance_bound_um() const { return impl_->hole_clearance_bound_um; }

double DruRuleEngine::hole_to_hole_bound_um() const { return impl_->hole_to_hole_bound_um; }

bool DruRuleEngine::has_area_hole_rules() const {
    return std::any_of(impl_->compiled_rules.begin(), impl_->compiled_rules.end(), [](const CompiledRule& r) {
        return r.hole_pair && r.uses_area &&
               std::any_of(r.raw.constraints.begin(), r.raw.constraints.end(),
                           [](const DruConstraint& c) { return c.kind == "hole_to_hole"; });
    });
}

std::optional<DruRuleEngine::NetHoleDistances> DruRuleEngine::net_hole_distances() const {
    const Impl& d = *impl_;
    const bool board_wide = std::any_of(d.compiled_rules.begin(), d.compiled_rules.end(), [](const CompiledRule& r) {
        return r.hole_pair && !r.uses_area &&
               std::any_of(r.raw.constraints.begin(), r.raw.constraints.end(),
                           [](const DruConstraint& c) { return c.kind == "hole_to_hole"; });
    });
    if (!board_wide) return std::nullopt;
    // A via goes through all layers, so the largest value of the layers applies.
    NetHoleDistances out;
    for (const auto& r : d.base_hole_to_hole_tables[Impl::net_case(true)]) out.same_um = std::max(out.same_um, r.effective_um);
    for (const auto& r : d.base_hole_to_hole_tables[Impl::net_case(false)]) out.other_um = std::max(out.other_um, r.effective_um);
    return out;
}

HoleClearanceCheck DruRuleEngine::check_hole_to_hole_spacing(Vec2 hole_a, double drill_a_um,
                                                             Vec2 hole_b, double drill_b_um,
                                                             int layer_idx, std::optional<bool> same_net) const {
    HoleClearanceCheck res;
    const double req = query_hole_to_hole(layer_idx, hole_a, hole_b, same_net).effective_um;
    const double gap = norm(hole_b - hole_a) - 0.5 * (std::max(0.0, drill_a_um) + std::max(0.0, drill_b_um));
    res.min_gap_um = gap;
    res.required_um = req;
    res.clear = (gap >= req - kZeroGap);
    if (!res.clear) res.obstacle_label = "hole_to_hole";
    return res;
}

// ---------------------------------------------------------------------------
// Pre-compiled routing policy queries (O(1))
// ---------------------------------------------------------------------------

bool DruRuleEngine::has_layer_cost_override(int layer_idx) const {
    return layer_idx >= 0 && layer_idx < 64 && (impl_->manual_layer_costs & (std::uint64_t{1} << layer_idx));
}

double DruRuleEngine::layer_cost_multiplier(int layer_idx) const {
    if (layer_idx < 0 || layer_idx >= static_cast<int>(impl_->layer_cost.size())) return 1.0;
    return impl_->layer_cost[static_cast<std::size_t>(layer_idx)];
}

std::uint64_t DruRuleEngine::allowed_layers_mask(int net_idx) const {
    if (net_idx < 0 || net_idx >= static_cast<int>(impl_->allowed_layers.size())) {
        return impl_->all_layers_mask;
    }
    return impl_->allowed_layers[static_cast<std::size_t>(net_idx)];
}

bool DruRuleEngine::is_layer_allowed(int net_idx, int layer_idx) const {
    if (layer_idx < 0 || layer_idx >= static_cast<int>(impl_->layers.size())) return false;
    return (allowed_layers_mask(net_idx) & (std::uint64_t{1} << layer_idx)) != 0;
}

KeepAwayQuery DruRuleEngine::query_keep_away(int net_a, int net_b) const {
    return impl_->lookup_keep_away(net_a, net_b);
}

double DruRuleEngine::query_keep_away_soft_penalty(int net_a, int net_b, double separation_um) const {
    return impl_->lookup_keep_away(net_a, net_b).soft_penalty_at(separation_um);
}

bool DruRuleEngine::is_neckdown_forbidden(int net_idx) const {
    if (net_idx < 0 || net_idx >= static_cast<int>(impl_->no_neckdown.size())) return false;
    return impl_->no_neckdown[static_cast<std::size_t>(net_idx)] != 0;
}

// ---------------------------------------------------------------------------
// Kelvin sense star-point policy & copper-shape routed topology verification
// ---------------------------------------------------------------------------

const std::vector<KelvinSenseRule>& DruRuleEngine::kelvin_sense_rules() const {
    return impl_->kelvin_rules;
}

const KelvinSenseRule* DruRuleEngine::find_kelvin_rule_for_net(int net_idx) const {
    auto it = impl_->kelvin_by_net.find(net_idx);
    if (it == impl_->kelvin_by_net.end() || it->second.empty()) return nullptr;
    return &impl_->kelvin_rules[it->second.front()];
}

std::vector<const KelvinSenseRule*> DruRuleEngine::find_kelvin_rules_for_net(int net_idx) const {
    std::vector<const KelvinSenseRule*> out;
    auto it = impl_->kelvin_by_net.find(net_idx);
    if (it == impl_->kelvin_by_net.end()) return out;
    out.reserve(it->second.size());
    for (std::size_t idx : it->second) out.push_back(&impl_->kelvin_rules[idx]);
    return out;
}

KelvinJoinCheck DruRuleEngine::check_kelvin_join(int net_idx, Vec2 join_pos_um, int layer_idx,
                                                 std::string_view sense_pad_uuid,
                                                 double tol_um) const {
    KelvinJoinCheck res;
    const auto rules = find_kelvin_rules_for_net(net_idx);
    if (rules.empty()) {
        res.verdict = KelvinJoinVerdict::NotKelvinNet;
        return res;
    }

    std::vector<const KelvinSenseRule*> candidates;
    if (!sense_pad_uuid.empty()) {
        for (const auto* r : rules) {
            if (std::find(r->sense_pad_uuids.begin(), r->sense_pad_uuids.end(), sense_pad_uuid) !=
                r->sense_pad_uuids.end()) {
                candidates.push_back(r);
            }
        }
        if (candidates.empty()) {
            res.verdict = KelvinJoinVerdict::NotKelvinNet;
            return res;
        }
    } else {
        candidates = rules;
    }

    auto check_one = [&](const KelvinSenseRule& rule) -> KelvinJoinCheck {
        KelvinJoinCheck c;
        c.group_name = rule.group_name;
        if (layer_idx >= 0 && layer_idx < static_cast<int>(impl_->layers.size())) {
            const std::uint64_t lbit = (std::uint64_t{1} << layer_idx);
            if ((rule.star_layer_mask & lbit) == 0) {
                c.verdict = KelvinJoinVerdict::RejectedWrongLayer;
                c.reason = "Kelvin sense join on layer '" + layer_name(layer_idx) +
                           "' does not touch star pad " + rule.star_footprint_ref + "." +
                           rule.star_pad_number;
                return c;
            }
        }
        const double dist = rule.star_copper_shapes.empty()
                                ? dist_point_shape(join_pos_um, rule.star_copper_shape)
                                : dist_point_shapes(join_pos_um, rule.star_copper_shapes);
        if (dist <= std::max(0.0, tol_um) + kZeroGap) {
            c.verdict = KelvinJoinVerdict::AcceptedAtStarPad;
            c.reason = "join lands on Kelvin star pad " + rule.star_footprint_ref + "." +
                       rule.star_pad_number;
        } else {
            c.verdict = KelvinJoinVerdict::RejectedNonStarJoin;
            c.reason = "Kelvin sense branch join at (" + format_clean_double(join_pos_um.x, 1) + ", " +
                       format_clean_double(join_pos_um.y, 1) +
                       ") um bypasses star pad " + rule.star_footprint_ref + "." +
                       rule.star_pad_number + " (distance " + format_clean_double(dist, 1) + " um)";
        }
        return c;
    };

    KelvinJoinCheck fallback;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        KelvinJoinCheck cur = check_one(*candidates[i]);
        if (cur.verdict == KelvinJoinVerdict::AcceptedAtStarPad) return cur;
        if (i == 0) fallback = std::move(cur);
    }
    return fallback;
}

KelvinRoutingAudit DruRuleEngine::verify_kelvin_routing(const KiCadPcb& pcb,
                                                        const KelvinSenseRule& rule) const {
    KelvinRoutingAudit audit;
    audit.group_name = rule.group_name;
    audit.net_name = rule.net_name;

    constexpr double kTolUm = 1.0;
    const auto segs = pcb.segments_on_net(rule.net_name);
    const auto vias = pcb.vias_on_net(rule.net_name);
    const KiCadPad* star_pad = pcb.find_pad(rule.star_footprint_ref, rule.star_pad_number);
    if (!star_pad) {
        audit.valid = false;
        audit.violations.push_back("star pad " + rule.star_footprint_ref + "." + rule.star_pad_number + " missing");
        return audit;
    }
    if (star_pad->net_name != rule.net_name) {
        audit.valid = false;
        audit.violations.push_back("star pad " + rule.star_footprint_ref + "." + rule.star_pad_number +
                                   " is on net '" + star_pad->net_name + "' instead of '" + rule.net_name + "'");
        return audit;
    }
    std::vector<Shape> current_star_shapes;
    std::string star_shape_err;
    if (!extract_exact_kelvin_pad_shapes(pcb, *star_pad, current_star_shapes, star_shape_err)) {
        audit.valid = false;
        audit.violations.push_back("star pad " + rule.star_footprint_ref + "." + rule.star_pad_number +
                                   " " + star_shape_err);
        return audit;
    }

    std::vector<const KiCadPad*> sense_pads;
    std::vector<const KiCadPad*> power_pads;
    std::set<std::pair<std::string, std::string>> sense_set(rule.sense_ref_pads.begin(),
                                                            rule.sense_ref_pads.end());
    // Resolve EVERY configured sense pad explicitly so missing or reassigned pads are reported!
    if (rule.sense_ref_pads.empty()) {
        audit.valid = false;
        audit.violations.push_back("Kelvin rule '" + rule.group_name + "' has no configured sense pads");
        return audit;
    }
    for (const auto& [sref, spad] : rule.sense_ref_pads) {
        const KiCadPad* sp = pcb.find_pad(sref, spad);
        if (!sp) {
            audit.valid = false;
            audit.violations.push_back("configured sense pad " + sref + "." + spad + " missing from board");
        } else if (sp->net_name != rule.net_name) {
            audit.valid = false;
            audit.violations.push_back("configured sense pad " + sref + "." + spad + " is on net '" +
                                       sp->net_name + "' instead of '" + rule.net_name + "'");
        } else {
            sense_pads.push_back(sp);
        }
    }
    for (const auto* p : pcb.pads_on_net(rule.net_name)) {
        if (p == star_pad || (p->footprint_ref == star_pad->footprint_ref &&
                              p->pad_number == star_pad->pad_number)) {
            continue;
        }
        if (sense_set.count({p->footprint_ref, p->pad_number}) == 0) {
            power_pads.push_back(p);
        }
    }

    // Build copper-shape graph: segments (split across the audited star pad on star layers so
    // identical copper gets the same verdict regardless of segment boundaries), vias, same-net
    // filled zone polygons, and non-star same-net pads as layer-spanning connectivity bridges.
    // Edges represent physical copper overlap OUTSIDE the audited star pad (with star exclusion
    // applied ONLY on layers where the audited star pad actually has copper!).
    struct CopperElem {
        std::vector<Shape> shapes;
        Box bbox;
        std::vector<std::string> layers;
        bool touches_star = false;
        bool is_pad = false;
    };
    std::vector<CopperElem> elems;
    elems.reserve(segs.size() + vias.size() + sense_pads.size() + power_pads.size());

    for (const auto* s : segs) {
        const double hw = std::max(0.0, s->width_um * 0.5);
        const bool on_star_layer = pad_is_on_copper_layer(pcb, *star_pad, s->layer);
        std::vector<std::vector<Shape>> pieces =
            on_star_layer ? split_segment_by_star(s->start_um, s->end_um, hw, current_star_shapes, kTolUm)
                          : std::vector<std::vector<Shape>>{{Shape::capsule(s->start_um, s->end_um, hw)}};
        for (auto& piece : pieces) {
            CopperElem ce;
            ce.bbox = shapes_bbox(piece);
            ce.layers = {s->layer};
            if (on_star_layer) {
                for (const auto& shp : piece) {
                    if (dist_shape_shapes(shp, current_star_shapes) <= kTolUm) {
                        ce.touches_star = true;
                        break;
                    }
                }
            }
            ce.shapes = std::move(piece);
            elems.push_back(std::move(ce));
        }
    }
    for (const auto* v : vias) {
        CopperElem ce;
        const Shape vshp = Shape::circle(v->position_um, std::max(0.0, v->size_um * 0.5));
        ce.bbox = vshp.bbox();
        ce.layers = v->span_layers;
        for (const auto& l : ce.layers) {
            if (pad_is_on_copper_layer(pcb, *star_pad, l) &&
                dist_shape_shapes(vshp, current_star_shapes) <= kTolUm) {
                ce.touches_star = true;
                break;
            }
        }
        ce.shapes.push_back(vshp);
        elems.push_back(std::move(ce));
    }
    // Include same-net filled zone copper polygons from pcb.zones!
    for (const auto& z : pcb.zones) {
        for (const auto& fpoly : z.filled_polygons) {
            if (fpoly.net_name != rule.net_name || fpoly.pts_um.size() < 3) continue;
            CopperElem ce;
            const Shape pshp = Shape::polygon(fpoly.pts_um);
            ce.bbox = pshp.bbox();
            ce.layers = {fpoly.layer};
            ce.touches_star = pad_is_on_copper_layer(pcb, *star_pad, fpoly.layer) &&
                              dist_shape_shapes(pshp, current_star_shapes) <= kTolUm;
            ce.shapes.push_back(pshp);
            elems.push_back(std::move(ce));
        }
    }

    const std::size_t routed_elem_count = elems.size();
    std::map<const KiCadPad*, std::size_t> pad_elem_idx;
    auto add_non_star_pad = [&](const KiCadPad* p) {
        if (!p || p->pad_type == "np_thru_hole" || pad_elem_idx.count(p) != 0) return;
        std::vector<Shape> pshapes;
        std::string perr;
        if (!extract_exact_kelvin_pad_shapes(pcb, *p, pshapes, perr)) {
            pshapes.push_back(p->copper_shape_world());
        }
        std::vector<std::string> players = pad_effective_copper_layers(pcb, *p);
        if (pshapes.empty() || players.empty()) return;
        CopperElem ce;
        ce.bbox = shapes_bbox(pshapes);
        ce.layers = std::move(players);
        ce.is_pad = true;
        for (const auto& l : ce.layers) {
            if (!pad_is_on_copper_layer(pcb, *star_pad, l)) continue;
            for (const auto& shp : pshapes) {
                if (dist_shape_shapes(shp, current_star_shapes) <= kTolUm) {
                    ce.touches_star = true;
                    break;
                }
            }
            if (ce.touches_star) break;
        }
        ce.shapes = std::move(pshapes);
        pad_elem_idx[p] = elems.size();
        elems.push_back(std::move(ce));
    };
    for (const auto* sp : sense_pads) add_non_star_pad(sp);
    for (const auto* pp : power_pads) add_non_star_pad(pp);

    const std::size_t M = elems.size();
    std::vector<std::vector<std::size_t>> adj_outside_star(M);
    for (std::size_t i = 0; i < M; ++i) {
        for (std::size_t j = i + 1; j < M; ++j) {
            bool any_shared = false;
            bool shared_non_star_layer = false;
            for (const auto& la : elems[i].layers) {
                for (const auto& lb : elems[j].layers) {
                    if (la == lb) {
                        any_shared = true;
                        if (!pad_is_on_copper_layer(pcb, *star_pad, la)) shared_non_star_layer = true;
                    }
                }
            }
            if (!any_shared) continue;
            if (!boxes_overlap(elems[i].bbox.inflated(kTolUm), elems[j].bbox)) continue;
            bool linked = false;
            for (const auto& sa : elems[i].shapes) {
                for (const auto& sb : elems[j].shapes) {
                    linked = shared_non_star_layer
                                 ? (dist_shape_shape(sa, sb) <= kTolUm)
                                 : copper_shapes_overlap_outside_star(sa, sb, current_star_shapes, kTolUm);
                    if (linked) break;
                }
                if (linked) break;
            }
            if (linked) {
                adj_outside_star[i].push_back(j);
                adj_outside_star[j].push_back(i);
            }
        }
    }

    auto pad_touching_routed_elems = [&](const KiCadPad* p) -> std::vector<std::size_t> {
        std::vector<std::size_t> out;
        std::vector<Shape> pshapes;
        std::string perr;
        if (auto it = pad_elem_idx.find(p); it != pad_elem_idx.end()) {
            pshapes = elems[it->second].shapes;
        } else if (!extract_exact_kelvin_pad_shapes(pcb, *p, pshapes, perr)) {
            pshapes.push_back(p->copper_shape_world());
        }
        const Box pbb = shapes_bbox(pshapes).inflated(kTolUm);
        for (std::size_t i = 0; i < routed_elem_count; ++i) {
            if (!boxes_overlap(pbb, elems[i].bbox)) continue;
            bool layer_ok = false;
            for (const auto& l : elems[i].layers) {
                if (pad_is_on_copper_layer(pcb, *p, l)) {
                    layer_ok = true;
                    break;
                }
            }
            if (!layer_ok) continue;
            bool hit = false;
            for (const auto& sa : elems[i].shapes) {
                if (dist_shape_shapes(sa, pshapes) <= kTolUm) {
                    hit = true;
                    break;
                }
            }
            if (hit) out.push_back(i);
        }
        return out;
    };

    std::set<std::size_t> power_elem_set;
    for (const auto* pp : power_pads) {
        if (auto it = pad_elem_idx.find(pp); it != pad_elem_idx.end()) {
            power_elem_set.insert(it->second);
        } else {
            for (std::size_t idx : pad_touching_routed_elems(pp)) power_elem_set.insert(idx);
        }
    }

    for (const auto* sp : sense_pads) {
        const auto sp_routed = pad_touching_routed_elems(sp);
        if (sp_routed.empty()) {
            audit.valid = false;
            audit.violations.push_back("sense pad " + sp->footprint_ref + "." + sp->pad_number +
                                       " has no routed copper");
            continue;
        }
        std::vector<std::uint8_t> vis(M, 0);
        std::queue<std::size_t> q;
        bool reached_power_outside_star = false;
        bool reached_star = false;
        auto push_seed = [&](std::size_t idx) {
            if (!vis[idx]) {
                vis[idx] = 1;
                q.push(idx);
            }
        };
        if (auto it = pad_elem_idx.find(sp); it != pad_elem_idx.end()) {
            push_seed(it->second);
        } else {
            for (std::size_t s : sp_routed) push_seed(s);
        }
        while (!q.empty()) {
            const std::size_t u = q.front();
            q.pop();
            if (elems[u].touches_star) reached_star = true;
            if (power_elem_set.count(u) != 0) reached_power_outside_star = true;
            for (std::size_t v : adj_outside_star[u]) {
                push_seed(v);
            }
        }
        if (reached_power_outside_star) {
            audit.valid = false;
            audit.violations.push_back("sense pad " + sp->footprint_ref + "." + sp->pad_number +
                                       " shorts to power branch outside star pad " +
                                       rule.star_footprint_ref + "." + rule.star_pad_number);
        }
        if (!reached_star) {
            audit.valid = false;
            audit.violations.push_back("sense pad " + sp->footprint_ref + "." + sp->pad_number +
                                       " does not connect to star pad " +
                                       rule.star_footprint_ref + "." + rule.star_pad_number);
        }
    }

    return audit;
}

// ---------------------------------------------------------------------------
// Disclosed recovery / fab-tier escalation ladder
// ---------------------------------------------------------------------------

const EscalationPolicy& DruRuleEngine::escalation_policy() const { return impl_->escalation; }
FabFloorSpec DruRuleEngine::active_fab_floor() const { return impl_->active_fab_floor; }

ResolvedSpokeRule DruRuleEngine::query_min_resolved_spokes(int net_idx, int layer_idx,
                                                           std::string_view footprint_ref,
                                                           std::optional<Vec2> pos_um) const {
    const Impl& d = *impl_;
    ResolvedSpokeRule out;
    EvalEnv env;
    env.net_a = net_idx;
    env.layer_a = layer_idx;
    env.layer_b = layer_idx;
    env.type_a = DruItemType::Pad;
    env.type_b = DruItemType::Pad;
    env.fp_a = footprint_ref;
    env.point_a_um = pos_um;

    for (const auto& r : d.compiled_rules) {
        if (r.uses_b) continue;
        for (const auto& c : r.raw.constraints) {
            if (c.kind != "min_resolved_spokes") continue;
            if (!c.min_count && !c.opt_count) continue;
            if (d.rule_matches(r, env, false)) {
                out.min_spokes = c.min_count.value_or(c.opt_count.value_or(0));
                out.has_rule = true;
                out.source_kind = RuleSourceKind::CustomDruRule;
                out.source_name = r.raw.name;
                out.rule_priority = r.raw.priority;
                return out;
            }
        }
    }
    return out;
}

EscalationDisclosureEntry DruRuleEngine::evaluate_escalation(const EscalationRequest& req) const {
    const Impl& d = *impl_;
    EscalationDisclosureEntry entry;
    entry.net_name = req.net_name;
    const int nid = net_index(req.net_name);
    if (nid < 0) {
        entry.net_classes = {"Default"};
        entry.accepted = false;
        entry.step_applied = EscalationStep::None;
        entry.reason = req.net_name.empty()
                           ? "refused: empty primary net name"
                           : ("refused: unknown primary net '" + req.net_name + "'");
        return entry;
    }
    const int peer_nid = req.peer_net_name.empty() ? -1 : net_index(req.peer_net_name);
    if (!req.peer_net_name.empty() && peer_nid < 0) {
        entry.net_classes = net_classes_for(nid);
        entry.neckdown_protected = is_neckdown_forbidden(nid);
        entry.accepted = false;
        entry.step_applied = EscalationStep::None;
        entry.reason = "refused: unknown peer net '" + req.peer_net_name + "'";
        return entry;
    }
    entry.net_classes = net_classes_for(nid);
    entry.neckdown_protected = is_neckdown_forbidden(nid);

    // Resolve all applicable copper layers: for board-wide requests (layer_idx < 0), sweep every
    // copper layer allowed for this net so layer-specific rules are never bypassed!
    std::vector<int> layers_to_check;
    if (req.layer_idx >= 0) {
        layers_to_check.push_back(req.layer_idx);
    } else {
        for (int li = 0; li < static_cast<int>(d.layers.size()); ++li) {
            if (is_layer_allowed(nid, li)) layers_to_check.push_back(li);
        }
        if (layers_to_check.empty()) {
            for (int li = 0; li < static_cast<int>(d.layers.size()); ++li) layers_to_check.push_back(li);
        }
        if (layers_to_check.empty()) layers_to_check.push_back(-1);
    }

    auto merge_conservative = [](ResolvedScalarRule& dst, bool& has_dst, const ResolvedScalarRule& cand) {
        if (!has_dst) {
            dst = cand;
            has_dst = true;
            return;
        }
        if (cand.conflict) {
            dst.conflict = true;
            if (dst.conflict_reason.empty()) dst.conflict_reason = cand.conflict_reason;
        }
        if (cand.effective_um > dst.effective_um + kEpsUm) {
            dst.effective_um = cand.effective_um;
            dst.source_kind = cand.source_kind;
            dst.source_name = cand.source_name;
            dst.rule_priority = cand.rule_priority;
        }
        if (cand.min_um && (!dst.min_um || *cand.min_um > *dst.min_um + kEpsUm)) {
            dst.min_um = cand.min_um;
        }
        if (cand.max_um && (!dst.max_um || *cand.max_um < *dst.max_um - kEpsUm)) {
            dst.max_um = cand.max_um;
        }
        if (dst.max_um && dst.effective_um > *dst.max_um + kEpsUm) {
            dst.conflict = true;
            if (dst.conflict_reason.empty()) {
                dst.conflict_reason = "combined active minimum (" + format_clean_double(dst.effective_um, 1) +
                                      " um) exceeds maximum (" + format_clean_double(*dst.max_um, 1) + " um)";
            }
        }
    };

    const bool unknown_planar_geom = (!req.point_um && !req.segment_um);
    const bool unknown_via_geom = !req.point_um.has_value();
    const bool unknown_b = req.peer_net_name.empty();

    ResolvedScalarRule base_w;
    ResolvedScalarRule base_c;
    ViaRuleResolution base_v;
    bool has_w = false, has_c = false, has_vd = false, has_vdr = false, has_va = false;

    for (int li : layers_to_check) {
        merge_conservative(base_w, has_w,
                           query_track_width({nid, li, DruItemType::Track, req.point_um, req.segment_um}));
        if (!unknown_b) {
            ClearanceQuery cq;
            cq.net_a = nid;
            cq.net_b = peer_nid;
            cq.layer_idx = li;
            cq.point_um = req.point_um;
            cq.segment_um = req.segment_um;
            cq.single_net = false;
            merge_conservative(base_c, has_c, query_clearance(cq));
        } else {
            // Merge fully resolved clearances across all possible distinct peer nets (including
            // ordinary net-class, layer-constraint, custom DRU, and hard keep-away clearances).
            bool any_peer = false;
            for (int other_nid = 0; other_nid < static_cast<int>(d.nets.size()); ++other_nid) {
                if (other_nid == nid) continue;
                any_peer = true;
                ClearanceQuery pcq;
                pcq.net_a = nid;
                pcq.net_b = other_nid;
                pcq.layer_idx = li;
                pcq.point_um = req.point_um;
                pcq.segment_um = req.segment_um;
                pcq.single_net = false;
                merge_conservative(base_c, has_c, query_clearance(pcq));
            }
            if (!any_peer) {
                ClearanceQuery single_q;
                single_q.net_a = nid;
                single_q.net_b = -1;
                single_q.layer_idx = li;
                single_q.point_um = req.point_um;
                single_q.segment_um = req.segment_um;
                single_q.single_net = true;
                merge_conservative(base_c, has_c, query_clearance(single_q));
            }
        }

        const auto v = query_via_rules(nid, li, li, req.point_um);
        merge_conservative(base_v.diameter, has_vd, v.diameter);
        merge_conservative(base_v.drill, has_vdr, v.drill);
        merge_conservative(base_v.annular_width, has_va, v.annular_width);
    }
    if (req.layer_idx < 0 && d.layers.size() >= 2) {
        const auto vt = query_via_rules(nid, 0, static_cast<int>(d.layers.size()) - 1, req.point_um);
        merge_conservative(base_v.diameter, has_vd, vt.diameter);
        merge_conservative(base_v.drill, has_vdr, vt.drill);
        merge_conservative(base_v.annular_width, has_va, vt.annular_width);
    }

    // Track non-relaxable hard --keep-away floor separately so disclosed escalation steps can
    // never relax clearance below hard keep-away rules.
    double hard_keep_away_floor_um = 0.0;
    if (!unknown_b) {
        hard_keep_away_floor_um = d.lookup_keep_away(nid, peer_nid).hard_clearance_um;
    } else if (nid < static_cast<int>(d.keep_away_group.size()) && d.num_keep_away_groups > 0) {
        const int ga = d.keep_away_group[static_cast<std::size_t>(nid)];
        if (ga >= 0) {
            for (int gb = 0; gb < d.num_keep_away_groups; ++gb) {
                if (gb == ga && d.keep_away_group_size[static_cast<std::size_t>(ga)] <= 1) continue;
                const auto& ka = d.keep_away_matrix[static_cast<std::size_t>(ga) *
                                                    static_cast<std::size_t>(d.num_keep_away_groups) +
                                                    static_cast<std::size_t>(gb)];
                hard_keep_away_floor_um = std::max(hard_keep_away_floor_um, ka.hard_clearance_um);
            }
        }
    }

    // Sound AST-based conservative bound across all potentially matching spatial and/or peer rules
    // (catches multi-area intersections, negated area rules, segment-only via-area bounds, and
    // pair-specific clearance rules without relying on representative-point sampling!).
    if (unknown_planar_geom || unknown_via_geom || unknown_b) {
        const double w_bmin = d.board_rules.min_track_width_um.value_or(0.0);
        const double c_bmin = d.board_rules.min_clearance_um.value_or(0.0);
        const double vd_bmin = d.board_rules.min_via_diameter_um.value_or(0.0);
        const double vdr_bmin = d.board_rules.min_via_drill_um.value_or(0.0);
        const double va_bmin = d.board_rules.min_via_annular_width_um.value_or(0.0);

        auto merge_conservative_via_span = [&](int l_from, int l_to) {
            const std::uint64_t smask =
                inclusive_span_mask(l_from, l_to, static_cast<int>(d.layers.size()), d.all_layers_mask);
            EvalEnv venv;
            venv.net_a = nid;
            venv.layer_a = l_from;
            venv.layer_b = l_to;
            venv.layer_mask_a = smask;
            venv.layer_mask_b = smask;
            venv.type_a = DruItemType::Via;
            venv.type_b = DruItemType::Via;
            bool vd_def = false, vdr_def = false, va_def = false;
            for (const auto& r : d.compiled_rules) {
                if (r.uses_b) continue;
                const auto poss = d.rule_possible(r, venv, false, true, false);
                if (!poss.can_be_true) continue;
                for (const auto& c : r.raw.constraints) {
                    if (c.kind == "via_diameter" && !vd_def) {
                        ResolvedScalarRule cand = base_v.diameter;
                        apply_scalar_bounds(cand, c, vd_bmin, true, r.raw.name, r.raw.priority);
                        enforce_board_min_floor(cand, vd_bmin);
                        merge_conservative(base_v.diameter, has_vd, cand);
                        if (!poss.can_be_false) vd_def = true;
                    } else if ((c.kind == "via_drill" || c.kind == "hole_size") && !vdr_def) {
                        ResolvedScalarRule cand = base_v.drill;
                        apply_scalar_bounds(cand, c, vdr_bmin, true, r.raw.name, r.raw.priority);
                        enforce_board_min_floor(cand, vdr_bmin);
                        merge_conservative(base_v.drill, has_vdr, cand);
                        if (!poss.can_be_false) vdr_def = true;
                    } else if (c.kind == "annular_width" && !va_def) {
                        ResolvedScalarRule cand = base_v.annular_width;
                        apply_scalar_bounds(cand, c, va_bmin, false, r.raw.name, r.raw.priority);
                        enforce_board_min_floor(cand, va_bmin);
                        merge_conservative(base_v.annular_width, has_va, cand);
                        if (!poss.can_be_false) va_def = true;
                    }
                }
            }
        };

        for (int li : layers_to_check) {
            if (unknown_planar_geom) {
                EvalEnv wenv;
                wenv.net_a = nid;
                wenv.layer_a = li;
                wenv.layer_b = li;
                wenv.type_a = DruItemType::Track;
                for (const auto& r : d.compiled_rules) {
                    if (r.uses_b) continue;
                    const DruConstraint* matched_c = nullptr;
                    for (const auto& c : r.raw.constraints) {
                        if (c.kind == "track_width") {
                            matched_c = &c;
                            break;
                        }
                    }
                    if (!matched_c) continue;
                    const auto poss = d.rule_possible(r, wenv, false, true, false);
                    if (!poss.can_be_true) continue;
                    ResolvedScalarRule cand = d.base_width_table[d.table_idx(nid, li)];
                    apply_scalar_bounds(cand, *matched_c, w_bmin, true, r.raw.name, r.raw.priority);
                    enforce_board_min_floor(cand, w_bmin);
                    merge_conservative(base_w, has_w, cand);
                    if (!poss.can_be_false) break;
                }
            }

            if (unknown_planar_geom || unknown_b) {
                EvalEnv cenv;
                cenv.net_a = nid;
                cenv.net_b = peer_nid;
                cenv.nets_known = true;
                cenv.layer_a = li;
                cenv.layer_b = li;
                cenv.type_a = DruItemType::Track;
                cenv.type_b = DruItemType::Track;
                cenv.point_a_um = req.point_um;
                cenv.segment_a_um = req.segment_um;
                for (const auto& r : d.compiled_rules) {
                    const DruConstraint* matched_c = nullptr;
                    for (const auto& c : r.raw.constraints) {
                        if (c.kind == "clearance" && c.min_um) {
                            matched_c = &c;
                            break;
                        }
                    }
                    if (!matched_c) continue;
                    const auto poss = d.rule_possible(r, cenv, true, unknown_planar_geom, unknown_b);
                    if (!poss.can_be_true) continue;
                    ResolvedScalarRule cand = d.base_clearance_table[d.table_idx(nid, li)];
                    apply_scalar_bounds(cand, *matched_c, c_bmin, false, r.raw.name, r.raw.priority);
                    enforce_board_min_floor(cand, c_bmin);
                    merge_conservative(base_c, has_c, cand);
                    if (!poss.can_be_false) break;
                }
            }

            if (unknown_via_geom) {
                merge_conservative_via_span(li, li);
            }
        }
        if (unknown_via_geom && req.layer_idx < 0 && d.layers.size() >= 2) {
            merge_conservative_via_span(0, static_cast<int>(d.layers.size()) - 1);
        }
    }

    entry.original_width_um = base_w.effective_um;
    entry.original_clearance_um = base_c.effective_um;
    entry.original_via_diameter_um = base_v.diameter.effective_um;
    entry.original_via_drill_um = base_v.drill.effective_um;

    entry.effective_width_um = entry.original_width_um;
    entry.effective_clearance_um = entry.original_clearance_um;
    entry.effective_via_diameter_um = entry.original_via_diameter_um;
    entry.effective_via_drill_um = entry.original_via_drill_um;

    // Refuse immediately if active rules contain an unsatisfiable bound conflict (e.g. min > max).
    auto first_conflict = [&]() -> std::string {
        if (base_w.conflict) return base_w.conflict_reason;
        if (base_c.conflict) return base_c.conflict_reason;
        if (base_v.diameter.conflict) return base_v.diameter.conflict_reason;
        if (base_v.drill.conflict) return base_v.drill.conflict_reason;
        if (base_v.annular_width.conflict) return base_v.annular_width.conflict_reason;
        return {};
    };
    if (const std::string cmsg = first_conflict(); !cmsg.empty()) {
        entry.accepted = false;
        entry.step_applied = EscalationStep::None;
        entry.reason = "refused: conflicting active rule bounds (" + cmsg + ")";
        return entry;
    }

    const double req_w = req.requested_width_um.value_or(entry.original_width_um);
    const double req_c = req.requested_clearance_um.value_or(entry.original_clearance_um);
    const double req_vd = req.requested_via_diameter_um.value_or(entry.original_via_diameter_um);
    const double req_vdr = req.requested_via_drill_um.value_or(entry.original_via_drill_um);
    if (!std::isfinite(req_w) || req_w < 0.0 || !std::isfinite(req_c) || req_c < 0.0 ||
        !std::isfinite(req_vd) || req_vd < 0.0 || !std::isfinite(req_vdr) || req_vdr < 0.0) {
        entry.accepted = false;
        entry.step_applied = EscalationStep::None;
        entry.reason = "refused: requested escalation dimensions must be finite and non-negative";
        return entry;
    }

    const bool narrows_w = (req_w < entry.original_width_um - kEpsUm);
    const bool narrows_c = (req_c < entry.original_clearance_um - kEpsUm);
    const bool narrows_vd = (req_vd < entry.original_via_diameter_um - kEpsUm);
    const bool narrows_vdr = (req_vdr < entry.original_via_drill_um - kEpsUm);
    const bool any_narrowing = narrows_w || narrows_c || narrows_vd || narrows_vdr;

    const bool via_requested = req.requested_via_diameter_um.has_value() || req.requested_via_drill_um.has_value();
    const double req_annular = base_v.annular_width.effective_um;
    auto check_via_annular = [&](double dia, double drill) -> bool {
        if (dia <= 0.0 && drill <= 0.0) return true;
        const double actual_annular = (dia - drill) * 0.5;
        if (actual_annular < req_annular - kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: via diameter " + format_clean_double(dia, 1) +
                           " um with drill " + format_clean_double(drill, 1) +
                           " um leaves annular width " + format_clean_double(actual_annular, 1) +
                           " um below minimum " + format_clean_double(req_annular, 1) + " um";
            return false;
        }
        if (base_v.annular_width.max_um && actual_annular > *base_v.annular_width.max_um + kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: via diameter " + format_clean_double(dia, 1) +
                           " um with drill " + format_clean_double(drill, 1) +
                           " um leaves annular width " + format_clean_double(actual_annular, 1) +
                           " um exceeding maximum " + format_clean_double(*base_v.annular_width.max_um, 1) + " um";
            return false;
        }
        return true;
    };

    auto check_non_relaxable_floors = [&](double w, double c, double vd, double vdr) -> bool {
        if (d.board_rules.min_track_width_um && *d.board_rules.min_track_width_um > 0.0 &&
            w < *d.board_rules.min_track_width_um - kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: effective track width " + format_clean_double(w, 1) +
                           " um is below non-relaxable board minimum " +
                           format_clean_double(*d.board_rules.min_track_width_um, 1) + " um";
            return false;
        }
        if (d.board_rules.min_clearance_um && *d.board_rules.min_clearance_um > 0.0 &&
            c < *d.board_rules.min_clearance_um - kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: effective clearance " + format_clean_double(c, 1) +
                           " um is below non-relaxable board minimum " +
                           format_clean_double(*d.board_rules.min_clearance_um, 1) + " um";
            return false;
        }
        if (hard_keep_away_floor_um > 0.0 && c < hard_keep_away_floor_um - kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: effective clearance " + format_clean_double(c, 1) +
                           " um is below non-relaxable hard keep-away floor " +
                           format_clean_double(hard_keep_away_floor_um, 1) + " um";
            return false;
        }
        if (d.board_rules.min_via_diameter_um && *d.board_rules.min_via_diameter_um > 0.0 &&
            vd < *d.board_rules.min_via_diameter_um - kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: effective via diameter " + format_clean_double(vd, 1) +
                           " um is below non-relaxable board minimum " +
                           format_clean_double(*d.board_rules.min_via_diameter_um, 1) + " um";
            return false;
        }
        if (d.board_rules.min_via_drill_um && *d.board_rules.min_via_drill_um > 0.0 &&
            vdr < *d.board_rules.min_via_drill_um - kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: effective via drill " + format_clean_double(vdr, 1) +
                           " um is below non-relaxable board minimum " +
                           format_clean_double(*d.board_rules.min_via_drill_um, 1) + " um";
            return false;
        }
        return true;
    };

    auto check_upper_bounds = [&](double w, double c, double vd, double vdr) -> bool {
        if (base_w.max_um && w > *base_w.max_um + kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: requested track width " + format_clean_double(w, 1) +
                           " um exceeds maximum " + format_clean_double(*base_w.max_um, 1) + " um";
            return false;
        }
        if (base_c.max_um && c > *base_c.max_um + kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: requested clearance " + format_clean_double(c, 1) +
                           " um exceeds maximum " + format_clean_double(*base_c.max_um, 1) + " um";
            return false;
        }
        if (base_v.diameter.max_um && vd > *base_v.diameter.max_um + kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: requested via diameter " + format_clean_double(vd, 1) +
                           " um exceeds maximum " + format_clean_double(*base_v.diameter.max_um, 1) + " um";
            return false;
        }
        if (base_v.drill.max_um && vdr > *base_v.drill.max_um + kEpsUm) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: requested via drill " + format_clean_double(vdr, 1) +
                           " um exceeds maximum " + format_clean_double(*base_v.drill.max_um, 1) + " um";
            return false;
        }
        return true;
    };

    auto finalize_accept = [&](EscalationStep step, double eff_w, double eff_c,
                               double eff_vd, double eff_vdr, std::string reason) -> EscalationDisclosureEntry {
        if (!check_non_relaxable_floors(eff_w, eff_c, eff_vd, eff_vdr)) return entry;
        if ((via_requested || (base_v.annular_width.max_um && eff_vd > 0.0 && eff_vdr > 0.0)) &&
            !check_via_annular(eff_vd, eff_vdr)) {
            return entry;
        }
        if (!check_upper_bounds(eff_w, eff_c, eff_vd, eff_vdr)) return entry;
        entry.accepted = true;
        entry.step_applied = step;
        entry.effective_width_um = eff_w;
        entry.effective_clearance_um = eff_c;
        entry.effective_via_diameter_um = eff_vd;
        entry.effective_via_drill_um = eff_vdr;
        entry.reason = std::move(reason);
        return entry;
    };

    if (d.escalation.mode == EscalationMode::StrictSizes) {
        if (!any_narrowing && !req.needs_fine_grid && !req.needs_neckdown) {
            return finalize_accept(EscalationStep::None, req_w, req_c, req_vd, req_vdr,
                                   "meets active strict rules");
        }
        entry.accepted = false;
        entry.step_applied = EscalationStep::None;
        if (!any_narrowing && req.needs_fine_grid && !req.needs_neckdown) {
            entry.reason = "refused: strict-sizes mode requires explicit opt-in for escalation steps";
        } else {
            entry.reason = "refused: strict-sizes mode forbids narrowing below active rule floor";
        }
        return entry;
    }

    const auto step_rank = [](EscalationStep s) { return static_cast<int>(s); };
    const int max_rank = step_rank(d.escalation.max_step);

    if (req.needs_fine_grid && !any_narrowing && !req.needs_neckdown) {
        if (max_rank < step_rank(EscalationStep::LocalFineGrid)) {
            entry.accepted = false;
            entry.reason = "refused: escalation max_step does not permit LocalFineGrid";
            return entry;
        }
        return finalize_accept(EscalationStep::LocalFineGrid, req_w, req_c, req_vd, req_vdr,
                               "accepted local fine-grid retry without narrowing copper rules");
    }

    if (!any_narrowing && !req.needs_neckdown) {
        return finalize_accept(EscalationStep::None, req_w, req_c, req_vd, req_vdr,
                               "meets active strict rules");
    }

    if ((narrows_w || req.needs_neckdown) && entry.neckdown_protected) {
        entry.accepted = false;
        entry.step_applied = EscalationStep::None;
        entry.reason = "refused: track width narrowing blocked by --no-neckdown-classes";
        return entry;
    }

    const FabFloorSpec& ff = d.active_fab_floor;

    if (req.needs_neckdown && !narrows_c && !narrows_vd && !narrows_vdr) {
        if (max_rank < step_rank(EscalationStep::TaperedNeckDown)) {
            entry.accepted = false;
            entry.reason = "refused: escalation max_step does not permit TaperedNeckDown";
            return entry;
        }
        const double configured_nd_floor = std::max(d.escalation.neckdown_width_um, ff.min_track_width_um);
        if (configured_nd_floor <= kEpsUm) {
            entry.accepted = false;
            entry.reason = "refused: no positive neck-down or fab-tier width floor configured";
            return entry;
        }
        const double nd_floor = std::max(configured_nd_floor, d.board_rules.min_track_width_um.value_or(0.0));
        const double target_w = req.requested_width_um.value_or(std::min(entry.original_width_um, nd_floor));
        if (target_w < configured_nd_floor - kEpsUm) {
            entry.accepted = false;
            entry.reason = "refused: requested neck-down width " + format_clean_double(target_w, 1) +
                           " um is below floor " + format_clean_double(configured_nd_floor, 1) + " um";
            return entry;
        }
        return finalize_accept(EscalationStep::TaperedNeckDown, target_w, req_c, req_vd, req_vdr,
                               "disclosed tapered neck-down from " +
                                   format_clean_double(entry.original_width_um, 1) + " um to " +
                                   format_clean_double(target_w, 1) + " um");
    }

    if (max_rank < step_rank(EscalationStep::FabFloorStepDown)) {
        entry.accepted = false;
        entry.reason = "refused: escalation max_step does not permit FabFloorStepDown";
        return entry;
    }
    if (ff.min_track_width_um <= 0.0 && ff.min_clearance_um <= 0.0 &&
        ff.min_via_diameter_um <= 0.0 && ff.min_via_drill_um <= 0.0) {
        entry.accepted = false;
        entry.reason = "refused: no fab-tier manufacturing floor configured";
        return entry;
    }
    if (narrows_w && (ff.min_track_width_um <= 0.0 || req_w < ff.min_track_width_um - kEpsUm)) {
        entry.accepted = false;
        entry.reason = "refused: requested width " + format_clean_double(req_w, 1) +
                       " um is below fab floor " + format_clean_double(ff.min_track_width_um, 1) + " um";
        return entry;
    }
    if (narrows_c && (ff.min_clearance_um <= 0.0 || req_c < ff.min_clearance_um - kEpsUm)) {
        entry.accepted = false;
        entry.reason = "refused: requested clearance " + format_clean_double(req_c, 1) +
                       " um is below fab floor " + format_clean_double(ff.min_clearance_um, 1) + " um";
        return entry;
    }
    if (narrows_vd && (ff.min_via_diameter_um <= 0.0 || req_vd < ff.min_via_diameter_um - kEpsUm)) {
        entry.accepted = false;
        entry.reason = "refused: requested via diameter " + format_clean_double(req_vd, 1) +
                       " um is below fab floor " + format_clean_double(ff.min_via_diameter_um, 1) + " um";
        return entry;
    }
    if (narrows_vdr && (ff.min_via_drill_um <= 0.0 || req_vdr < ff.min_via_drill_um - kEpsUm)) {
        entry.accepted = false;
        entry.reason = "refused: requested via drill " + format_clean_double(req_vdr, 1) +
                       " um is below fab floor " + format_clean_double(ff.min_via_drill_um, 1) + " um";
        return entry;
    }

    return finalize_accept(EscalationStep::FabFloorStepDown, req_w, req_c, req_vd, req_vdr,
                           std::string("disclosed fab-floor step-down under tier '") +
                               fab_tier_name(d.escalation.fab_tier) + "'");
}

EscalationReport DruRuleEngine::build_escalation_report(
    const std::vector<EscalationRequest>& requests) const {
    EscalationReport rep;
    rep.schema_version = 1;
    rep.mode = impl_->escalation.mode;
    rep.fab_tier = impl_->escalation.fab_tier;
    rep.active_fab_floor = impl_->active_fab_floor;
    rep.entries.reserve(requests.size());
    for (const auto& req : requests) {
        rep.entries.push_back(evaluate_escalation(req));
    }
    std::stable_sort(rep.entries.begin(), rep.entries.end(),
                     [](const EscalationDisclosureEntry& a, const EscalationDisclosureEntry& b) {
                         return a.net_name < b.net_name;
                     });
    return rep;
}

// ---------------------------------------------------------------------------
// Deterministic state fingerprint
// ---------------------------------------------------------------------------

std::uint64_t DruRuleEngine::state_fingerprint() const {
    const Impl& d = *impl_;
    std::uint64_t h = 0x517cc1b727220a95ULL;
    auto hash_opt = [&](const std::optional<double>& opt) {
        hash_u64(h, opt.has_value() ? 1ULL : 0ULL);
        if (opt) hash_double(h, *opt);
    };
    auto hash_scalar = [&](const ResolvedScalarRule& r) {
        hash_double(h, r.effective_um);
        hash_opt(r.min_um);
        hash_opt(r.opt_um);
        hash_opt(r.max_um);
        hash_u64(h, static_cast<std::uint64_t>(r.source_kind));
        hash_u64(h, r.conflict ? 1ULL : 0ULL);
    };
    auto hash_box = [&](const Box& b) {
        hash_u64(h, b.empty() ? 0ULL : 1ULL);
        if (!b.empty()) {
            hash_double(h, b.x0);
            hash_double(h, b.y0);
            hash_double(h, b.x1);
            hash_double(h, b.y1);
        }
    };
    auto hash_shape = [&](const Shape& s) {
        hash_u64(h, static_cast<std::uint64_t>(s.kind));
        hash_double(h, s.a.x);
        hash_double(h, s.a.y);
        hash_double(h, s.b.x);
        hash_double(h, s.b.y);
        hash_double(h, s.r);
        hash_u64(h, s.pts.size());
        for (const auto& p : s.pts) {
            hash_double(h, p.x);
            hash_double(h, p.y);
        }
        hash_u64(h, s.holes.size());
    };

    hash_u64(h, d.layers.size());
    for (const auto& l : d.layers) hash_str(h, l);
    if (const auto* def_nc = d.find_net_class("Default")) {
        hash_u64(h, 1ULL);
        hash_opt(def_nc->via_diameter_um);
        hash_opt(def_nc->via_drill_um);
    } else {
        hash_u64(h, 0ULL);
    }
    hash_u64(h, d.nets.size());
    for (std::size_t i = 0; i < d.nets.size(); ++i) {
        hash_str(h, d.nets[i]);
        hash_u64(h, d.net_classes[i].size());
        for (const auto& c : d.net_classes[i]) {
            hash_str(h, c);
            if (const auto* nc = d.find_net_class(c)) {
                hash_u64(h, 1ULL);
                hash_opt(nc->via_diameter_um);
                hash_opt(nc->via_drill_um);
            } else {
                hash_u64(h, 0ULL);
            }
        }
        hash_u64(h, d.net_is_diff_pair[i]);
        hash_str(h, d.net_pair_name[i]);
    }

    hash_opt(d.board_rules.min_track_width_um);
    hash_opt(d.board_rules.min_clearance_um);
    hash_opt(d.board_rules.min_via_diameter_um);
    hash_opt(d.board_rules.min_via_drill_um);
    hash_opt(d.board_rules.min_via_annular_width_um);
    hash_opt(d.board_rules.min_hole_clearance_um);
    hash_opt(d.board_rules.min_hole_to_hole_um);
    hash_u64(h, d.board_rules.allow_blind_buried_vias.value_or(false) ? 1ULL : 0ULL);
    hash_u64(h, d.board_rules.allow_microvias.value_or(false) ? 1ULL : 0ULL);
    hash_double(h, d.fallback_width_um);
    hash_double(h, d.fallback_clearance_um);
    hash_double(h, d.fallback_hole_clearance_um);
    hash_double(h, d.fallback_hole_to_hole_um);
    hash_double(h, d.fallback_mounting_hole_ring_um);
    hash_double(h, d.netless_pad_clearance_floor_um);

    hash_u64(h, d.pad_clearance_by_uuid.size());
    for (const auto& [k, v] : d.pad_clearance_by_uuid) { hash_str(h, k); hash_double(h, v); }
    hash_u64(h, d.pad_clearance_by_ref_pin.size());
    for (const auto& [k, v] : d.pad_clearance_by_ref_pin) {
        hash_str(h, k.first);
        hash_str(h, k.second);
        hash_double(h, v);
    }
    hash_u64(h, d.fp_clearance_by_ref.size());
    for (const auto& [k, v] : d.fp_clearance_by_ref) { hash_str(h, k); hash_double(h, v); }

    hash_u64(h, d.areas.size());
    for (const auto& a : d.areas) {
        hash_str(h, a.name);
        hash_u64(h, a.layer_mask);
        hash_u64(h, a.all_layers ? 1ULL : 0ULL);
        hash_u64(h, (a.is_keepout ? 1ULL : 0ULL) | (a.room ? 2ULL : 0ULL));
        hash_u64(h, (a.keepout.disallow_tracks ? 1ULL : 0ULL) |
                        (a.keepout.disallow_vias ? 2ULL : 0ULL) |
                        (a.keepout.disallow_pads ? 4ULL : 0ULL) |
                        (a.keepout.disallow_copperpour ? 8ULL : 0ULL) |
                        (a.keepout.disallow_footprints ? 16ULL : 0ULL));
        hash_u64(h, static_cast<std::uint64_t>(a.net_filter_idx));
        hash_u64(h, static_cast<std::uint64_t>(a.allowed_net_idx));
        hash_u64(h, a.outline_um.size());
        for (const auto& p : a.outline_um) {
            hash_double(h, p.x);
            hash_double(h, p.y);
        }
        for (const auto& hole : a.polygon_shape.holes) {
            hash_u64(h, hole.pts.size());
            for (const auto& p : hole.pts) {
                hash_double(h, p.x);
                hash_double(h, p.y);
            }
        }
    }

    hash_u64(h, d.compiled_rules.size());
    for (const auto& r : d.compiled_rules) {
        hash_str(h, r.raw.name);
        hash_u64(h, static_cast<std::uint64_t>(r.raw.priority));
        hash_u64(h, static_cast<std::uint64_t>(r.raw.source_order));
        hash_str(h, r.raw.layer_filter);
        hash_str(h, r.raw.condition);
        hash_str(h, r.raw.severity);
        hash_u64(h, r.layer_mask);
        hash_u64(h, r.raw.constraints.size());
        for (const auto& c : r.raw.constraints) {
            hash_str(h, c.kind);
            hash_opt(c.min_um);
            hash_opt(c.opt_um);
            hash_opt(c.max_um);
            hash_opt(c.min_ps);
            hash_opt(c.opt_ps);
            hash_opt(c.max_ps);
            hash_u64(h, c.disallowed_items.size());
            for (const auto& di : c.disallowed_items) hash_str(h, di);
            hash_str(h, c.span_start_layer);
            hash_str(h, c.span_end_layer);
        }
    }

    for (const auto& w : d.base_width_table) hash_scalar(w);
    for (const auto& c : d.base_clearance_table) hash_scalar(c);
    for (const auto& hc : d.base_hole_clearance_table) hash_scalar(hc);
    for (const auto& table : d.base_hole_to_hole_tables)
        for (const auto& hh : table) hash_scalar(hh);
    for (const auto& lc : d.layer_cost) hash_double(h, lc);
    if (d.manual_layer_costs) hash_u64(h, d.manual_layer_costs);
    for (const auto& am : d.allowed_layers) hash_u64(h, am);
    for (const auto& nd : d.no_neckdown) hash_u64(h, nd);

    hash_u64(h, d.keep_away_group.size());
    for (int g : d.keep_away_group) hash_u64(h, static_cast<std::uint64_t>(g));
    hash_u64(h, d.keep_away_matrix.size());
    for (const auto& ka : d.keep_away_matrix) {
        hash_double(h, ka.hard_clearance_um);
        hash_double(h, ka.soft_distance_um);
        hash_double(h, ka.soft_cost_penalty);
        hash_u64(h, ka.soft_bands.size());
        for (const auto& band : ka.soft_bands) {
            hash_double(h, band.distance_um);
            hash_double(h, band.cost_penalty);
        }
    }

    hash_u64(h, d.mask_openings.size());
    for (const auto& mo : d.mask_openings) {
        hash_str(h, mo.name);
        hash_str(h, mo.mask_layer);
        hash_u64(h, static_cast<std::uint64_t>(mo.copper_layer_idx));
        hash_double(h, mo.mask_clearance_um);
        hash_u64(h, static_cast<std::uint64_t>(mo.allowed_net_idx));
        hash_box(mo.bbox_um);
        hash_shape(mo.shape);
    }

    for (const auto& pad : d.area_pad_holes) {
        hash_str(h, pad.label);
        hash_u64(h, static_cast<std::uint64_t>(pad.net));
        hash_shape(pad.drill);
        hash_u64(h, pad.copper.size());
        for (const auto& land : pad.copper) hash_shape(land);
    }
    hash_u64(h, d.netless_obstacles.size());
    for (const auto& obs : d.netless_obstacles) {
        hash_str(h, obs.footprint_ref);
        hash_str(h, obs.pad_number);
        hash_str(h, obs.pad_type);
        hash_double(h, obs.position_um.x);
        hash_double(h, obs.position_um.y);
        hash_double(h, obs.hole_position_um.x);
        hash_double(h, obs.hole_position_um.y);
        hash_double(h, obs.drill_size_um.x);
        hash_double(h, obs.drill_size_um.y);
        hash_u64(h, obs.drill_is_oval ? 1ULL : 0ULL);
        hash_u64(h, obs.layer_mask);
        hash_u64(h, obs.has_copper ? 1ULL : 0ULL);
        hash_u64(h, obs.is_mounting_hole ? 1ULL : 0ULL);
        hash_double(h, obs.copper_clearance_um);
        hash_double(h, obs.hole_clearance_um);
        hash_box(obs.copper_bbox_um);
        hash_box(obs.hole_bbox_um);
    }

    hash_u64(h, d.kelvin_rules.size());
    for (const auto& kr_rule : d.kelvin_rules) {
        hash_str(h, kr_rule.group_name);
        hash_str(h, kr_rule.star_footprint_ref);
        hash_str(h, kr_rule.star_pad_number);
        hash_u64(h, static_cast<std::uint64_t>(kr_rule.net_idx));
        hash_double(h, kr_rule.star_position_um.x);
        hash_double(h, kr_rule.star_position_um.y);
        hash_u64(h, kr_rule.star_layer_mask);
        hash_u64(h, kr_rule.star_copper_shapes.size());
        for (const auto& shp : kr_rule.star_copper_shapes) hash_shape(shp);
        hash_u64(h, kr_rule.sense_ref_pads.size());
        for (const auto& sp : kr_rule.sense_ref_pads) {
            hash_str(h, sp.first);
            hash_str(h, sp.second);
        }
    }

    hash_u64(h, static_cast<std::uint64_t>(d.escalation.mode));
    hash_u64(h, static_cast<std::uint64_t>(d.escalation.fab_tier));
    hash_u64(h, static_cast<std::uint64_t>(d.escalation.max_step));
    hash_double(h, d.escalation.neckdown_width_um);
    hash_double(h, d.active_fab_floor.min_track_width_um);
    hash_double(h, d.active_fab_floor.min_clearance_um);
    hash_double(h, d.active_fab_floor.min_via_diameter_um);
    hash_double(h, d.active_fab_floor.min_via_drill_um);
    hash_double(h, d.active_fab_floor.min_hole_clearance_um);

    hash_u64(h, d.errors.size());
    for (const auto& err : d.errors) hash_str(h, err);
    return h;
}

std::vector<DruConditionNetSelector> extract_dru_condition_net_selectors(std::string_view condition) {
    std::vector<DruConditionNetSelector> out;
    const auto toks = tokenize_condition(condition);
    auto attr_label = [](DruAttr attr) -> const char* {
        switch (attr) {
            case DruAttr::ANetClass: return "A.NetClass";
            case DruAttr::BNetClass: return "B.NetClass";
            case DruAttr::ANetName: return "A.NetName";
            case DruAttr::BNetName: return "B.NetName";
            default: return "";
        }
    };
    auto add_attr_selector = [&](DruAttr attr, const std::string& pattern, bool negated) {
        if (attr != DruAttr::ANetClass && attr != DruAttr::BNetClass &&
            attr != DruAttr::ANetName && attr != DruAttr::BNetName) {
            return;
        }
        const bool is_net = (attr == DruAttr::ANetName || attr == DruAttr::BNetName);
        if (is_net && pattern.empty()) return;
        DruConditionNetSelector sel;
        sel.kind = is_net ? DruConditionNetSelector::Kind::NetName : DruConditionNetSelector::Kind::NetClass;
        sel.side = attr_is_b(attr) ? "B" : "A";
        sel.negated = negated;
        sel.pattern = pattern;
        sel.expression = std::string(attr_label(attr)) + (negated ? " != '" : " == '") + pattern + "'";
        out.push_back(std::move(sel));
    };

    // A negated group changes the polarity of every selector inside it.
    std::vector<bool> group_negated{false};
    bool pending_not = false;
    std::size_t i = 0;
    while (i < toks.size() && toks[i].kind != DruToken::Kind::End) {
        const DruToken& cur = toks[i];
        if (cur.kind == DruToken::Kind::Not) {
            pending_not = !pending_not;
            ++i;
            continue;
        }
        if (cur.kind == DruToken::Kind::And || cur.kind == DruToken::Kind::Or ||
            cur.kind == DruToken::Kind::LParen || cur.kind == DruToken::Kind::RParen ||
            cur.kind == DruToken::Kind::Comma) {
            if (cur.kind == DruToken::Kind::LParen) {
                group_negated.push_back(group_negated.back() != pending_not);
            } else if (cur.kind == DruToken::Kind::RParen && group_negated.size() > 1) {
                group_negated.pop_back();
            }
            pending_not = false;
            ++i;
            continue;
        }
        if (cur.kind == DruToken::Kind::Ident && i + 1 < toks.size() &&
            toks[i + 1].kind == DruToken::Kind::LParen) {
            const std::string call_name = cur.text;
            const bool neg = group_negated.back() != pending_not;
            pending_not = false;
            i += 2;
            std::vector<std::string> args;
            while (i < toks.size() && toks[i].kind != DruToken::Kind::RParen &&
                   toks[i].kind != DruToken::Kind::End) {
                if (toks[i].kind == DruToken::Kind::String || toks[i].kind == DruToken::Kind::Ident) {
                    args.push_back(toks[i].text);
                }
                ++i;
            }
            if (i < toks.size() && toks[i].kind == DruToken::Kind::RParen) ++i;

            const std::string fn = to_lower_ascii(call_name);
            std::string side = "A";
            std::string method = fn;
            if (starts_with_ci(fn, "ab.")) {
                side = "AB";
                method = fn.substr(3);
            } else if (starts_with_ci(fn, "a.")) {
                side = "A";
                method = fn.substr(2);
            } else if (starts_with_ci(fn, "b.")) {
                side = "B";
                method = fn.substr(2);
            }
            const std::string arg0 = args.empty() ? std::string("*") : args[0];
            if (method == "hasnetclass") {
                DruConditionNetSelector sel;
                sel.kind = DruConditionNetSelector::Kind::NetClass;
                sel.side = (side == "AB") ? "A" : side;
                sel.negated = neg;
                sel.pattern = arg0;
                sel.expression = (neg ? "!" : "") + call_name + "('" + arg0 + "')";
                out.push_back(std::move(sel));
            } else if (method == "indiffpair" || method == "iscoupleddiffpair") {
                DruConditionNetSelector sel;
                sel.kind = DruConditionNetSelector::Kind::DiffPair;
                sel.side = side;
                sel.negated = neg;
                sel.pattern = arg0;
                sel.expression = (neg ? "!" : "") + call_name + "('" + arg0 + "')";
                out.push_back(std::move(sel));
            }
            continue;
        }
        if ((cur.kind == DruToken::Kind::Ident || cur.kind == DruToken::Kind::String) &&
            i + 2 < toks.size() &&
            (toks[i + 1].kind == DruToken::Kind::Eq || toks[i + 1].kind == DruToken::Kind::Neq) &&
            (toks[i + 2].kind == DruToken::Kind::Ident || toks[i + 2].kind == DruToken::Kind::String)) {
            const bool cmp_neg = (toks[i + 1].kind == DruToken::Kind::Neq);
            const bool eff_neg = (cmp_neg != pending_not) != group_negated.back();
            pending_not = false;
            const DruAttr la = (cur.kind == DruToken::Kind::Ident) ? parse_attr(cur.text) : DruAttr::None;
            const DruAttr ra =
                (toks[i + 2].kind == DruToken::Kind::Ident) ? parse_attr(toks[i + 2].text) : DruAttr::None;
            if (la != DruAttr::None && ra == DruAttr::None) {
                add_attr_selector(la, toks[i + 2].text, eff_neg);
            } else if (ra != DruAttr::None && la == DruAttr::None) {
                add_attr_selector(ra, cur.text, eff_neg);
            }
            i += 3;
            continue;
        }
        pending_not = false;
        ++i;
    }
    return out;
}

}  // namespace kr
