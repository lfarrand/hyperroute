// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dru_rules.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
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
    if (prefer_opt && c.opt_um) {
        val = *c.opt_um;
    } else if (c.min_um) {
        val = *c.min_um;
    } else if (c.opt_um) {
        val = *c.opt_um;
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
    AType,
    BType,
    ALayer,
    BLayer,
    AFootprint,
    BFootprint,
};

DruAttr parse_attr(std::string_view ident) {
    const std::string k = to_lower_ascii(ident);
    if (k == "a.netclass") return DruAttr::ANetClass;
    if (k == "b.netclass") return DruAttr::BNetClass;
    if (k == "a.netname") return DruAttr::ANetName;
    if (k == "b.netname") return DruAttr::BNetName;
    if (k == "a.type") return DruAttr::AType;
    if (k == "b.type") return DruAttr::BType;
    if (k == "a.layer") return DruAttr::ALayer;
    if (k == "b.layer") return DruAttr::BLayer;
    if (k == "a.footprint" || k == "a.reference") return DruAttr::AFootprint;
    if (k == "b.footprint" || k == "b.reference") return DruAttr::BFootprint;
    return DruAttr::None;
}

bool attr_is_b(DruAttr a) {
    return a == DruAttr::BNetClass || a == DruAttr::BNetName || a == DruAttr::BType ||
           a == DruAttr::BLayer || a == DruAttr::BFootprint;
}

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
        AreaIntersects,   // A/B/AB intersectsArea (pre-resolved area_ids)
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
    std::vector<int> area_ids;
    std::unique_ptr<CompiledExpr> left;
    std::unique_ptr<CompiledExpr> right;
};

struct DruToken {
    enum class Kind { End, Ident, String, LParen, RParen, And, Or, Not, Eq, Neq, Comma, Invalid };
    Kind kind = Kind::End;
    std::string text;
};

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

struct CompiledRuleArea {
    int id = -1;
    std::string name;
    std::string uuid;
    std::uint64_t layer_mask = 0;
    bool all_layers = false;
    bool is_keepout = false;
    KeepoutFlags keepout;
    int net_filter_idx = -1;  // -1 = applies to all nets
    std::vector<Vec2> outline_um;
    Shape polygon_shape;
    Box bbox_um;
};

struct CompiledRule {
    DruRule raw;
    std::uint64_t layer_mask = 0;
    std::unique_ptr<CompiledExpr> expr;
    bool uses_area = false;
    bool requires_area_overlap = false;  // true ONLY when the AST cannot match outside required_area_bbox
    bool uses_b = false;
    Box required_area_bbox;
};

struct EvalEnv {
    int net_a = -1;
    int net_b = -1;
    int layer_a = -1;
    int layer_b = -1;
    std::uint64_t layer_mask_a = 0;
    std::uint64_t layer_mask_b = 0;
    DruItemType type_a = DruItemType::Track;
    DruItemType type_b = DruItemType::Track;
    std::string_view fp_a;
    std::string_view fp_b;
    std::optional<Vec2> point_a_um;
    std::optional<std::pair<Vec2, Vec2>> segment_a_um;
    std::optional<Vec2> point_b_um;
    std::optional<std::pair<Vec2, Vec2>> segment_b_um;
};

// Prove whether `e` strictly requires at least one area overlap to evaluate to True.
// Negations (`!A.insideArea(...)`) and disjunctions with non-area branches return false!
bool analyze_required_area_overlap(const CompiledExpr& e,
                                   const std::vector<CompiledRuleArea>& areas,
                                   Box& out_bbox) {
    switch (e.op) {
        case CompiledExpr::Op::AreaInside:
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
        case CompiledExpr::Op::And: {
            Box bl, br;
            const bool rl = analyze_required_area_overlap(*e.left, areas, bl);
            const bool rr = analyze_required_area_overlap(*e.right, areas, br);
            if (rl && rr) {
                // Both conjuncts require area overlap; since A and B may hold different geometries
                // in two-item queries, unioning their required bboxes stays sound for both sides.
                out_bbox = bl;
                out_bbox.add(br);
                return true;
            }
            if (rl) {
                out_bbox = bl;
                return true;
            }
            if (rr) {
                out_bbox = br;
                return true;
            }
            return false;
        }
        case CompiledExpr::Op::Or: {
            Box bl, br;
            const bool rl = analyze_required_area_overlap(*e.left, areas, bl);
            const bool rr = analyze_required_area_overlap(*e.right, areas, br);
            if (rl && rr) {
                out_bbox = bl;
                out_bbox.add(br);
                return true;
            }
            return false;
        }
        case CompiledExpr::Op::Not:
            return false;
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
        case DruItemType::Any: return "Any";
    }
    return "Any";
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

std::string load_companion_dru_text(const std::string& pcb_path) {
    std::string stem = pcb_path;
    const std::size_t dot = stem.rfind('.');
    if (dot != std::string::npos) stem = stem.substr(0, dot);
    std::ifstream f(stem + ".kicad_dru", std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::vector<DruRule> parse_dru_rules(std::string_view dru_text, std::vector<std::string>* warnings) {
    std::vector<DruRule> out;
    if (trim_ascii(dru_text).empty()) return out;
    const auto forms = parse_kicad_sexpr_list(dru_text);
    int order = 0;
    for (const auto& form : forms) {
        if (!form.is_list || form.head() != "rule" || form.size() < 2) continue;
        DruRule rule;
        rule.name = form.atom_at(1);
        rule.source_order = order++;
        if (const auto* pr = form.find("priority"); pr && pr->size() >= 2 && !pr->items[1].is_list) {
            double pv = 0.0;
            if (parse_number(pr->items[1].atom, pv)) {
                rule.priority = static_cast<int>(std::llround(pv));
            } else if (warnings) {
                warnings->push_back("rule '" + rule.name + "': invalid priority '" + pr->items[1].atom + "'");
            }
        }
        if (const auto* lf = form.find("layer"); lf && lf->size() >= 2 && !lf->items[1].is_list) {
            rule.layer_filter = lf->items[1].atom;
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
            if (c.kind == "disallow") {
                for (std::size_t k = 2; k < con->size(); ++k) {
                    if (!con->items[k].is_list) {
                        c.disallowed_items.push_back(to_lower_ascii(con->items[k].atom));
                    }
                }
            } else if (c.kind == "via_span") {
                if (const auto* ls = con->find("layers"); ls && ls->size() >= 3 &&
                    !ls->items[1].is_list && !ls->items[2].is_list) {
                    c.span_start_layer = ls->items[1].atom;
                    c.span_end_layer = ls->items[2].atom;
                } else if (con->size() >= 4 && !con->items[2].is_list && !con->items[3].is_list) {
                    c.span_start_layer = con->items[2].atom;
                    c.span_end_layer = con->items[3].atom;
                }
            } else {
                for (std::size_t k = 2; k < con->size(); ++k) {
                    const auto& b = con->items[k];
                    if (!b.is_list || b.size() < 2 || b.items[1].is_list) continue;
                    const std::string bk = to_lower_ascii(b.head());
                    const std::string& bv = b.items[1].atom;
                    double ps = 0.0;
                    double um = 0.0;
                    if (parse_dru_time_ps(bv, ps)) {
                        if (bk == "min") c.min_ps = ps;
                        else if (bk == "opt") c.opt_ps = ps;
                        else if (bk == "max") c.max_ps = ps;
                    } else if (parse_dru_length_um(bv, um)) {
                        if (bk == "min") c.min_um = um;
                        else if (bk == "opt") c.opt_um = um;
                        else if (bk == "max") c.max_um = um;
                    } else if (warnings) {
                        warnings->push_back("rule '" + rule.name + "': unrecognized value '" + bv + "' in " + c.kind);
                    }
                }
            }
            rule.constraints.push_back(std::move(c));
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
    std::vector<std::string> warnings;

    // Interned layers (copper layers in stackup order 0..L-1)
    std::vector<std::string> layers;
    std::map<std::string, int> layer_map;
    std::uint64_t all_layers_mask = 0;
    std::uint64_t outer_layers_mask = 0;
    std::uint64_t inner_layers_mask = 0;

    // Interned nets (sorted deterministically by net name)
    std::vector<std::string> nets;
    std::map<std::string, int> net_map;
    std::vector<std::vector<std::string>> net_classes;
    std::vector<std::uint8_t> net_is_diff_pair;
    std::vector<std::string> net_pair_name;

    // Board design rules snapshot
    KiCadBoardRules board_rules;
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

    // Spatial rule areas & keepouts
    std::vector<CompiledRuleArea> areas;
    std::vector<Box> area_union_bbox_per_layer;

    // Exact-shape solder-mask openings
    std::vector<SolderMaskOpening> mask_openings;

    // Netless pads & mounting holes
    std::vector<NetlessPadObstacle> netless_obstacles;

    // Compiled .kicad_dru custom rules (sorted by priority DESC, source_order DESC)
    std::vector<CompiledRule> compiled_rules;
    std::vector<std::size_t> area_rule_indices;
    bool has_non_bbox_area_rule = false;  // true if any area rule can match outside its bbox (e.g. !insideArea or ||)
    std::vector<Box> active_area_rule_bbox_per_layer;

    // Pre-compiled O(1) lookup tables
    std::vector<ResolvedScalarRule> base_width_table;
    std::vector<ResolvedScalarRule> base_clearance_table;
    std::vector<ResolvedScalarRule> base_hole_clearance_table;
    std::vector<ResolvedScalarRule> base_hole_to_hole_table;

    // Routing policy controls (pre-compiled O(1))
    std::vector<double> layer_cost;
    std::vector<std::uint64_t> allowed_layers;
    std::vector<std::uint8_t> no_neckdown;

    // Symmetric O(1) pairwise keep-away table via compressed equivalence classes
    std::vector<int> keep_away_group;
    int num_keep_away_groups = 0;
    std::vector<KeepAwayQuery> keep_away_matrix;

    // Kelvin sense star-point rules (supports multiple Kelvin groups on one net!)
    std::vector<KelvinSenseRule> kelvin_rules;
    std::map<int, std::vector<std::size_t>> kelvin_by_net;

    // Escalation policy
    EscalationPolicy escalation;
    FabFloorSpec active_fab_floor;

    std::uint64_t match_layer_mask(std::string_view pattern) const {
        const std::string p = trim_ascii(pattern);
        if (p.empty() || p == "*" || p == "*.Cu" || p == "all") return all_layers_mask;
        const std::string pl = to_lower_ascii(p);
        if (pl == "outer" || pl == "outer_layers" || pl == "f&b.cu") return outer_layers_mask;
        if (pl == "inner" || pl == "inner_layers") return inner_layers_mask;
        std::uint64_t mask = 0;
        for (int i = 0; i < static_cast<int>(layers.size()); ++i) {
            if (glob_match(p, layers[static_cast<std::size_t>(i)])) {
                mask |= (std::uint64_t{1} << i);
            }
        }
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
                     bool& uses_area, bool& uses_b, std::vector<std::string>& out_errors)
            : impl_(impl),
              toks_(toks),
              rule_name_(rule_name),
              raw_cond_(raw_cond),
              uses_area_(uses_area),
              uses_b_(uses_b),
              errors_(out_errors) {}

        std::unique_ptr<CompiledExpr> compile() {
            if (peek().kind == DruToken::Kind::End) {
                auto n = std::make_unique<CompiledExpr>();
                n->op = CompiledExpr::Op::ConstTrue;
                return n;
            }
            for (const auto& t : toks_) {
                if (t.kind == DruToken::Kind::Invalid) {
                    report_error("invalid token '" + t.text + "'");
                    auto unk = std::make_unique<CompiledExpr>();
                    unk->op = CompiledExpr::Op::ConstUnknown;
                    return unk;
                }
            }
            auto root = parse_or();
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
        bool& uses_area_;
        bool& uses_b_;
        std::vector<std::string>& errors_;

        const DruToken& peek() const { return toks_[idx_]; }
        const DruToken& take() { return toks_[idx_++]; }

        void report_error(const std::string& detail) {
            errors_.push_back("rule '" + rule_name_ + "' condition \"" + raw_cond_ + "\": " + detail);
        }

        std::unique_ptr<CompiledExpr> parse_or() {
            auto left = parse_and();
            while (peek().kind == DruToken::Kind::Or) {
                take();
                auto right = parse_and();
                auto node = std::make_unique<CompiledExpr>();
                node->op = CompiledExpr::Op::Or;
                node->left = std::move(left);
                node->right = std::move(right);
                left = std::move(node);
            }
            return left;
        }

        std::unique_ptr<CompiledExpr> parse_and() {
            auto left = parse_unary();
            while (peek().kind == DruToken::Kind::And) {
                take();
                auto right = parse_unary();
                auto node = std::make_unique<CompiledExpr>();
                node->op = CompiledExpr::Op::And;
                node->left = std::move(left);
                node->right = std::move(right);
                left = std::move(node);
            }
            return left;
        }

        std::unique_ptr<CompiledExpr> parse_unary() {
            if (peek().kind == DruToken::Kind::Not) {
                take();
                auto node = std::make_unique<CompiledExpr>();
                node->op = CompiledExpr::Op::Not;
                node->left = parse_unary();
                return node;
            }
            if (peek().kind == DruToken::Kind::LParen) {
                take();
                auto v = parse_or();
                if (peek().kind == DruToken::Kind::RParen) {
                    take();
                } else {
                    report_error("missing closing ')'");
                }
                return v;
            }
            return parse_predicate();
        }

        std::unique_ptr<CompiledExpr> build_net_class_match(int side, const std::string& pat, bool negate) {
            if (side == 1) uses_b_ = true;
            auto node = std::make_unique<CompiledExpr>();
            node->op = CompiledExpr::Op::NetMaskMatch;
            node->side = side;
            node->negate = negate;
            node->pattern = pat;
            node->net_match.resize(impl_.nets.size(), 0);
            for (std::size_t i = 0; i < impl_.nets.size(); ++i) {
                node->net_match[i] = impl_.net_has_class(static_cast<int>(i), pat) ? 1 : 0;
            }
            node->match_netless = class_matches(pat, "Default");
            return node;
        }

        std::unique_ptr<CompiledExpr> build_net_name_match(int side, const std::string& pat, bool negate) {
            if (side == 1) uses_b_ = true;
            auto node = std::make_unique<CompiledExpr>();
            node->op = CompiledExpr::Op::NetMaskMatch;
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
            auto node = std::make_unique<CompiledExpr>();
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
            node->op = (side == 2) ? CompiledExpr::Op::PairSameDiffPair : CompiledExpr::Op::NetMaskMatch;
            return node;
        }

        std::unique_ptr<CompiledExpr> build_area_match(int side, bool is_intersects, const std::string& area_pat) {
            uses_area_ = true;
            if (side >= 1) uses_b_ = true;
            auto node = std::make_unique<CompiledExpr>();
            node->op = is_intersects ? CompiledExpr::Op::AreaIntersects : CompiledExpr::Op::AreaInside;
            node->side = side;
            node->pattern = area_pat;
            for (const auto& area : impl_.areas) {
                if (!area.name.empty() && glob_match(area_pat, area.name)) {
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
                    auto node = std::make_unique<CompiledExpr>();
                    node->op = CompiledExpr::Op::LayerMaskMatch;
                    node->side = side;
                    node->negate = negate;
                    node->layer_mask = impl_.match_layer_mask(lit);
                    return node;
                }
                case DruAttr::AType:
                case DruAttr::BType: {
                    auto node = std::make_unique<CompiledExpr>();
                    node->op = CompiledExpr::Op::TypeMatch;
                    node->side = side;
                    node->negate = negate;
                    node->pattern = lit;
                    return node;
                }
                case DruAttr::AFootprint:
                case DruAttr::BFootprint: {
                    auto node = std::make_unique<CompiledExpr>();
                    node->op = CompiledExpr::Op::FootprintMatch;
                    node->side = side;
                    node->negate = negate;
                    node->pattern = lit;
                    return node;
                }
                case DruAttr::None:
                    break;
            }
            report_error("unsupported attribute");
            auto unk = std::make_unique<CompiledExpr>();
            unk->op = CompiledExpr::Op::ConstUnknown;
            return unk;
        }

        std::unique_ptr<CompiledExpr> parse_predicate() {
            if (peek().kind != DruToken::Kind::Ident && peek().kind != DruToken::Kind::String) {
                report_error("expected identifier or string, got '" + peek().text + "'");
                auto unk = std::make_unique<CompiledExpr>();
                unk->op = CompiledExpr::Op::ConstUnknown;
                return unk;
            }
            DruToken lhs = take();

            if (lhs.kind == DruToken::Kind::Ident && peek().kind == DruToken::Kind::LParen) {
                take();  // '('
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
                if (method == "insidearea" || method == "withinarea") {
                    return build_area_match(side, false, arg0);
                }
                if (method == "intersectsarea") {
                    return build_area_match(side, true, arg0);
                }
                if (method == "indiffpair" || method == "iscoupleddiffpair") {
                    return build_diff_pair_match(side, arg0);
                }
                if (method == "hasnetclass") {
                    return build_net_class_match(side == 2 ? 0 : side, arg0, false);
                }
                if (method == "existsonlayer") {
                    if (side == 1) uses_b_ = true;
                    auto node = std::make_unique<CompiledExpr>();
                    node->op = CompiledExpr::Op::LayerMaskMatch;
                    node->side = (side == 2) ? 0 : side;
                    node->layer_mask = impl_.match_layer_mask(arg0);
                    return node;
                }
                report_error("unsupported function '" + lhs.text + "'");
                auto unk = std::make_unique<CompiledExpr>();
                unk->op = CompiledExpr::Op::ConstUnknown;
                return unk;
            }

            if (peek().kind == DruToken::Kind::Eq || peek().kind == DruToken::Kind::Neq) {
                const bool negate = (take().kind == DruToken::Kind::Neq);
                if (peek().kind != DruToken::Kind::String && peek().kind != DruToken::Kind::Ident) {
                    report_error("missing right-hand operand in comparison");
                    auto unk = std::make_unique<CompiledExpr>();
                    unk->op = CompiledExpr::Op::ConstUnknown;
                    return unk;
                }
                DruToken rhs = take();
                const DruAttr la = (lhs.kind == DruToken::Kind::Ident) ? parse_attr(lhs.text) : DruAttr::None;
                const DruAttr ra = (rhs.kind == DruToken::Kind::Ident) ? parse_attr(rhs.text) : DruAttr::None;
                if (la != DruAttr::None && ra != DruAttr::None) {
                    if (attr_is_b(la) || attr_is_b(ra)) uses_b_ = true;
                    auto node = std::make_unique<CompiledExpr>();
                    node->op = CompiledExpr::Op::AttrCompareAttr;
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
                if (lhs.kind == DruToken::Kind::Ident && lhs.text.find('.') != std::string::npos) {
                    report_error("unrecognized attribute '" + lhs.text + "'");
                    auto unk = std::make_unique<CompiledExpr>();
                    unk->op = CompiledExpr::Op::ConstUnknown;
                    return unk;
                }
                if (rhs.kind == DruToken::Kind::Ident && rhs.text.find('.') != std::string::npos) {
                    report_error("unrecognized attribute '" + rhs.text + "'");
                    auto unk = std::make_unique<CompiledExpr>();
                    unk->op = CompiledExpr::Op::ConstUnknown;
                    return unk;
                }
                const bool eq = (to_lower_ascii(lhs.text) == to_lower_ascii(rhs.text));
                auto node = std::make_unique<CompiledExpr>();
                node->op = (eq != negate) ? CompiledExpr::Op::ConstTrue : CompiledExpr::Op::ConstFalse;
                return node;
            }

            const std::string low = to_lower_ascii(lhs.text);
            auto node = std::make_unique<CompiledExpr>();
            if (low == "true" || low == "yes") {
                node->op = CompiledExpr::Op::ConstTrue;
            } else if (low == "false" || low == "no") {
                node->op = CompiledExpr::Op::ConstFalse;
            } else {
                report_error("unrecognized condition term '" + lhs.text + "'");
                node->op = CompiledExpr::Op::ConstUnknown;
            }
            return node;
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
        const auto& pt = (side == 1 && (env.point_b_um || env.segment_b_um)) ? env.point_b_um : env.point_a_um;
        const auto& seg = (side == 1 && (env.point_b_um || env.segment_b_um)) ? env.segment_b_um : env.segment_a_um;
        if (!pt && !seg) return Tri::Unknown;
        if (e.area_ids.empty()) return Tri::False;

        const std::uint64_t lmask = effective_side_layer_mask(side, env);
        const bool is_intersects = (e.op == CompiledExpr::Op::AreaIntersects);
        for (int aid : e.area_ids) {
            const auto& area = areas[static_cast<std::size_t>(aid)];
            if (lmask != 0 && !area.all_layers && (area.layer_mask & lmask) == 0) continue;
            if (seg) {
                if (is_intersects ? segment_intersects_polygon(seg->first, seg->second, area.outline_um, area.bbox_um)
                                  : segment_inside_polygon(seg->first, seg->second, area.outline_um, area.bbox_um)) {
                    return Tri::True;
                }
            } else if (pt) {
                if (point_in_or_on_polygon(*pt, area.outline_um, area.bbox_um)) {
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
                const Tri l = eval_expr(*e.left, env);
                if (l == Tri::False) return Tri::False;
                return tri_and(l, eval_expr(*e.right, env));
            }
            case CompiledExpr::Op::Or: {
                const Tri l = eval_expr(*e.left, env);
                if (l == Tri::True) return Tri::True;
                return tri_or(l, eval_expr(*e.right, env));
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
                    if (env.net_a < 0 || env.net_b < 0) return Tri::Unknown;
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
            case CompiledExpr::Op::AreaIntersects: {
                if (e.side == 2) {
                    return tri_and(eval_area_for_side(e, 0, env), eval_area_for_side(e, 1, env));
                }
                return eval_area_for_side(e, e.side, env);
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
                        const Box& bb) const {
        if (bb.empty()) return false;
        if (seg) return boxes_overlap(segment_bbox(seg->first, seg->second), bb);
        if (pt) return bb.inflated(kZeroGap).contains(*pt);
        return false;
    }

    bool rule_matches(const CompiledRule& r, const EvalEnv& env, bool allow_swapped_ab) const {
        if (!rule_layer_matches(r, env)) return false;
        if (r.requires_area_overlap) {
            const bool a_hits = geom_hits_bbox(env.point_a_um, env.segment_a_um, r.required_area_bbox);
            const bool b_hits = (env.point_b_um || env.segment_b_um)
                                    ? geom_hits_bbox(env.point_b_um, env.segment_b_um, r.required_area_bbox)
                                    : a_hits;
            if (!a_hits && !b_hits) return false;
        }
        if (eval_expr(*r.expr, env) == Tri::True) return true;
        if (allow_swapped_ab) {
            EvalEnv swapped = env;
            std::swap(swapped.net_a, swapped.net_b);
            std::swap(swapped.layer_a, swapped.layer_b);
            std::swap(swapped.layer_mask_a, swapped.layer_mask_b);
            std::swap(swapped.type_a, swapped.type_b);
            std::swap(swapped.fp_a, swapped.fp_b);
            std::swap(swapped.point_a_um, swapped.point_b_um);
            std::swap(swapped.segment_a_um, swapped.segment_b_um);
            if (eval_expr(*r.expr, swapped) == Tri::True) return true;
        }
        return false;
    }

    // -----------------------------------------------------------------------
    // Base (non-area) rule resolvers used to populate pre-compiled tables
    // -----------------------------------------------------------------------
    ResolvedScalarRule compute_base_width(int net_idx, int layer_idx) const {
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

        if (net_idx >= 0 && net_idx < static_cast<int>(net_classes.size())) {
            for (const auto& cname : net_classes[static_cast<std::size_t>(net_idx)]) {
                const auto* nc = find_net_class(cname);
                if (nc && nc->track_width_um && *nc->track_width_um > 0.0) {
                    out.opt_um = *nc->track_width_um;
                    out.effective_um = std::max(*nc->track_width_um, board_min);
                    out.source_kind = RuleSourceKind::NetClass;
                    out.source_name = "net_class:" + cname;
                    break;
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
            }
        }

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

    ResolvedScalarRule compute_base_single_clearance(int net_idx, int layer_idx) const {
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

        if (net_idx >= 0 && net_idx < static_cast<int>(net_classes.size())) {
            for (const auto& cname : net_classes[static_cast<std::size_t>(net_idx)]) {
                const auto* nc = find_net_class(cname);
                if (nc && nc->clearance_um && *nc->clearance_um > 0.0) {
                    out.min_um = std::max(*nc->clearance_um, board_min);
                    out.effective_um = *out.min_um;
                    out.source_kind = RuleSourceKind::NetClass;
                    out.source_name = "net_class:" + cname;
                    break;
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
            }
        }
        enforce_board_min_floor(out, board_min);
        return out;
    }

    ResolvedScalarRule compute_base_hole_clearance(int net_idx, int layer_idx) const {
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

    ResolvedScalarRule compute_base_hole_to_hole(int layer_idx) const {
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
        env.type_a = DruItemType::Hole;
        env.type_b = DruItemType::Hole;
        for (const auto& r : compiled_rules) {
            if (r.uses_area) continue;
            const DruConstraint* matched_c = nullptr;
            for (const auto& c : r.raw.constraints) {
                if (c.kind == "hole_to_hole") {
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

std::vector<Vec2> extract_zone_polygon_um(const KiCadSExpr& zone_node) {
    std::vector<Vec2> pts_out;
    const auto* poly = zone_node.find("polygon");
    if (!poly) return pts_out;
    const auto* pts = poly->find("pts");
    if (!pts) return pts_out;
    for (std::size_t k = 1; k < pts->size(); ++k) {
        const auto& pt = pts->items[k];
        if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
            pts_out.push_back({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0});
        }
    }
    return pts_out;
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

// Tessellate a 3-point KiCad arc (start, mid, end) into exact capsule chords (sagitta <= 1 um).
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
    const double max_step = (r > 1.0) ? (2.0 * std::acos(std::clamp(1.0 - 1.0 / r, -1.0, 1.0))) : 0.25;
    const int segs = std::clamp(static_cast<int>(std::ceil(std::abs(sweep) / std::max(0.02, max_step))), 4, 64);
    Vec2 prev = p0;
    for (int s = 1; s <= segs; ++s) {
        const double ang = a0 + sweep * (static_cast<double>(s) / static_cast<double>(segs));
        const Vec2 cur = (s == segs) ? p1 : Vec2{center.x + r * std::cos(ang), center.y + r * std::sin(ang)};
        out.push_back(Shape::capsule(prev, cur, half_sw));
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

Shape build_drill_shape(Vec2 pos_um, const ParsedPadDrill& dr) {
    const double hx = std::max(0.0, dr.size_um.x * 0.5);
    const double hy = std::max(0.0, dr.size_um.y * 0.5);
    if (!dr.is_oval || std::abs(hx - hy) <= kZeroGap) {
        return Shape::circle(pos_um, std::max(hx, hy));
    }
    const double r = std::min(hx, hy);
    const double half_span = std::max(hx, hy) - r;
    const Vec2 axis = (hx >= hy) ? Vec2{half_span, 0.0} : Vec2{0.0, half_span};
    const Vec2 d = kicad_rotate_point(axis, dr.rotation_deg);
    return Shape::capsule(pos_um - d, pos_um + d, r);
}

// Compute whether two copper shapes physically overlap OUTSIDE `star_shape`.
bool copper_shapes_overlap_outside_star(const Shape& a, const Shape& b,
                                        const Shape& star_shape, double tol_um) {
    if (dist_shape_shape(a, b) > tol_um) return false;

    auto pt_outside_star = [&](Vec2 p) -> bool {
        return dist_point_shape(p, star_shape) > tol_um;
    };

    // Circle vs Circle (two vias)
    if (a.kind == Shape::Kind::Circle && b.kind == Shape::Kind::Circle) {
        const Vec2 dv = b.a - a.a;
        const double d = norm(dv);
        const double rsum = a.r + b.r;
        Vec2 q = a.a;
        if (d > 1e-9 && rsum > 1e-9) {
            const double t = std::clamp(a.r / rsum, 0.0, 1.0);
            q = a.a + dv * t;
        }
        return pt_outside_star(q) || (d <= b.r && pt_outside_star(a.a)) || (d <= a.r && pt_outside_star(b.a));
    }

    // Capsule vs Circle (segment vs via)
    auto test_cap_vs_circle = [&](const Shape& cap, const Shape& circ) -> bool {
        const Vec2 ab = cap.b - cap.a;
        const double len2 = dot(ab, ab);
        const double rlim = cap.r + circ.r + tol_um;
        const double rsum = std::max(1e-9, cap.r + circ.r);
        // Sample centerline points (endpoints + projection + sub-samples) to catch any overlap outside star
        const double t_proj = (len2 > 1e-12) ? std::clamp(dot(circ.a - cap.a, ab) / len2, 0.0, 1.0) : 0.0;
        const std::array<double, 5> ts = {0.0, 1.0, t_proj, std::max(0.0, t_proj - 0.1), std::min(1.0, t_proj + 0.1)};
        for (double t : ts) {
            const Vec2 p = cap.a + ab * t;
            if (norm(p - circ.a) <= rlim) {
                const Vec2 q = p + (circ.a - p) * (cap.r / rsum);
                if (pt_outside_star(q) || pt_outside_star(p)) return true;
            }
        }
        return false;
    };
    if (a.kind == Shape::Kind::Capsule && b.kind == Shape::Kind::Circle) return test_cap_vs_circle(a, b);
    if (a.kind == Shape::Kind::Circle && b.kind == Shape::Kind::Capsule) return test_cap_vs_circle(b, a);

    // Capsule vs Capsule (two segments on the same layer)
    if (a.kind == Shape::Kind::Capsule && b.kind == Shape::Kind::Capsule) {
        const double rlim = a.r + b.r + tol_um;
        const double rsum = std::max(1e-9, a.r + b.r);
        const Vec2 da = a.b - a.a;
        const Vec2 db = b.b - b.a;
        const double da2 = dot(da, da);
        const double db2 = dot(db, db);

        // 1. Centerline intersection point
        const double denom = cross(da, db);
        if (std::abs(denom) > 1e-12) {
            const Vec2 ab0 = b.a - a.a;
            const double t = cross(ab0, db) / denom;
            const double u = cross(ab0, da) / denom;
            if (t >= -1e-9 && t <= 1.0 + 1e-9 && u >= -1e-9 && u <= 1.0 + 1e-9) {
                const Vec2 x = a.a + da * std::clamp(t, 0.0, 1.0);
                if (pt_outside_star(x)) return true;
            }
        }

        // 2. Sample points along capsule A and capsule B (including endpoints and fine exterior samples)
        //    to detect parallel or overlapping tracks anywhere outside `star_shape`.
        auto check_point_on_a = [&](Vec2 pa) -> bool {
            const double u = (db2 > 1e-12) ? std::clamp(dot(pa - b.a, db) / db2, 0.0, 1.0) : 0.0;
            const Vec2 pb = b.a + db * u;
            if (norm(pa - pb) > rlim) return false;
            const Vec2 q = pa + (pb - pa) * (a.r / rsum);
            return pt_outside_star(q);
        };
        auto check_point_on_b = [&](Vec2 pb) -> bool {
            const double t = (da2 > 1e-12) ? std::clamp(dot(pb - a.a, da) / da2, 0.0, 1.0) : 0.0;
            const Vec2 pa = a.a + da * t;
            if (norm(pa - pb) > rlim) return false;
            const Vec2 q = pb + (pa - pb) * (b.r / rsum);
            return pt_outside_star(q);
        };

        constexpr int kSamples = 16;
        for (int i = 0; i <= kSamples; ++i) {
            const double s = static_cast<double>(i) / static_cast<double>(kSamples);
            if (check_point_on_a(a.a + da * s)) return true;
            if (check_point_on_b(b.a + db * s)) return true;
        }
        return false;
    }

    return true;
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
    return compile(pcb, rules, cfg);
}

DruRuleEngine DruRuleEngine::compile(const KiCadPcb& pcb, const KiCadDesignRules& rules,
                                     const DruEngineConfig& config) {
    DruRuleEngine eng;
    Impl& d = *eng.impl_;

    d.board_rules = rules.board_rules;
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
        if (i == 0 || i + 1 == static_cast<int>(d.layers.size())) {
            d.outer_layers_mask |= bit;
        } else {
            d.inner_layers_mask |= bit;
        }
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
    //    pad/footprint local clearance overrides, oval pad drills, zones/keepouts (top-level AND
    //    footprint-nested), stroked/filled mask openings (poly/rect/circle/line/arc honoring
    //    allow_soldermask_bridges), and Kelvin sense groups from pcb.root.
    double mask_to_copper_clearance_um = std::max(config.solder_mask_to_copper_clearance_um,
                                                  config.default_mask_clearance_um);
    if (pcb.root.is_list) {
        if (const auto* setup = pcb.root.find("setup")) {
            if (const auto* smc = setup->find("solder_mask_to_copper_clearance"); smc && smc->size() >= 2) {
                double mm = 0.0;
                if (!smc->items[1].is_list && parse_number(smc->items[1].atom, mm)) {
                    mask_to_copper_clearance_um = std::max(mask_to_copper_clearance_um, std::max(0.0, mm * 1000.0));
                }
            }
        }
    }

    auto add_rule_area = [&](std::string name, std::string uuid, const std::vector<std::string>& layer_names,
                             std::vector<Vec2> outline, bool is_keepout, const KeepoutFlags& ko_flags,
                             const std::string& net_filter) {
        if (outline.size() < 3) return;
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
                    area.layer_mask |= d.match_layer_mask(ln);
                }
            }
        }
        if (!net_filter.empty()) {
            auto it = d.net_map.find(net_filter);
            if (it != d.net_map.end()) area.net_filter_idx = it->second;
        }
        for (const auto& pt : outline) area.bbox_um.add(pt);
        area.polygon_shape = Shape::polygon(outline);
        area.outline_um = std::move(outline);
        d.areas.push_back(std::move(area));
    };

    std::vector<KelvinGroupSpec> parsed_kelvin_groups;
    std::map<std::string, ParsedPadDrill> pad_drills_by_uuid;
    std::map<std::pair<std::string, std::string>, ParsedPadDrill> pad_drills_by_ref_pin;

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
                              extract_zone_polygon_um(item), is_ko, flags, "");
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
                    }
                }
                // Pad local clearances & exact oval/circular drills
                for (const auto* padn : item.find_all("pad")) {
                    if (padn->size() < 4) continue;
                    const std::string pad_num = padn->atom_at(1);
                    const std::string puuid = read_uuid(*padn);
                    if (const auto* clr = padn->find("clearance");
                        clr && clr->size() >= 2 && !clr->items[1].is_list) {
                        double mm = 0.0;
                        if (parse_number(clr->items[1].atom, mm) && mm > 0.0) {
                            const double um = mm * 1000.0;
                            if (!puuid.empty()) d.pad_clearance_by_uuid[puuid] = um;
                            if (!fp_ref.empty()) d.pad_clearance_by_ref_pin[{fp_ref, pad_num}] = um;
                        }
                    }
                    ParsedPadDrill dr = parse_pad_drill_node(padn);
                    if (dr.size_um.x > 0.0 || dr.size_um.y > 0.0) {
                        if (!puuid.empty()) pad_drills_by_uuid[puuid] = dr;
                        if (!fp_ref.empty()) pad_drills_by_ref_pin[{fp_ref, pad_num}] = dr;
                    }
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
                                  extract_zone_polygon_um(*zn), is_ko, flags, "");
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
                        const double eff_clr = std::max(0.0, mask_to_copper_clearance_um +
                                                             read_graphic_mask_margin_um(sub));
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
                const double eff_clr = std::max(0.0, mask_to_copper_clearance_um +
                                                     read_graphic_mask_margin_um(item));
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
            add_rule_area(z.name, z.uuid, z.layers, z.outline_um, z.is_keepout, flags, "");
        }
    }

    // Infer sole exposed net (`allowed_net_idx`) for native mask openings extracted from `pcb.root`
    // (mirrors KiCad's single-net aperture exemption in tools/kicad_roundtrip.py:1101-1104).
    if (!d.mask_openings.empty()) {
        struct LayerCopperRef {
            int net_idx = -1;
            Shape shape;
            Box bbox;
        };
        std::map<int, std::vector<LayerCopperRef>> face_copper;
        auto add_copper = [&](int layer_idx, int net_idx, Shape shp) {
            if (layer_idx < 0 || net_idx < 0) return;
            Box bb = shp.bbox();
            face_copper[layer_idx].push_back({net_idx, std::move(shp), bb});
        };
        const int fcu_idx = (d.layer_map.count("F.Cu") != 0) ? d.layer_map["F.Cu"] : -1;
        const int bcu_idx = (d.layer_map.count("B.Cu") != 0) ? d.layer_map["B.Cu"] : -1;
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.net_name.empty()) continue;
                auto nit = d.net_map.find(pad.net_name);
                if (nit == d.net_map.end()) continue;
                if (fcu_idx >= 0 && pad.on_layer("F.Cu")) add_copper(fcu_idx, nit->second, pad.copper_shape_world());
                if (bcu_idx >= 0 && pad.on_layer("B.Cu")) add_copper(bcu_idx, nit->second, pad.copper_shape_world());
            }
        }
        for (const auto& seg : pcb.segments) {
            if (seg.net_name.empty()) continue;
            auto nit = d.net_map.find(seg.net_name);
            auto lit = d.layer_map.find(seg.layer);
            if (nit == d.net_map.end() || lit == d.layer_map.end()) continue;
            if (lit->second == fcu_idx || lit->second == bcu_idx) {
                add_copper(lit->second, nit->second,
                           Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5));
            }
        }
        for (const auto& via : pcb.vias) {
            if (via.net_name.empty()) continue;
            auto nit = d.net_map.find(via.net_name);
            if (nit == d.net_map.end()) continue;
            if (fcu_idx >= 0 && via.spans_layer("F.Cu")) {
                add_copper(fcu_idx, nit->second, Shape::circle(via.position_um, via.size_um * 0.5));
            }
            if (bcu_idx >= 0 && via.spans_layer("B.Cu")) {
                add_copper(bcu_idx, nit->second, Shape::circle(via.position_um, via.size_um * 0.5));
            }
        }
        for (auto& mo : d.mask_openings) {
            if (mo.allowed_net_idx >= 0 || mo.copper_layer_idx < 0) continue;
            auto it = face_copper.find(mo.copper_layer_idx);
            if (it == face_copper.end()) continue;
            std::set<int> exposed;
            const Box mbb = mo.bbox_um.inflated(mo.mask_clearance_um + kZeroGap);
            for (const auto& cu : it->second) {
                if (!boxes_overlap(mbb, cu.bbox)) continue;
                if (dist_shape_shape(mo.shape, cu.shape) <= mo.mask_clearance_um + kZeroGap) {
                    exposed.insert(cu.net_idx);
                    if (exposed.size() > 1) break;
                }
            }
            if (exposed.size() == 1) {
                mo.allowed_net_idx = *exposed.begin();
                mo.allowed_net_name = d.nets[static_cast<std::size_t>(mo.allowed_net_idx)];
            }
        }
    }

    // Merge explicit extra rule areas, pad overrides, and mask openings from config.
    for (const auto& ra : config.extra_rule_areas) {
        add_rule_area(ra.name, ra.uuid, ra.layers, ra.outline_um, ra.is_keepout, ra.keepout, ra.net_filter);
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
        for (auto& r : parse_dru_rules(config.raw_dru_text, &d.warnings)) {
            r.source_order = next_order++;
            all_dru.push_back(std::move(r));
        }
    } else {
        for (auto& r : convert_kicad_dru_rules(rules.custom_rules, next_order)) {
            next_order = r.source_order + 1;
            all_dru.push_back(std::move(r));
        }
    }
    for (auto r : config.extra_rules) {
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
        CompiledRule cr;
        cr.layer_mask = d.match_layer_mask(r.layer_filter);
        const auto toks = tokenize_condition(r.condition);
        Impl::ExprCompiler compiler(d, toks, r.name, r.condition, cr.uses_area, cr.uses_b, d.errors);
        cr.expr = compiler.compile();
        if (cr.uses_area) {
            cr.requires_area_overlap = analyze_required_area_overlap(*cr.expr, d.areas, cr.required_area_bbox);
        }
        cr.raw = std::move(r);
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

    // 6. Populate pre-compiled base lookup tables (per net x layer).
    const std::size_t N = d.nets.size();
    const std::size_t L = d.layers.size();
    d.base_width_table.resize((N + 1) * (L + 1));
    d.base_clearance_table.resize((N + 1) * (L + 1));
    d.base_hole_clearance_table.resize((N + 1) * (L + 1));
    d.base_hole_to_hole_table.resize(L + 1);

    for (std::size_t l = 0; l <= L; ++l) {
        const int lid = (l < L) ? static_cast<int>(l) : -1;
        d.base_hole_to_hole_table[l] = d.compute_base_hole_to_hole(lid);
    }
    for (std::size_t n = 0; n <= N; ++n) {
        const int nid = (n < N) ? static_cast<int>(n) : -1;
        for (std::size_t l = 0; l <= L; ++l) {
            const int lid = (l < L) ? static_cast<int>(l) : -1;
            const std::size_t slot = n * (L + 1) + l;
            d.base_width_table[slot] = d.compute_base_width(nid, lid);
            d.base_clearance_table[slot] = d.compute_base_single_clearance(nid, lid);
            d.base_hole_clearance_table[slot] = d.compute_base_hole_clearance(nid, lid);
        }
    }

    // 7. Index netless pads & mounting holes from pcb.footprints (preserving oval/slotted drills!).
    const double board_hole_clr = d.base_hole_clearance_table[N * (L + 1) + L].effective_um;
    const double board_min_clr = d.base_clearance_table[N * (L + 1) + L].effective_um;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            const bool is_netless = (pad.net_id <= 0 && pad.net_name.empty());
            const bool is_npth = (pad.pad_type == "np_thru_hole");
            if (!is_netless && !is_npth) continue;

            NetlessPadObstacle obs;
            obs.footprint_ref = fp.reference;
            obs.pad_number = pad.pad_number;
            obs.uuid = pad.uuid;
            obs.pad_type = pad.pad_type;
            obs.position_um = pad.position_um;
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
            obs.has_copper = !is_npth && (pad.size_um.x > 0.0 || pad.size_um.y > 0.0);
            if (obs.has_copper) {
                obs.copper_shape = pad.copper_shape_world();
                obs.copper_bbox_um = obs.copper_shape.bbox();
                for (const auto& cl : pad.copper_layers) {
                    obs.layer_mask |= d.match_layer_mask(cl);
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
                                        ? std::max(board_hole_clr, d.fallback_mounting_hole_ring_um)
                                        : board_hole_clr;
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
        std::vector<std::vector<std::uint8_t>> sigs(N);
        auto selector_matches = [&](const KeepAwaySelector& sel, std::size_t ni) -> bool {
            return (sel.kind == KeepAwaySelector::Kind::Net)
                       ? glob_match(sel.pattern, d.nets[ni])
                       : d.net_has_class(static_cast<int>(ni), sel.pattern);
        };
        for (std::size_t i = 0; i < N; ++i) {
            sigs[i].resize(R, 0);
            for (std::size_t r = 0; r < R; ++r) {
                std::uint8_t bits = 0;
                if (selector_matches(config.keep_away_rules[r].group_a, i)) bits |= 1u;
                if (selector_matches(config.keep_away_rules[r].group_b, i)) bits |= 2u;
                sigs[i][r] = bits;
            }
        }
        std::map<std::vector<std::uint8_t>, int> sig_to_group;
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
        d.keep_away_matrix.assign(static_cast<std::size_t>(G) * static_cast<std::size_t>(G), KeepAwayQuery{});
        for (int ga = 0; ga < G; ++ga) {
            for (int gb = ga; gb < G; ++gb) {
                KeepAwayQuery q;
                for (std::size_t r = 0; r < R; ++r) {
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
                        if (rule.soft_cost_penalty > q.soft_cost_penalty ||
                            (rule.soft_cost_penalty == q.soft_cost_penalty &&
                             rule.soft_distance_um > q.soft_distance_um)) {
                            q.soft_distance_um = rule.soft_distance_um;
                            q.soft_cost_penalty = rule.soft_cost_penalty;
                            q.soft_rule_index = static_cast<int>(r);
                        }
                    }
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
        KelvinSenseRule kr_rule;
        kr_rule.group_name = kg.group_name;
        kr_rule.star_footprint_ref = star->footprint_ref;
        kr_rule.star_pad_number = star->pad_number;
        kr_rule.star_pad_uuid = star->uuid;
        kr_rule.net_name = star->net_name;
        auto nit = d.net_map.find(star->net_name);
        kr_rule.net_idx = (nit != d.net_map.end()) ? nit->second : -1;
        kr_rule.star_position_um = star->position_um;
        kr_rule.star_copper_shape = star->copper_shape_world();
        for (const auto& cl : star->copper_layers) {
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
    FabFloorSpec floor = fab_tier_preset(d.escalation.fab_tier);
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

    return eng;
}

// ---------------------------------------------------------------------------
// Accessors
// ---------------------------------------------------------------------------

bool DruRuleEngine::ok() const { return impl_->errors.empty(); }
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
    ResolvedScalarRule out = d.base_width_table[d.table_idx(q.net_idx, q.layer_idx)];

    // Fast path: only skip area-rule scan when no rule can match without an area overlap!
    const bool has_geom = q.point_um.has_value() || q.segment_um.has_value();
    if (!d.has_non_bbox_area_rule && q.item_type == DruItemType::Track) {
        if (d.area_rule_indices.empty() || !has_geom) return out;
        if (q.layer_idx >= 0 && q.layer_idx < static_cast<int>(d.layers.size())) {
            const Box& layer_bb = d.active_area_rule_bbox_per_layer[static_cast<std::size_t>(q.layer_idx)];
            if (!d.geom_hits_bbox(q.point_um, q.segment_um, layer_bb)) return out;
        }
    }

    EvalEnv env;
    env.net_a = q.net_idx;
    env.layer_a = q.layer_idx;
    env.layer_b = q.layer_idx;
    env.type_a = q.item_type;
    env.point_a_um = q.point_um;
    env.segment_a_um = q.segment_um;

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

ResolvedScalarRule DruRuleEngine::query_clearance(const ClearanceQuery& q) const {
    const Impl& d = *impl_;
    const double board_min = d.board_rules.min_clearance_um.value_or(0.0);

    // 1. Base clearance from pre-compiled O(1) table (BoardMinimum -> NetClass -> LayerConstraint).
    const ResolvedScalarRule base_a = d.base_clearance_table[d.table_idx(q.net_a, q.layer_idx)];
    const ResolvedScalarRule base_b = d.base_clearance_table[d.table_idx(q.net_b, q.layer_idx)];
    ResolvedScalarRule base = (base_b.effective_um > base_a.effective_um + kEpsUm) ? base_b : base_a;

    // 2. Pad / footprint local clearance overrides (highest precedence ahead of custom rules,
    //    while still enforcing board minimum and hard keep-away floors).
    std::optional<double> pad_ov_um;
    RuleSourceKind pad_ov_kind = RuleSourceKind::PadOverride;
    std::string pad_ov_name;
    auto check_pad_side = [&](const std::string& puuid, const std::string& fpref, DruItemType t) {
        if (puuid.empty() && fpref.empty() && t != DruItemType::Pad && t != DruItemType::PTH &&
            t != DruItemType::NPTH) {
            return;
        }
        if (auto ov = d.lookup_pad_override(puuid, fpref)) {
            if (!pad_ov_um || ov->first > *pad_ov_um + kEpsUm) {
                pad_ov_um = ov->first;
                pad_ov_kind = ov->second.first;
                pad_ov_name = ov->second.second;
            }
        }
    };
    check_pad_side(q.pad_uuid_a, q.footprint_ref_a, q.type_a);
    check_pad_side(q.pad_uuid_b, q.footprint_ref_b, q.type_b);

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
        //    testing BOTH (A, B) and (B, A) orientations for full symmetry!
        EvalEnv env;
        env.net_a = q.net_a;
        env.net_b = q.net_b;
        env.layer_a = q.layer_idx;
        env.layer_b = q.layer_idx;
        env.layer_mask_a = q.layer_mask_a;
        env.layer_mask_b = q.layer_mask_b;
        env.type_a = q.type_a;
        env.type_b = q.type_b;
        env.fp_a = q.footprint_ref_a;
        env.fp_b = q.footprint_ref_b;
        env.point_a_um = q.point_um;
        env.segment_a_um = q.segment_um;
        env.point_b_um = q.point_b_um;
        env.segment_b_um = q.segment_b_um;

        for (const auto& r : d.compiled_rules) {
            const DruConstraint* c_found = nullptr;
            for (const auto& c : r.raw.constraints) {
                if (c.kind == "clearance") {
                    c_found = &c;
                    break;
                }
            }
            if (!c_found) continue;
            if (!d.rule_matches(r, env, true)) continue;
            apply_scalar_bounds(res, *c_found, board_min, false, r.raw.name, r.raw.priority);
            break;
        }
        enforce_board_min_floor(res, board_min);
    }

    // 4. Enforce symmetric hard --keep-away minimum clearance between net groups.
    const KeepAwayQuery ka = query_keep_away(q.net_a, q.net_b);
    if (ka.hard_clearance_um > res.effective_um + kEpsUm) {
        res.effective_um = ka.hard_clearance_um;
        res.min_um = ka.hard_clearance_um;
        res.source_kind = RuleSourceKind::KeepAwayHard;
        res.source_name = "keep_away:" + std::to_string(ka.hard_rule_index);
    }

    return res;
}

ResolvedScalarRule DruRuleEngine::query_hole_clearance(int net_idx, int layer_idx,
                                                       std::optional<Vec2> pos,
                                                       DruItemType hole_type,
                                                       std::optional<Vec2> track_pos) const {
    const Impl& d = *impl_;
    const double board_min = d.board_rules.min_hole_clearance_um.value_or(0.0);
    ResolvedScalarRule out = d.base_hole_clearance_table[d.table_idx(net_idx, layer_idx)];
    if (!pos && !track_pos && hole_type == DruItemType::Hole && !d.has_non_bbox_area_rule) return out;

    EvalEnv env;
    env.net_a = net_idx;
    env.layer_a = layer_idx;
    env.layer_b = layer_idx;
    env.type_a = DruItemType::Track;
    env.type_b = hole_type;
    env.point_a_um = track_pos ? track_pos : pos;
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

ResolvedScalarRule DruRuleEngine::query_hole_to_hole(int layer_idx, std::optional<Vec2> pos_a,
                                                     std::optional<Vec2> pos_b) const {
    const Impl& d = *impl_;
    const double board_min = d.board_rules.min_hole_to_hole_um.value_or(0.0);
    const std::size_t col = (layer_idx >= 0 && layer_idx < static_cast<int>(d.layers.size()))
                                ? static_cast<std::size_t>(layer_idx)
                                : d.layers.size();
    ResolvedScalarRule out = d.base_hole_to_hole_table[col];
    if (!pos_a && !pos_b && !d.has_non_bbox_area_rule) return out;

    EvalEnv env;
    env.layer_a = layer_idx;
    env.layer_b = layer_idx;
    env.type_a = DruItemType::Hole;
    env.type_b = DruItemType::Hole;
    env.point_a_um = pos_a;
    env.point_b_um = pos_b;

    for (const auto& r : d.compiled_rules) {
        const DruConstraint* matched_c = nullptr;
        for (const auto& c : r.raw.constraints) {
            if (c.kind == "hole_to_hole") {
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

ViaRuleResolution DruRuleEngine::query_via_rules(int net_idx, int from_layer_idx, int to_layer_idx,
                                                 std::optional<Vec2> pos) const {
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
            if (nc->via_diameter_um && out.diameter.source_kind != RuleSourceKind::NetClass) {
                out.diameter.opt_um = *nc->via_diameter_um;
                out.diameter.effective_um = std::max(*nc->via_diameter_um, min_dia);
                out.diameter.source_kind = RuleSourceKind::NetClass;
                out.diameter.source_name = "net_class:" + cname;
            }
            if (nc->via_drill_um && out.drill.source_kind != RuleSourceKind::NetClass) {
                out.drill.opt_um = *nc->via_drill_um;
                out.drill.effective_um = std::max(*nc->via_drill_um, min_drl);
                out.drill.source_kind = RuleSourceKind::NetClass;
                out.drill.source_name = "net_class:" + cname;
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
            } else if (c.kind == "via_drill" && !drill_set) {
                apply_scalar_bounds(out.drill, c, min_drl, true, r.raw.name, r.raw.priority);
                drill_set = true;
            } else if (c.kind == "annular_width" && !ann_set) {
                apply_scalar_bounds(out.annular_width, c, min_ann, false, r.raw.name, r.raw.priority);
                ann_set = true;
            } else if (c.kind == "disallow") {
                for (const auto& item : c.disallowed_items) {
                    if (item == "via" || item == "all") {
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
    return out;
}

// ---------------------------------------------------------------------------
// Spatial rule-area, keepout & exact-shape solder-mask opening queries
// ---------------------------------------------------------------------------

std::size_t DruRuleEngine::rule_area_count() const { return impl_->areas.size(); }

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
        if (point_in_or_on_polygon(p, area.outline_um, area.bbox_um)) hits.push_back(area.id);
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
        if (segment_intersects_polygon(a, b, area.outline_um, area.bbox_um)) hits.push_back(area.id);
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
            point_in_or_on_polygon(p, area.outline_um, area.bbox_um)) {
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
            segment_inside_polygon(a, b, area.outline_um, area.bbox_um)) {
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
            segment_intersects_polygon(a, b, area.outline_um, area.bbox_um)) {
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
        if (lbit != 0 && !area.all_layers && (area.layer_mask & lbit) == 0) continue;
        if (area.net_filter_idx >= 0 && net_idx >= 0 && area.net_filter_idx != net_idx) continue;
        if (!boxes_overlap(qbb, area.bbox_um)) continue;
        const double dist = dist_segment_shape(a, b, area.polygon_shape);
        if (dist < req - kZeroGap || (req <= kZeroGap && dist <= kZeroGap)) {
            if (blocking_name) *blocking_name = area.name.empty() ? area.uuid : area.name;
            return true;
        }
    }
    return false;
}

bool DruRuleEngine::is_via_blocked_by_keepout(Vec2 pos, double via_radius_um, double clearance_um,
                                              std::uint64_t span_layer_mask, int net_idx,
                                              std::string* blocking_name) const {
    const Impl& d = *impl_;
    const double req = std::max(0.0, via_radius_um) + std::max(0.0, clearance_um);
    const std::uint64_t mask = (span_layer_mask != 0) ? span_layer_mask : d.all_layers_mask;
    for (const auto& area : d.areas) {
        if (!area.is_keepout || !area.keepout.disallow_vias) continue;
        if (!area.all_layers && (area.layer_mask & mask) == 0) continue;
        if (area.net_filter_idx >= 0 && net_idx >= 0 && area.net_filter_idx != net_idx) continue;
        if (!area.bbox_um.inflated(req).contains(pos)) continue;
        const double dist = dist_point_shape(pos, area.polygon_shape);
        if (dist < req - kZeroGap || (req <= kZeroGap && dist <= kZeroGap)) {
            if (blocking_name) *blocking_name = area.name.empty() ? area.uuid : area.name;
            return true;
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
    const Vec2 seg_mid = (a + b) * 0.5;

    for (const auto& obs : d.netless_obstacles) {
        if (obs.has_copper && (lbit == 0 || (obs.layer_mask & lbit) != 0)) {
            // Resolve full custom-rule clearance (including HV / area / pad-type rules!)
            // AND preserve local pad override & netless-pad clearance floor.
            ClearanceQuery cq;
            cq.net_a = net_idx;
            cq.net_b = -1;
            cq.layer_idx = layer_idx;
            cq.type_a = DruItemType::Track;
            cq.type_b = (obs.pad_type == "thru_hole") ? DruItemType::PTH : DruItemType::Pad;
            cq.segment_um = std::make_pair(a, b);
            cq.point_b_um = obs.position_um;
            cq.footprint_ref_b = obs.footprint_ref;
            // Query custom/net rules without letting obs's local override mask a wider HV rule!
            const double custom_clr = query_clearance(cq).effective_um;
            cq.pad_uuid_b = obs.uuid;
            const double pad_clr = query_clearance(cq).effective_um;
            const double req = std::max({obs.copper_clearance_um, custom_clr, pad_clr});

            if (boxes_overlap(segment_bbox(a, b).inflated(hw + req + kEpsUm), obs.copper_bbox_um)) {
                const double gap = dist_segment_shape(a, b, obs.copper_shape) - hw;
                if (gap < res.min_gap_um) res.min_gap_um = gap;
                if (gap < req - kZeroGap) {
                    res.clear = false;
                    res.required_um = req;
                    res.obstacle_label = "netless_pad:" + obs.footprint_ref + "." + obs.pad_number;
                    return res;
                }
            }
        }
        if (obs.drill_um > 0.0) {
            const DruItemType htype = (obs.pad_type == "np_thru_hole") ? DruItemType::NPTH : DruItemType::PTH;
            const double dyn_hole_clr =
                query_hole_clearance(net_idx, layer_idx, obs.position_um, htype, seg_mid).effective_um;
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

HoleClearanceCheck DruRuleEngine::check_hole_to_hole_spacing(Vec2 hole_a, double drill_a_um,
                                                             Vec2 hole_b, double drill_b_um,
                                                             int layer_idx) const {
    HoleClearanceCheck res;
    const double req = query_hole_to_hole(layer_idx, hole_a, hole_b).effective_um;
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
    const Impl& d = *impl_;
    if (net_a < 0 || net_b < 0 || net_a == net_b || d.num_keep_away_groups == 0) return {};
    if (net_a >= static_cast<int>(d.keep_away_group.size()) ||
        net_b >= static_cast<int>(d.keep_away_group.size())) {
        return {};
    }
    const int ga = d.keep_away_group[static_cast<std::size_t>(net_a)];
    const int gb = d.keep_away_group[static_cast<std::size_t>(net_b)];
    if (ga < 0 || gb < 0) return {};
    return d.keep_away_matrix[static_cast<std::size_t>(ga) * static_cast<std::size_t>(d.num_keep_away_groups) +
                              static_cast<std::size_t>(gb)];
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
        const double dist = dist_point_shape(join_pos_um, rule.star_copper_shape);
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

    std::vector<const KiCadPad*> sense_pads;
    std::vector<const KiCadPad*> power_pads;
    std::set<std::pair<std::string, std::string>> sense_set(rule.sense_ref_pads.begin(),
                                                            rule.sense_ref_pads.end());
    for (const auto* p : pcb.pads_on_net(rule.net_name)) {
        if (p == star_pad || (p->footprint_ref == star_pad->footprint_ref &&
                              p->pad_number == star_pad->pad_number)) {
            continue;
        }
        if (sense_set.count({p->footprint_ref, p->pad_number}) != 0) sense_pads.push_back(p);
        else power_pads.push_back(p);
    }

    // Build copper-shape graph: each segment (capsule with real width) and each via (circle with
    // real diameter) is a vertex. Edges represent physical copper overlap OUTSIDE the star pad!
    struct CopperElem {
        Shape shape;
        Box bbox;
        std::vector<std::string> layers;
        bool touches_star = false;
    };
    std::vector<CopperElem> elems;
    elems.reserve(segs.size() + vias.size());

    auto shares_layer = [](const std::vector<std::string>& a, const std::vector<std::string>& b) -> bool {
        for (const auto& la : a) {
            for (const auto& lb : b) {
                if (la == lb) return true;
            }
        }
        return false;
    };

    for (const auto* s : segs) {
        CopperElem ce;
        ce.shape = Shape::capsule(s->start_um, s->end_um, std::max(0.0, s->width_um * 0.5));
        ce.bbox = ce.shape.bbox();
        ce.layers = {s->layer};
        ce.touches_star = star_pad->on_layer(s->layer) &&
                          dist_shape_shape(ce.shape, rule.star_copper_shape) <= kTolUm;
        elems.push_back(std::move(ce));
    }
    for (const auto* v : vias) {
        CopperElem ce;
        ce.shape = Shape::circle(v->position_um, std::max(0.0, v->size_um * 0.5));
        ce.bbox = ce.shape.bbox();
        ce.layers = v->span_layers;
        for (const auto& l : ce.layers) {
            if (star_pad->on_layer(l) && dist_shape_shape(ce.shape, rule.star_copper_shape) <= kTolUm) {
                ce.touches_star = true;
                break;
            }
        }
        elems.push_back(std::move(ce));
    }

    const std::size_t M = elems.size();
    std::vector<std::vector<std::size_t>> adj_outside_star(M);
    for (std::size_t i = 0; i < M; ++i) {
        for (std::size_t j = i + 1; j < M; ++j) {
            if (!shares_layer(elems[i].layers, elems[j].layers)) continue;
            if (!boxes_overlap(elems[i].bbox.inflated(kTolUm), elems[j].bbox)) continue;
            if (copper_shapes_overlap_outside_star(elems[i].shape, elems[j].shape,
                                                   rule.star_copper_shape, kTolUm)) {
                adj_outside_star[i].push_back(j);
                adj_outside_star[j].push_back(i);
            }
        }
    }

    auto pad_touching_elems = [&](const KiCadPad* p) -> std::vector<std::size_t> {
        std::vector<std::size_t> out;
        const Shape pshp = p->copper_shape_world();
        const Box pbb = pshp.bbox().inflated(kTolUm);
        for (std::size_t i = 0; i < M; ++i) {
            if (!boxes_overlap(pbb, elems[i].bbox)) continue;
            bool layer_ok = false;
            for (const auto& l : elems[i].layers) {
                if (p->on_layer(l)) {
                    layer_ok = true;
                    break;
                }
            }
            if (!layer_ok) continue;
            if (dist_shape_shape(elems[i].shape, pshp) <= kTolUm) out.push_back(i);
        }
        return out;
    };

    std::set<std::size_t> power_elem_set;
    for (const auto* pp : power_pads) {
        for (std::size_t idx : pad_touching_elems(pp)) power_elem_set.insert(idx);
    }

    for (const auto* sp : sense_pads) {
        const auto sp_elems = pad_touching_elems(sp);
        if (sp_elems.empty()) {
            audit.valid = false;
            audit.violations.push_back("sense pad " + sp->footprint_ref + "." + sp->pad_number +
                                       " has no routed copper");
            continue;
        }
        std::vector<std::uint8_t> vis(M, 0);
        std::queue<std::size_t> q;
        bool reached_power_outside_star = false;
        bool reached_star = false;
        for (std::size_t s : sp_elems) {
            if (!vis[s]) {
                vis[s] = 1;
                q.push(s);
            }
        }
        while (!q.empty()) {
            const std::size_t u = q.front();
            q.pop();
            if (elems[u].touches_star) reached_star = true;
            if (power_elem_set.count(u) != 0) reached_power_outside_star = true;
            for (std::size_t v : adj_outside_star[u]) {
                if (!vis[v]) {
                    vis[v] = 1;
                    q.push(v);
                }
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

EscalationDisclosureEntry DruRuleEngine::evaluate_escalation(const EscalationRequest& req) const {
    const Impl& d = *impl_;
    EscalationDisclosureEntry entry;
    entry.net_name = req.net_name;
    const int nid = net_index(req.net_name);
    entry.net_classes = (nid >= 0) ? net_classes_for(nid) : std::vector<std::string>{"Default"};
    entry.neckdown_protected = is_neckdown_forbidden(nid);

    ResolvedScalarRule base_w =
        query_track_width({nid, req.layer_idx, DruItemType::Track, req.point_um, req.segment_um});
    ClearanceQuery cq;
    cq.net_a = nid;
    cq.net_b = -1;
    cq.layer_idx = req.layer_idx;
    cq.point_um = req.point_um;
    cq.segment_um = req.segment_um;
    ResolvedScalarRule base_c = query_clearance(cq);
    ViaRuleResolution base_v = query_via_rules(nid, req.layer_idx, req.layer_idx, req.point_um);

    // When location is omitted, enforce a conservative upper bound across any area-scoped rule
    // that could apply to this net/layer so strict mode cannot accept an under-sized track!
    if (!req.point_um && !req.segment_um && !d.area_rule_indices.empty()) {
        for (std::size_t ridx : d.area_rule_indices) {
            const auto& r = d.compiled_rules[ridx];
            if (req.layer_idx >= 0 && req.layer_idx < static_cast<int>(d.layers.size()) &&
                (r.layer_mask & (std::uint64_t{1} << req.layer_idx)) == 0) {
                continue;
            }
            for (const auto& area : d.areas) {
                if (area.outline_um.empty()) continue;
                Vec2 sample = area.outline_um[0];
                if (area.outline_um.size() >= 3) {
                    Vec2 c{0.0, 0.0};
                    for (const auto& p : area.outline_um) c = c + p;
                    c = c * (1.0 / static_cast<double>(area.outline_um.size()));
                    if (point_in_or_on_polygon(c, area.outline_um, area.bbox_um)) sample = c;
                }
                const auto aw = query_track_width({nid, req.layer_idx, DruItemType::Track, sample, {}});
                if (aw.effective_um > base_w.effective_um + kEpsUm) base_w = aw;
                ClearanceQuery acq = cq;
                acq.point_um = sample;
                const auto ac = query_clearance(acq);
                if (ac.effective_um > base_c.effective_um + kEpsUm) base_c = ac;
                const auto av = query_via_rules(nid, req.layer_idx, req.layer_idx, sample);
                if (av.diameter.effective_um > base_v.diameter.effective_um + kEpsUm) base_v.diameter = av.diameter;
                if (av.drill.effective_um > base_v.drill.effective_um + kEpsUm) base_v.drill = av.drill;
                if (av.annular_width.effective_um > base_v.annular_width.effective_um + kEpsUm) {
                    base_v.annular_width = av.annular_width;
                }
            }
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

    // Validate via diameter/drill pair against active annular-width requirement whenever a via
    // dimension is requested!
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
        return true;
    };

    if (d.escalation.mode == EscalationMode::StrictSizes) {
        if (!any_narrowing && !req.needs_fine_grid && !req.needs_neckdown) {
            if (via_requested && !check_via_annular(req_vd, req_vdr)) return entry;
            entry.accepted = true;
            entry.step_applied = EscalationStep::None;
            entry.reason = "meets active strict rules";
        } else if (!any_narrowing && req.needs_fine_grid && !req.needs_neckdown) {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
            entry.reason = "refused: strict-sizes mode requires explicit opt-in for escalation steps";
        } else {
            entry.accepted = false;
            entry.step_applied = EscalationStep::None;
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
        entry.accepted = true;
        entry.step_applied = EscalationStep::LocalFineGrid;
        entry.reason = "accepted local fine-grid retry without narrowing copper rules";
        return entry;
    }

    if (!any_narrowing && !req.needs_neckdown) {
        if (via_requested && !check_via_annular(req_vd, req_vdr)) return entry;
        entry.accepted = true;
        entry.step_applied = EscalationStep::None;
        entry.reason = "meets active strict rules";
        return entry;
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
        const double nd_floor = std::max(d.escalation.neckdown_width_um, ff.min_track_width_um);
        if (nd_floor <= kEpsUm) {
            entry.accepted = false;
            entry.reason = "refused: no positive neck-down or fab-tier width floor configured";
            return entry;
        }
        const double target_w = req.requested_width_um.value_or(std::min(entry.original_width_um, nd_floor));
        if (target_w < nd_floor - kEpsUm) {
            entry.accepted = false;
            entry.reason = "refused: requested neck-down width " + format_clean_double(target_w, 1) +
                           " um is below floor " + format_clean_double(nd_floor, 1) + " um";
            return entry;
        }
        entry.accepted = true;
        entry.step_applied = EscalationStep::TaperedNeckDown;
        entry.effective_width_um = target_w;
        entry.reason = "disclosed tapered neck-down from " +
                       format_clean_double(entry.original_width_um, 1) + " um to " +
                       format_clean_double(target_w, 1) + " um";
        return entry;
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
    if ((narrows_vd || narrows_vdr || via_requested) && !check_via_annular(req_vd, req_vdr)) {
        return entry;
    }

    entry.accepted = true;
    entry.step_applied = EscalationStep::FabFloorStepDown;
    entry.effective_width_um = req_w;
    entry.effective_clearance_um = req_c;
    entry.effective_via_diameter_um = req_vd;
    entry.effective_via_drill_um = req_vdr;
    entry.reason = std::string("disclosed fab-floor step-down under tier '") +
                   fab_tier_name(d.escalation.fab_tier) + "'";
    return entry;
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
    hash_u64(h, d.layers.size());
    for (const auto& l : d.layers) hash_str(h, l);
    hash_u64(h, d.nets.size());
    for (const auto& n : d.nets) hash_str(h, n);
    hash_u64(h, d.areas.size());
    for (const auto& a : d.areas) {
        hash_str(h, a.name);
        hash_u64(h, a.layer_mask);
        hash_u64(h, a.is_keepout ? 1ULL : 0ULL);
        hash_u64(h, a.outline_um.size());
        for (const auto& p : a.outline_um) {
            hash_double(h, p.x);
            hash_double(h, p.y);
        }
    }
    hash_u64(h, d.compiled_rules.size());
    for (const auto& r : d.compiled_rules) {
        hash_str(h, r.raw.name);
        hash_u64(h, static_cast<std::uint64_t>(r.raw.priority));
        hash_u64(h, r.layer_mask);
    }
    for (const auto& w : d.base_width_table) hash_double(h, w.effective_um);
    for (const auto& c : d.base_clearance_table) hash_double(h, c.effective_um);
    for (const auto& hc : d.base_hole_clearance_table) hash_double(h, hc.effective_um);
    for (const auto& lc : d.layer_cost) hash_double(h, lc);
    for (const auto& am : d.allowed_layers) hash_u64(h, am);
    hash_u64(h, d.mask_openings.size());
    hash_u64(h, d.netless_obstacles.size());
    hash_u64(h, d.kelvin_rules.size());
    return h;
}

}  // namespace kr
