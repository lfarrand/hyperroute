// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/placer.hpp"
#include "kr/legalize_runs.hpp"
#include "kr/layout_checks.hpp"
#include "kr/floorplan_check.hpp"
#include "kr/placement_crossing_cost.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/board.hpp"
#include "apple_vector.hpp"
#include "name_hint.hpp"
#include "kr/bus_guidance.hpp"

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kCoordEps = 1e-6;
constexpr int kMaxJsonDepth = 64;

bool is_finite_vec(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

bool is_finite_box(const Box& b) {
    return std::isfinite(b.x0) && std::isfinite(b.y0) && std::isfinite(b.x1) && std::isfinite(b.y1);
}

// Explicit deterministic PRNG (SplitMix64) so multi-seed perturbations are bit-identical
// across platforms and standard libraries (never std::uniform_real_distribution).
struct SplitMix64 {
    std::uint64_t state = 0;

    explicit SplitMix64(std::uint64_t s) : state(s) {}

    std::uint64_t next_u64() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    // Uniform in [-1.0, 1.0).
    double next_signed_unit() {
        const double u = static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
        return 2.0 * u - 1.0;
    }
};

double normalize_angle_deg(double deg) {
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (std::abs(a - 360.0) < 1e-9 || std::abs(a) < 1e-9) a = 0.0;
    return a;
}

Vec2 rotate_exact_or_trig(Vec2 p, double deg) {
    const double a = normalize_angle_deg(deg);
    if (std::abs(a - 0.0) < 1e-9) return p;
    if (std::abs(a - 90.0) < 1e-9) return {-p.y, p.x};
    if (std::abs(a - 180.0) < 1e-9) return {-p.x, -p.y};
    if (std::abs(a - 270.0) < 1e-9) return {p.y, -p.x};
    const double rad = a * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c - p.y * s, p.x * s + p.y * c};
}

Vec2 transform_local_point(const PlacerPart& part, Vec2 local_p) {
    Vec2 p = local_p;
    if (part.side == PlacerSide::Back) p.x = -p.x;
    p = rotate_exact_or_trig(p, part.angle_deg);
    return {p.x + part.pos_um.x, p.y + part.pos_um.y};
}

Box transform_local_box(const PlacerPart& part, const Box& local_box) {
    Box out;
    const Vec2 corners[4] = {
        {local_box.x0, local_box.y0},
        {local_box.x1, local_box.y0},
        {local_box.x1, local_box.y1},
        {local_box.x0, local_box.y1},
    };
    for (const Vec2& c : corners) {
        out.add(transform_local_point(part, c));
    }
    return out;
}

double polygon_signed_area(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double area2 = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % n];
        area2 += a.x * b.y - b.x * a.y;
    }
    return 0.5 * area2;
}

Box polygon_bbox(const std::vector<Vec2>& poly) {
    Box b;
    for (const Vec2& p : poly) b.add(p);
    return b;
}

std::vector<Vec2> box_to_polygon(const Box& b) {
    return {{b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}};
}

std::vector<Vec2> keepout_polygon(const PlacerKeepout& ko) {
    if (ko.polygon_um.size() >= 3) return ko.polygon_um;
    return box_to_polygon(ko.box_um);
}

bool point_inside_or_on_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    return point_in_polygon(p, poly) || dist_point_polyline_closed(p, poly) <= kCoordEps;
}

bool pad_inside_polygon(Vec2 center, double radius, const std::vector<Vec2>& poly) {
    if (!point_in_polygon(center, poly)) return false;
    const double d = dist_point_polyline_closed(center, poly);
    return d >= radius - kCoordEps;
}

bool pad_hits_polygon(Vec2 center, double radius, const std::vector<Vec2>& poly) {
    if (point_in_polygon(center, poly)) return true;
    const double d = dist_point_polyline_closed(center, poly);
    return d < radius - kCoordEps;
}

bool box_inside_polygon(const Box& b, const std::vector<Vec2>& poly, double margin) {
    if (poly.size() < 3 || b.empty()) return false;
    const double w = b.x1 - b.x0;
    const double h = b.y1 - b.y0;
    const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
    if (!point_in_polygon(center, poly)) return false;

    const Vec2 corners[4] = {{b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}};
    for (const Vec2& c : corners) {
        if (margin > kCoordEps) {
            if (!point_in_polygon(c, poly)) return false;
            if (dist_point_polyline_closed(c, poly) < margin - kCoordEps) return false;
        } else {
            if (!point_inside_or_on_polygon(c, poly)) return false;
        }
    }

    // Shrink slightly to check strict interior crossing without false positives on flush edges.
    const double ex = std::min(1e-3, 0.05 * w);
    const double ey = std::min(1e-3, 0.05 * h);
    const Box inner{b.x0 + ex, b.y0 + ey, b.x1 - ex, b.y1 - ey};
    const Vec2 ic[4] = {
        {inner.x0, inner.y0}, {inner.x1, inner.y0}, {inner.x1, inner.y1}, {inner.x0, inner.y1}};
    for (const Vec2& c : ic) {
        if (!point_in_polygon(c, poly)) return false;
    }

    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % n];
        if (p0.x > inner.x0 && p0.x < inner.x1 && p0.y > inner.y0 && p0.y < inner.y1) {
            return false;
        }
        for (int e = 0; e < 4; ++e) {
            const Vec2& a = ic[e];
            const Vec2& d = ic[(e + 1) % 4];
            if (segments_intersect(a, d, p0, p1)) return false;
            if (margin > kCoordEps) {
                const Vec2& oa = corners[e];
                const Vec2& od = corners[(e + 1) % 4];
                if (dist_segment_segment(oa, od, p0, p1) < margin - kCoordEps) return false;
            }
        }
    }
    return true;
}

bool box_intersects_polygon(const Box& b, const std::vector<Vec2>& poly) {
    if (poly.size() < 3 || b.empty()) return false;
    const Box pb = polygon_bbox(poly);
    if (b.x1 <= pb.x0 + kCoordEps || b.x0 >= pb.x1 - kCoordEps ||
        b.y1 <= pb.y0 + kCoordEps || b.y0 >= pb.y1 - kCoordEps) {
        return false;
    }

    const double w = b.x1 - b.x0;
    const double h = b.y1 - b.y0;
    const double ex = std::min(1e-3, 0.05 * w);
    const double ey = std::min(1e-3, 0.05 * h);
    const Box inner{b.x0 + ex, b.y0 + ey, b.x1 - ex, b.y1 - ey};
    const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
    if (point_in_polygon(center, poly)) return true;

    const Vec2 ic[4] = {
        {inner.x0, inner.y0}, {inner.x1, inner.y0}, {inner.x1, inner.y1}, {inner.x0, inner.y1}};
    for (const Vec2& c : ic) {
        if (point_in_polygon(c, poly)) return true;
    }

    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % n];
        if (p0.x > inner.x0 && p0.x < inner.x1 && p0.y > inner.y0 && p0.y < inner.y1) {
            return true;
        }
        for (int e = 0; e < 4; ++e) {
            if (segments_intersect(ic[e], ic[(e + 1) % 4], p0, p1)) return true;
        }
    }
    return false;
}

double box_box_distance(const Box& a, const Box& b) {
    const double dx = std::max(0.0, std::max(a.x0 - b.x1, b.x0 - a.x1));
    const double dy = std::max(0.0, std::max(a.y0 - b.y1, b.y0 - a.y1));
    return std::sqrt(dx * dx + dy * dy);
}

bool boxes_strictly_overlap(const Box& a, const Box& b) {
    const double ox = std::min(a.x1, b.x1) - std::max(a.x0, b.x0);
    const double oy = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
    return ox > kCoordEps && oy > kCoordEps;
}

bool boxes_violate_margin(const Box& a, const Box& b, double margin) {
    if (margin < 0.0) return false;  // A board rule permits an overlap.
    if (boxes_strictly_overlap(a, b)) return true;
    if (margin > kCoordEps) {
        return box_box_distance(a, b) < margin - kCoordEps;
    }
    return false;
}

bool box_inside_box(const Box& inner, const Box& outer) {
    return inner.x0 >= outer.x0 - kCoordEps && inner.x1 <= outer.x1 + kCoordEps &&
           inner.y0 >= outer.y0 - kCoordEps && inner.y1 <= outer.y1 + kCoordEps;
}

bool part_has_through_hole(const PlacerPart& part) {
    for (const auto& pin : part.pins) {
        if (pin.through_hole) return true;
    }
    return false;
}

bool parts_share_side(const PlacerPart& a, const PlacerPart& b) {
    if (a.side == b.side) return true;
    return part_has_through_hole(a) || part_has_through_hole(b);
}

// True if the box is nearer to the polygon than a board rule permits.
bool box_near_polygon(const Box& b, const std::vector<Vec2>& poly, double rule_um) {
    return rule_um > 0.0 && dist_shape_shape(Shape::polygon(box_to_polygon(b)), Shape::polygon(poly)) <
                                rule_um - kCoordEps;
}

std::string gap_text(double um) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(3) << um / 1000.0 << " mm";
    return os.str();
}

// Name the board rule if it is larger than the option.
std::string pair_gap_source(const PlacerBoard& board, const PlacerPart& a, const PlacerPart& b,
                            const PlacerOptions& options) {
    if (board.rules && placer_pair_gap_um(board, a, b, options) > options.courtyard_margin_um) {
        const int rule = board.rules->pair_rule(a.rule_class, b.rule_class, a.side == PlacerSide::Back);
        return "rule '" + board.rules->rules()[static_cast<std::size_t>(rule)].name + "'";
    }
    return options.courtyard_margin_source;
}

// A courtyard or a pad in a cutout of the keepout does not hit it.
bool box_hits_keepout(const Box& b, const PlacerKeepout& ko, const std::vector<Vec2>& poly) {
    return box_intersects_polygon(b, poly) &&
           std::none_of(ko.cutouts_um.begin(), ko.cutouts_um.end(),
                        [&](const auto& ring) { return box_inside_polygon(b, ring, 0.0); });
}

bool pad_hits_keepout(Vec2 center, double radius, const PlacerKeepout& ko, const std::vector<Vec2>& poly) {
    return pad_hits_polygon(center, radius, poly) &&
           std::none_of(ko.cutouts_um.begin(), ko.cutouts_um.end(),
                        [&](const auto& ring) { return pad_inside_polygon(center, radius, ring); });
}

bool keepout_applies_to_part(const PlacerKeepout& ko, const PlacerPart& part) {
    if (ko.kind == PlacerKeepoutKind::Cutout) return true;
    if (ko.side == PlacerSidePreference::Any) return true;
    if (part_has_through_hole(part)) return true;
    if (ko.side == PlacerSidePreference::Front) return part.side == PlacerSide::Front;
    return part.side == PlacerSide::Back;
}

std::vector<int> effective_allowed_rotations(const PlacerPart& part) {
    if (part.allowed_rotations_deg.empty()) {
        return {0, 90, 180, 270};
    }
    std::vector<int> rots;
    for (int r : part.allowed_rotations_deg) {
        const int nr = static_cast<int>(std::llround(normalize_angle_deg(static_cast<double>(r))));
        if (nr == 0 || nr == 90 || nr == 180 || nr == 270) {
            if (std::find(rots.begin(), rots.end(), nr) == rots.end()) {
                rots.push_back(nr);
            }
        }
    }
    std::sort(rots.begin(), rots.end());
    if (rots.empty()) rots.push_back(0);
    return rots;
}

std::vector<PlacerSide> effective_allowed_sides(const PlacerPart& part,
                                                const PlacerOptions& options) {
    if (options.allow_side_flip && part.allow_side_flip) {
        if (part.side == PlacerSide::Front) {
            return {PlacerSide::Front, PlacerSide::Back};
        }
        return {PlacerSide::Back, PlacerSide::Front};
    }
    return {part.side};
}

bool part_side_matches_pref(PlacerSide side, PlacerSidePreference pref) {
    if (pref == PlacerSidePreference::Front) return side == PlacerSide::Front;
    if (pref == PlacerSidePreference::Back) return side == PlacerSide::Back;
    return true;
}

bool point_in_region_poly(Vec2 p, const std::vector<Vec2>& poly,
                          const std::vector<std::vector<Vec2>>& cutouts) {
    if (poly.size() < 3) return false;
    if (!point_inside_or_on_polygon(p, poly)) return false;
    for (const auto& cut : cutouts) {
        if (cut.size() >= 3 && point_in_polygon(p, cut)) return false;
    }
    return true;
}

bool box_in_region_poly(const Box& b, const std::vector<Vec2>& poly,
                        const std::vector<std::vector<Vec2>>& cutouts) {
    if (!box_inside_polygon(b, poly, 0.0)) return false;
    for (const auto& cut : cutouts) {
        if (cut.size() >= 3 && box_intersects_polygon(b, cut)) return false;
    }
    return true;
}

bool box_hits_region_poly(const Box& b, const std::vector<Vec2>& poly,
                          const std::vector<std::vector<Vec2>>& cutouts) {
    if (!box_intersects_polygon(b, poly)) return false;
    for (const auto& cut : cutouts) {
        if (cut.size() >= 3 && box_inside_polygon(b, cut, 0.0)) return false;
    }
    return true;
}

double region_poly_area(const std::vector<Vec2>& poly,
                        const std::vector<std::vector<Vec2>>& cutouts) {
    if (poly.size() < 3) return 0.0;
    double area = std::abs(polygon_signed_area(poly));
    for (const auto& cut : cutouts) {
        if (cut.size() >= 3) area -= std::abs(polygon_signed_area(cut));
    }
    return std::max(0.0, area);
}

Vec2 closest_point_on_polyline(Vec2 p, const std::vector<Vec2>& poly) {
    if (poly.empty()) return p;
    Vec2 best = poly.front();
    double best_d2 = std::numeric_limits<double>::infinity();
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = poly[i];
        const Vec2 b = poly[(i + 1) % n];
        const Vec2 ab = b - a;
        const double l2 = ab.x * ab.x + ab.y * ab.y;
        const double t = (l2 > kCoordEps * kCoordEps)
                             ? std::clamp(((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / l2, 0.0, 1.0)
                             : 0.0;
        const Vec2 q{a.x + t * ab.x, a.y + t * ab.y};
        const double d2 = (p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = q;
        }
    }
    return best;
}

Vec2 closest_point_on_region_poly(Vec2 p, const std::vector<Vec2>& poly,
                                  const std::vector<std::vector<Vec2>>& cutouts) {
    if (poly.size() < 3) return p;
    if (!point_inside_or_on_polygon(p, poly)) return closest_point_on_polyline(p, poly);
    for (const auto& cut : cutouts) {
        if (cut.size() >= 3 && point_in_polygon(p, cut)) return closest_point_on_polyline(p, cut);
    }
    return p;
}

Vec2 region_poly_interior_point(const std::vector<Vec2>& poly,
                                const std::vector<std::vector<Vec2>>& cutouts) {
    const Box bb = polygon_bbox(poly);
    const Vec2 center{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
    if (point_in_region_poly(center, poly, cutouts)) return center;
    Vec2 best = center;
    double best_clear = -1.0;
    constexpr int kGrid = 17;
    for (int iy = 1; iy < kGrid; ++iy) {
        const double y = bb.y0 + (bb.y1 - bb.y0) * (static_cast<double>(iy) / kGrid);
        for (int ix = 1; ix < kGrid; ++ix) {
            const double x = bb.x0 + (bb.x1 - bb.x0) * (static_cast<double>(ix) / kGrid);
            const Vec2 cand{x, y};
            if (!point_in_region_poly(cand, poly, cutouts)) continue;
            double clear = dist_point_polyline_closed(cand, poly);
            for (const auto& cut : cutouts) {
                if (cut.size() >= 3) clear = std::min(clear, dist_point_polyline_closed(cand, cut));
            }
            if (clear > best_clear) {
                best_clear = clear;
                best = cand;
            }
        }
    }
    if (best_clear >= 0.0) return best;
    return poly.empty() ? center : poly.front();
}

Vec2 board_outline_interior_point(const std::vector<Vec2>& poly,
                                  const std::vector<std::vector<Vec2>>& cutouts) {
    const Box bb = polygon_bbox(poly);
    const Vec2 center{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
    if (point_in_region_poly(center, poly, cutouts)) {
        double clear = dist_point_polyline_closed(center, poly);
        for (const auto& cut : cutouts) {
            if (cut.size() >= 3) clear = std::min(clear, dist_point_polyline_closed(center, cut));
        }
        if (clear > kCoordEps) return center;
    }
    Vec2 best = center;
    double best_clear = -1.0;
    constexpr int kGrid = 17;
    for (int iy = 1; iy < kGrid; ++iy) {
        const double y = bb.y0 + (bb.y1 - bb.y0) * (static_cast<double>(iy) / kGrid);
        for (int ix = 1; ix < kGrid; ++ix) {
            const double x = bb.x0 + (bb.x1 - bb.x0) * (static_cast<double>(ix) / kGrid);
            const Vec2 cand{x, y};
            if (!point_in_region_poly(cand, poly, cutouts)) continue;
            double clear = dist_point_polyline_closed(cand, poly);
            for (const auto& cut : cutouts) {
                if (cut.size() >= 3) clear = std::min(clear, dist_point_polyline_closed(cand, cut));
            }
            if (clear > best_clear) {
                best_clear = clear;
                best = cand;
            }
        }
    }
    if (best_clear > kCoordEps) return best;
    return poly.empty() ? center : poly.front();
}

double region_box_overhang_um(const Box& b, const std::vector<Vec2>& poly,
                              const std::vector<std::vector<Vec2>>& cutouts) {
    if (poly.size() < 3 || b.empty()) return 0.0;
    const Vec2 pts[5] = {
        {0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)},
        {b.x0, b.y0},
        {b.x1, b.y0},
        {b.x1, b.y1},
        {b.x0, b.y1},
    };
    double worst = 0.0;
    for (const Vec2& pt : pts) {
        if (!point_in_region_poly(pt, poly, cutouts)) {
            worst = std::max(worst, norm(pt - closest_point_on_region_poly(pt, poly, cutouts)));
        }
    }
    return worst;
}

bool rule_area_sheet_matches(std::string_view area_sheet, std::string_view part_sheet) {
    if (area_sheet.empty()) return false;
    auto norm_s = [](std::string_view s) {
        std::string out(s);
        if (out.empty()) return std::string("/");
        if (out.back() != '/') out.push_back('/');
        return out;
    };
    const std::string area = norm_s(area_sheet);
    const std::string part = norm_s(part_sheet);
    if (area == "/") return part.starts_with('/');
    return part == area || part.starts_with(area);
}

double snap_to_grid(double v, double grid) {
    if (grid > kCoordEps) {
        return std::round(v / grid) * grid;
    }
    return std::round(v);
}

// --- Strict RFC 8259 JSON parser (zero std::pair<std::string, Self>) ---

struct JsonVal {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    bool is_int = false;
    std::int64_t int_val = 0;
    std::string str_val;
    std::vector<JsonVal> arr_val;
    std::vector<std::string> obj_keys;
    std::vector<JsonVal> obj_vals;

    const JsonVal* find(std::string_view key) const {
        if (type != Type::Object) return nullptr;
        for (std::size_t i = 0; i < obj_keys.size(); ++i) {
            if (obj_keys[i] == key) return &obj_vals[i];
        }
        return nullptr;
    }
};

class StrictJsonParser {
public:
    explicit StrictJsonParser(std::string_view input) : s_(input) {}

    bool parse(JsonVal& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, 0, err)) return false;
        skip_ws();
        if (pos_ != s_.size()) {
            err = "unexpected trailing characters at byte " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    std::string_view s_;
    std::size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size()) {
            const char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    static bool is_hex(char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }

    static unsigned hex_val(char c) {
        if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
        if (c >= 'a' && c <= 'f') return 10u + static_cast<unsigned>(c - 'a');
        return 10u + static_cast<unsigned>(c - 'A');
    }

    static void append_utf8(std::string& out, std::uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool parse_hex4(std::uint32_t& out, std::string& err) {
        if (pos_ + 4 > s_.size()) {
            err = "truncated \\uXXXX escape";
            return false;
        }
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            if (!is_hex(c)) {
                err = "invalid hex digit in \\uXXXX escape";
                return false;
            }
            v = (v << 4) | hex_val(c);
        }
        out = v;
        return true;
    }

    bool parse_string(std::string& out, std::string& err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            err = "expected '\"'";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const unsigned char uc = static_cast<unsigned char>(s_[pos_++]);
            if (uc == '"') return true;
            if (uc < 0x20u) {
                err = "unescaped control character in JSON string";
                return false;
            }
            if (uc != '\\') {
                out.push_back(static_cast<char>(uc));
                continue;
            }
            if (pos_ >= s_.size()) {
                err = "unterminated escape sequence";
                return false;
            }
            const char esc = s_[pos_++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!parse_hex4(cp, err)) return false;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') {
                            err = "unpaired high surrogate in JSON string";
                            return false;
                        }
                        pos_ += 2;
                        std::uint32_t low = 0;
                        if (!parse_hex4(low, err)) return false;
                        if (low < 0xDC00u || low > 0xDFFFu) {
                            err = "invalid low surrogate in JSON string";
                            return false;
                        }
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        err = "unexpected low surrogate in JSON string";
                        return false;
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    err = std::string("invalid escape sequence \\") + esc;
                    return false;
            }
        }
        err = "unterminated JSON string";
        return false;
    }

    bool parse_number(JsonVal& out, std::string& err) {
        const std::size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) {
            err = "invalid JSON number";
            return false;
        }
        if (s_[pos_] == '0') {
            ++pos_;
            if (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
                err = "leading zero in JSON number";
                return false;
            }
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            err = "invalid JSON number";
            return false;
        }
        bool has_frac_or_exp = false;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            has_frac_or_exp = true;
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                err = "missing digits after decimal point";
                return false;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            has_frac_or_exp = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                err = "missing exponent digits in JSON number";
                return false;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }

        const std::string token(s_.substr(start, pos_ - start));
        char* end_ptr = nullptr;
        const double dv = std::strtod(token.c_str(), &end_ptr);
        if (end_ptr != token.c_str() + token.size() || !std::isfinite(dv)) {
            err = "JSON number out of finite double range";
            return false;
        }
        out.type = JsonVal::Type::Number;
        out.num_val = dv;
        out.is_int = false;
        if (!has_frac_or_exp) {
            char* iend = nullptr;
            const long long iv = std::strtoll(token.c_str(), &iend, 10);
            if (iend == token.c_str() + token.size()) {
                out.is_int = true;
                out.int_val = static_cast<std::int64_t>(iv);
            }
        }
        return true;
    }

    bool parse_value(JsonVal& out, int depth, std::string& err) {
        if (depth > kMaxJsonDepth) {
            err = "JSON nesting depth exceeded";
            return false;
        }
        skip_ws();
        if (pos_ >= s_.size()) {
            err = "unexpected end of JSON input";
            return false;
        }
        const char c = s_[pos_];
        if (c == '{') return parse_object(out, depth + 1, err);
        if (c == '[') return parse_array(out, depth + 1, err);
        if (c == '"') {
            out.type = JsonVal::Type::String;
            return parse_string(out.str_val, err);
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(out, err);
        if (s_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out.type = JsonVal::Type::Bool;
            out.bool_val = true;
            return true;
        }
        if (s_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out.type = JsonVal::Type::Bool;
            out.bool_val = false;
            return true;
        }
        if (s_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out.type = JsonVal::Type::Null;
            return true;
        }
        err = "unexpected token at byte " + std::to_string(pos_);
        return false;
    }

    bool parse_array(JsonVal& out, int depth, std::string& err) {
        ++pos_;  // '['
        out.type = JsonVal::Type::Array;
        out.arr_val.clear();
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            JsonVal elem;
            if (!parse_value(elem, depth, err)) return false;
            out.arr_val.push_back(std::move(elem));
            skip_ws();
            if (pos_ >= s_.size()) {
                err = "unterminated JSON array";
                return false;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (s_[pos_] != ',') {
                err = "expected ',' or ']' in JSON array";
                return false;
            }
            ++pos_;
        }
    }

    bool parse_object(JsonVal& out, int depth, std::string& err) {
        ++pos_;  // '{'
        out.type = JsonVal::Type::Object;
        out.obj_keys.clear();
        out.obj_vals.clear();
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key, err)) return false;
            for (const auto& existing : out.obj_keys) {
                if (existing == key) {
                    err = "duplicate JSON key '" + key + "'";
                    return false;
                }
            }
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                err = "expected ':' after key '" + key + "'";
                return false;
            }
            ++pos_;
            JsonVal val;
            if (!parse_value(val, depth, err)) return false;
            out.obj_keys.push_back(std::move(key));
            out.obj_vals.push_back(std::move(val));
            skip_ws();
            if (pos_ >= s_.size()) {
                err = "unterminated JSON object";
                return false;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (s_[pos_] != ',') {
                err = "expected ',' or '}' in JSON object";
                return false;
            }
            ++pos_;
        }
    }
};

bool check_allowed_keys(const JsonVal& obj, const std::vector<std::string_view>& allowed,
                        std::string_view context, std::string& err) {
    for (const auto& key : obj.obj_keys) {
        bool ok = false;
        for (const auto& a : allowed) {
            if (key == a) {
                ok = true;
                break;
            }
        }
        if (!ok) {
            detail::NameHint hint(key);
            for (const auto name : allowed) hint.consider(name);
            err = "unknown key '" + detail::single_line(key) + "' in " + std::string(context) + hint.text();
            return false;
        }
    }
    return true;
}

bool parse_string_list(const JsonVal& v, std::string_view field, std::vector<std::string>& out,
                       std::string& err) {
    if (v.type != JsonVal::Type::Array) {
        err = "field '" + std::string(field) + "' must be an array of strings";
        return false;
    }
    out.clear();
    for (const auto& elem : v.arr_val) {
        if (elem.type != JsonVal::Type::String || elem.str_val.empty()) {
            err = "field '" + std::string(field) + "' entries must be non-empty strings";
            return false;
        }
        out.push_back(elem.str_val);
    }
    return true;
}

bool parse_floorplan_box(const JsonVal& obj, std::string_view field, FloorplanBox& out,
                         std::string& err) {
    if (obj.type != JsonVal::Type::Object) {
        err = "field '" + std::string(field) + "' must be an object {x0, y0, x1, y1}";
        return false;
    }
    if (!check_allowed_keys(obj, {"x0", "y0", "x1", "y1"}, field, err)) return false;
    auto read_num = [&](std::string_view k, double& dst) -> bool {
        const JsonVal* p = obj.find(k);
        if (!p || p->type != JsonVal::Type::Number || !std::isfinite(p->num_val)) {
            err = "field '" + std::string(field) + "." + std::string(k) +
                  "' must be a finite number";
            return false;
        }
        dst = p->num_val;
        return true;
    };
    if (!read_num("x0", out.x0_um) || !read_num("y0", out.y0_um) ||
        !read_num("x1", out.x1_um) || !read_num("y1", out.y1_um)) {
        return false;
    }
    if (!(out.x1_um > out.x0_um) || !(out.y1_um > out.y0_um)) {
        err = "box '" + std::string(field) + "' must have x1 > x0 and y1 > y0";
        return false;
    }
    return true;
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
                if (c < 0x20u) {
                    static const char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0xFu]);
                    out.push_back(kHex[c & 0xFu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

void write_json_double(std::ostringstream& os, double v) {
    if (!std::isfinite(v)) {
        os << "0.0";
        return;
    }
    if (std::abs(v) < 1e-12) v = 0.0;
    os << std::fixed << std::setprecision(3) << v;
}

// --- Internal canonical problem representation ---

struct CanonicalNet {
    std::string name;
    double weight = 1.0;
    double min_clearance_um = 0.0;
    struct PinRef {
        int part_idx = 0;  // index in canonical part order
        int pin_idx = 0;   // index in part.pins
    };
    std::vector<PinRef> pins;
};

struct CanonicalBlock {
    int spec_idx = 0;
    std::vector<int> members;  // canonical part indices, sorted ascending
    std::vector<std::uint8_t> is_member;
};

// Edge indices increase by a quarter turn in the placer's Y-up frame.
constexpr std::array<std::string_view, 4> kEdges{"right", "top", "left", "bottom"};

constexpr std::array<std::string_view, 4> kMechanicalEdges{"east", "north", "west", "south"};

bool connector_rotation_allowed(const PlacerPart& part, double angle) {
    if (part.allowed_rotations_deg.empty()) return true;
    const double turn = normalize_angle_deg(angle);
    return std::fmod(turn, 90.0) == 0.0 &&
           std::any_of(part.allowed_rotations_deg.begin(), part.allowed_rotations_deg.end(),
                       [turn](int r) { return normalize_angle_deg(r) == turn; });
}

struct ConnectorRule {
    ConnectorPlacement report;
    PlacerSide side;
    bool horizontal = false;
    double normal_position = 0.0;
    // The normal position follows the real outline, not the board bounds.
    bool follows_outline = false;
    // The pose follows a curved (arc/circle) outline edge using its exact outward normal.
    bool follows_arc = false;
    // Optional cardinal sector (0=right, 1=top, 2=left, 3=bottom) when an edge was stated.
    std::optional<int> arc_edge_sector;
    // Rules to try, in order, when no slot obeys this rule.
    std::vector<ConnectorRule> fallbacks;
};

Box connector_copper(const PlacerPart& part) {
    if (!part.local_copper_um.empty()) return part.local_copper_um;
    Box copper;
    for (const auto& pin : part.pins) {
        const Vec2 r{pin.pad_radius_um, pin.pad_radius_um};
        copper.add(pin.local_pos_um - r);
        copper.add(pin.local_pos_um + r);
    }
    return copper;
}

// Compare opposite extensions beyond the pad field. A long, centred header
// has no mating direction. Ignore ties and sub-micrometre drawing noise.
int mating_face(const Box& body, const Box& copper) {
    const double dx = std::max(0.0, body.x1 - copper.x1) - std::max(0.0, copper.x0 - body.x0);
    const double dy = std::max(0.0, body.y1 - copper.y1) - std::max(0.0, copper.y0 - body.y0);
    if (std::abs(std::abs(dx) - std::abs(dy)) < 1.0) return -1;
    if (std::abs(dx) > std::abs(dy)) return dx > 0 ? 0 : 2;
    return dy > 0 ? 1 : 3;
}

using ConnectorRules = std::map<std::size_t, ConnectorRule>;

// One decoupling rule with its parts and pads. All indices are in the board order.
struct DecouplingTerm {
    int rule = 0;
    int cap = 0;
    int ic = 0;
    double weight = 0.0;
    double limit_um = 0.0;
    double escape_um = 0.0;
    std::vector<int> cap_supply, cap_ground, ic_supply;
    std::vector<int> ic_ground;  // nearest to the supply pin first
};

struct DecouplingDistance {
    double supply = std::numeric_limits<double>::infinity();
    double ground = std::numeric_limits<double>::infinity();
    Vec2 pull{0.0, 0.0};  // from the pin to the supply pad
};

// Skip a rule if the board does not have its parts or pads.
std::vector<DecouplingTerm> resolve_decoupling(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                               const PlacerIdentityTable& ids) {
    std::vector<DecouplingTerm> terms;
    if (floorplan.decoupling.rules.empty()) return terms;
    for (std::size_t r = 0; r < floorplan.decoupling.rules.size(); ++r) {
        const DecouplingRule& rule = floorplan.decoupling.rules[r];
        const PartMatch cap = resolve_part_selector(ids, rule.cap_ref);
        const PartMatch ic = resolve_part_selector(ids, rule.ic_ref);
        if (cap.kind != PartMatchKind::Unique || ic.kind != PartMatchKind::Unique) continue;
        DecouplingTerm term;
        term.rule = static_cast<int>(r);
        term.cap = static_cast<int>(cap.index);
        term.ic = static_cast<int>(ic.index);
        term.weight = rule.weight;
        term.limit_um = rule.limit_um;
        term.escape_um = rule.escape_um;
        const auto& cap_pins = board.parts[static_cast<std::size_t>(term.cap)].pins;
        for (std::size_t p = 0; p < cap_pins.size(); ++p) {
            if (cap_pins[p].net_name == rule.supply_net &&
                (rule.part_pin.empty() || cap_pins[p].name == rule.part_pin)) term.cap_supply.push_back(static_cast<int>(p));
            if (!rule.ground_net.empty() && cap_pins[p].net_name == rule.ground_net) term.cap_ground.push_back(static_cast<int>(p));
        }
        const auto& ic_pins = board.parts[static_cast<std::size_t>(term.ic)].pins;
        for (std::size_t p = 0; p < ic_pins.size(); ++p) {
            if (ic_pins[p].name == rule.pin && ic_pins[p].net_name == rule.supply_net) {
                term.ic_supply.push_back(static_cast<int>(p));
            }
            if (!rule.ground_net.empty() && ic_pins[p].net_name == rule.ground_net) term.ic_ground.push_back(static_cast<int>(p));
        }
        if (term.cap_supply.empty() || term.ic_supply.empty()) continue;
        const auto from_pin = [&](int g) {
            const PlacerPin& ground = ic_pins[static_cast<std::size_t>(g)];
            double best = std::numeric_limits<double>::infinity();
            for (int s : term.ic_supply) {
                best = std::min(best, norm(ground.local_pos_um - ic_pins[static_cast<std::size_t>(s)].local_pos_um));
            }
            return std::tuple(std::round(best), ground.local_pos_um.y, ground.local_pos_um.x);
        };
        std::sort(term.ic_ground.begin(), term.ic_ground.end(),
                  [&](int a, int b) { return from_pin(a) < from_pin(b); });
        // A large package can have hundreds of ground pads. Only the pads near the pin matter.
        constexpr std::size_t kMaxGroundPads = 8;
        if (term.ic_ground.size() > kMaxGroundPads) term.ic_ground.resize(kMaxGroundPads);
        terms.push_back(std::move(term));
    }
    return terms;
}

DecouplingDistance decoupling_distance(const PlacerBoard& board, const DecouplingTerm& term) {
    const PlacerPart& cap = board.parts[static_cast<std::size_t>(term.cap)];
    const PlacerPart& ic = board.parts[static_cast<std::size_t>(term.ic)];
    DecouplingDistance out;
    for (int c : term.cap_supply) {
        const Vec2 pad = placer_part_pin_world(cap, cap.pins[static_cast<std::size_t>(c)]);
        for (int s : term.ic_supply) {
            const Vec2 d = pad - placer_part_pin_world(ic, ic.pins[static_cast<std::size_t>(s)]);
            if (norm(d) < out.supply) {
                out.supply = norm(d);
                out.pull = d;
            }
        }
    }
    for (int c : term.cap_ground) {
        const Vec2 pad = placer_part_pin_world(cap, cap.pins[static_cast<std::size_t>(c)]);
        for (int g : term.ic_ground) {
            out.ground = std::min(
                out.ground, norm(pad - placer_part_pin_world(ic, ic.pins[static_cast<std::size_t>(g)])));
        }
    }
    return out;
}

// The weight has the same unit as a net weight, so 1 is the cost of 1 um of wirelength.
double decoupling_cost(const PlacerBoard& board, const DecouplingTerm& term) {
    if (term.weight <= 0.0) return 0.0;
    const DecouplingDistance d = decoupling_distance(board, term);
    double cost = d.supply + 2.0 * std::max(0.0, d.supply - term.limit_um);
    if (std::isfinite(d.ground)) cost += 0.5 * d.ground;
    const PlacerPart& cap = board.parts[static_cast<std::size_t>(term.cap)];
    const PlacerPart& ic = board.parts[static_cast<std::size_t>(term.ic)];
    if (term.escape_um > 0.0 && cap.side == ic.side) {
        // Keep the vias of a fine-pitch part free. This cost is larger than the gain in distance.
        const double gap = box_box_distance(placer_part_courtyard_world(cap),
                                            transform_local_box(ic, connector_copper(ic)));
        cost += 4.0 * std::max(0.0, term.escape_um - gap);
    }
    return term.weight * cost;
}

// One target of a datasheet layout with the indices of this board, in the board order.
struct LayoutTerm {
    struct Pull {
        int pad = 0;
        int anchor = 0;
        std::vector<int> anchor_pads;
    };
    int target = 0;  // index in FloorplanSpec::layout.targets
    int part = 0;
    int ic = 0;
    std::vector<Pull> pulls;
};

// A distance rule can move either end. The pad indices refer to the anchor.
struct PartAttachment {
    std::size_t other;
    bool reverse;
    double limit_um;
    std::vector<std::size_t> pads;  // empty for the origin of the anchor
};

struct PartBounds {
    std::vector<Vec2> points;
    std::vector<std::pair<std::string, double>> edges;
    std::vector<PartAttachment> attachments;
};

struct CanonicalProblem {
    PlacerIdentityTable ids;
    ConnectorRules connectors;
    std::set<std::size_t> fixed_connectors;
    FloorplanSpec connector_constraints;
    std::map<std::size_t, std::size_t> constraint_parts;  // orig part index -> canon index
    std::vector<int> canon_to_orig;
    std::vector<int> orig_to_canon;
    std::vector<std::uint8_t> movable;
    std::vector<std::uint8_t> static_unconnected;
    std::vector<std::uint8_t> stayed_fiducial;
    std::vector<std::uint8_t> local_fiducial;
    std::vector<CanonicalNet> nets;
    std::vector<std::vector<int>> part_nets;
    std::vector<CanonicalBlock> blocks;
    std::vector<std::vector<int>> part_blocks;
    std::map<int, PartBounds> part_bounds;  // canonical index
    std::map<std::string, int> block_name_to_idx;
    Box outline_bbox;
    Vec2 outline_centroid{0.0, 0.0};
    Vec2 outline_interior{0.0, 0.0};
    double board_span = 1000.0;
    std::map<std::string, double> clearance;
    double collision_margin = 0.0;
    std::vector<DecouplingTerm> decoupling;
    std::vector<std::vector<std::size_t>> part_decoupling;

    // The rule that pulls this part, or null.
    const DecouplingTerm* pull_of(int ci) const {
        if (part_decoupling.empty()) return nullptr;
        const auto& indices = part_decoupling[static_cast<std::size_t>(ci)];
        return indices.empty() ? nullptr : &decoupling[indices.front()];
    }

    // A crystal or a protection array can have more than one pin rule.
    double pin_cost(const PlacerBoard& board, int ci) const {
        double cost = 0.0;
        for (auto k : part_decoupling[static_cast<std::size_t>(ci)]) cost += decoupling_cost(board, decoupling[k]);
        return cost;
    }

    std::vector<LayoutTerm> layout;
    std::vector<int> part_layout;   // the index in `layout` for a movable part, or -1; empty without a plan
    std::vector<int> layout_order;  // the order of the ICs and their parts from 1, or 0; empty without a plan

    const LayoutTerm* layout_of(int ci) const {
        if (part_layout.empty()) return nullptr;
        const int k = part_layout[static_cast<std::size_t>(ci)];
        return k < 0 ? nullptr : &layout[static_cast<std::size_t>(k)];
    }
    bool in_layout(int ci) const { return !layout_order.empty() && layout_order[static_cast<std::size_t>(ci)] > 0; }
};

void resolve_part_bounds(CanonicalProblem& cp, const PlacerBoard& board, const FloorplanSpec& spec) {
    for (const auto& rule : spec.part_rules) {
        const auto subject = resolve_part_selector(cp.ids, rule.ref);
        if (subject.kind != PartMatchKind::Unique) continue;
        const int ci = cp.orig_to_canon[subject.index];
        if (rule.fixed_point_um) cp.part_bounds[ci].points.push_back(*rule.fixed_point_um);
        if (!rule.board_edge.empty())
            cp.part_bounds[ci].edges.emplace_back(rule.board_edge, rule.edge_margin_mm * 1000.0);
        if (rule.attach_to_part.empty() || rule.max_distance_mm <= 0.0) continue;
        const auto anchor = resolve_part_selector(cp.ids, rule.attach_to_part);
        if (anchor.kind != PartMatchKind::Unique || anchor.index == subject.index) continue;
        const int cj = cp.orig_to_canon[anchor.index];
        std::vector<std::size_t> pads;
        if (!rule.attach_to_pin.empty()) {
            const auto matches = [&](const std::string& name) {
                return std::equal(name.begin(), name.end(), rule.attach_to_pin.begin(), rule.attach_to_pin.end(),
                                  [](unsigned char a, unsigned char b) { return std::toupper(a) == std::toupper(b); });
            };
            const auto& pins = board.parts[anchor.index].pins;
            for (std::size_t i = 0; i < pins.size(); ++i)
                if (matches(pins[i].name) || matches(pins[i].net_name)) pads.push_back(i);
            if (pads.empty()) continue;
        }
        const double limit = rule.max_distance_mm * 1000.0;
        cp.part_bounds[ci].attachments.push_back({static_cast<std::size_t>(cj), false, limit, pads});
        cp.part_bounds[cj].attachments.push_back({static_cast<std::size_t>(ci), true, limit, std::move(pads)});
    }
}

// Return the vector from the nearest point of the subject to the nearest anchor pad.
Vec2 attachment_vector(const PlacerPart& subject, const PlacerPart& anchor, const PartAttachment& link) {
    Vec2 best{};
    double distance = std::numeric_limits<double>::infinity();
    const auto consider = [&](Vec2 delta) {
        const double d = norm(delta);
        if (d < distance) {
            distance = d;
            best = delta;
        }
    };
    const auto measure = [&](Vec2 target) {
        consider(target - subject.pos_um);
        for (const auto& pin : subject.pins) consider(target - placer_part_pin_world(subject, pin));
    };
    if (link.pads.empty()) measure(anchor.pos_um);
    for (const auto i : link.pads) measure(placer_part_pin_world(anchor, anchor.pins[i]));
    return best;
}

// Project the position onto each bound, or measure the total excess at a trial position.
// During legalization, use a distance only after the other part has a legal position.
double apply_part_bounds(PlacerBoard& board, const CanonicalProblem& cp, int ci, bool project,
                         const std::vector<std::uint8_t>* active = nullptr) {
    const auto it = cp.part_bounds.find(ci);
    if (it == cp.part_bounds.end()) return 0.0;
    const auto& bounds = it->second;
    auto& part = board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
    double excess = 0.0;
    for (const auto& link : bounds.attachments) {
        if (active && !(*active)[link.other]) continue;
        const auto& other = board.parts[static_cast<std::size_t>(cp.canon_to_orig[link.other])];
        const Vec2 delta = link.reverse ? attachment_vector(other, part, link) * -1.0
                                        : attachment_vector(part, other, link);
        const double d = norm(delta);
        if (d <= link.limit_um) continue;
        excess += d - link.limit_um;
        if (project) part.pos_um = part.pos_um + delta * ((d - link.limit_um) / d);
    }
    for (const auto& [edge, margin] : bounds.edges) {
        const Box cy = placer_part_courtyard_world(part);
        const Box& box = cp.outline_bbox;
        const std::array gaps{box.x1 - cy.x1, box.y1 - cy.y1, cy.x0 - box.x0, cy.y0 - box.y0};
        constexpr std::array<Vec2, 4> outward{{{1, 0}, {0, 1}, {-1, 0}, {0, -1}}};
        const auto side = edge == "any"
            ? std::min_element(gaps.begin(), gaps.end()) - gaps.begin()
            : std::find(kMechanicalEdges.begin(), kMechanicalEdges.end(), edge) - kMechanicalEdges.begin();
        const auto k = static_cast<std::size_t>(side);
        if (k == gaps.size()) continue;
        const double offset = std::max(0.0, gaps[k] - margin);
        excess += offset;
        if (project) part.pos_um = part.pos_um + outward[k] * offset;
    }
    for (const Vec2 point : bounds.points) {
        excess += std::max(0.0, norm(part.pos_um - point) - 50.0);
        if (project) part.pos_um = point;
    }
    return excess;
}

// Set the angle, the side and the normal position for one board edge.
void aim_connector(ConnectorRule& rule, const PlacerPart& part, const PlacerOptions& options,
                   const Box& outline, std::size_t edge, const std::optional<int>* stated_angle,
                   bool vertical) {
    auto& d = rule.report;
    d.edge = kEdges[edge];
    d.gap_um = options.copper_to_edge_um + 250.0;
    const Box copper = connector_copper(part);
    const Box& fab = part.local_body_um;
    const Box& body = (fab.x1 > fab.x0 && fab.y1 > fab.y0) ? fab : part.local_courtyard_um;
    const int face = mating_face(body, copper);
    if (stated_angle && stated_angle->has_value()) {
        d.angle_deg = **stated_angle;
        d.rotation_reason = "explicit";
    } else if (vertical || face < 0) {
        d.angle_deg = part.angle_deg;
        d.rotation_reason = vertical ? "vertical_header" : "no_unique_face";
    } else {
        // Keep the original side if possible. Mirror local X before rotation.
        for (PlacerSide side : effective_allowed_sides(part, options)) {
            const int direction = side == PlacerSide::Back ? (6 - face) % 4 : face;
            const int angle = 90 * ((static_cast<int>(edge) - direction + 4) % 4);
            if (side != part.side && !connector_rotation_allowed(part, angle)) continue;
            rule.side = side;
            d.angle_deg = angle;
            if (connector_rotation_allowed(part, angle)) break;
        }
        d.rotation_reason = "outward";
    }

    PlacerPart pose;
    pose.angle_deg = d.angle_deg;
    pose.side = rule.side;
    const Box pads = transform_local_box(pose, copper);
    rule.horizontal = edge == 1 || edge == 3;
    const std::array<double, 4> positions{
        outline.x1 - d.gap_um - pads.x1, outline.y1 - d.gap_um - pads.y1,
        outline.x0 + d.gap_um - pads.x0, outline.y0 + d.gap_um - pads.y0};
    rule.normal_position = positions[edge];
}

void resolve_connectors(CanonicalProblem& cp, const PlacerBoard& board,
                        const FloorplanSpec& fp, const PlacerOptions& options,
                        const std::map<std::string, const PlacerPart*>& originals) {
    const Box& outline = cp.outline_bbox;
    for (std::size_t i = 0; i < cp.movable.size(); ++i) {
        const auto orig_idx = static_cast<std::size_t>(cp.canon_to_orig[i]);
        const auto& current = board.parts[orig_idx];
        const auto it = originals.find(cp.ids.parts[orig_idx].key);
        const auto& part = it == originals.end() ? current : *it->second;
        const auto intent = std::find_if(fp.connectors.begin(), fp.connectors.end(),
            [&](const auto& c) {
                const PartMatch m = resolve_part_selector(cp.ids, c.ref);
                return m.kind == PartMatchKind::Unique && m.index == orig_idx;
            });
        const bool stated = intent != fp.connectors.end();
        if (stated && intent->edge == "none") continue;

        std::string id;
        for (char c : part.footprint + " " + part.value) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (c != '_' && c != '-' && c != ' ') id += c;
        }
        const auto has = [&](std::string_view token) { return id.find(token) != std::string::npos; };
        const bool header = has("pinheader") || has("pinsocket");
        const bool named = part.ref.size() > 1 && (part.ref[0] == 'J' || part.ref[0] == 'P') &&
                           part.ref[1] >= '0' && part.ref[1] <= '9';
        if (!stated && ((!named && !header && !has("connector")) ||
                        has("button") || has("push") || has("switch") || has("tactile"))) continue;
        if (part.pins.empty()) continue;

        if (!cp.movable[i]) {
            // Decision 35 permits the body of an existing socket to overhang.
            // Keep the pad, cutout, keepout and collision checks.
            cp.fixed_connectors.insert(i);
            continue;
        }

        ConnectorRule rule{};
        auto& d = rule.report;
        d.ref = cp.ids.parts[orig_idx].display;
        rule.side = part.side;
        const bool vertical = header && !has("horizontal") && !has("rightangle") && !has("angled");
        if (vertical && !stated) {
            d.reason = "vertical_header";
            d.rotation_reason = "preserve";
            d.angle_deg = part.angle_deg;
            cp.connectors.emplace(i, std::move(rule));
            continue;
        }

        const auto mechanical = std::find_if(fp.part_rules.begin(), fp.part_rules.end(),
            [&](const auto& r) {
                if (r.board_edge.empty() || r.board_edge == "any") return false;
                const PartMatch m = resolve_part_selector(cp.ids, r.ref);
                return m.kind == PartMatchKind::Unique && m.index == orig_idx;
            });
        // A board rule that keeps the courtyard away from the edge is stronger than an assumed edge.
        if (!stated && mechanical == fp.part_rules.end() && placer_edge_rule_um(board, part) > 0.0) continue;
        // The first entry is the selected edge. An automatic selection adds the others.
        std::vector<std::size_t> edges;
        Vec2 region_center = cp.outline_centroid;
        if (stated) {
            const auto e = std::find(kEdges.begin(), kEdges.end(), intent->edge);
            if (e == kEdges.end()) continue;  // Invalid specs fail validation.
            edges = {static_cast<std::size_t>(e - kEdges.begin())};
            d.reason = "explicit";
        } else if (mechanical != fp.part_rules.end()) {
            const auto e = std::find(kMechanicalEdges.begin(), kMechanicalEdges.end(), mechanical->board_edge);
            if (e == kMechanicalEdges.end()) continue;
            edges = {static_cast<std::size_t>(e - kMechanicalEdges.begin())};
            d.reason = "part_rule:" + mechanical->board_edge;
        } else {
            Vec2 center = cp.outline_centroid;
            d.reason = "board_center";
            for (int bi : cp.part_blocks[i]) {
                const auto& block = fp.blocks[static_cast<std::size_t>(
                    cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
                const auto& region = block.hard_fence_um ? block.hard_fence_um : block.target_box_um;
                if (!region) continue;
                center = {(region->x0_um + region->x1_um) / 2, (region->y0_um + region->y1_um) / 2};
                d.reason = (block.hard_fence_um ? "hard_fence:" : "target_box:") + block.name;
                break;
            }
            region_center = center;
            const std::array<double, 4> distances{
                outline.x1 - center.x, outline.y1 - center.y, center.x - outline.x0, center.y - outline.y0};
            edges = {0, 1, 2, 3};
            std::stable_sort(edges.begin(), edges.end(), [&](std::size_t a, std::size_t b) {
                return distances[a] < distances[b];
            });
        }
        const std::optional<int>* angle = stated ? &intent->angle_deg : nullptr;
        const ConnectorRule unaimed = rule;
        aim_connector(rule, part, options, outline, edges.front(), angle, vertical);
        for (std::size_t edge : edges) {
            ConnectorRule next = unaimed;
            aim_connector(next, part, options, outline, edge, angle, vertical);
            next.follows_outline = true;
            if (edge != edges.front()) next.report.reason = "alternate_edge";
            rule.fallbacks.push_back(std::move(next));
        }
        if (outline_has_curved_edges(board.outline_um, board.outline_arcs_um)) {
            ConnectorRule arc_rule = unaimed;
            arc_rule.follows_arc = true;
            arc_rule.report.edge = (stated || mechanical != fp.part_rules.end())
                                       ? std::string(kEdges[edges.front()])
                                       : "curved";
            arc_rule.report.gap_um = options.copper_to_edge_um + 250.0;
            if (stated || mechanical != fp.part_rules.end()) {
                arc_rule.arc_edge_sector = static_cast<int>(edges.front());
            }
            const Box copper = connector_copper(part);
            const Box& fab = part.local_body_um;
            const Box& body = (fab.x1 > fab.x0 && fab.y1 > fab.y0) ? fab : part.local_courtyard_um;
            const int face = mating_face(body, copper);
            if (angle && angle->has_value()) {
                arc_rule.report.angle_deg = **angle;
                arc_rule.report.rotation_reason = "explicit";
            } else if (vertical || face < 0) {
                arc_rule.report.angle_deg = part.angle_deg;
                arc_rule.report.rotation_reason = vertical ? "vertical_header" : "no_unique_face";
            } else {
                arc_rule.report.rotation_reason = "outward";
            }
            bool prefer_arc = false;
            if (!board.outline_arcs_um.empty() && !stated && mechanical == fp.part_rules.end()) {
                const OutlineEdgeContact contact =
                    nearest_outline_point_and_normal(region_center, board.outline_um, board.outline_arcs_um);
                if (contact.valid && contact.on_arc) prefer_arc = true;
            }
            if (prefer_arc) {
                // On a board with explicit arc/circle edges, align directly to the arc outward normal.
                auto fallbacks = std::move(rule.fallbacks);
                rule = arc_rule;
                rule.fallbacks.push_back(arc_rule);
                rule.fallbacks.insert(rule.fallbacks.end(), fallbacks.begin(), fallbacks.end());
            } else {
                rule.fallbacks.push_back(std::move(arc_rule));
            }
        }
        cp.connectors.emplace(i, std::move(rule));
    }

    if (fp.part_rules.empty() || cp.connectors.empty()) return;
    for (std::size_t i = 0; i < cp.canon_to_orig.size(); ++i) {
        cp.constraint_parts.emplace(static_cast<std::size_t>(cp.canon_to_orig[i]), i);
    }
    const auto at_edge = [&](const std::string& selector) {
        if (selector.empty()) return false;
        const PartMatch m = resolve_part_selector(cp.ids, selector);
        if (m.kind != PartMatchKind::Unique) return false;
        const auto idx = cp.constraint_parts.find(m.index);
        if (idx == cp.constraint_parts.end()) return false;
        const auto it = cp.connectors.find(idx->second);
        return it != cp.connectors.end() && !it->second.report.edge.empty();
    };
    for (const auto& r : fp.part_rules) {
        const PartMatch rm = resolve_part_selector(cp.ids, r.ref);
        if (rm.kind == PartMatchKind::Ambiguous) continue;
        if (!r.attach_to_part.empty() &&
            resolve_part_selector(cp.ids, r.attach_to_part).kind == PartMatchKind::Ambiguous) {
            continue;
        }
        if (at_edge(r.ref) || at_edge(r.attach_to_part)) cp.connector_constraints.part_rules.push_back(r);
    }
}

// Resolve the references of the layout plan. Ignore a target if a part or a pad is not on the board.
void resolve_layout(const PlacerBoard& board, const LayoutPlan& plan, CanonicalProblem& cp) {
    if (plan.targets.empty()) return;
    std::map<std::string, int> by_ref;
    for (std::size_t i = 0; i < board.parts.size(); ++i) by_ref.emplace(board.parts[i].ref, static_cast<int>(i));
    const auto pad_ok = [&](int part, int pad) {
        return pad >= 0 && static_cast<std::size_t>(pad) < board.parts[static_cast<std::size_t>(part)].pins.size();
    };
    cp.part_layout.assign(board.parts.size(), -1);
    cp.layout_order.assign(board.parts.size(), 0);
    int order = 0;
    for (std::size_t t = 0; t < plan.targets.size(); ++t) {
        const LayoutTarget& target = plan.targets[t];
        const auto part = by_ref.find(target.part_ref), ic = by_ref.find(target.ic_ref);
        if (part == by_ref.end() || ic == by_ref.end() || part == ic) continue;
        if (target.angle_deg && (!pad_ok(part->second, target.first_pad) || !pad_ok(part->second, target.second_pad))) {
            continue;
        }
        LayoutTerm term;
        term.target = static_cast<int>(t);
        term.part = part->second;
        term.ic = ic->second;
        for (const LayoutPull& pull : target.pulls) {
            const auto anchor = by_ref.find(pull.anchor_ref);
            if (anchor == by_ref.end() || pull.anchor_pads.empty() || !pad_ok(term.part, pull.pad) ||
                !std::all_of(pull.anchor_pads.begin(), pull.anchor_pads.end(),
                             [&](int pad) { return pad_ok(anchor->second, pad); })) {
                continue;
            }
            term.pulls.push_back({pull.pad, anchor->second, pull.anchor_pads});
        }
        if (!target.exact && term.pulls.empty()) continue;
        for (const int i : {term.ic, term.part}) {
            int& at = cp.layout_order[static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(i)])];
            if (at == 0) at = ++order;
        }
        const auto ci = static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(term.part)]);
        if (cp.movable[ci]) cp.part_layout[ci] = static_cast<int>(cp.layout.size());
        cp.layout.push_back(std::move(term));
    }
}

bool floorplan_block_selects_part(const FloorplanBlock& blk, std::size_t orig_idx,
                                  const PlacerBoard& board, const PlacerIdentityTable& ids) {
    for (const auto& r : blk.refs) {
        const PartMatch m = resolve_part_selector(ids, r);
        if (m.kind == PartMatchKind::Unique && m.index == orig_idx) return true;
    }
    const auto& part = board.parts[orig_idx];
    FloorplanBlock no_refs = blk;
    no_refs.refs.clear();
    return floorplan_block_selects(no_refs, part.ref, part.sheet_name, part.group_names,
                                   part.component_classes);
}

CanonicalProblem build_canonical_problem(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                         const PlacerOptions& options,
                                         const PlacerBoard* reference_board = nullptr) {
    CanonicalProblem cp;
    cp.ids = resolve_placer_identities(board);
    const int n = static_cast<int>(board.parts.size());
    cp.canon_to_orig.resize(static_cast<std::size_t>(n));
    std::iota(cp.canon_to_orig.begin(), cp.canon_to_orig.end(), 0);
    std::sort(cp.canon_to_orig.begin(), cp.canon_to_orig.end(), [&](int a, int b) {
        const auto sa = static_cast<std::size_t>(a);
        const auto sb = static_cast<std::size_t>(b);
        if (board.parts[sa].ref != board.parts[sb].ref) {
            return board.parts[sa].ref < board.parts[sb].ref;
        }
        if (cp.ids.parts[sa].key != cp.ids.parts[sb].key) {
            return cp.ids.parts[sa].key < cp.ids.parts[sb].key;
        }
        return a < b;
    });
    cp.orig_to_canon.assign(static_cast<std::size_t>(n), -1);
    for (int ci = 0; ci < n; ++ci) {
        cp.orig_to_canon[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])] =
            ci;
    }

    std::map<std::string, const PlacerPart*> ref_parts;
    std::map<std::string, std::size_t> ref_part_indices;
    PlacerIdentityTable ref_ids;
    if (reference_board != nullptr) {
        ref_ids = resolve_placer_identities(*reference_board);
        for (std::size_t i = 0; i < reference_board->parts.size(); ++i) {
            ref_parts[ref_ids.parts[i].key] = &reference_board->parts[i];
            ref_part_indices[ref_ids.parts[i].key] = i;
        }
    }

    cp.movable.assign(static_cast<std::size_t>(n), std::uint8_t{0});
    cp.static_unconnected.assign(static_cast<std::size_t>(n), std::uint8_t{0});
    cp.stayed_fiducial.assign(static_cast<std::size_t>(n), std::uint8_t{0});
    cp.local_fiducial.assign(static_cast<std::size_t>(n), std::uint8_t{0});
    for (int ci = 0; ci < n; ++ci) {
        const auto orig_idx = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        const auto& part = board.parts[orig_idx];
        const bool is_local_fid = is_local_fiducial_part(part);
        const bool is_stayed_fid =
            !is_local_fid && options.fiducials_mode == FiducialPlacementMode::Stay &&
            is_global_fiducial_part(part);
        cp.local_fiducial[static_cast<std::size_t>(ci)] = static_cast<std::uint8_t>(is_local_fid);
        cp.stayed_fiducial[static_cast<std::size_t>(ci)] = static_cast<std::uint8_t>(is_stayed_fid);
        if (is_local_fid || is_stayed_fid) {
            cp.movable[static_cast<std::size_t>(ci)] = std::uint8_t{0};
            continue;
        }
        bool static_unc = false;
        if (reference_board != nullptr) {
            const auto rit = ref_part_indices.find(cp.ids.parts[orig_idx].key);
            if (rit != ref_part_indices.end()) {
                static_unc = is_static_unconnected_part(*reference_board, ref_ids, rit->second, &floorplan);
            } else {
                static_unc = is_static_unconnected_part(board, cp.ids, orig_idx, &floorplan);
            }
        } else {
            static_unc = is_static_unconnected_part(board, cp.ids, orig_idx, &floorplan);
        }
        cp.static_unconnected[static_cast<std::size_t>(ci)] = static_cast<std::uint8_t>(static_unc);
        if (static_unc) {
            cp.movable[static_cast<std::size_t>(ci)] = std::uint8_t{0};
            continue;
        }
        if (options.mode == PlacerMode::All) {
            cp.movable[static_cast<std::size_t>(ci)] = static_cast<std::uint8_t>(!part.locked);
        } else if (options.mode == PlacerMode::Missing) {
            if (reference_board != nullptr) {
                const auto it = ref_parts.find(cp.ids.parts[orig_idx].key);
                if (it != ref_parts.end()) {
                    const PlacerPart& rp = *it->second;
                    cp.movable[static_cast<std::size_t>(ci)] = static_cast<std::uint8_t>(
                        !part.locked && !rp.locked && !is_part_on_board(*reference_board, rp));
                    continue;
                }
            }
            cp.movable[static_cast<std::size_t>(ci)] =
                static_cast<std::uint8_t>(!part.locked && !is_part_on_board(board, part));
        }
    }

    resolve_part_bounds(cp, board, floorplan);
    cp.decoupling = resolve_decoupling(board, floorplan, cp.ids);
    if (!cp.decoupling.empty()) cp.part_decoupling.resize(static_cast<std::size_t>(n));
    for (std::size_t k = 0; k < cp.decoupling.size(); ++k) {
        DecouplingTerm& term = cp.decoupling[k];
        const auto ci = static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(term.cap)]);
        if (!cp.movable[ci]) term.weight = 0.0;
        if (term.weight > 0.0) cp.part_decoupling[ci].push_back(k);
    }

    resolve_layout(board, floorplan.layout, cp);

    // Build canonical sorted net map (explicit nets + pin-referenced nets).
    std::map<std::string, CanonicalNet> net_map;
    for (const auto& net : board.nets) {
        if (net.name.empty()) continue;
        auto& dst = net_map[net.name];
        dst.name = net.name;
        dst.weight = net.weight;
        dst.min_clearance_um = std::max(dst.min_clearance_um, net.min_clearance_um);
    }
    for (int ci = 0; ci < n; ++ci) {
        const auto& part = board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
        std::vector<int> pin_order(part.pins.size());
        std::iota(pin_order.begin(), pin_order.end(), 0);
        std::sort(pin_order.begin(), pin_order.end(), [&](int a, int b) {
            return part.pins[static_cast<std::size_t>(a)].name <
                   part.pins[static_cast<std::size_t>(b)].name;
        });
        for (int pi : pin_order) {
            const auto& pin = part.pins[static_cast<std::size_t>(pi)];
            if (pin.net_name.empty()) continue;
            auto& dst = net_map[pin.net_name];
            if (dst.name.empty()) dst.name = pin.net_name;
            dst.pins.push_back({ci, pi});
        }
    }

    cp.collision_margin = std::max(options.courtyard_margin_um, board.rules ? board.rules->widest_gap_um() : 0.0);
    for (const auto& ka : floorplan.keep_away)
        if (ka.hard) cp.collision_margin = std::max(cp.collision_margin, ka.min_distance_um);
    cp.part_nets.resize(static_cast<std::size_t>(n));
    for (auto& kv : net_map) {
        const int ni = static_cast<int>(cp.nets.size());
        std::set<int> seen_parts;
        for (const auto& pr : kv.second.pins) {
            if (seen_parts.insert(pr.part_idx).second) {
                cp.part_nets[static_cast<std::size_t>(pr.part_idx)].push_back(ni);
            }
        }
        if (kv.second.min_clearance_um > 0) {
            cp.clearance[kv.second.name] = kv.second.min_clearance_um;
            cp.collision_margin = std::max(cp.collision_margin, kv.second.min_clearance_um);
        }
        cp.nets.push_back(std::move(kv.second));
    }

    // Resolve floorplan blocks in canonical sorted block-name order.
    std::vector<int> block_order(floorplan.blocks.size());
    std::iota(block_order.begin(), block_order.end(), 0);
    std::sort(block_order.begin(), block_order.end(), [&](int a, int b) {
        return floorplan.blocks[static_cast<std::size_t>(a)].name <
               floorplan.blocks[static_cast<std::size_t>(b)].name;
    });

    cp.part_blocks.resize(static_cast<std::size_t>(n));
    for (int bi_idx = 0; bi_idx < static_cast<int>(block_order.size()); ++bi_idx) {
        const int si = block_order[static_cast<std::size_t>(bi_idx)];
        const auto& blk = floorplan.blocks[static_cast<std::size_t>(si)];
        CanonicalBlock cb;
        cb.spec_idx = si;
        cb.is_member.assign(static_cast<std::size_t>(n), std::uint8_t{0});
        for (int ci = 0; ci < n; ++ci) {
            const auto orig_idx = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
            if (floorplan_block_selects_part(blk, orig_idx, board, cp.ids)) {
                cb.members.push_back(ci);
                cb.is_member[static_cast<std::size_t>(ci)] = std::uint8_t{1};
                cp.part_blocks[static_cast<std::size_t>(ci)].push_back(bi_idx);
            }
        }
        cp.block_name_to_idx[blk.name] = bi_idx;
        cp.blocks.push_back(std::move(cb));
    }

    cp.outline_bbox = board.outline_bbox();
    if (!cp.outline_bbox.empty()) {
        cp.outline_centroid = {0.5 * (cp.outline_bbox.x0 + cp.outline_bbox.x1),
                               0.5 * (cp.outline_bbox.y0 + cp.outline_bbox.y1)};
        cp.outline_interior = board_outline_interior_point(board.outline_um, board.cutouts_um);
        cp.board_span = std::max({1000.0, cp.outline_bbox.x1 - cp.outline_bbox.x0,
                                  cp.outline_bbox.y1 - cp.outline_bbox.y0});
    }
    if (board.place_connectors && options.mode != PlacerMode::Off) {
        resolve_connectors(cp, board, floorplan, options, ref_parts);
    }
    return cp;
}

std::vector<PlacerSide> allowed_sides_for_part(const CanonicalProblem& cp,
                                               const FloorplanSpec& floorplan, int ci,
                                               const PlacerPart& part,
                                               const PlacerOptions& options) {
    if (part.locked || !part.allow_side_flip) return {part.side};
    PlacerSidePreference hard_pref = PlacerSidePreference::Any;
    PlacerSidePreference soft_rule_pref = PlacerSidePreference::Any;
    for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
        const auto& blk = floorplan.blocks[static_cast<std::size_t>(
            cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
        if (blk.hard_side && blk.preferred_side != PlacerSidePreference::Any) {
            hard_pref = blk.preferred_side;
            break;
        }
        if (blk.from_rule_area && blk.preferred_side != PlacerSidePreference::Any &&
            soft_rule_pref == PlacerSidePreference::Any) {
            soft_rule_pref = blk.preferred_side;
        }
    }
    if (hard_pref == PlacerSidePreference::Front) return {PlacerSide::Front};
    if (hard_pref == PlacerSidePreference::Back) return {PlacerSide::Back};
    if (soft_rule_pref == PlacerSidePreference::Front) {
        return {PlacerSide::Front, PlacerSide::Back};
    }
    if (soft_rule_pref == PlacerSidePreference::Back) {
        return {PlacerSide::Back, PlacerSide::Front};
    }
    return effective_allowed_sides(part, options);
}

double compute_weighted_hpwl_canon(const PlacerBoard& board, const CanonicalProblem& cp) {
    double total = 0.0;
    for (const auto& net : cp.nets) {
        if (net.pins.size() < 2 || net.weight <= 0.0) continue;
        double min_x = std::numeric_limits<double>::infinity();
        double max_x = -std::numeric_limits<double>::infinity();
        double min_y = std::numeric_limits<double>::infinity();
        double max_y = -std::numeric_limits<double>::infinity();
        for (const auto& pr : net.pins) {
            const auto& part =
                board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(pr.part_idx)])];
            const Vec2 wp = placer_part_pin_world(part, part.pins[static_cast<std::size_t>(pr.pin_idx)]);
            min_x = std::min(min_x, wp.x);
            max_x = std::max(max_x, wp.x);
            min_y = std::min(min_y, wp.y);
            max_y = std::max(max_y, wp.y);
        }
        total += net.weight * ((max_x - min_x) + (max_y - min_y));
    }
    return total;
}

double compute_incident_hpwl(const PlacerBoard& board, const CanonicalProblem& cp, int ci) {
    double total = 0.0;
    for (int ni : cp.part_nets[static_cast<std::size_t>(ci)]) {
        const auto& net = cp.nets[static_cast<std::size_t>(ni)];
        if (net.pins.size() < 2 || net.weight <= 0.0) continue;
        double min_x = std::numeric_limits<double>::infinity();
        double max_x = -std::numeric_limits<double>::infinity();
        double min_y = std::numeric_limits<double>::infinity();
        double max_y = -std::numeric_limits<double>::infinity();
        for (const auto& pr : net.pins) {
            const auto& part =
                board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(pr.part_idx)])];
            const Vec2 wp = placer_part_pin_world(part, part.pins[static_cast<std::size_t>(pr.pin_idx)]);
            min_x = std::min(min_x, wp.x);
            max_x = std::max(max_x, wp.x);
            min_y = std::min(min_y, wp.y);
            max_y = std::max(max_y, wp.y);
        }
        total += net.weight * ((max_x - min_x) + (max_y - min_y));
    }
    return total;
}

double evaluate_full_objective(
    const PlacerBoard& board, const FloorplanSpec& floorplan, const CanonicalProblem& cp,
    const std::vector<ResolvedChannelArray>* resolved_arrays = nullptr) {
    double obj = compute_weighted_hpwl_canon(board, cp);
    for (const DecouplingTerm& term : cp.decoupling) obj += decoupling_cost(board, term);

    // Block cohesion, soft target region pull, and preferred side penalty.
    std::vector<Vec2> block_centroids(cp.blocks.size(), Vec2{0.0, 0.0});
    for (std::size_t bi = 0; bi < cp.blocks.size(); ++bi) {
        const auto& cb = cp.blocks[bi];
        const auto& blk = floorplan.blocks[static_cast<std::size_t>(cb.spec_idx)];
        if (cb.members.empty()) continue;
        Vec2 sum{0.0, 0.0};
        for (int ci : cb.members) {
            const auto& part =
                board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
            sum.x += part.pos_um.x;
            sum.y += part.pos_um.y;
        }
        const double inv_m = 1.0 / static_cast<double>(cb.members.size());
        const Vec2 cen{sum.x * inv_m, sum.y * inv_m};
        block_centroids[bi] = cen;

        for (int ci : cb.members) {
            const auto& part =
                board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
            if (cb.members.size() >= 2 && blk.cohesion_weight > 0.0) {
                obj += 0.25 * blk.cohesion_weight * norm(part.pos_um - cen);
            }
            if (blk.target_polygon_um.size() >= 3 && blk.region_weight > 0.0) {
                const Vec2 cp_pt =
                    closest_point_on_region_poly(part.pos_um, blk.target_polygon_um, blk.target_cutouts_um);
                const double center_d = norm(part.pos_um - cp_pt);
                const double cy_over = region_box_overhang_um(
                    placer_part_courtyard_world(part), blk.target_polygon_um, blk.target_cutouts_um);
                obj += 2.5 * blk.region_weight * (center_d + 0.5 * cy_over);
            } else if (blk.target_box_um && blk.region_weight > 0.0) {
                const Box tb = blk.target_box_um->to_box();
                const double dx = std::max({0.0, tb.x0 - part.pos_um.x, part.pos_um.x - tb.x1});
                const double dy = std::max({0.0, tb.y0 - part.pos_um.y, part.pos_um.y - tb.y1});
                obj += 1.5 * blk.region_weight * (dx + dy);
            }
            if (!part_side_matches_pref(part.side, blk.preferred_side)) {
                obj += 5000.0;
            }
        }
    }

    // Inter-block adjacency pull.
    for (const auto& adj : floorplan.adjacency) {
        const auto it_a = cp.block_name_to_idx.find(adj.block_a);
        const auto it_b = cp.block_name_to_idx.find(adj.block_b);
        if (it_a == cp.block_name_to_idx.end() || it_b == cp.block_name_to_idx.end()) continue;
        if (cp.blocks[static_cast<std::size_t>(it_a->second)].members.empty() ||
            cp.blocks[static_cast<std::size_t>(it_b->second)].members.empty()) {
            continue;
        }
        const double d = norm(block_centroids[static_cast<std::size_t>(it_a->second)] -
                              block_centroids[static_cast<std::size_t>(it_b->second)]);
        if (d > adj.max_distance_um) {
            obj += adj.weight * (d - adj.max_distance_um);
        }
    }

    // Inter-block keep_away separation penalty.
    for (const auto& ka : floorplan.keep_away) {
        const auto it_a = cp.block_name_to_idx.find(ka.block_a);
        const auto it_b = cp.block_name_to_idx.find(ka.block_b);
        if (it_a == cp.block_name_to_idx.end() || it_b == cp.block_name_to_idx.end()) continue;
        const auto& ma = cp.blocks[static_cast<std::size_t>(it_a->second)].members;
        const auto& mb = cp.blocks[static_cast<std::size_t>(it_b->second)].members;
        for (int ca : ma) {
            const auto& pa =
                board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ca)])];
            const Box ba = placer_part_courtyard_world(pa);
            for (int cb_part : mb) {
                if (ca == cb_part) continue;
                const auto& pb = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(cb_part)])];
                const double dist = box_box_distance(ba, placer_part_courtyard_world(pb));
                if (dist < ka.min_distance_um) {
                    obj += 3.0 * ka.weight * (ka.min_distance_um - dist);
                }
            }
        }
    }

    // Opt-in soft channel-array slot penalty (plan item 195).
    if (resolved_arrays && !resolved_arrays->empty()) {
        for (const auto& arr : *resolved_arrays) {
            if (arr.mode != ChannelArrayMode::Soft || arr.soft_weight <= 0.0) continue;
            for (const auto& slot : arr.slots) {
                const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
                if (m.kind != PartMatchKind::Unique) continue;
                const auto& part = board.parts[m.index];
                const Vec2 target = arr.resolved_origin_um + slot.local_slot_offset_um;
                obj += 0.5 * arr.soft_weight * norm(part.pos_um - target);
                const double adiff =
                    std::abs(normalize_angle_deg(part.angle_deg) - normalize_angle_deg(slot.rotation_deg));
                if (std::min(adiff, 360.0 - adiff) > 1e-4) {
                    obj += 250.0 * arr.soft_weight;
                }
            }
        }
    }

    return obj;
}

// Use the same order for the exact checks and for the gradient sums on every grid.
// Clamp overhangs to the edge bins. Large boxes go into a separate list.
class PlacementGrid {
    Box domain;
    int side;
    std::vector<std::vector<int>> bins;
    std::vector<int> large;
    std::vector<Box> bounds;
    std::vector<int> hits;
    // Trial parts can be anywhere. Include them in every query until the
    // trial ends. The bins always describe the last accepted placement.
    std::vector<int> trial_ids;

    template<class Visit>
    bool visit(const Box& b, Visit emit) {
        auto bin = [&](double x, double lo, double hi) {
            const double t = (x - lo) / (hi - lo);
            return static_cast<int>(std::clamp(t * side, 0.0, double(side - 1)));
        };
        const int x0 = bin(b.x0, domain.x0, domain.x1), x1 = bin(b.x1, domain.x0, domain.x1);
        const int y0 = bin(b.y0, domain.y0, domain.y1), y1 = bin(b.y1, domain.y0, domain.y1);
        if ((x1 - x0 + 1) * (y1 - y0 + 1) > 64) return false;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) emit(bins[static_cast<std::size_t>(y * side + x)]);
        return true;
    }

public:
    explicit PlacementGrid(const CanonicalProblem& cp)
        : domain(cp.outline_bbox),
          side(std::max(1, static_cast<int>(std::sqrt(cp.canon_to_orig.size())))),
          bins(static_cast<std::size_t>(side * side)), bounds(cp.canon_to_orig.size()) {}

    void update(int id, const Box& box) {
        auto& old = bounds[static_cast<std::size_t>(id)];
        if (!old.empty() && !visit(old, [&](auto& bin) { std::erase(bin, id); }))
            std::erase(large, id);
        old = box;
        if (!visit(box, [&](auto& bin) { bin.push_back(id); })) large.push_back(id);
    }

    void stage(int id) { trial_ids.push_back(id); }
    void end_trial() { trial_ids.clear(); }

    const std::vector<int>& query(const Box& box) {
        hits.clear();
        auto collect = [&](const auto& bin) { hits.insert(hits.end(), bin.begin(), bin.end()); };
        if (visit(box, collect)) {
            collect(large);
        } else {
            for (std::size_t i = 0; i < bounds.size(); ++i)
                if (!bounds[i].empty()) hits.push_back(static_cast<int>(i));
            if (trial_ids.empty()) return hits;
        }
        collect(trial_ids);
        std::sort(hits.begin(), hits.end());
        hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
        return hits;
    }
};

Box collision_bounds(const PlacerPart& part) {
    Box box = placer_part_courtyard_world(part);
    for (const auto& ko : placer_part_keepouts_world(part)) box.add(ko);
    for (const auto& pin : part.pins) {
        const auto p = placer_part_pin_world(part, pin);
        box.add(Box{p.x, p.y, p.x, p.y}.inflated(pin.pad_radius_um));
    }
    return box;
}

bool copper_bounds_inside(const PlacerBoard& board, const PlacerPart& part, double gap) {
    if (!part.copper_bounds_complete) return false;
    const Box pads = transform_local_box(part, connector_copper(part));
    if (!box_inside_polygon(pads, board.outline_um, gap)) return false;
    for (const auto& cut : board.cutouts_um) {
        if (dist_shape_shape(Shape::polygon(box_to_polygon(pads)), Shape::polygon(cut))
            < gap - kCoordEps) return false;
    }
    return true;
}

// An interval on one axis. A blocked interval does not include its ends.
struct Span {
    double lo = 0.0;
    double hi = 0.0;
};

// The part of the line y = v that is closer than `margin` to the segment ab.
void add_capsule_span(double v, double margin, Vec2 a, Vec2 b, double shift, Span& out) {
    auto add = [&](double lo, double hi) {
        out.lo = std::min(out.lo, lo - shift);
        out.hi = std::max(out.hi, hi - shift);
    };
    for (const Vec2 c : {a, b}) {
        const double dy = v - c.y;
        if (std::abs(dy) >= margin) continue;
        const double half = std::sqrt(margin * margin - dy * dy);
        add(c.x - half, c.x + half);
    }
    const double len = norm(b - a);
    if (len <= kCoordEps) return;
    const Vec2 n{(a.y - b.y) / len * margin, (b.x - a.x) / len * margin};
    const std::array<Vec2, 4> quad{a + n, b + n, b - n, a - n};
    for (std::size_t i = 0; i < quad.size(); ++i) {
        const Vec2 p = quad[i];
        const Vec2 q = quad[(i + 1) % quad.size()];
        if ((p.y > v) == (q.y > v)) continue;
        const double x = p.x + (v - p.y) / (q.y - p.y) * (q.x - p.x);
        add(x, x);
    }
}

// Move `box` to (u, v). Find each u that puts the box closer than `margin` to the
// segment ab. The box and the segment are convex, so the answer is one interval.
std::optional<Span> blocked_by_segment(const Box& box, double v, double margin, Vec2 a, Vec2 b) {
    Span out{std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    if (a.y > b.y) std::swap(a, b);
    auto add_band = [&](double y0, double y1, double grow) {
        if (b.y <= y0 + kCoordEps || a.y >= y1 - kCoordEps) return;
        auto at = [&](double y) {
            return b.y - a.y > kCoordEps ? a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x) : a.x;
        };
        const double x0 = a.y < y0 ? at(y0) : a.x;
        const double x1 = b.y > y1 ? at(y1) : b.x;
        out.lo = std::min(out.lo, std::min(x0, x1) - box.x1 - grow);
        out.hi = std::max(out.hi, std::max(x0, x1) - box.x0 + grow);
    };
    add_band(v + box.y0, v + box.y1, margin);
    if (margin > kCoordEps) {
        add_band(v + box.y0 - margin, v + box.y1 + margin, 0.0);
        for (double cx : {box.x0, box.x1}) {
            for (double cy : {box.y0, box.y1}) add_capsule_span(v + cy, margin, a, b, cx, out);
        }
    }
    if (out.lo >= out.hi) return std::nullopt;
    return out;
}

// Move `box` to (u, v). Find each u that violates the margin to another box.
std::optional<Span> blocked_by_box(const Box& box, double v, double margin, const Box& other) {
    const double dy = std::max(other.y0 - v - box.y1, v + box.y0 - other.y1);
    double half = margin;
    if (dy > -kCoordEps) {
        if (dy >= margin - kCoordEps) return std::nullopt;
        const double rise = std::max(0.0, dy);
        half = std::sqrt(margin * margin - rise * rise);
    }
    return Span{other.x0 - box.x1 - half, other.x1 - box.x0 + half};
}

// Return the free intervals in ascending order. An interval can be one point.
std::vector<Span> free_spans(Span domain, std::vector<Span> blocked) {
    std::sort(blocked.begin(), blocked.end(), [](const Span& a, const Span& b) {
        return a.lo != b.lo ? a.lo < b.lo : a.hi < b.hi;
    });
    std::vector<Span> out;
    double cursor = domain.lo;
    for (const Span& b : blocked) {
        if (b.lo > domain.hi) break;
        if (b.lo >= cursor - kCoordEps) out.push_back({cursor, std::max(cursor, b.lo)});
        cursor = std::max(cursor, b.hi);
    }
    if (cursor <= domain.hi + kCoordEps) out.push_back({cursor, std::max(cursor, domain.hi)});
    return out;
}

// Use whole micrometres inside a free interval, so that a saved board keeps the gap.
double round_up_um(double x) { return std::ceil(x - 0.5 * kCoordEps); }
double round_down_um(double x) { return std::floor(x + 0.5 * kCoordEps); }

double settle_in_span(const Span& free, double want) {
    const double lo = round_up_um(free.lo);
    const double hi = round_down_um(free.hi);
    if (lo > hi) return 0.5 * (free.lo + free.hi);
    return std::clamp(std::round(want), lo, hi);
}

Vec2 swap_xy(Vec2 p) { return {p.y, p.x}; }
Box swap_xy(const Box& b) { return {b.y0, b.x0, b.y1, b.x1}; }

template <class Visit>
void for_each_edge(const std::vector<Vec2>& poly, Visit visit) {
    for (std::size_t i = 0; i < poly.size(); ++i) visit(poly[i], poly[(i + 1) % poly.size()]);
}

// Oriented 4 corners of a local box in board coordinates.
std::vector<Vec2> oriented_box_corners(const PlacerPart& part, const Box& local_box) {
    return {
        transform_local_point(part, {local_box.x0, local_box.y0}),
        transform_local_point(part, {local_box.x1, local_box.y0}),
        transform_local_point(part, {local_box.x1, local_box.y1}),
        transform_local_point(part, {local_box.x0, local_box.y1}),
    };
}

double angular_diff_deg_local(double a, double b) {
    const double d = std::abs(normalize_angle_deg(a) - normalize_angle_deg(b));
    return std::min(d, 360.0 - d);
}

bool oriented_poly_inside_polygon(const std::vector<Vec2>& inner_poly,
                                  const std::vector<Vec2>& outer_poly, double margin) {
    if (inner_poly.size() < 3 || outer_poly.size() < 3) return false;
    Vec2 center{0.0, 0.0};
    for (const Vec2& p : inner_poly) center = center + p;
    center = center * (1.0 / static_cast<double>(inner_poly.size()));
    if (!point_in_polygon(center, outer_poly)) return false;

    for (const Vec2& c : inner_poly) {
        if (margin > kCoordEps) {
            if (!point_in_polygon(c, outer_poly)) return false;
            if (dist_point_polyline_closed(c, outer_poly) < margin - kCoordEps) return false;
        } else {
            if (!point_inside_or_on_polygon(c, outer_poly)) return false;
        }
    }

    std::vector<Vec2> shrunk;
    shrunk.reserve(inner_poly.size());
    for (const Vec2& c : inner_poly) {
        const Vec2 dc = c - center;
        const double l = norm(dc);
        const double inset = std::min(1e-3, 0.05 * l);
        shrunk.push_back(l > 1e-9 ? c - dc * (inset / l) : c);
    }
    for (const Vec2& c : shrunk) {
        if (!point_in_polygon(c, outer_poly)) return false;
    }

    const std::size_t m = inner_poly.size();
    const std::size_t n = outer_poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = outer_poly[i];
        const Vec2& p1 = outer_poly[(i + 1) % n];
        if (point_in_polygon(p0, shrunk)) return false;
        for (std::size_t e = 0; e < m; ++e) {
            if (segments_intersect(shrunk[e], shrunk[(e + 1) % m], p0, p1)) return false;
            if (margin > kCoordEps) {
                if (dist_segment_segment(inner_poly[e], inner_poly[(e + 1) % m], p0, p1) <
                    margin - kCoordEps) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool oriented_copper_bounds_inside(const PlacerBoard& board, const PlacerPart& part, double gap) {
    if (!part.copper_bounds_complete) return false;
    const double a = normalize_angle_deg(part.angle_deg);
    if (std::abs(std::fmod(a, 90.0)) < 1e-6 || std::abs(std::fmod(a, 90.0) - 90.0) < 1e-6) {
        return copper_bounds_inside(board, part, gap);
    }
    const auto copper_poly = oriented_box_corners(part, connector_copper(part));
    if (!oriented_poly_inside_polygon(copper_poly, board.outline_um, gap)) return false;
    for (const auto& cut : board.cutouts_um) {
        if (dist_shape_shape(Shape::polygon(copper_poly), Shape::polygon(cut)) < gap - kCoordEps) {
            return false;
        }
    }
    return true;
}

Vec2 cardinal_edge_dir(std::string_view edge) {
    if (edge == "top") return {0.0, 1.0};
    if (edge == "left") return {-1.0, 0.0};
    if (edge == "bottom") return {0.0, -1.0};
    return {1.0, 0.0};
}

Vec2 connector_world_mating_dir(const PlacerPart& part, int face) {
    const std::array<Vec2, 4> local_dirs = {{{1.0, 0.0}, {0.0, 1.0}, {-1.0, 0.0}, {0.0, -1.0}}};
    Vec2 d = local_dirs[static_cast<std::size_t>(face)];
    if (part.side == PlacerSide::Back) d.x = -d.x;
    return rotate_exact_or_trig(d, part.angle_deg);
}

bool connector_mating_corridor_ok(const PlacerBoard& board, const PlacerPart& part,
                                  const PlacerOptions& options, Vec2 mating_dir) {
    const Box copper = connector_copper(part);
    const Box& fab = part.local_body_um;
    const Box& body = (fab.x1 > fab.x0 && fab.y1 > fab.y0) ? fab : part.local_courtyard_um;
    const auto body_corners = oriented_box_corners(part, body);
    const auto copper_corners = oriented_box_corners(part, copper);
    return check_connector_mating_corridor(
               board.outline_um, board.cutouts_um, body_corners, copper_corners,
               mating_dir, options.connector_plug_clearance_um)
        .free_path;
}

bool closest_arc_pose_for_normal(const PlacerPart& part, const PlacerOptions& options,
                                 const ConnectorRule& rule, int face, double outward_deg,
                                 PlacerSide& out_side, double& out_angle) {
    if (rule.report.rotation_reason == "explicit") {
        out_side = rule.side;
        out_angle = normalize_angle_deg(rule.report.angle_deg);
        return connector_rotation_allowed(part, out_angle);
    }
    if (face < 0 || rule.report.rotation_reason == "vertical_header" ||
        rule.report.rotation_reason == "no_unique_face") {
        out_side = rule.side;
        out_angle = normalize_angle_deg(rule.report.angle_deg);
        return true;
    }
    if (part.allowed_rotations_deg.empty()) {
        out_side = part.side;
        const int face_dir = out_side == PlacerSide::Back ? (6 - face) % 4 : face;
        out_angle = normalize_angle_deg(outward_deg - 90.0 * static_cast<double>(face_dir));
        return true;
    }
    bool found = false;
    double best_err = std::numeric_limits<double>::infinity();
    for (PlacerSide side : effective_allowed_sides(part, options)) {
        const int face_dir = side == PlacerSide::Back ? (6 - face) % 4 : face;
        for (int rot : effective_allowed_rotations(part)) {
            if (!connector_rotation_allowed(part, rot)) continue;
            const double achieved = normalize_angle_deg(90.0 * static_cast<double>(face_dir) + rot);
            const double err = angular_diff_deg_local(achieved, outward_deg);
            if (err < 90.0 - 1e-6 &&
                (!found || err + 1e-6 < best_err ||
                 (std::abs(err - best_err) <= 1e-6 &&
                  std::tuple(static_cast<int>(side), rot) <
                      std::tuple(static_cast<int>(out_side), static_cast<int>(std::llround(out_angle)))))) {
                found = true;
                best_err = err;
                out_side = side;
                out_angle = static_cast<double>(rot);
            }
        }
    }
    return found;
}

bool arc_non_mating_body_inside(const PlacerBoard& board, const PlacerPart& part, int face) {
    const Box copper = connector_copper(part);
    Box local_keep = part.local_courtyard_um;
    if (!part.local_body_um.empty()) {
        const auto body_poly = oriented_box_corners(part, part.local_body_um);
        for (const auto& cut : board.cutouts_um) {
            if (dist_shape_shape(Shape::polygon(body_poly), Shape::polygon(cut)) < kCoordEps) {
                return false;
            }
        }
        local_keep.add(part.local_body_um);
    }
    // Only the mating face past the copper may overhang the curved edge.
    if (face == 0) local_keep.x1 = std::min(local_keep.x1, copper.x1);
    else if (face == 1) local_keep.y1 = std::min(local_keep.y1, copper.y1);
    else if (face == 2) local_keep.x0 = std::max(local_keep.x0, copper.x0);
    else if (face == 3) local_keep.y0 = std::max(local_keep.y0, copper.y0);
    else local_keep = copper;
    if (local_keep.x1 <= local_keep.x0 + kCoordEps || local_keep.y1 <= local_keep.y0 + kCoordEps) {
        return true;
    }
    return oriented_poly_inside_polygon(oriented_box_corners(part, local_keep), board.outline_um, 0.0);
}

bool arc_connector_pose_ok(const PlacerBoard& board, const PlacerPart& part,
                           const ConnectorRule& rule, const PlacerOptions& options) {
    const auto& d = rule.report;
    if (!part.copper_bounds_complete) return false;
    const Box copper = connector_copper(part);
    const Box& fab = part.local_body_um;
    const Box& body = (fab.x1 > fab.x0 && fab.y1 > fab.y0) ? fab : part.local_courtyard_um;
    const int face = mating_face(body, copper);

    const Vec2 local_cu_center{0.5 * (copper.x0 + copper.x1), 0.5 * (copper.y0 + copper.y1)};
    const Vec2 cu_center_world = transform_local_point(part, local_cu_center);
    const OutlineEdgeContact contact =
        nearest_outline_point_and_normal(cu_center_world, board.outline_um, board.outline_arcs_um);
    if (!contact.valid) return false;

    if (rule.arc_edge_sector) {
        const Vec2 sector_dir = cardinal_edge_dir(kEdges[static_cast<std::size_t>(*rule.arc_edge_sector)]);
        if (dot(contact.outward_normal, sector_dir) <= 0.5) return false;
    }

    PlacerSide expected_side = part.side;
    double expected_angle = part.angle_deg;
    if (!closest_arc_pose_for_normal(part, options, rule, face, contact.outward_angle_deg,
                                     expected_side, expected_angle)) {
        return false;
    }
    if (part.side != expected_side) return false;
    if (angular_diff_deg_local(part.angle_deg, expected_angle) > 1.5) return false;

    if (!oriented_copper_bounds_inside(board, part, d.gap_um)) return false;
    if (!arc_non_mating_body_inside(board, part, face)) return false;

    // Ensure the connector sits against the curved edge (moving 3 um outward breaks fit).
    PlacerPart nudged = part;
    nudged.pos_um = part.pos_um + contact.outward_normal * 3.0;
    if (oriented_copper_bounds_inside(board, nudged, d.gap_um) &&
        arc_non_mating_body_inside(board, nudged, face)) {
        return false;
    }

    const Vec2 mating_dir =
        (face >= 0 && d.rotation_reason == "outward")
            ? connector_world_mating_dir(part, face)
            : contact.outward_normal;
    return connector_mating_corridor_ok(board, part, options, mating_dir);
}

// Find where the copper stops when the part moves out of the board at `tangent`.
// `pads` gives the copper bounds for a part at the origin. A strip of board that is too
// narrow for the copper, or a recess opening narrower than body + plug clearance, blocks the edge.
std::optional<double> outline_contact(const PlacerBoard& board, const ConnectorRule& rule,
                                      const PlacerPart& part, const PlacerOptions& options,
                                      const Box& pads, double tangent) {
    const bool outward = rule.report.edge == "right" || rule.report.edge == "top";
    const Box box = rule.horizontal ? swap_xy(pads) : pads;
    const Box bounds = rule.horizontal ? swap_xy(board.outline_bbox()) : board.outline_bbox();
    std::vector<Span> blocked;
    auto add_edge = [&](Vec2 a, Vec2 b) {
        if (rule.horizontal) {
            a = swap_xy(a);
            b = swap_xy(b);
        }
        if (const auto span = blocked_by_segment(box, tangent, rule.report.gap_um, a, b)) {
            blocked.push_back(*span);
        }
    };
    for_each_edge(board.outline_um, add_edge);
    auto spans = free_spans({bounds.x0 - box.x0, bounds.x1 - box.x1}, std::move(blocked));
    if (outward) std::reverse(spans.begin(), spans.end());
    for (const Span& span : spans) {
        // Count how often a line from the copper to the outside crosses the outline.
        const double x = 0.5 * (span.lo + span.hi) + 0.5 * (box.x0 + box.x1);
        const double y = tangent + 0.5 * (box.y0 + box.y1);
        int crossings = 0;
        for_each_edge(board.outline_um, [&](Vec2 a, Vec2 b) {
            if (rule.horizontal) {
                a = swap_xy(a);
                b = swap_xy(b);
            }
            if ((a.y > y) == (b.y > y)) return;
            const double at = a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x);
            if (outward ? at > x : at < x) ++crossings;
        });
        if (crossings == 0) continue;  // outside the board
        if (crossings > 1) return std::nullopt;
        const double pos_val = settle_in_span(span, outward ? span.hi : span.lo);
        PlacerPart trial = part;
        trial.pos_um = rule.horizontal ? Vec2{tangent, pos_val} : Vec2{pos_val, tangent};
        trial.angle_deg = rule.report.angle_deg;
        trial.side = rule.side;
        if (!connector_mating_corridor_ok(board, trial, options, cardinal_edge_dir(rule.report.edge))) {
            return std::nullopt;
        }
        return pos_val;
    }
    return std::nullopt;
}

// Use the same check for the slot search, later moves and final verification.
// Only the selected edge can intersect the courtyard. Keep copper inside the
// real outline, including where the bounding box spans a recess.
bool connector_pose_ok(const PlacerBoard& board, const PlacerPart& part,
                       const ConnectorRule& rule, const PlacerOptions& options, Box courtyard) {
    if (rule.follows_arc) {
        return arc_connector_pose_ok(board, part, rule, options);
    }
    const auto& d = rule.report;
    if (part.side != rule.side || normalize_angle_deg(part.angle_deg) != normalize_angle_deg(d.angle_deg) ||
        !connector_rotation_allowed(part, part.angle_deg)) return false;
    if (d.edge.empty()) return true;
    const double normal = rule.horizontal ? part.pos_um.y : part.pos_um.x;
    double expected = rule.normal_position;
    Box limit = board.outline_bbox();
    if (rule.follows_outline) {
        PlacerPart origin = part;
        origin.pos_um = {0.0, 0.0};
        const Box pads = transform_local_box(origin, connector_copper(part));
        const auto contact = outline_contact(board, rule, part, options, pads,
                                             rule.horizontal ? part.pos_um.x : part.pos_um.y);
        if (!contact) return false;
        expected = *contact;
        // A curved edge crosses the body. Only the body past the copper can overhang.
        limit = {part.pos_um.x + pads.x0, part.pos_um.y + pads.y0,
                 part.pos_um.x + pads.x1, part.pos_um.y + pads.y1};
    }
    if (std::abs(normal - expected) > kCoordEps) return false;
    // A mating tongue can extend beyond the courtyard in the fabrication drawing.
    if (!part.local_body_um.empty()) {
        const Box body = transform_local_box(part, part.local_body_um);
        for (const auto& cut : board.cutouts_um) {
            if (box_intersects_polygon(body, cut)) return false;
        }
        courtyard.add(body);
    }
    if (d.edge == "right") courtyard.x1 = std::min(courtyard.x1, limit.x1);
    if (d.edge == "top") courtyard.y1 = std::min(courtyard.y1, limit.y1);
    if (d.edge == "left") courtyard.x0 = std::max(courtyard.x0, limit.x0);
    if (d.edge == "bottom") courtyard.y0 = std::max(courtyard.y0, limit.y0);
    return box_inside_polygon(courtyard, board.outline_um, 0.0) &&
           copper_bounds_inside(board, part, d.gap_um);
}

// Check the same envelope in the move test and the final legality report.
bool part_hits_keepout(const PlacerPart& part, const Box& courtyard, const PlacerKeepout& ko) {
    if (const auto hit = ko.panel_overlap(part)) return *hit;
    const auto poly = keepout_polygon(ko);
    if (box_hits_keepout(courtyard, ko, poly)) return true;
    for (const auto& pin : part.pins) {
        if (pad_hits_keepout(placer_part_pin_world(part, pin), pin.pad_radius_um, ko, poly)) return true;
    }
    return false;
}

// Single-part exact hard-constraint check against outline, cutouts, keepouts, hard fences,
// hard keep_away, placed parts' courtyards/keepouts, and inter-net pad clearances.
bool is_part_pose_legal(const PlacerBoard& board, const FloorplanSpec& floorplan,
                        const PlacerOptions& options, const CanonicalProblem& cp, int ci,
                        const std::vector<std::uint8_t>& active_mask,
                        PlacementGrid* index = nullptr, PlacementPairCounts* counts = nullptr) {
    const int orig_i = cp.canon_to_orig[static_cast<std::size_t>(ci)];
    const PlacerPart& part = board.parts[static_cast<std::size_t>(orig_i)];
    const Box cw = placer_part_courtyard_world(part);
    if (options.height_limits && !height_pose_allowed(part, *options.height_limits)) return false;
    const std::vector<Box> part_kos = placer_part_keepouts_world(part);

    // 1. An edge connector uses its copper bounds below. A disk around
    // a long, narrow pad can cross the edge even when all copper is clear.
    const auto connector = cp.connectors.find(static_cast<std::size_t>(ci));
    const bool at_edge = connector != cp.connectors.end() && !connector->second.report.edge.empty();
    if (!at_edge) {
        for (const auto& pin : part.pins) {
            const Vec2 wp = placer_part_pin_world(part, pin);
            if (!pad_inside_polygon(wp, pin.pad_radius_um, board.outline_um)) return false;
            for (const auto& cut : board.cutouts_um) {
                if (pad_hits_polygon(wp, pin.pad_radius_um, cut)) return false;
            }
        }
    }

    // 2. Courtyard inside board outline (unless overhanging connector with pads).
    const double edge_rule = at_edge ? 0.0 : placer_edge_rule_um(board, part);
    const double edge_margin = std::max(
        cp.movable[static_cast<std::size_t>(ci)] ? options.outline_margin_um : 0.0, edge_rule);
    if (connector != cp.connectors.end() && !connector_pose_ok(board, part, connector->second, options, cw)) {
        return false;
    }
    if (edge_rule > 0.0 ||
        (!at_edge && !part.allow_body_overhang && (part.pins.empty() || options.require_courtyard_in_outline))) {
        if (!box_inside_polygon(cw, board.outline_um, edge_margin)) return false;
    }

    // An attachment applies as soon as both parts have a pose. Check either
    // endpoint again on each later move, including blocker relocation.
    if (!cp.connector_constraints.part_rules.empty()) {
        const auto orig_ci = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        FloorplanSpec applicable;
        for (const auto& r : cp.connector_constraints.part_rules) {
            const PartMatch m_ref = resolve_part_selector(cp.ids, r.ref);
            const PartMatch m_att = r.attach_to_part.empty()
                                        ? PartMatch{}
                                        : resolve_part_selector(cp.ids, r.attach_to_part);
            const bool is_ref = (m_ref.kind == PartMatchKind::Unique && m_ref.index == orig_ci);
            const bool is_att = (m_att.kind == PartMatchKind::Unique && m_att.index == orig_ci);
            if (!is_ref && !is_att) continue;
            const PartMatch& other_m = is_ref ? m_att : m_ref;
            if (other_m.kind == PartMatchKind::Unique) {
                const auto other = cp.constraint_parts.find(other_m.index);
                if (other != cp.constraint_parts.end() && !active_mask[other->second]) {
                    if (!is_ref) continue;
                    applicable.part_rules.push_back(r);
                    applicable.part_rules.back().attach_to_part.clear();
                    continue;
                }
            }
            applicable.part_rules.push_back(r);
        }
        if (!applicable.part_rules.empty() && !evaluate_part_floorplan_rules(board, applicable).ok) return false;
    }

    // 3. Courtyard clear of cutouts.
    for (const auto& cut : board.cutouts_um) {
        if (box_intersects_polygon(cw, cut) || box_near_polygon(cw, cut, edge_rule)) return false;
    }

    // 4. Courtyard and pads clear of board keepouts on matching side.
    for (const auto& ko : board.keepouts) {
        if (!keepout_applies_to_part(ko, part)) continue;
        if (part_hits_keepout(part, cw, ko)) return false;
    }

    // 5. Hard fences and hard board-side rules (member must stay inside; non-member must stay outside exclusive fence).
    for (const auto& cb : cp.blocks) {
        const auto& blk = floorplan.blocks[static_cast<std::size_t>(cb.spec_idx)];
        const bool has_poly = blk.hard_fence_polygon_um.size() >= 3;
        if ((!has_poly && !blk.hard_fence_um &&
             !(blk.hard_side && blk.preferred_side != PlacerSidePreference::Any)) ||
            cb.members.empty()) {
            continue;
        }
        if (cb.is_member[static_cast<std::size_t>(ci)]) {
            if (blk.hard_side && !part_side_matches_pref(part.side, blk.preferred_side)) return false;
            if (has_poly) {
                if (!box_in_region_poly(cw, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)) return false;
            } else if (blk.hard_fence_um) {
                if (!box_inside_box(cw, blk.hard_fence_um->to_box())) return false;
            }
        } else if (blk.hard_fence_exclusive) {
            if (has_poly) {
                if (box_hits_region_poly(cw, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)) return false;
            } else if (blk.hard_fence_um) {
                if (boxes_strictly_overlap(cw, blk.hard_fence_um->to_box())) return false;
            }
        }
    }

    // 6. Pairwise checks against active parts (courtyard overlap, local keepouts, hard keep_away,
    //    and inter-net pad clearance).
    const auto& net_clr = cp.clearance;
    const auto* candidates = index ? &index->query(collision_bounds(part).inflated(
        cp.collision_margin + kCoordEps)) : nullptr;
    const auto count = candidates ? candidates->size() : board.parts.size();
    for (std::size_t k = 0; k < count; ++k) {
        const int cj = candidates ? (*candidates)[k] : static_cast<int>(k);
        if (cj == ci || !active_mask[static_cast<std::size_t>(cj)]) continue;
        if (counts) ++counts->legalizer;
        const PlacerPart& other =
            board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(cj)])];
        const Box other_cw = placer_part_courtyard_world(other);

        if (parts_share_side(part, other)) {
            const double req_margin = placer_pair_gap_um(board, part, other, options);
            if (boxes_violate_margin(cw, other_cw, req_margin)) return false;

            // Footprint-owned local keepouts (e.g. antenna keepout).
            for (const Box& lko : placer_part_keepouts_world(other)) {
                if (boxes_strictly_overlap(cw, lko)) return false;
                const auto poly = box_to_polygon(lko);
                for (const auto& pin : part.pins) {
                    if (pad_hits_polygon(placer_part_pin_world(part, pin), pin.pad_radius_um, poly)) {
                        return false;
                    }
                }
            }
            for (const Box& lko : part_kos) {
                if (boxes_strictly_overlap(other_cw, lko)) return false;
                const auto poly = box_to_polygon(lko);
                for (const auto& pin : other.pins) {
                    if (pad_hits_polygon(placer_part_pin_world(other, pin), pin.pad_radius_um, poly)) {
                        return false;
                    }
                }
            }
        }

        // Hard inter-block keep_away constraints.
        for (const auto& ka : floorplan.keep_away) {
            if (!ka.hard) continue;
            const auto it_a = cp.block_name_to_idx.find(ka.block_a);
            const auto it_b = cp.block_name_to_idx.find(ka.block_b);
            if (it_a == cp.block_name_to_idx.end() || it_b == cp.block_name_to_idx.end()) continue;
            const auto& ma = cp.blocks[static_cast<std::size_t>(it_a->second)].is_member;
            const auto& mb = cp.blocks[static_cast<std::size_t>(it_b->second)].is_member;
            const bool pair_matches =
                (ma[static_cast<std::size_t>(ci)] && mb[static_cast<std::size_t>(cj)]) ||
                (mb[static_cast<std::size_t>(ci)] && ma[static_cast<std::size_t>(cj)]);
            if (pair_matches && box_box_distance(cw, other_cw) < ka.min_distance_um - kCoordEps) {
                return false;
            }
        }

        // Inter-net pad clearance floors.
        if (!net_clr.empty() && parts_share_side(part, other)) {
            for (const auto& p1 : part.pins) {
                if (p1.net_name.empty()) continue;
                const auto it1 = net_clr.find(p1.net_name);
                const double c1 = (it1 != net_clr.end()) ? it1->second : 0.0;
                const Vec2 w1 = placer_part_pin_world(part, p1);
                for (const auto& p2 : other.pins) {
                    if (p2.net_name.empty() || p2.net_name == p1.net_name) continue;
                    const auto it2 = net_clr.find(p2.net_name);
                    const double c2 = (it2 != net_clr.end()) ? it2->second : 0.0;
                    const double req = std::max(c1, c2);
                    if (req <= 0.0) continue;
                    const Vec2 w2 = placer_part_pin_world(other, p2);
                    const double gap = norm(w1 - w2) - p1.pad_radius_um - p2.pad_radius_um;
                    if (gap < req - kCoordEps) return false;
                }
            }
        }
    }
    return true;
}

Box feasible_search_bounds(const PlacerBoard& board, const FloorplanSpec& floorplan,
                           const CanonicalProblem& cp, int ci) {
    Box bounds = cp.outline_bbox;
    for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
        const auto& blk = floorplan.blocks[static_cast<std::size_t>(cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
        const bool has_poly = blk.hard_fence_polygon_um.size() >= 3;
        if (has_poly || blk.hard_fence_um) {
            const Box fb = has_poly ? polygon_bbox(blk.hard_fence_polygon_um) : blk.hard_fence_um->to_box();
            bounds.x0 = std::max(bounds.x0, fb.x0);
            bounds.y0 = std::max(bounds.y0, fb.y0);
            bounds.x1 = std::min(bounds.x1, fb.x1);
            bounds.y1 = std::min(bounds.y1, fb.y1);
        }
    }
    (void)board;
    return bounds;
}

struct LegalPoseCandidate {
    bool found = false;
    Vec2 pos{0.0, 0.0};
    double angle = 0.0;
    PlacerSide side = PlacerSide::Front;
    double cost = std::numeric_limits<double>::infinity();
    double disp = std::numeric_limits<double>::infinity();
    double excess_um = 0.0;
};

bool candidate_better(const LegalPoseCandidate& a, const LegalPoseCandidate& b) {
    if (!b.found) return a.found;
    if (!a.found) return false;
    if (std::abs(a.excess_um - b.excess_um) > kCoordEps) return a.excess_um < b.excess_um;
    if (std::abs(a.cost - b.cost) > 1e-6) return a.cost < b.cost;
    if (std::abs(a.disp - b.disp) > 1e-6) return a.disp < b.disp;
    if (a.side != b.side) return static_cast<int>(a.side) < static_cast<int>(b.side);
    if (std::abs(a.angle - b.angle) > 1e-6) return a.angle < b.angle;
    if (std::abs(a.pos.y - b.pos.y) > 1e-6) return a.pos.y < b.pos.y;
    return a.pos.x < b.pos.x;
}

// Put the pose of a part back at the end of a search.
class PoseGuard {
    PlacerPart& part;
    Vec2 pos;
    double angle;
    PlacerSide side;

public:
    explicit PoseGuard(PlacerPart& p) : part(p), pos(p.pos_um), angle(p.angle_deg), side(p.side) {}
    PoseGuard(const PoseGuard&) = delete;
    PoseGuard& operator=(const PoseGuard&) = delete;
    ~PoseGuard() {
        part.pos_um = pos;
        part.angle_deg = angle;
        part.side = side;
    }
};

// Nearest moves a part as little as possible. Pack uses the lowest free position.
enum class SlotOrder { Nearest, Pack };

void sort_unique(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}

// Slide an edge connector along the outline. Try each grid line and each line where
// the courtyard touches another courtyard or a side of the outline.
LegalPoseCandidate find_edge_slot(PlacerBoard& board, const FloorplanSpec& floorplan,
                                  const PlacerOptions& options, const CanonicalProblem& cp,
                                  int ci, Vec2 target, const std::vector<std::uint8_t>& active_mask,
                                  PlacementGrid& index, PlacementPairCounts* counts, SlotOrder order) {
    PlacerPart& part =
        board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
    const ConnectorRule& rule = cp.connectors.at(static_cast<std::size_t>(ci));
    LegalPoseCandidate best;
    if (!part.copper_bounds_complete) return best;
    const PoseGuard guard(part);
    part.pos_um = {0.0, 0.0};
    part.angle_deg = rule.report.angle_deg;
    part.side = rule.side;
    const Box pads = transform_local_box(part, connector_copper(part));
    auto along = [&](const Box& b) { return rule.horizontal ? Span{b.x0, b.x1} : Span{b.y0, b.y1}; };
    const Span body = along(placer_part_courtyard_world(part));
    const Span bounds = along(cp.outline_bbox);
    const double wanted = rule.horizontal ? target.x : target.y;

    std::vector<double> tangents{std::clamp(std::round(wanted), bounds.lo, bounds.hi)};
    const double grid = options.placement_grid_um > kCoordEps ? options.placement_grid_um : 1.0;
    const double step = std::max(grid, (bounds.hi - bounds.lo) / 1024.0);
    for (double t = bounds.lo; t <= bounds.hi + kCoordEps; t += step) tangents.push_back(t);
    for (const auto& r : cp.connector_constraints.part_rules) {
        if (r.ref != part.ref || !r.fixed_point_um) continue;
        tangents.push_back(rule.horizontal ? r.fixed_point_um->x : r.fixed_point_um->y);
    }
    auto touch = [&](const Span& other, double margin) {
        tangents.push_back(round_up_um(other.hi + margin - body.lo));
        tangents.push_back(round_down_um(other.lo - margin - body.hi));
    };
    for (std::size_t j = 0; j < active_mask.size(); ++j) {
        if (!active_mask[j] || j == static_cast<std::size_t>(ci)) continue;
        const auto& other = board.parts[static_cast<std::size_t>(cp.canon_to_orig[j])];
        if (!parts_share_side(part, other)) continue;
        touch(along(placer_part_courtyard_world(other)), placer_pair_gap_um(board, part, other, options));
        for (const Box& ko : placer_part_keepouts_world(other)) touch(along(ko), 0.0);
    }
    for (const Vec2& p : board.outline_um) {
        const double side = rule.horizontal ? p.x : p.y;
        touch({side, side}, 0.0);
    }
    sort_unique(tangents);

    for (double t : tangents) {
        const auto normal = outline_contact(board, rule, part, options, pads, t);
        if (!normal) continue;
        part.pos_um = rule.horizontal ? Vec2{t, *normal} : Vec2{*normal, t};
        if (!is_part_pose_legal(board, floorplan, options, cp, ci, active_mask, &index, counts)) continue;
        LegalPoseCandidate cand;
        cand.found = true;
        cand.pos = part.pos_um;
        cand.angle = part.angle_deg;
        cand.side = part.side;
        cand.disp = norm(cand.pos - target);
        cand.cost = order == SlotOrder::Pack ? t
                                             : cand.disp + 0.35 * compute_incident_hpwl(board, cp, ci);
        if (candidate_better(cand, best)) best = cand;
        if (order == SlotOrder::Pack) break;
    }
    return best;
}

// Slide a connector along curved outline edges, aligning its mating face with the exact outward
// unit normal (or closest permitted angle) and seating its oriented copper at the required gap.
LegalPoseCandidate find_arc_edge_slot(PlacerBoard& board, const FloorplanSpec& floorplan,
                                      const PlacerOptions& options, const CanonicalProblem& cp,
                                      int ci, Vec2 target, const std::vector<std::uint8_t>& active_mask,
                                      PlacementGrid& index, PlacementPairCounts* counts,
                                      SlotOrder order) {
    PlacerPart& part =
        board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
    const ConnectorRule& rule = cp.connectors.at(static_cast<std::size_t>(ci));
    LegalPoseCandidate best;
    if (!part.copper_bounds_complete) return best;
    const PoseGuard guard(part);

    const Box copper = connector_copper(part);
    const Box& fab = part.local_body_um;
    const Box& body = (fab.x1 > fab.x0 && fab.y1 > fab.y0) ? fab : part.local_courtyard_um;
    const int face = mating_face(body, copper);

    std::vector<Vec2> boundary_samples;
    if (const auto c_target =
            nearest_outline_point_and_normal(target, board.outline_um, board.outline_arcs_um);
        c_target.valid) {
        boundary_samples.push_back(c_target.point_um);
    }
    for (const auto& r : cp.connector_constraints.part_rules) {
        if (r.ref != part.ref || !r.fixed_point_um) continue;
        if (const auto c_fp = nearest_outline_point_and_normal(
                *r.fixed_point_um, board.outline_um, board.outline_arcs_um);
            c_fp.valid) {
            boundary_samples.push_back(c_fp.point_um);
        }
    }
    if (!board.outline_arcs_um.empty()) {
        for (const OutlineArcEdge& arc : board.outline_arcs_um) {
            if (arc.is_full_circle && arc.radius_um > 1e-3) {
                for (int k = 0; k < 72; ++k) {
                    const double a = (2.0 * kPi * k) / 72.0;
                    boundary_samples.push_back(
                        {arc.center.x + arc.radius_um * std::cos(a),
                         arc.center.y + arc.radius_um * std::sin(a)});
                }
            } else if (arc.radius_um > 1e-3) {
                const double ang_a = std::atan2(arc.a.y - arc.center.y, arc.a.x - arc.center.x);
                const double ang_m = std::atan2(arc.mid.y - arc.center.y, arc.mid.x - arc.center.x);
                const double ang_b = std::atan2(arc.b.y - arc.center.y, arc.b.x - arc.center.x);
                auto norm_pos = [](double d) {
                    while (d < 0.0) d += 2.0 * kPi;
                    while (d >= 2.0 * kPi) d -= 2.0 * kPi;
                    return d;
                };
                const double ccw_am = norm_pos(ang_m - ang_a);
                const double ccw_ab = norm_pos(ang_b - ang_a);
                const double sweep = (ccw_am <= ccw_ab) ? ccw_ab : (ccw_ab - 2.0 * kPi);
                const int steps = std::clamp(
                    static_cast<int>(std::ceil(std::abs(sweep) / (5.0 * kPi / 180.0))), 8, 72);
                for (int k = 0; k <= steps; ++k) {
                    const double a = ang_a + sweep * (static_cast<double>(k) / steps);
                    boundary_samples.push_back(
                        {arc.center.x + arc.radius_um * std::cos(a),
                         arc.center.y + arc.radius_um * std::sin(a)});
                }
            }
        }
    } else {
        const std::size_t n = board.outline_um.size();
        for (std::size_t i = 0; i < n; ++i) {
            boundary_samples.push_back(board.outline_um[i]);
            boundary_samples.push_back((board.outline_um[i] + board.outline_um[(i + 1) % n]) * 0.5);
        }
    }

    const double max_part_ext =
        std::hypot(std::max(std::abs(body.x0), std::abs(body.x1)),
                   std::max(std::abs(body.y0), std::abs(body.y1))) +
        rule.report.gap_um + 500.0;
    const double max_search_inset = std::min(cp.board_span * 0.5, max_part_ext + 4000.0);

    for (const Vec2& q : boundary_samples) {
        const OutlineEdgeContact contact =
            nearest_outline_point_and_normal(q, board.outline_um, board.outline_arcs_um);
        if (!contact.valid) continue;
        if (rule.arc_edge_sector) {
            const Vec2 sector_dir = cardinal_edge_dir(kEdges[static_cast<std::size_t>(*rule.arc_edge_sector)]);
            if (dot(contact.outward_normal, sector_dir) <= 0.5) continue;
        }

        PlacerSide side = part.side;
        double angle = part.angle_deg;
        if (!closest_arc_pose_for_normal(part, options, rule, face, contact.outward_angle_deg,
                                         side, angle)) {
            continue;
        }
        part.side = side;
        part.angle_deg = angle;

        // Compute tightest inset along -outward_normal where copper and non-mating body fit.
        part.pos_um = {0.0, 0.0};
        double max_cu_proj = -std::numeric_limits<double>::infinity();
        for (const Vec2& c : oriented_box_corners(part, copper)) {
            max_cu_proj = std::max(max_cu_proj, dot(c, contact.outward_normal));
        }
        double lo = max_cu_proj + rule.report.gap_um - 10.0;
        double hi = max_search_inset;
        auto fits_at = [&](double inset) {
            part.pos_um = contact.point_um - contact.outward_normal * inset;
            return oriented_copper_bounds_inside(board, part, rule.report.gap_um) &&
                   arc_non_mating_body_inside(board, part, face);
        };
        if (!fits_at(hi)) {
            // Try a couple of intermediate depths for concave/narrow shapes before giving up.
            bool found_hi = false;
            for (double frac : {0.25, 0.5, 0.75}) {
                const double mid = lo + frac * (hi - lo);
                if (fits_at(mid)) {
                    hi = mid;
                    found_hi = true;
                    break;
                }
            }
            if (!found_hi) continue;
        }
        if (fits_at(lo)) continue;
        for (int iter = 0; iter < 24; ++iter) {
            const double mid = 0.5 * (lo + hi);
            if (fits_at(mid)) hi = mid;
            else lo = mid;
        }
        part.pos_um = contact.point_um - contact.outward_normal * (hi + 0.25);
        if (!is_part_pose_legal(board, floorplan, options, cp, ci, active_mask, &index, counts)) {
            continue;
        }
        LegalPoseCandidate cand;
        cand.found = true;
        cand.pos = part.pos_um;
        cand.angle = part.angle_deg;
        cand.side = part.side;
        cand.disp = norm(cand.pos - target);
        cand.cost = order == SlotOrder::Pack ? contact.outward_angle_deg
                                             : cand.disp + 0.35 * compute_incident_hpwl(board, cp, ci);
        if (candidate_better(cand, best)) best = cand;
        if (order == SlotOrder::Pack) break;
    }
    return best;
}

// Find the nearest (or the lowest) free position between exact courtyards and outline.
// Each row is a grid line or a line where the courtyard touches an obstacle above or
// below. In a row, solve for the free intervals and not for sample points. If all the
// obstacles are rectangles, a free region always has a corner on one of these rows.
LegalPoseCandidate find_exact_slot(PlacerBoard& board, const FloorplanSpec& floorplan,
                                   const PlacerOptions& options, const CanonicalProblem& cp,
                                   int ci, Vec2 target, double target_angle,
                                   const std::vector<std::uint8_t>& active_mask,
                                   PlacementGrid& index, PlacementPairCounts* counts, SlotOrder order) {
    PlacerPart& part =
        board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
    LegalPoseCandidate best;
    const PoseGuard guard(part);

    std::vector<PlacerSide> sides = allowed_sides_for_part(cp, floorplan, ci, part, options);
    std::vector<double> angles;
    if (const auto header = cp.connectors.find(static_cast<std::size_t>(ci)); header != cp.connectors.end()) {
        sides = {header->second.side};
        angles = {header->second.report.angle_deg};
    } else {
        for (int r : effective_allowed_rotations(part)) angles.push_back(r);
        const double preferred = std::round(normalize_angle_deg(target_angle));
        std::stable_partition(angles.begin(), angles.end(), [&](double a) { return a == preferred; });
    }
    const double grid = options.placement_grid_um > kCoordEps ? options.placement_grid_um : 1.0;
    const bool inside = !part.allow_body_overhang &&
                        (part.pins.empty() || options.require_courtyard_in_outline);
    const bool pack = order == SlotOrder::Pack;

    struct Obstacle {
        Box box;
        double margin;
    };
    for (PlacerSide side : sides) {
        for (double angle : angles) {
            part.pos_um = {0.0, 0.0};
            part.angle_deg = angle;
            part.side = side;
            const Box cw = placer_part_courtyard_world(part);
            const double edge_rule = placer_edge_rule_um(board, part);
            const bool contained = inside || edge_rule > 0.0;
            const double edge_margin = std::max(std::max(0.0, options.outline_margin_um), edge_rule);

            Box domain = cp.outline_bbox;
            if (contained) {
                domain = {domain.x0 + edge_margin - cw.x0, domain.y0 + edge_margin - cw.y0,
                          domain.x1 - edge_margin - cw.x1, domain.y1 - edge_margin - cw.y1};
            }
            std::vector<Obstacle> obstacles;
            std::vector<const std::vector<Vec2>*> fence_polys;
            for (const auto& cb : cp.blocks) {
                const auto& blk = floorplan.blocks[static_cast<std::size_t>(cb.spec_idx)];
                const bool has_poly = blk.hard_fence_polygon_um.size() >= 3;
                if ((!has_poly && !blk.hard_fence_um) || cb.members.empty()) continue;
                const Box fence = has_poly ? polygon_bbox(blk.hard_fence_polygon_um)
                                           : blk.hard_fence_um->to_box();
                if (cb.is_member[static_cast<std::size_t>(ci)]) {
                    domain.x0 = std::max(domain.x0, fence.x0 - cw.x0);
                    domain.y0 = std::max(domain.y0, fence.y0 - cw.y0);
                    domain.x1 = std::min(domain.x1, fence.x1 - cw.x1);
                    domain.y1 = std::min(domain.y1, fence.y1 - cw.y1);
                    if (has_poly) {
                        fence_polys.push_back(&blk.hard_fence_polygon_um);
                        for (const auto& ring : blk.hard_fence_cutouts_um) {
                            if (ring.size() >= 3) fence_polys.push_back(&ring);
                        }
                    }
                } else if (blk.hard_fence_exclusive) {
                    obstacles.push_back({fence, 0.0});
                }
            }
            if (domain.x1 < domain.x0 - kCoordEps || domain.y1 < domain.y0 - kCoordEps) continue;
            domain.x1 = std::max(domain.x0, domain.x1);
            domain.y1 = std::max(domain.y0, domain.y1);
            for (std::size_t j = 0; j < active_mask.size(); ++j) {
                if (!active_mask[j] || j == static_cast<std::size_t>(ci)) continue;
                const auto& other = board.parts[static_cast<std::size_t>(cp.canon_to_orig[j])];
                if (!parts_share_side(part, other)) continue;
                obstacles.push_back({placer_part_courtyard_world(other), placer_pair_gap_um(board, part, other, options)});
                for (const Box& ko : placer_part_keepouts_world(other)) obstacles.push_back({ko, 0.0});
            }

            struct Wall {
                Vec2 a, b;
                double margin;
            };
            std::vector<Wall> walls;  // cutouts and keepouts
            std::vector<double> rows{std::clamp(std::round(target.y), domain.y0, domain.y1), domain.y0};
            auto touch = [&](double y0, double y1, double margin) {
                rows.push_back(round_up_um(y1 + margin - cw.y0));
                rows.push_back(round_down_um(y0 - margin - cw.y1));
            };
            auto add_wall = [&](const std::vector<Vec2>& poly, double margin) {
                for_each_edge(poly, [&](Vec2 a, Vec2 b) { walls.push_back({a, b, margin}); });
                const Box box = polygon_bbox(poly);
                touch(box.y0, box.y1, margin);
            };
            for (const auto& cut : board.cutouts_um) add_wall(cut, edge_rule);
            for (const auto& ko : board.keepouts) {
                if (!keepout_applies_to_part(ko, part)) continue;
                add_wall(keepout_polygon(ko), 0.0);
                for (const auto& ring : ko.cutouts_um) add_wall(ring, 0.0);
            }
            for (const auto* fpoly : fence_polys) add_wall(*fpoly, 0.0);
            for (const auto& o : obstacles) touch(o.box.y0, o.box.y1, o.margin);
            if (contained) {
                for_each_edge(board.outline_um, [&](Vec2 a, Vec2 b) {
                    if (std::abs(a.y - b.y) <= kCoordEps) touch(a.y, a.y, edge_margin);
                });
            }
            const double row_step = std::max(grid, (domain.y1 - domain.y0) / 256.0);
            for (double y = domain.y0; y <= domain.y1 + kCoordEps; y += row_step) rows.push_back(y);
            sort_unique(rows);
            std::erase_if(rows, [&](double y) {
                return y < domain.y0 - kCoordEps || y > domain.y1 + kCoordEps;
            });
            if (!pack) {
                std::stable_sort(rows.begin(), rows.end(), [&](double a, double b) {
                    return std::abs(a - target.y) < std::abs(b - target.y);
                });
            }

            const double column_step = std::max(grid, (domain.x1 - domain.x0) / 256.0);
            for (double y : rows) {
                if (options.cancelled()) break;
                // Pack compares the top of the courtyard, so that a flat turn wins.
                if ((pack ? y + cw.y1 : std::abs(y - target.y)) >= best.cost) break;
                std::vector<Span> blocked;
                auto block = [&](const std::optional<Span>& span) {
                    if (span) blocked.push_back(*span);
                };
                for (const auto& o : obstacles) block(blocked_by_box(cw, y, o.margin, o.box));
                for (const auto& w : walls) block(blocked_by_segment(cw, y, w.margin, w.a, w.b));
                if (contained) {
                    for_each_edge(board.outline_um, [&](Vec2 a, Vec2 b) {
                        block(blocked_by_segment(cw, y, edge_margin, a, b));
                    });
                }
                const double wanted = pack ? domain.x0 : target.x;
                std::vector<double> columns;
                for (const Span& span : free_spans({domain.x0, domain.x1}, std::move(blocked))) {
                    columns.push_back(settle_in_span(span, wanted));
                    // Pads, attachments and local keepouts can still refuse the best column.
                    for (double x = std::ceil(span.lo / column_step) * column_step; x <= span.hi;
                         x += column_step) {
                        columns.push_back(x);
                    }
                }
                std::stable_sort(columns.begin(), columns.end(), [&](double a, double b) {
                    return std::abs(a - wanted) < std::abs(b - wanted);
                });
                for (double x : columns) {
                    const double disp = norm(Vec2{x, y} - target);
                    const double cost = pack ? y + cw.y1 : disp;
                    if (cost >= best.cost) break;
                    part.pos_um = {x, y};
                    if (!is_part_pose_legal(board, floorplan, options, cp, ci, active_mask, &index, counts)) {
                        continue;
                    }
                    best = {true, part.pos_um, angle, side, cost, disp};
                    break;
                }
            }
        }
        if (best.found) break;
    }
    return best;
}

// Find the legal pose with the lowest cost of the decoupling rule. Try the grid positions round the
// supply pin, the lowest cost first. The part keeps its pose. Ignore a pose that costs
// `max_cost` or more, or that is farther than `max_distance` from the pin.
LegalPoseCandidate find_decoupling_slot(PlacerBoard& board, const FloorplanSpec& floorplan,
                                        const PlacerOptions& options, const CanonicalProblem& cp,
                                        int ci, const std::vector<std::uint8_t>& active_mask,
                                        PlacementGrid* index, PlacementPairCounts* counts,
                                        double max_cost = std::numeric_limits<double>::infinity(),
                                        double max_distance = std::numeric_limits<double>::infinity(),
                                        const DecouplingTerm* focus = nullptr) {
    const DecouplingTerm& term = focus ? *focus : *cp.pull_of(ci);
    PlacerPart& cap = board.parts[static_cast<std::size_t>(term.cap)];
    const PlacerPart& ic = board.parts[static_cast<std::size_t>(term.ic)];
    const PoseGuard guard(cap);
    const Box bounds = feasible_search_bounds(board, floorplan, cp, ci);
    if (bounds.empty()) return {};
    const double grid = options.placement_grid_um > kCoordEps ? options.placement_grid_um : 1.0;
    const Box& cy = cap.local_courtyard_um;
    const double cap_size = std::max(cy.x1 - cy.x0, cy.y1 - cy.y0);
    const Box ic_box = placer_part_courtyard_world(ic);
    double gap = options.courtyard_margin_um;
    for (PlacerSide side : effective_allowed_sides(cap, options)) {
        cap.side = side;
        gap = std::max(gap, placer_pair_gap_um(board, cap, ic, options));
    }

    std::vector<LegalPoseCandidate> poses;
    std::set<std::pair<double, double>> seen;
    for (int s : term.ic_supply) {
        const Vec2 pin = placer_part_pin_world(ic, ic.pins[static_cast<std::size_t>(s)]);
        // The search must reach past the nearest side of the IC.
        const double to_side = std::max(0.0, std::min({pin.x - ic_box.x0, ic_box.x1 - pin.x,
                                                       pin.y - ic_box.y0, ic_box.y1 - pin.y}));
        double reach = std::max(term.limit_um, to_side + term.escape_um) + cap_size + gap;
        // Without a gap rule, 64 steps of the default grid are sufficient.
        if (gap <= options.courtyard_margin_um) {
            reach = std::min(reach, 64.0 * std::max(grid, PlacerOptions{}.placement_grid_um));
        }
        // Use a larger step if 64 steps of the grid do not cover the reach.
        const double step = grid * std::max(1.0, std::ceil(reach / (64.0 * grid)));
        const int rings = static_cast<int>(std::ceil(reach / step));
        const Vec2 center{snap_to_grid(pin.x, grid), snap_to_grid(pin.y, grid)};
        for (int dy = -rings; dy <= rings; ++dy) {
            for (int dx = -rings; dx <= rings; ++dx) {
                const Vec2 pos{center.x + dx * step, center.y + dy * step};
                if (pos.x < bounds.x0 || pos.x > bounds.x1 || pos.y < bounds.y0 || pos.y > bounds.y1) continue;
                if (term.ic_supply.size() > 1 && !seen.insert({pos.x, pos.y}).second) continue;
                cap.pos_um = pos;
                for (PlacerSide side : effective_allowed_sides(cap, options)) {
                    cap.side = side;
                    for (int angle : effective_allowed_rotations(cap)) {
                        cap.angle_deg = static_cast<double>(angle);
                        if (parts_share_side(cap, ic) &&
                            boxes_strictly_overlap(placer_part_courtyard_world(cap), ic_box)) {
                            continue;
                        }
                        const DecouplingDistance d = decoupling_distance(board, term);
                        const double cost = cp.pin_cost(board, ci);
                        if (cost >= max_cost || d.supply > max_distance) continue;
                        poses.push_back({true, pos, cap.angle_deg, side, cost, d.supply});
                    }
                }
            }
        }
    }
    std::sort(poses.begin(), poses.end(), [](const LegalPoseCandidate& a, const LegalPoseCandidate& b) {
        // Round the cost, because candidate_better() has a tolerance and is not a strict order.
        const auto key = [](const LegalPoseCandidate& c) {
            return std::tuple(std::round(c.cost * 1e3), std::round(c.disp * 1e3), static_cast<int>(c.side),
                              c.angle, c.pos.y, c.pos.x);
        };
        return key(a) < key(b);
    });
    for (const LegalPoseCandidate& pose : poses) {
        cap.pos_um = pose.pos;
        cap.angle_deg = pose.angle;
        cap.side = pose.side;
        if (apply_part_bounds(board, cp, ci, false, &active_mask) > kCoordEps) continue;
        if (is_part_pose_legal(board, floorplan, options, cp, ci, active_mask, index, counts)) return pose;
    }
    return {};
}

PlacerSide layout_side(const PlacerPart& ic, const LayoutTarget& target) {
    return (ic.side == PlacerSide::Front) == target.opposite_side ? PlacerSide::Back : PlacerSide::Front;
}

// The vector between two points of the footprint, on the board.
Vec2 world_vector(const PlacerPart& part, Vec2 local) {
    return transform_local_point(part, local) - part.pos_um;
}

double vector_angle_deg(Vec2 v) { return std::atan2(v.y, v.x) * 180.0 / kPi; }

double angle_between_deg(double a, double b) { return std::abs(std::remainder(a - b, 360.0)); }

// The angle of the part in the example, for the present side of the part.
double layout_angle(const PlacerPart& part, const PlacerPart& ic, const LayoutTarget& target) {
    const double rad = *target.angle_deg * (kPi / 180.0);
    Vec2 pads = part.pins[static_cast<std::size_t>(target.second_pad)].local_pos_um -
                part.pins[static_cast<std::size_t>(target.first_pad)].local_pos_um;
    if (part.side == PlacerSide::Back) pads.x = -pads.x;
    const double angle = normalize_angle_deg(vector_angle_deg(world_vector(ic, {std::cos(rad), std::sin(rad)})) -
                                             vector_angle_deg(pads));
    // Remove the rounding error of the trigonometry. KiCad files have six digits.
    return normalize_angle_deg(std::round(angle * 1e6) / 1e6);
}

Vec2 pads_center_um(const PlacerPart& part) {
    Box box;
    for (const PlacerPin& pin : part.pins) box.add(pin.local_pos_um);
    return {0.5 * (box.x0 + box.x1), 0.5 * (box.y0 + box.y1)};
}

// The position of the footprint that puts the center of its pads on the target.
Vec2 layout_position(const PlacerPart& part, const PlacerPart& ic, const LayoutTarget& target) {
    return transform_local_point(ic, target.offset_um) - world_vector(part, pads_center_um(part));
}

double pull_distance(const PlacerBoard& board, const LayoutTerm& term, const LayoutTerm::Pull& pull) {
    const PlacerPart& part = board.parts[static_cast<std::size_t>(term.part)];
    const PlacerPart& anchor = board.parts[static_cast<std::size_t>(pull.anchor)];
    const Vec2 at = placer_part_pin_world(part, part.pins[static_cast<std::size_t>(pull.pad)]);
    double best = std::numeric_limits<double>::infinity();
    for (const int pad : pull.anchor_pads) {
        best = std::min(best, norm(placer_part_pin_world(anchor, anchor.pins[static_cast<std::size_t>(pad)]) - at));
    }
    return best;
}

double direction_error_deg(const PlacerPart& part, const PlacerPart& ic, const LayoutTarget& target) {
    const Vec2 to = transform_local_point(part, pads_center_um(part)) - transform_local_point(ic, pads_center_um(ic));
    return angle_between_deg(vector_angle_deg(to), vector_angle_deg(world_vector(ic, *target.direction)));
}

// The distance that a pose is from the example, in um. An error in the angle costs up to 1 mm.
double layout_cost(const PlacerBoard& board, const LayoutTerm& term, const LayoutTarget& target) {
    const PlacerPart& part = board.parts[static_cast<std::size_t>(term.part)];
    const PlacerPart& ic = board.parts[static_cast<std::size_t>(term.ic)];
    const auto turn_cost = [](double error_deg) { return 500.0 * (1.0 - std::cos(error_deg * (kPi / 180.0))); };
    double cost = 0.0;
    if (target.exact) {
        cost = norm(transform_local_point(part, pads_center_um(part)) - transform_local_point(ic, target.offset_um));
        if (target.angle_deg) return cost + turn_cost(angle_between_deg(part.angle_deg, layout_angle(part, ic, target)));
        // The source gives no angle. The pads then select it.
        for (const auto& pull : term.pulls) cost += 1e-3 * pull_distance(board, term, pull);
        return cost;
    }
    for (const auto& pull : term.pulls) cost += pull_distance(board, term, pull);
    if (target.direction) cost += turn_cost(direction_error_deg(part, ic, target));
    return cost;
}

std::vector<double> layout_angles(const PlacerPart& part, const PlacerPart& ic, const LayoutTarget& target) {
    std::vector<double> out;
    for (const int angle : effective_allowed_rotations(part)) out.push_back(static_cast<double>(angle));
    if (!target.exact || !target.angle_deg) return out;
    const double wanted = layout_angle(part, ic, target);
    const auto same = [&](double a) { return angle_between_deg(a, wanted) < 1e-6; };
    // An IC can have an angle that is not a quarter turn. Its parts then turn with it.
    if (std::none_of(out.begin(), out.end(), same) && part.allowed_rotations_deg.empty()) out.push_back(wanted);
    std::stable_sort(out.begin(), out.end(), [&](double a, double b) { return same(a) > same(b); });
    return out;
}

// Find the legal pose that is nearest to the example. First try the position of the source. The part
// keeps its pose. With `exact_only`, do not search. Ignore a pose that has a pad more than
// `max_distance` from its anchor.
LegalPoseCandidate find_layout_slot(PlacerBoard& board, const FloorplanSpec& floorplan,
                                    const PlacerOptions& options, const CanonicalProblem& cp,
                                    const LayoutTerm& term, const std::vector<std::uint8_t>& active_mask,
                                    PlacementGrid* index, PlacementPairCounts* counts, bool exact_only = false,
                                    double max_distance = std::numeric_limits<double>::infinity()) {
    const LayoutTarget& target = floorplan.layout.targets[static_cast<std::size_t>(term.target)];
    PlacerPart& part = board.parts[static_cast<std::size_t>(term.part)];
    const PlacerPart& ic = board.parts[static_cast<std::size_t>(term.ic)];
    const int ci = cp.orig_to_canon[static_cast<std::size_t>(term.part)];
    const PoseGuard guard(part);
    const Box bounds = feasible_search_bounds(board, floorplan, cp, ci);
    if (bounds.empty()) return {};
    const auto sides = effective_allowed_sides(part, options);
    if (std::find(sides.begin(), sides.end(), layout_side(ic, target)) != sides.end()) part.side = layout_side(ic, target);
    const std::vector<double> angles = layout_angles(part, ic, target);

    std::vector<LegalPoseCandidate> poses;
    const auto consider = [&](Vec2 pos, double angle) {
        part.pos_um = pos;
        part.angle_deg = angle;
        for (const auto& pull : term.pulls) {
            if (pull_distance(board, term, pull) > max_distance) return;
        }
        poses.push_back({true, pos, angle, part.side, layout_cost(board, term, target), 0.0});
    };
    const auto first_legal = [&]() -> LegalPoseCandidate {
        std::sort(poses.begin(), poses.end(), [](const LegalPoseCandidate& a, const LegalPoseCandidate& b) {
            const auto key = [](const LegalPoseCandidate& c) {
                return std::tuple(std::round(c.cost * 1e3), c.angle, c.pos.y, c.pos.x);
            };
            return key(a) < key(b);
        });
        for (const LegalPoseCandidate& pose : poses) {
            part.pos_um = pose.pos;
            part.angle_deg = pose.angle;
            if (apply_part_bounds(board, cp, ci, false, &active_mask) > kCoordEps) continue;
            if (is_part_pose_legal(board, floorplan, options, cp, ci, active_mask, index, counts)) return pose;
        }
        return {};
    };

    if (target.exact) {
        for (const double angle : angles) {
            part.angle_deg = angle;
            if (target.angle_deg && angle_between_deg(angle, layout_angle(part, ic, target)) > 1e-6) continue;
            consider(layout_position(part, ic, target), angle);
        }
        const LegalPoseCandidate slot = first_legal();
        if (slot.found || exact_only) return slot;
        poses.clear();
    }

    const double grid = options.placement_grid_um > kCoordEps ? options.placement_grid_um : 1.0;
    const auto size = [](const Box& b) { return std::max(b.x1 - b.x0, b.y1 - b.y0); };
    // The search must reach past the IC and past the part.
    const double reach = size(ic.local_courtyard_um) + size(part.local_courtyard_um) + 2000.0 +
                         placer_pair_gap_um(board, part, ic, options);
    const double step = grid * std::max(1.0, std::ceil(reach / (48.0 * grid)));
    const int rings = static_cast<int>(std::ceil(reach / step));
    const auto search_round = [&](Vec2 center, double angle) {
        for (int dy = -rings; dy <= rings; ++dy) {
            for (int dx = -rings; dx <= rings; ++dx) {
                const Vec2 pos{center.x + dx * step, center.y + dy * step};
                if (pos.x < bounds.x0 || pos.x > bounds.x1 || pos.y < bounds.y0 || pos.y > bounds.y1) continue;
                consider(pos, angle);
            }
        }
    };
    for (const double angle : angles) {
        part.angle_deg = angle;
        if (target.exact) {
            search_round(layout_position(part, ic, target), angle);
            continue;
        }
        // The first pull is the first terminal of the source. Its nearest anchor pads are the centers.
        const PlacerPart& anchor = board.parts[static_cast<std::size_t>(term.pulls.front().anchor)];
        const auto& pads = term.pulls.front().anchor_pads;
        for (std::size_t k = 0; k < std::min<std::size_t>(pads.size(), 4); ++k) {
            const Vec2 pin = placer_part_pin_world(anchor, anchor.pins[static_cast<std::size_t>(pads[k])]);
            search_round({snap_to_grid(pin.x, grid), snap_to_grid(pin.y, grid)}, angle);
        }
    }
    return first_legal();
}

bool same_bits(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

bool same_position(Vec2 a, Vec2 b) {
    return same_bits(a.x, b.x) && same_bits(a.y, b.y);
}

// A line can run along either axis. Keep the ordinal of each site because
// comparisons with a tolerance can depend on the order of the comparisons.
struct SlotSite {
    Vec2 pos;
    double angle;
    PlacerSide side;
    bool vertical;
    std::size_t ordinal;

    double along() const { return vertical ? pos.y : pos.x; }
    double across() const { return vertical ? pos.x : pos.y; }
    auto line() const { return std::tuple(side, angle, vertical, across()); }
};

// The moving part is at the origin, in the orientation of this line.
// Only exclude sites where a courtyard check alone proves a collision.
void cover_contact_line(const PlacerBoard& board, const PlacerOptions& options,
                        const CanonicalProblem& cp, int ci, const std::vector<std::uint8_t>& active,
                        PlacementGrid& index, const SlotSite& first, const SlotSite& last,
                        CoveredRunSet& runs) {
    const auto& part = board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
    const auto orient = [&](Box box) { return first.vertical ? swap_xy(box) : box; };
    const Box cw = orient(placer_part_courtyard_world(part));
    const double row = first.across();
    const Box sweep{first.along() + cw.x0, row + cw.y0, last.along() + cw.x1, row + cw.y1};
    const auto add_box = [&](Box obstacle, double gap) {
        if (auto run = blocked_run_for_box(cw, row, gap, orient(obstacle))) {
            runs.add_run(run->lo, run->hi);
        }
    };
    runs.clear();
    for (int cj : index.query(orient(sweep).inflated(cp.collision_margin + kCoordEps))) {
        const auto j = static_cast<std::size_t>(cj);
        if (cj == ci || !active[j]) continue;
        const auto& other = board.parts[static_cast<std::size_t>(cp.canon_to_orig[j])];
        if (!parts_share_side(part, other)) continue;
        add_box(placer_part_courtyard_world(other), placer_pair_gap_um(board, part, other, options));
        for (const auto& box : placer_part_keepouts_world(other)) add_box(box, 0.0);
    }
    const auto add_polygon = [&](std::vector<Vec2> poly) {
        if (first.vertical) {
            for (auto& p : poly) std::swap(p.x, p.y);
        }
        append_blocked_runs_for_polygon_obstacle(cw, row, 0.0, poly, runs);
    };
    for (const auto& cut : board.cutouts_um) add_polygon(cut);
    for (const auto& ko : board.keepouts) {
        // A hole can admit the whole part. Panel rules test body or copper.
        if (!ko.cutouts_um.empty() || ko.kind == PlacerKeepoutKind::PanelBody ||
            ko.kind == PlacerKeepoutKind::PanelCopper || !keepout_applies_to_part(ko, part)) continue;
        add_polygon(keepout_polygon(ko));
    }
    runs.finalize();
}

LegalPoseCandidate find_best_legal_slot(PlacerBoard& board, const FloorplanSpec& floorplan,
                                        const PlacerOptions& options, const CanonicalProblem& cp,
                                        int ci, Vec2 target_pos, double target_angle,
                                        PlacerSide target_side,
                                        const std::vector<std::uint8_t>& active_mask,
                                        PlacementGrid& index, PlacementPairCounts* counts) {
    const int orig_i = cp.canon_to_orig[static_cast<std::size_t>(ci)];
    PlacerPart& part = board.parts[static_cast<std::size_t>(orig_i)];
    const Vec2 saved_pos = part.pos_um;
    const double saved_angle = part.angle_deg;
    const PlacerSide saved_side = part.side;

    const auto sides = allowed_sides_for_part(cp, floorplan, ci, part, options);
    auto rots = effective_allowed_rotations(part);
    const int pref_rot = static_cast<int>(std::llround(normalize_angle_deg(target_angle)));
    std::stable_sort(rots.begin(), rots.end(), [&](int a, int b) {
        return (a == pref_rot ? 0 : 1) < (b == pref_rot ? 0 : 1);
    });

    // Determine preferred side from floorplan blocks (if any).
    PlacerSidePreference side_pref = PlacerSidePreference::Any;
    for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
        const auto& blk =
            floorplan.blocks[static_cast<std::size_t>(cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
        if (blk.preferred_side != PlacerSidePreference::Any) {
            side_pref = blk.preferred_side;
            break;
        }
    }

    const Box bounds = feasible_search_bounds(board, floorplan, cp, ci);
    if (bounds.empty()) {
        part.pos_um = saved_pos;
        part.angle_deg = saved_angle;
        part.side = saved_side;
        return {};
    }

    const double grid = (options.placement_grid_um > kCoordEps) ? options.placement_grid_um : 1.0;
    const double cw_w = part.local_courtyard_um.x1 - part.local_courtyard_um.x0;
    const double cw_h = part.local_courtyard_um.y1 - part.local_courtyard_um.y0;
    const double min_dim = std::max(grid, std::min(cw_w, cw_h));

    const auto connector = cp.connectors.find(static_cast<std::size_t>(ci));
    if (connector != cp.connectors.end() && connector->second.follows_arc) {
        return find_arc_edge_slot(board, floorplan, options, cp, ci, target_pos, active_mask, index,
                                  counts, SlotOrder::Nearest);
    }
    if (connector != cp.connectors.end() && connector->second.follows_outline) {
        return find_edge_slot(board, floorplan, options, cp, ci, target_pos, active_mask, index,
                              counts, SlotOrder::Nearest);
    }
    LegalPoseCandidate best;
    auto score_pose = [&](Vec2 pos, double ang, PlacerSide side) -> LegalPoseCandidate {
        if (connector != cp.connectors.end()) {
            ang = connector->second.report.angle_deg;
            side = connector->second.side;
        }
        part.pos_um = pos;
        part.angle_deg = ang;
        part.side = side;
        if (!is_part_pose_legal(board, floorplan, options, cp, ci, active_mask, &index, counts)) return {};
        const double disp = norm(pos - target_pos);
        const double hpwl = compute_incident_hpwl(board, cp, ci);
        double side_pen = 0.0;
        if (side_pref == PlacerSidePreference::Front && side != PlacerSide::Front) side_pen = 5000.0;
        if (side_pref == PlacerSidePreference::Back && side != PlacerSide::Back) side_pen = 5000.0;
        if (side != target_side && side_pref == PlacerSidePreference::Any) side_pen += 50.0;
        double poly_pen = 0.0;
        for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
            const auto& blk = floorplan.blocks[static_cast<std::size_t>(
                cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
            if (blk.target_polygon_um.size() >= 3 && blk.region_weight > 0.0) {
                const double over = region_box_overhang_um(
                    placer_part_courtyard_world(part), blk.target_polygon_um, blk.target_cutouts_um);
                if (over > kCoordEps) poly_pen += 2.5 * blk.region_weight * over;
            }
        }
        LegalPoseCandidate cand;
        cand.found = true;
        cand.pos = pos;
        cand.angle = ang;
        cand.side = side;
        cand.disp = disp;
        cand.cost = disp + 0.35 * hpwl + side_pen + poly_pen;
        if (!cp.part_bounds.empty()) cand.excess_um = apply_part_bounds(board, cp, ci, false, &active_mask);
        return cand;
    };
    const auto eval_pose = [&](Vec2 pos, double ang, PlacerSide side) {
        const auto cand = score_pose(pos, ang, side);
        if (candidate_better(cand, best)) best = cand;
    };

    const Vec2 snapped_target{
        snap_to_grid(std::clamp(target_pos.x, bounds.x0, bounds.x1), grid),
        snap_to_grid(std::clamp(target_pos.y, bounds.y0, bounds.y1), grid),
    };

    if (connector != cp.connectors.end() && !connector->second.report.edge.empty()) {
        if (!part.copper_bounds_complete) return {};
        // Only the tangent is free. Do not round the copper gap to the placement grid.
        const auto& rule = connector->second;
        const double lo = rule.horizontal ? bounds.x0 : bounds.y0;
        const double hi = rule.horizontal ? bounds.x1 : bounds.y1;
        // A stated fixed point can fall between grid lines.
        for (const auto& r : cp.connector_constraints.part_rules) {
            if (r.ref != part.ref || !r.fixed_point_um) continue;
            Vec2 pos = *r.fixed_point_um;
            if (rule.horizontal) pos.y = rule.normal_position;
            else pos.x = rule.normal_position;
            eval_pose(pos, rule.report.angle_deg, rule.side);
        }
        const double step = std::max(grid, (hi - lo) / 10000.0);
        for (double t = lo; t <= hi + kCoordEps && t + step > t; t += step) {
            const Vec2 pos = rule.horizontal ? Vec2{t, rule.normal_position}
                                             : Vec2{rule.normal_position, t};
            eval_pose(pos, rule.report.angle_deg, rule.side);
        }
        part.pos_um = saved_pos;
        part.angle_deg = saved_angle;
        part.side = saved_side;
        return best;
    }

    // A fixed point can be between grid lines. An anchor can move during legalization.
    if (cp.part_bounds.contains(ci)) {
        for (PlacerSide s : sides) {
            for (int ang : rots) {
                part.pos_um = snapped_target;
                part.angle_deg = ang;
                part.side = s;
                apply_part_bounds(board, cp, ci, true, &active_mask);
                if (bounds.contains(part.pos_um)) eval_pose(part.pos_um, ang, s);
            }
        }
    }

    // A ring, the perimeter contacts, or one fallback row form a batch.
    // Use the original floating-point coordinates, including the scan's
    // repeated additions. Never infer a site from a rounded grid index.
    std::vector<SlotSite> sites;
    std::vector<LegalPoseCandidate> scores;
    std::vector<double> coords;
    CoveredRunSet runs;
    const auto submit = [&](Vec2 pos, double angle, PlacerSide side, bool vertical = false) {
        if (!options.fast_legalize || connector != cp.connectors.end()) {
            eval_pose(pos, angle, side);
            return;
        }
        sites.push_back({pos, angle, side, vertical, sites.size()});
    };
    const auto flush = [&] {
        if (sites.empty()) return;
        std::sort(sites.begin(), sites.end(), [](const auto& a, const auto& b) {
            if (a.line() != b.line()) return a.line() < b.line();
            return a.along() < b.along();
        });
        scores.resize(sites.size());
        auto* pruned = counts ? &counts->sites_pruned : nullptr;
        for (std::size_t begin = 0; begin < sites.size();) {
            const auto& first = sites[begin];
            coords.clear();
            std::size_t end = begin;
            while (end < sites.size() && sites[end].line() == first.line()) {
                coords.push_back(sites[end++].along());
            }
            part.pos_um = {};
            part.angle_deg = first.angle;
            part.side = first.side;
            cover_contact_line(board, options, cp, ci, active_mask, index, first, sites[end - 1], runs);
            const double target = first.vertical ? target_pos.y : target_pos.x;
            std::size_t right = static_cast<std::size_t>(
                std::lower_bound(coords.begin(), coords.end(), target) - coords.begin());
            std::size_t left = right, left_run = runs.run_count(), right_run = 0;
            const SlotSite* previous = nullptr;
            for (;;) {
                left = runs.skip_covered_descending(coords, left, left_run, pruned);
                right = runs.skip_covered_ascending(coords, right, right_run, pruned);
                if (!left && right == coords.size()) break;
                const bool go_left = right == coords.size() ||
                                     (left && target - coords[left - 1] <= coords[right] - target);
                const auto& site = sites[begin + (go_left ? --left : right++)];
                // Several neighbors can give the same snapped contact. Score
                // it once but keep every comparison in the original order.
                scores[site.ordinal] = previous && same_position(previous->pos, site.pos)
                    ? scores[previous->ordinal] : score_pose(site.pos, site.angle, site.side);
                previous = &site;
            }
            begin = end;
        }
        for (const auto& cand : scores) {
            if (candidate_better(cand, best)) best = cand;
        }
        scores.clear();
        sites.clear();
    };

    // Stage 1: Exact target + expanding spiral search at fine and medium step sizes.
    const double step_fine = std::max(grid, std::round((0.5 * min_dim) / grid) * grid);
    const std::array<double, 2> steps = {grid, std::max(grid * 2.0, step_fine)};
    for (double step : steps) {
        const int max_ring = (step <= grid * 1.5) ? 10 : 18;
        for (int r = 0; r <= max_ring; ++r) {
            if (options.cancelled()) break;
            if (r == 0) {
                for (PlacerSide s : sides) {
                    for (int ang : rots) {
                        eval_pose(snapped_target, static_cast<double>(ang), s);
                    }
                }
            } else {
                for (int dy = -r; dy <= r; ++dy) {
                    for (int dx = -r; dx <= r; ++dx) {
                        if (std::abs(dx) != r && std::abs(dy) != r) continue;
                        const Vec2 cand_p{snapped_target.x + static_cast<double>(dx) * step,
                                          snapped_target.y + static_cast<double>(dy) * step};
                        if (cand_p.x < bounds.x0 - kCoordEps || cand_p.x > bounds.x1 + kCoordEps ||
                            cand_p.y < bounds.y0 - kCoordEps || cand_p.y > bounds.y1 + kCoordEps) {
                            continue;
                        }
                        for (PlacerSide s : sides) {
                            for (int ang : rots) {
                                submit(cand_p, ang, s, std::abs(dy) != r);
                            }
                        }
                    }
                }
            }
            flush();
            if (best.found && best.excess_um <= kCoordEps && r >= 2) break;
        }
        if (best.found && best.excess_um <= kCoordEps) break;
    }

    // Also test exact perimeter anchors around already-placed parts (close-packing pockets).
    if (!best.found || best.excess_um > kCoordEps || best.disp > min_dim) {
        const int n = static_cast<int>(board.parts.size());
        for (int cj = 0; cj < n; ++cj) {
            if (cj == ci || !active_mask[static_cast<std::size_t>(cj)]) continue;
            const auto& other =
                board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(cj)])];
            const Box ob = placer_part_courtyard_world(other);
            for (PlacerSide s : sides) {
                for (int ang : rots) {
                    part.pos_um = {0.0, 0.0};
                    part.angle_deg = static_cast<double>(ang);
                    part.side = s;
                    const Box lb = placer_part_courtyard_world(part);
                    const double pad_gap = std::max(0.0, placer_pair_gap_um(board, part, other, options)) + grid;
                    const Vec2 anchors[4] = {
                        {snap_to_grid(ob.x1 + pad_gap - lb.x0, grid),
                         snap_to_grid(target_pos.y, grid)},
                        {snap_to_grid(ob.x0 - pad_gap - lb.x1, grid),
                         snap_to_grid(target_pos.y, grid)},
                        {snap_to_grid(target_pos.x, grid),
                         snap_to_grid(ob.y1 + pad_gap - lb.y0, grid)},
                        {snap_to_grid(target_pos.x, grid),
                         snap_to_grid(ob.y0 - pad_gap - lb.y1, grid)},
                    };
                    for (int k = 0; k < 4; ++k) {
                        const Vec2& ap = anchors[k];
                        if (ap.x < bounds.x0 - kCoordEps || ap.x > bounds.x1 + kCoordEps ||
                            ap.y < bounds.y0 - kCoordEps || ap.y > bounds.y1 + kCoordEps) {
                            continue;
                        }
                        submit(ap, ang, s, k >= 2);
                    }
                }
            }
        }
        flush();
    }

    // Stage 2: Deterministic whole-bounds free-space scan fallback.
    if (!best.found) {
        const double bw = bounds.x1 - bounds.x0;
        const double bh = bounds.y1 - bounds.y0;
        const double scan_step =
            std::max(grid, std::round((std::max(bw, bh) / 36.0) / grid) * grid);
        for (double y = std::ceil(bounds.y0 / grid) * grid; y <= bounds.y1 + kCoordEps;
             y += scan_step) {
            if (options.cancelled()) break;
            for (double x = std::ceil(bounds.x0 / grid) * grid; x <= bounds.x1 + kCoordEps;
                 x += scan_step) {
                for (PlacerSide s : sides) {
                    for (int ang : rots) {
                        submit({x, y}, ang, s);
                    }
                }
            }
            flush();
        }
        // Finer scan if coarse scan missed a tight pocket.
        if (!best.found && scan_step > grid) {
            const double fine = std::max(grid, 0.5 * min_dim);
            const int max_nx = static_cast<int>(std::ceil(bw / fine));
            const int max_ny = static_cast<int>(std::ceil(bh / fine));
            if (max_nx * max_ny <= 4096) {
                for (double y = bounds.y0; y <= bounds.y1 + kCoordEps; y += fine) {
                    if (options.cancelled()) break;
                    for (double x = bounds.x0; x <= bounds.x1 + kCoordEps; x += fine) {
                        const Vec2 p{snap_to_grid(x, grid), snap_to_grid(y, grid)};
                        for (PlacerSide s : sides) {
                            for (int ang : rots) {
                                submit(p, ang, s);
                            }
                        }
                    }
                    flush();
                }
            }
        }
    }

    part.pos_um = saved_pos;
    part.angle_deg = saved_angle;
    part.side = saved_side;
    return best;
}

}  // namespace

// --- Enum name helpers ---

const char* placer_side_name(PlacerSide side) {
    switch (side) {
        case PlacerSide::Front: return "front";
        case PlacerSide::Back: return "back";
    }
    return "front";
}

const char* placer_side_preference_name(PlacerSidePreference pref) {
    switch (pref) {
        case PlacerSidePreference::Any: return "any";
        case PlacerSidePreference::Front: return "front";
        case PlacerSidePreference::Back: return "back";
    }
    return "any";
}

const char* placer_mode_name(PlacerMode mode) {
    switch (mode) {
        case PlacerMode::Off: return "off";
        case PlacerMode::Missing: return "missing";
        case PlacerMode::All: return "all";
    }
    return "all";
}

const char* rule_areas_mode_name(RuleAreasMode mode) {
    switch (mode) {
        case RuleAreasMode::Off: return "off";
        case RuleAreasMode::Soft: return "soft";
        case RuleAreasMode::Hard: return "hard";
    }
    return "soft";
}

std::optional<RuleAreasMode> parse_rule_areas_mode(std::string_view text) {
    if (text == "off") return RuleAreasMode::Off;
    if (text == "soft") return RuleAreasMode::Soft;
    if (text == "hard") return RuleAreasMode::Hard;
    return std::nullopt;
}

const char* fiducial_placement_mode_name(FiducialPlacementMode mode) {
    switch (mode) {
        case FiducialPlacementMode::Auto: return "auto";
        case FiducialPlacementMode::Stay: return "stay";
    }
    return "auto";
}

std::optional<FiducialPlacementMode> parse_fiducial_placement_mode(std::string_view text) {
    if (text == "auto") return FiducialPlacementMode::Auto;
    if (text == "stay") return FiducialPlacementMode::Stay;
    return std::nullopt;
}

const char* placer_keepout_kind_name(PlacerKeepoutKind kind) {
    switch (kind) {
        case PlacerKeepoutKind::FootprintForbid: return "footprint_forbid";
        case PlacerKeepoutKind::Cutout: return "cutout";
        case PlacerKeepoutKind::Antenna: return "antenna";
        case PlacerKeepoutKind::PanelBody: return "panel_body";
        case PlacerKeepoutKind::PanelCopper: return "panel_copper";
    }
    return "footprint_forbid";
}

const char* placer_violation_kind_name(PlacerViolationKind kind) {
    switch (kind) {
        case PlacerViolationKind::OutOfBounds: return "out_of_bounds";
        case PlacerViolationKind::CutoutCollision: return "cutout_collision";
        case PlacerViolationKind::KeepoutCollision: return "keepout_collision";
        case PlacerViolationKind::HardFenceViolation: return "hard_fence_violation";
        case PlacerViolationKind::CourtyardOverlap: return "courtyard_overlap";
        case PlacerViolationKind::CourtyardGap: return "courtyard_gap";
        case PlacerViolationKind::LockedPartMoved: return "locked_part_moved";
        case PlacerViolationKind::ClearanceViolation: return "clearance_violation";
    }
    return "out_of_bounds";
}

std::optional<bool> PlacerKeepout::panel_overlap(const PlacerPart& part) const {
    if (kind != PlacerKeepoutKind::PanelBody && kind != PlacerKeepoutKind::PanelCopper)
        return std::nullopt;
    const Box local = kind == PlacerKeepoutKind::PanelBody
                          ? (part.local_body_um.empty() ? part.local_courtyard_um : part.local_body_um)
                          : connector_copper(part);
    if (local.empty()) return false;
    const Box b = transform_local_box(part, local).inflated(kZeroGap);
    return b.x0 <= box_um.x1 && b.x1 >= box_um.x0 && b.y0 <= box_um.y1 && b.y1 >= box_um.y0;
}

PlacerKeepout PlacerKeepout::from_box(std::string keepout_name, const Box& box,
                                      PlacerKeepoutKind keepout_kind,
                                      PlacerSidePreference keepout_side) {
    PlacerKeepout ko;
    ko.name = std::move(keepout_name);
    ko.kind = keepout_kind;
    ko.side = keepout_side;
    ko.box_um = box;
    ko.polygon_um = box_to_polygon(box);
    return ko;
}

Box PlacerBoard::outline_bbox() const {
    return polygon_bbox(outline_um);
}

bool PlacerBoard::has_valid_outline() const {
    if (outline_um.size() < 3) return false;
    for (const Vec2& p : outline_um) {
        if (!is_finite_vec(p)) return false;
    }
    return std::abs(polygon_signed_area(outline_um)) > kCoordEps;
}

std::string format_uuid_list(const std::vector<std::string>& uuids) {
    std::string out;
    for (std::size_t i = 0; i < uuids.size(); ++i) {
        if (i > 0) out += ", ";
        out += uuids[i];
    }
    return out;
}

bool placer_part_has_connected_pad(const PlacerPart& part) {
    for (const auto& pin : part.pins) {
        if (!pin.net_name.empty()) return true;
    }
    return false;
}

PlacerIdentityTable resolve_placer_identities(const PlacerBoard& board) {
    PlacerIdentityTable table;
    const std::size_t n = board.parts.size();
    table.parts.resize(n);

    std::map<std::string, std::size_t> uuid_counts;
    std::map<std::string, std::size_t> ref_counts;
    bool any_shared_or_empty_ref = false;
    for (const auto& p : board.parts) {
        if (!p.uuid.empty()) ++uuid_counts[p.uuid];
        if (p.ref.empty()) {
            any_shared_or_empty_ref = true;
        } else {
            if (++ref_counts[p.ref] > 1) any_shared_or_empty_ref = true;
        }
    }
    const bool expect_uuids = board.from_kicad_pcb || !uuid_counts.empty() || any_shared_or_empty_ref;

    std::vector<std::size_t> file_order(n);
    std::iota(file_order.begin(), file_order.end(), std::size_t{0});
    std::sort(file_order.begin(), file_order.end(), [&](std::size_t a, std::size_t b) {
        const std::size_t oa = board.parts[a].source_order.value_or(a);
        const std::size_t ob = board.parts[b].source_order.value_or(b);
        if (oa != ob) return oa < ob;
        return a < b;
    });

    std::map<std::string, std::size_t> ref_occ;
    for (std::size_t idx : file_order) {
        const auto& p = board.parts[idx];
        auto& id = table.parts[idx];
        id.shared_or_empty_ref = p.ref.empty() || ref_counts[p.ref] > 1;
        const bool unique_uuid = !p.uuid.empty() && uuid_counts[p.uuid] == 1;
        const std::size_t occ = ++ref_occ[p.ref];

        if (unique_uuid) {
            id.key = p.uuid;
            id.used_fallback = false;
        } else if (!expect_uuids) {
            id.key = "ref:" + p.ref;
            id.used_fallback = false;
        } else {
            id.used_fallback = true;
            id.fallback_reason = p.uuid.empty() ? "missing_uuid" : "duplicate_uuid";
            const std::string label = p.ref.empty() ? "<empty>" : p.ref;
            std::string base = "fallback:" + label + "#" + std::to_string(occ);
            while (uuid_counts.count(base) > 0 || table.key_to_idx.count(base) > 0) {
                base += "_";
            }
            id.key = std::move(base);
            const std::size_t order_1based = p.source_order.value_or(idx) + 1;
            if (p.uuid.empty()) {
                table.identity_notes.push_back(
                    "Part '" + label + "' (file order " + std::to_string(order_1based) +
                    ") has no UUID; using fallback key '" + id.key +
                    "' from reference and file order.");
            } else {
                table.identity_notes.push_back(
                    "Part '" + label + "' (file order " + std::to_string(order_1based) +
                    ") shares duplicate UUID '" + p.uuid + "'; using fallback key '" + id.key +
                    "' from reference and file order.");
            }
        }

        if (!id.shared_or_empty_ref) {
            id.display = p.ref;
        } else if (!p.ref.empty()) {
            id.display = p.ref + " [" + id.key + "]";
        } else {
            id.display = id.key;
        }

        table.key_to_idx[id.key] = idx;
        if (!p.ref.empty()) table.ref_to_indices[p.ref].push_back(idx);
        if (!p.uuid.empty()) table.uuid_to_indices[p.uuid].push_back(idx);
    }

    auto sort_by_key = [&](std::vector<std::size_t>& indices) {
        std::sort(indices.begin(), indices.end(), [&](std::size_t a, std::size_t b) {
            if (table.parts[a].key != table.parts[b].key) {
                return table.parts[a].key < table.parts[b].key;
            }
            return a < b;
        });
    };
    for (auto& [r, vec] : table.ref_to_indices) sort_by_key(vec);
    for (auto& [u, vec] : table.uuid_to_indices) sort_by_key(vec);
    return table;
}

PartMatch resolve_part_selector(const PlacerIdentityTable& table, std::string_view selector) {
    PartMatch out;
    if (selector.empty()) return out;

    const std::string key(selector);
    if (const auto uit = table.uuid_to_indices.find(key); uit != table.uuid_to_indices.end()) {
        if (uit->second.size() == 1) {
            out.kind = PartMatchKind::Unique;
            out.index = uit->second[0];
            out.matches = uit->second;
            out.match_uuids = {table.parts[out.index].key};
            return out;
        }
        if (uit->second.size() > 1) {
            out.kind = PartMatchKind::Ambiguous;
            out.matches = uit->second;
            for (std::size_t idx : uit->second) out.match_uuids.push_back(table.parts[idx].key);
            return out;
        }
    }

    if (const auto kit = table.key_to_idx.find(key); kit != table.key_to_idx.end()) {
        out.kind = PartMatchKind::Unique;
        out.index = kit->second;
        out.matches = {kit->second};
        out.match_uuids = {table.parts[kit->second].key};
        return out;
    }

    if (const auto rit = table.ref_to_indices.find(key); rit != table.ref_to_indices.end()) {
        if (rit->second.size() == 1) {
            out.kind = PartMatchKind::Unique;
            out.index = rit->second[0];
            out.matches = rit->second;
            out.match_uuids = {table.parts[out.index].key};
            return out;
        }
        if (rit->second.size() > 1) {
            out.kind = PartMatchKind::Ambiguous;
            out.matches = rit->second;
            for (std::size_t idx : rit->second) out.match_uuids.push_back(table.parts[idx].key);
            return out;
        }
    }

    return out;
}

bool is_part_explicitly_requested_by_floorplan(const PlacerBoard& /*board*/,
                                               const PlacerIdentityTable& ids,
                                               std::size_t part_idx,
                                               const FloorplanSpec& floorplan) {
    auto matches_this = [&](const std::string& sel) {
        const PartMatch m = resolve_part_selector(ids, sel);
        return m.kind == PartMatchKind::Unique && m.index == part_idx;
    };
    for (const auto& blk : floorplan.blocks) {
        for (const auto& r : blk.refs) {
            if (matches_this(r)) return true;
        }
    }
    for (const auto& c : floorplan.connectors) {
        if (matches_this(c.ref)) return true;
    }
    for (const auto& pr : floorplan.part_rules) {
        if (matches_this(pr.ref)) return true;
    }
    for (const auto& ca : floorplan.channel_arrays) {
        for (const auto& sl : ca.slices) {
            for (const auto& r : sl.refs) {
                if (matches_this(r)) return true;
            }
        }
    }
    return false;
}

bool is_local_fiducial_part(const PlacerPart& part) {
    if (part.fiducial_role == PlacerFiducialRole::Local) return true;
    if (part.fiducial_role == PlacerFiducialRole::Global ||
        part.fiducial_role == PlacerFiducialRole::None) {
        return false;
    }
    if (placer_part_has_connected_pad(part)) return false;
    for (const auto& pin : part.pins) {
        if (pin.pad_property == "pad_prop_fiducial_loc") return true;
    }
    const auto lower_str = [](std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
        return out;
    };
    const std::string fp_low = lower_str(part.footprint);
    const std::string ref_low = lower_str(part.ref);
    const std::string val_low = lower_str(part.value);
    const auto is_local_tag = [](const std::string& s) {
        return s.find("fiducial_loc") != std::string::npos ||
               s.find("local_fiducial") != std::string::npos ||
               s.find("localfiducial") != std::string::npos ||
               s.find("ic_fid") != std::string::npos ||
               s.find("bga_fid") != std::string::npos ||
               (s.find("fiducial") != std::string::npos &&
                (s.find("local") != std::string::npos || s.find("_loc") != std::string::npos ||
                 s.find("-loc") != std::string::npos));
    };
    return is_local_tag(fp_low) || is_local_tag(ref_low) || is_local_tag(val_low);
}

bool is_global_fiducial_part(const PlacerPart& part) {
    if (part.fiducial_role == PlacerFiducialRole::None ||
        part.fiducial_role == PlacerFiducialRole::Local) {
        return false;
    }
    for (const auto& pin : part.pins) {
        if (pin.pad_property == "pad_prop_fiducial_loc") return false;
    }
    if (is_local_fiducial_part(part)) return false;
    if (part.fiducial_role == PlacerFiducialRole::Global) return true;
    bool has_glob_prop = false;
    for (const auto& pin : part.pins) {
        if (pin.pad_property == "pad_prop_fiducial_glob") has_glob_prop = true;
    }
    if (has_glob_prop) {
        return !placer_part_has_connected_pad(part) || part.pins.size() <= 1;
    }
    if (placer_part_has_connected_pad(part) || part.pins.size() > 1) return false;
    const auto lower_str = [](std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
        return out;
    };
    const std::string fp_low = lower_str(part.footprint);
    const std::string ref_low = lower_str(part.ref);
    const std::string val_low = lower_str(part.value);
    const auto has_local_hint = [](const std::string& s) {
        return s.find("local") != std::string::npos || s.find("_loc") != std::string::npos ||
               s.find("-loc") != std::string::npos || s.find("ic_fid") != std::string::npos ||
               s.find("bga_fid") != std::string::npos;
    };
    if (has_local_hint(fp_low) || has_local_hint(ref_low) || has_local_hint(val_low)) return false;
    if (fp_low.find("fiducial") != std::string::npos || val_low.find("fiducial") != std::string::npos) {
        return true;
    }
    if (ref_low.rfind("fid", 0) == 0 &&
        (ref_low.size() == 3 || std::isdigit(static_cast<unsigned char>(ref_low[3])) ||
         ref_low[3] == '_' || ref_low[3] == '-')) {
        return true;
    }
    return false;
}

bool is_static_unconnected_part(const PlacerBoard& board,
                                const PlacerIdentityTable& ids,
                                std::size_t part_idx,
                                const FloorplanSpec* floorplan) {
    if (part_idx >= board.parts.size() || part_idx >= ids.parts.size()) return false;
    if (!ids.parts[part_idx].shared_or_empty_ref) return false;
    if (placer_part_has_connected_pad(board.parts[part_idx])) return false;
    if (floorplan != nullptr &&
        is_part_explicitly_requested_by_floorplan(board, ids, part_idx, *floorplan)) {
        return false;
    }
    // An unlocked shared/empty-ref zero-net part starting off-board (unplaced heap)
    // must be pulled inside Edge.Cuts rather than left stranded outside the board.
    if (board.has_valid_outline() && !is_part_on_board(board, board.parts[part_idx])) {
        return false;
    }
    return true;
}

std::vector<std::uint8_t> classify_movable_mask(const PlacerBoard& board, PlacerMode mode,
                                                const FloorplanSpec* floorplan,
                                                FiducialPlacementMode fiducials_mode) {
    const std::size_t n = board.parts.size();
    std::vector<std::uint8_t> mask(n, std::uint8_t{0});
    if (mode == PlacerMode::Off) return mask;
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& part = board.parts[i];
        if (part.locked) continue;
        if (is_local_fiducial_part(part)) continue;
        if (fiducials_mode == FiducialPlacementMode::Stay && is_global_fiducial_part(part)) continue;
        if (is_static_unconnected_part(board, ids, i, floorplan)) continue;
        if (mode == PlacerMode::All || !is_part_on_board(board, part)) {
            mask[i] = std::uint8_t{1};
        }
    }
    return mask;
}

// --- Floorplan JSON parser & validators ---

bool floorplan_block_selects(const FloorplanBlock& block, const std::string& ref,
                             const std::string& sheet_name,
                             const std::vector<std::string>& group_names) {
    return floorplan_block_selects(block, ref, sheet_name, group_names, {});
}

bool floorplan_block_selects(const FloorplanBlock& block, const std::string& ref,
                             const std::string& sheet_name,
                             const std::vector<std::string>& group_names,
                             const std::vector<std::string>& component_classes) {
    if (std::find(block.refs.begin(), block.refs.end(), ref) != block.refs.end()) return true;
    const auto matches = [](const std::vector<std::string>& globs, const std::string& text) {
        return std::any_of(globs.begin(), globs.end(),
                           [&](const std::string& g) { return glob_match(g, text, false); });
    };
    if (matches(block.ref_globs, ref)) return true;
    if (block.from_rule_area) {
        for (const std::string& sh : block.sheet_names) {
            if (rule_area_sheet_matches(sh, sheet_name)) return true;
        }
    } else if (!sheet_name.empty() && matches(block.sheet_names, sheet_name)) {
        return true;
    }
    if (std::any_of(group_names.begin(), group_names.end(), [&](const std::string& name) {
            return block.from_rule_area
                       ? std::find(block.group_names.begin(), block.group_names.end(), name) !=
                             block.group_names.end()
                       : matches(block.group_names, name);
        })) {
        return true;
    }
    return std::any_of(component_classes.begin(), component_classes.end(),
                       [&](const std::string& cls) {
                           return std::find(block.component_classes.begin(),
                                            block.component_classes.end(),
                                            cls) != block.component_classes.end();
                       });
}

bool is_valid_floorplan_source(std::string_view source) {
    return source == "user" || source == "kicad_group" || source == "sheet" || source == "inferred";
}

namespace {

bool parse_floorplan_source(const JsonVal& obj, const std::string& ctx, std::string& dst, std::string& err) {
    const JsonVal* src = obj.find("source");
    if (!src) return true;
    if (src->type != JsonVal::Type::String || !is_valid_floorplan_source(src->str_val)) {
        err = ctx + ".source must be 'user', 'kicad_group', 'sheet', or 'inferred'";
        return false;
    }
    dst = src->str_val;
    return true;
}

void write_exact_json_double(std::ostringstream& os, double v) {
    if (!std::isfinite(v)) {
        os << "0";
        return;
    }
    if (v == 0.0) v = 0.0;  // avoid -0
    char buf[64];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    if (ec == std::errc{}) {
        os.write(buf, ptr - buf);
        return;
    }
    std::ostringstream fb;
    fb.imbue(std::locale::classic());
    fb << std::setprecision(17) << v;
    os << fb.str();
}

void write_json_string_array(std::ostringstream& os, const std::vector<std::string>& items) {
    os << "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) os << ", ";
        os << json_escape(items[i]);
    }
    os << "]";
}

void write_json_box(std::ostringstream& os, const FloorplanBox& box) {
    os << "{\"x0\": ";
    write_exact_json_double(os, box.x0_um);
    os << ", \"y0\": ";
    write_exact_json_double(os, box.y0_um);
    os << ", \"x1\": ";
    write_exact_json_double(os, box.x1_um);
    os << ", \"y1\": ";
    write_exact_json_double(os, box.y1_um);
    os << "}";
}

// The `intent` object of a floorplan file (plan item 346). A missing limit is permitted:
// the check then reports the rule as not checked.
bool parse_intent(const JsonVal& root, PlacementIntent& out, std::string& err) {
    const auto objects = [&](const char* key, const std::vector<std::string_view>& allowed, auto read) {
        const JsonVal* list = root.find(key);
        if (!list) return true;
        const std::string field = std::string("intent.") + key;
        if (list->type != JsonVal::Type::Array) {
            err = "'" + field + "' must be an array";
            return false;
        }
        for (std::size_t i = 0; i < list->arr_val.size(); ++i) {
            const JsonVal& item = list->arr_val[i];
            const std::string ctx = field + "[" + std::to_string(i) + "]";
            if (item.type != JsonVal::Type::Object) {
                err = ctx + " must be an object";
                return false;
            }
            if (!check_allowed_keys(item, allowed, ctx, err) || !read(item, ctx)) return false;
        }
        return true;
    };
    const auto text = [&](const JsonVal& item, const char* key, const std::string& ctx, std::string& dst) {
        const JsonVal* v = item.find(key);
        if (!v || v->type != JsonVal::Type::String || v->str_val.empty()) {
            err = ctx + "." + key + " must be a non-empty string";
            return false;
        }
        dst = v->str_val;
        return true;
    };
    const auto refs = [&](const JsonVal& item, const char* key, const std::string& ctx,
                          std::vector<std::string>& dst) {
        const JsonVal* v = item.find(key);
        if (!v) {
            err = ctx + " requires '" + key + "'";
            return false;
        }
        return parse_string_list(*v, ctx + "." + key, dst, err);
    };
    const auto limit = [&](const JsonVal& v, const std::string& field, double& dst) {
        if (v.type != JsonVal::Type::Number || !std::isfinite(v.num_val) || v.num_val < 0.0) {
            err = field + " must be a finite number >= 0";
            return false;
        }
        dst = v.num_val;
        return true;
    };
    const auto limits = [&](const char* key, std::vector<std::pair<std::string, double>>& dst) {
        const JsonVal* v = root.find(key);
        if (!v) return true;
        const std::string field = std::string("intent.") + key;
        if (v->type != JsonVal::Type::Object) {
            err = "'" + field + "' must be an object of part references and limits";
            return false;
        }
        for (const auto& ref : v->obj_keys) {
            double value = 0.0;
            if (ref.empty()) {
                err = "'" + field + "' has an empty part reference";
                return false;
            }
            if (!limit(*v->find(ref), field + "." + ref, value)) return false;
            dst.emplace_back(ref, value);
        }
        return true;
    };

    if (root.type != JsonVal::Type::Object) {
        err = "'intent' must be an object";
        return false;
    }
    return check_allowed_keys(root, {"hot_loops", "chains", "crystal_min_edge_mm", "radio_max_edge_mm",
                                     "blocks", "rows"}, "intent", err) &&
           objects("rows", {"name", "origin_mm", "axis_deg", "datum", "pitch_mm", "tolerance_mm", "slots"},
                   [&](const JsonVal& item, const std::string& ctx) {
                       RowIntent row;
                       if (!text(item, "name", ctx, row.name) || !text(item, "datum", ctx, row.datum)) return false;
                       const auto* origin = item.find("origin_mm");
                       if (!origin || origin->type != JsonVal::Type::Array || origin->arr_val.size() != 2 ||
                           origin->arr_val[0].type != JsonVal::Type::Number ||
                           origin->arr_val[1].type != JsonVal::Type::Number) {
                           err = ctx + ".origin_mm must be [x, y] in mm";
                           return false;
                       }
                       row.origin_mm = {origin->arr_val[0].num_val, origin->arr_val[1].num_val};
                       const auto number = [&](const char* key, double& dst) {
                           const auto* v = item.find(key);
                           if (!v || v->type != JsonVal::Type::Number) {
                               err = ctx + "." + key + " must be a number";
                               return false;
                           }
                           dst = v->num_val;
                           return true;
                       };
                       if (!number("axis_deg", row.axis_deg) || !number("pitch_mm", row.pitch_mm) ||
                           !number("tolerance_mm", row.tolerance_mm)) return false;
                       const auto* slots = item.find("slots");
                       if (!slots || slots->type != JsonVal::Type::Array) {
                           err = ctx + ".slots must be an array";
                           return false;
                       }
                       for (const auto& slot : slots->arr_val) {
                           const auto at = ctx + ".slots[" + std::to_string(row.slots.size()) + "]";
                           if (slot.type != JsonVal::Type::Object || slot.obj_keys.size() != 1 ||
                               (!slot.find("ref") && !slot.find("vacant"))) {
                               err = at + " must have either 'ref' or 'vacant'";
                               return false;
                           }
                           auto& entry = row.slots.emplace_back();
                           if (slot.find("ref")) {
                               if (!text(slot, "ref", at, entry.reference)) return false;
                           } else if (!text(slot, "vacant", at, entry.vacancy)) return false;
                       }
                       out.rows.push_back(std::move(row));
                       return true;
                   }) &&
           objects("hot_loops", {"name", "contacts", "max_area_mm2"},
                   [&](const JsonVal& item, const std::string& ctx) {
                       HotLoopIntent loop;
                       const JsonVal* contacts = item.find("contacts");
                       if (!text(item, "name", ctx, loop.name)) return false;
                       if (!contacts || contacts->type != JsonVal::Type::Array) {
                           err = ctx + ".contacts must be an array";
                           return false;
                       }
                       for (std::size_t i = 0; i < contacts->arr_val.size(); ++i) {
                           const JsonVal& c = contacts->arr_val[i];
                           const std::string at = ctx + ".contacts[" + std::to_string(i) + "]";
                           LoopContact contact;
                           if (c.type != JsonVal::Type::Object) {
                               err = at + " must be an object";
                               return false;
                           }
                           if (!check_allowed_keys(c, {"ref", "net"}, at, err) ||
                               !text(c, "ref", at, contact.reference) || !text(c, "net", at, contact.net)) {
                               return false;
                           }
                           loop.contacts.push_back(std::move(contact));
                       }
                       const JsonVal* area = item.find("max_area_mm2");
                       if (area && !limit(*area, ctx + ".max_area_mm2", loop.max_area_mm2)) return false;
                       out.hot_loops.push_back(std::move(loop));
                       return true;
                   }) &&
           objects("chains", {"name", "refs", "max_detour_ratio"},
                   [&](const JsonVal& item, const std::string& ctx) {
                       ChainIntent chain;
                       const JsonVal* ratio = item.find("max_detour_ratio");
                       if (!text(item, "name", ctx, chain.name) || !refs(item, "refs", ctx, chain.references) ||
                           (ratio && !limit(*ratio, ctx + ".max_detour_ratio", chain.max_detour_ratio))) {
                           return false;
                       }
                       out.chains.push_back(std::move(chain));
                       return true;
                   }) &&
           objects("blocks", {"name", "refs", "foreign_refs"},
                   [&](const JsonVal& item, const std::string& ctx) {
                       BlockIntent block;
                       if (!text(item, "name", ctx, block.name) || !refs(item, "refs", ctx, block.members) ||
                           !refs(item, "foreign_refs", ctx, block.foreign_parts)) {
                           return false;
                       }
                       out.blocks.push_back(std::move(block));
                       return true;
                   }) &&
           limits("crystal_min_edge_mm", out.crystal_min_edge_mm) &&
           limits("radio_max_edge_mm", out.radio_max_edge_mm);
}

}  // namespace

bool parse_floorplan_json(std::string_view json_text, FloorplanSpec& out, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };

    JsonVal root;
    std::string err;
    StrictJsonParser parser(json_text);
    if (!parser.parse(root, err)) return fail("floorplan JSON parse error: " + err);
    if (root.type != JsonVal::Type::Object) return fail("floorplan JSON root must be an object");
    if (!check_allowed_keys(root, {"schema_version", "blocks", "keep_away", "adjacency",
                                   "part_rules", "pin_rules", "channel_arrays", "connectors", "intent"},
                            "floorplan root", err)) {
        return fail(err);
    }

    const JsonVal* sv = root.find("schema_version");
    if (!sv || sv->type != JsonVal::Type::Number || !sv->is_int) {
        return fail("missing or non-integer 'schema_version'");
    }
    if (sv->int_val != kPlacerFloorplanSchemaVersion) {
        return fail("unsupported floorplan schema_version " + std::to_string(sv->int_val) +
                    " (expected " + std::to_string(kPlacerFloorplanSchemaVersion) + ")");
    }

    FloorplanSpec spec;
    spec.schema_version = static_cast<int>(sv->int_val);

    if (const auto* connectors = root.find("connectors")) {
        if (connectors->type != JsonVal::Type::Array) return fail("'connectors' must be an array");
        for (std::size_t i = 0; i < connectors->arr_val.size(); ++i) {
            const auto& entry = connectors->arr_val[i];
            const std::string ctx = "connectors[" + std::to_string(i) + "]";
            if (entry.type != JsonVal::Type::Object) return fail("connector must be an object");
            if (!check_allowed_keys(entry, {"ref", "edge", "angle_deg", "source"}, "connector", err)) {
                return fail(err);
            }
            const auto* ref = entry.find("ref");
            const auto* edge = entry.find("edge");
            if (!ref || ref->type != JsonVal::Type::String ||
                !edge || edge->type != JsonVal::Type::String) {
                return fail("connector requires string fields 'ref' and 'edge'");
            }
            FloorplanConnector c{ref->str_val, edge->str_val, std::nullopt, {}};
            if (const auto* angle = entry.find("angle_deg")) {
                if (!angle->is_int || angle->int_val < 0 || angle->int_val > 270) {
                    return fail("connector angle_deg must be 0, 90, 180 or 270");
                }
                c.angle_deg = static_cast<int>(angle->int_val);
            }
            if (!parse_floorplan_source(entry, ctx, c.source, err)) return fail(err);
            spec.connectors.push_back(std::move(c));
        }
    }

    if (const JsonVal* blocks_v = root.find("blocks")) {
        if (blocks_v->type != JsonVal::Type::Array) {
            return fail("'blocks' must be an array");
        }
        for (std::size_t i = 0; i < blocks_v->arr_val.size(); ++i) {
            const JsonVal& bv = blocks_v->arr_val[i];
            const std::string ctx = "blocks[" + std::to_string(i) + "]";
            if (bv.type != JsonVal::Type::Object) return fail(ctx + " must be an object");
            if (!check_allowed_keys(bv,
                                    {"name", "domain", "refs", "ref_globs", "sheet_names",
                                     "group_names", "target_box_um", "hard_fence_um", "hard_fence",
                                     "hard_fence_exclusive", "cohesion_weight", "region_weight",
                                     "preferred_side", "source"},
                                    ctx, err)) {
                return fail(err);
            }
            FloorplanBlock blk;
            const JsonVal* name_v = bv.find("name");
            if (!name_v || name_v->type != JsonVal::Type::String || name_v->str_val.empty()) {
                return fail(ctx + ".name must be a non-empty string");
            }
            blk.name = name_v->str_val;

            if (const JsonVal* dom = bv.find("domain")) {
                if (dom->type != JsonVal::Type::String || dom->str_val.empty()) {
                    return fail(ctx + ".domain must be a non-empty string");
                }
                blk.domain = dom->str_val;
            }
            if (const JsonVal* v = bv.find("refs")) {
                if (!parse_string_list(*v, ctx + ".refs", blk.refs, err)) return fail(err);
            }
            if (const JsonVal* v = bv.find("ref_globs")) {
                if (!parse_string_list(*v, ctx + ".ref_globs", blk.ref_globs, err)) return fail(err);
            }
            if (const JsonVal* v = bv.find("sheet_names")) {
                if (!parse_string_list(*v, ctx + ".sheet_names", blk.sheet_names, err)) {
                    return fail(err);
                }
            }
            if (const JsonVal* v = bv.find("group_names")) {
                if (!parse_string_list(*v, ctx + ".group_names", blk.group_names, err)) {
                    return fail(err);
                }
            }
            if (const JsonVal* tb = bv.find("target_box_um")) {
                FloorplanBox box;
                if (!parse_floorplan_box(*tb, ctx + ".target_box_um", box, err)) return fail(err);
                blk.target_box_um = box;
            }
            const JsonVal* hf1 = bv.find("hard_fence_um");
            const JsonVal* hf2 = bv.find("hard_fence");
            if (hf1 && hf2) {
                return fail(ctx + " cannot specify both 'hard_fence_um' and 'hard_fence'");
            }
            if (const JsonVal* hf = hf1 ? hf1 : hf2) {
                FloorplanBox box;
                if (!parse_floorplan_box(*hf, ctx + ".hard_fence", box, err)) return fail(err);
                blk.hard_fence_um = box;
            }
            if (const JsonVal* hfe = bv.find("hard_fence_exclusive")) {
                if (hfe->type != JsonVal::Type::Bool) {
                    return fail(ctx + ".hard_fence_exclusive must be a boolean");
                }
                blk.hard_fence_exclusive = hfe->bool_val;
            }
            if (const JsonVal* cw = bv.find("cohesion_weight")) {
                if (cw->type != JsonVal::Type::Number || !std::isfinite(cw->num_val) ||
                    cw->num_val < 0.0) {
                    return fail(ctx + ".cohesion_weight must be a finite number >= 0");
                }
                blk.cohesion_weight = cw->num_val;
            }
            if (const JsonVal* rw = bv.find("region_weight")) {
                if (rw->type != JsonVal::Type::Number || !std::isfinite(rw->num_val) ||
                    rw->num_val < 0.0) {
                    return fail(ctx + ".region_weight must be a finite number >= 0");
                }
                blk.region_weight = rw->num_val;
            }
            if (const JsonVal* ps = bv.find("preferred_side")) {
                if (ps->type != JsonVal::Type::String) {
                    return fail(ctx + ".preferred_side must be a string");
                }
                if (ps->str_val == "any") {
                    blk.preferred_side = PlacerSidePreference::Any;
                } else if (ps->str_val == "front") {
                    blk.preferred_side = PlacerSidePreference::Front;
                } else if (ps->str_val == "back") {
                    blk.preferred_side = PlacerSidePreference::Back;
                } else {
                    return fail(ctx + ".preferred_side must be 'any', 'front', or 'back'");
                }
            }
            if (!parse_floorplan_source(bv, ctx, blk.source, err)) return fail(err);
            spec.blocks.push_back(std::move(blk));
        }
    }

    if (const JsonVal* ka_v = root.find("keep_away")) {
        if (ka_v->type != JsonVal::Type::Array) return fail("'keep_away' must be an array");
        for (std::size_t i = 0; i < ka_v->arr_val.size(); ++i) {
            const JsonVal& item = ka_v->arr_val[i];
            const std::string ctx = "keep_away[" + std::to_string(i) + "]";
            if (item.type != JsonVal::Type::Object) return fail(ctx + " must be an object");
            if (!check_allowed_keys(item, {"block_a", "block_b", "min_distance_um", "weight", "hard", "source"},
                                    ctx, err)) {
                return fail(err);
            }
            FloorplanKeepAway ka;
            const JsonVal* ba = item.find("block_a");
            const JsonVal* bb = item.find("block_b");
            const JsonVal* md = item.find("min_distance_um");
            if (!ba || ba->type != JsonVal::Type::String || ba->str_val.empty() ||
                !bb || bb->type != JsonVal::Type::String || bb->str_val.empty()) {
                return fail(ctx + " requires non-empty string 'block_a' and 'block_b'");
            }
            if (!md || md->type != JsonVal::Type::Number || !std::isfinite(md->num_val) ||
                !(md->num_val > 0.0)) {
                return fail(ctx + ".min_distance_um must be a finite number > 0");
            }
            ka.block_a = ba->str_val;
            ka.block_b = bb->str_val;
            ka.min_distance_um = md->num_val;
            if (const JsonVal* w = item.find("weight")) {
                if (w->type != JsonVal::Type::Number || !std::isfinite(w->num_val) ||
                    w->num_val < 0.0) {
                    return fail(ctx + ".weight must be a finite number >= 0");
                }
                ka.weight = w->num_val;
            }
            if (const JsonVal* h = item.find("hard")) {
                if (h->type != JsonVal::Type::Bool) return fail(ctx + ".hard must be a boolean");
                ka.hard = h->bool_val;
            }
            if (!parse_floorplan_source(item, ctx, ka.source, err)) return fail(err);
            spec.keep_away.push_back(std::move(ka));
        }
    }

    if (const JsonVal* adj_v = root.find("adjacency")) {
        if (adj_v->type != JsonVal::Type::Array) return fail("'adjacency' must be an array");
        for (std::size_t i = 0; i < adj_v->arr_val.size(); ++i) {
            const JsonVal& item = adj_v->arr_val[i];
            const std::string ctx = "adjacency[" + std::to_string(i) + "]";
            if (item.type != JsonVal::Type::Object) return fail(ctx + " must be an object");
            if (!check_allowed_keys(item, {"block_a", "block_b", "weight", "max_distance_um", "source"},
                                    ctx, err)) {
                return fail(err);
            }
            FloorplanAdjacency adj;
            const JsonVal* ba = item.find("block_a");
            const JsonVal* bb = item.find("block_b");
            if (!ba || ba->type != JsonVal::Type::String || ba->str_val.empty() ||
                !bb || bb->type != JsonVal::Type::String || bb->str_val.empty()) {
                return fail(ctx + " requires non-empty string 'block_a' and 'block_b'");
            }
            adj.block_a = ba->str_val;
            adj.block_b = bb->str_val;
            if (const JsonVal* w = item.find("weight")) {
                if (w->type != JsonVal::Type::Number || !std::isfinite(w->num_val) ||
                    !(w->num_val > 0.0)) {
                    return fail(ctx + ".weight must be a finite number > 0");
                }
                adj.weight = w->num_val;
            }
            if (const JsonVal* md = item.find("max_distance_um")) {
                if (md->type != JsonVal::Type::Number || !std::isfinite(md->num_val) ||
                    md->num_val < 0.0) {
                    return fail(ctx + ".max_distance_um must be a finite number >= 0");
                }
                adj.max_distance_um = md->num_val;
            }
            if (!parse_floorplan_source(item, ctx, adj.source, err)) return fail(err);
            spec.adjacency.push_back(std::move(adj));
        }
    }

    if (const auto* rules = root.find("pin_rules")) {
        if (rules->type != JsonVal::Type::Array) return fail("pin_rules must be an array");
        for (const auto& item : rules->arr_val) {
            if (item.type != JsonVal::Type::Object) return fail("Each pin rule must be an object.");
            if (!check_allowed_keys(item, {"ref", "target", "pin", "limit_mm", "remove"}, "pin_rules", err))
                return fail(err);
            const auto* ref = item.find("ref");
            const auto* target = item.find("target");
            const auto* pin = item.find("pin");
            const auto* limit = item.find("limit_mm");
            const auto* remove = item.find("remove");
            if (!ref || ref->type != JsonVal::Type::String || ref->str_val.empty())
                return fail("Each pin rule needs a reference.");
            FloorplanPinRule rule;
            rule.ref = ref->str_val;
            if (remove) {
                if (remove->type != JsonVal::Type::Bool || !remove->bool_val || target || pin || limit)
                    return fail("Use only ref and remove=true to remove a pin rule.");
            } else {
                if (!target || target->type != JsonVal::Type::String || target->str_val.empty() ||
                    !pin || pin->type != JsonVal::Type::String || pin->str_val.empty() || target->str_val == rule.ref)
                    return fail("A pin rule needs a different target part and a pin.");
                if (limit && (limit->type != JsonVal::Type::Number || limit->num_val <= 0.0 ||
                              !std::isfinite(limit->num_val * 1000.0)))
                    return fail("The pin limit must be positive and finite.");
                rule.target = target->str_val;
                rule.pin = pin->str_val;
                if (limit) rule.limit_mm = limit->num_val;
            }
            for (const auto& prior : spec.pin_rules) {
                if (prior.ref == rule.ref && (prior.target.empty() || rule.target.empty() ||
                    (prior.target == rule.target && prior.pin == rule.pin)))
                    return fail("Duplicate or conflicting pin rules for " + rule.ref);
            }
            spec.pin_rules.push_back(std::move(rule));
        }
    }

    if (const JsonVal* pr_v = root.find("part_rules")) {
        if (pr_v->type != JsonVal::Type::Array) {
            return fail("'part_rules' must be an array");
        }
        for (std::size_t i = 0; i < pr_v->arr_val.size(); ++i) {
            const JsonVal& rv = pr_v->arr_val[i];
            const std::string ctx = "part_rules[" + std::to_string(i) + "]";
            if (rv.type != JsonVal::Type::Object) return fail(ctx + " must be an object");
            if (!check_allowed_keys(rv,
                                    {"ref", "fixed_point", "fixed_point_mm", "board_edge",
                                     "edge_margin_mm", "attach_to_part", "attach_to_pin",
                                     "max_distance_mm", "source_page", "source"},
                                    ctx, err)) {
                return fail(err);
            }
            FloorplanPartRule pr;
            const JsonVal* ref_v = rv.find("ref");
            if (!ref_v || ref_v->type != JsonVal::Type::String || ref_v->str_val.empty()) {
                return fail(ctx + ".ref must be a non-empty string");
            }
            pr.ref = ref_v->str_val;
            const JsonVal* fp_v = rv.find("fixed_point_mm");
            if (!fp_v) fp_v = rv.find("fixed_point");
            if (fp_v) {
                if (fp_v->type != JsonVal::Type::Array || fp_v->arr_val.size() != 2 ||
                    fp_v->arr_val[0].type != JsonVal::Type::Number ||
                    fp_v->arr_val[1].type != JsonVal::Type::Number) {
                    return fail(ctx + ".fixed_point must be a 2-number array [x_mm, y_mm]");
                }
                pr.fixed_point_um = Vec2{fp_v->arr_val[0].num_val * 1000.0,
                                         fp_v->arr_val[1].num_val * 1000.0};
            }
            if (const JsonVal* be = rv.find("board_edge")) {
                if (be->type != JsonVal::Type::String) return fail(ctx + ".board_edge must be a string");
                pr.board_edge = be->str_val;
            }
            if (const JsonVal* em = rv.find("edge_margin_mm")) {
                if (em->type != JsonVal::Type::Number || !std::isfinite(em->num_val) || em->num_val < 0.0) {
                    return fail(ctx + ".edge_margin_mm must be a non-negative number");
                }
                pr.edge_margin_mm = em->num_val;
            }
            if (const JsonVal* ap = rv.find("attach_to_part")) {
                if (ap->type != JsonVal::Type::String) return fail(ctx + ".attach_to_part must be a string");
                pr.attach_to_part = ap->str_val;
            }
            if (const JsonVal* pin = rv.find("attach_to_pin")) {
                if (pin->type != JsonVal::Type::String) return fail(ctx + ".attach_to_pin must be a string");
                const std::string& raw = pin->str_val;
                const std::size_t sep = raw.find_first_of(".:");
                if (pr.attach_to_part.empty() && sep != std::string::npos) {
                    pr.attach_to_part = raw.substr(0, sep);
                    pr.attach_to_pin = raw.substr(sep + 1);
                } else {
                    pr.attach_to_pin = raw;
                }
            }
            if (const JsonVal* md = rv.find("max_distance_mm")) {
                if (md->type != JsonVal::Type::Number || !std::isfinite(md->num_val) || md->num_val < 0.0) {
                    return fail(ctx + ".max_distance_mm must be a non-negative number");
                }
                pr.max_distance_mm = md->num_val;
            }
            if (const JsonVal* sp = rv.find("source_page")) {
                if (sp->type != JsonVal::Type::Number || !sp->is_int || sp->int_val < 0) {
                    return fail(ctx + ".source_page must be a non-negative integer");
                }
                pr.source_page = static_cast<int>(sp->int_val);
            }
            if (!parse_floorplan_source(rv, ctx, pr.source, err)) return fail(err);
            spec.part_rules.push_back(std::move(pr));
        }
    }

    auto parse_vec2 = [&](const JsonVal& v, std::string_view field, Vec2& dst) -> bool {
        if (v.type == JsonVal::Type::Array) {
            if (v.arr_val.size() != 2 || v.arr_val[0].type != JsonVal::Type::Number ||
                v.arr_val[1].type != JsonVal::Type::Number ||
                !std::isfinite(v.arr_val[0].num_val) || !std::isfinite(v.arr_val[1].num_val)) {
                err = "field '" + std::string(field) + "' must be [x, y] finite numbers";
                return false;
            }
            dst = {v.arr_val[0].num_val, v.arr_val[1].num_val};
            return true;
        }
        if (v.type == JsonVal::Type::Object) {
            if (!check_allowed_keys(v, {"x", "y"}, field, err)) return false;
            const JsonVal* xv = v.find("x");
            const JsonVal* yv = v.find("y");
            if (!xv || !yv || xv->type != JsonVal::Type::Number ||
                yv->type != JsonVal::Type::Number || !std::isfinite(xv->num_val) ||
                !std::isfinite(yv->num_val)) {
                err = "field '" + std::string(field) + "' requires finite numeric 'x' and 'y'";
                return false;
            }
            dst = {xv->num_val, yv->num_val};
            return true;
        }
        err = "field '" + std::string(field) + "' must be [x, y] or {x, y}";
        return false;
    };

    if (const JsonVal* ca_v = root.find("channel_arrays")) {
        if (ca_v->type != JsonVal::Type::Array) return fail("'channel_arrays' must be an array");
        for (std::size_t i = 0; i < ca_v->arr_val.size(); ++i) {
            const JsonVal& item = ca_v->arr_val[i];
            const std::string ctx = "channel_arrays[" + std::to_string(i) + "]";
            if (item.type != JsonVal::Type::Object) return fail(ctx + " must be an object");
            if (!check_allowed_keys(item,
                                    {"name", "mode", "layout", "columns", "pitch_x_um",
                                     "pitch_y_um", "origin_um", "soft_weight", "auto_discover",
                                     "anchor_ref", "min_channels", "roles", "slices", "source"},
                                    ctx, err)) {
                return fail(err);
            }
            FloorplanChannelArray ca;
            const JsonVal* name_v = item.find("name");
            if (!name_v || name_v->type != JsonVal::Type::String || name_v->str_val.empty()) {
                return fail(ctx + ".name must be a non-empty string");
            }
            ca.name = name_v->str_val;

            if (const JsonVal* mv = item.find("mode")) {
                if (mv->type != JsonVal::Type::String) return fail(ctx + ".mode must be a string");
                auto pm = parse_channel_array_mode(mv->str_val);
                if (!pm) return fail(ctx + ".mode must be 'free', 'soft', or 'hard'");
                ca.mode = *pm;
            }
            if (const JsonVal* lv = item.find("layout")) {
                if (lv->type != JsonVal::Type::String) return fail(ctx + ".layout must be a string");
                auto pl = parse_channel_array_layout(lv->str_val);
                if (!pl) return fail(ctx + ".layout must be 'row' or 'grid'");
                ca.layout = *pl;
            }
            if (const JsonVal* cv = item.find("columns")) {
                if (cv->type != JsonVal::Type::Number || !cv->is_int || cv->int_val < 0) {
                    return fail(ctx + ".columns must be a non-negative integer");
                }
                ca.columns = static_cast<int>(cv->int_val);
            }
            if (const JsonVal* px = item.find("pitch_x_um")) {
                if (px->type != JsonVal::Type::Number || !std::isfinite(px->num_val) ||
                    px->num_val < 0.0) {
                    return fail(ctx + ".pitch_x_um must be a finite number >= 0");
                }
                ca.pitch_x_um = px->num_val;
            }
            if (const JsonVal* py = item.find("pitch_y_um")) {
                if (py->type != JsonVal::Type::Number || !std::isfinite(py->num_val) ||
                    py->num_val < 0.0) {
                    return fail(ctx + ".pitch_y_um must be a finite number >= 0");
                }
                ca.pitch_y_um = py->num_val;
            }
            if (const JsonVal* ov = item.find("origin_um")) {
                Vec2 o;
                if (!parse_vec2(*ov, ctx + ".origin_um", o)) return fail(err);
                ca.origin_um = o;
            }
            if (const JsonVal* sw = item.find("soft_weight")) {
                if (sw->type != JsonVal::Type::Number || !std::isfinite(sw->num_val) ||
                    sw->num_val < 0.0) {
                    return fail(ctx + ".soft_weight must be a finite number >= 0");
                }
                ca.soft_weight = sw->num_val;
            }
            if (const JsonVal* ad = item.find("auto_discover")) {
                if (ad->type != JsonVal::Type::Bool) {
                    return fail(ctx + ".auto_discover must be a boolean");
                }
                ca.auto_discover = ad->bool_val;
            }
            if (const JsonVal* ar = item.find("anchor_ref")) {
                if (ar->type != JsonVal::Type::String) {
                    return fail(ctx + ".anchor_ref must be a string");
                }
                ca.anchor_ref = ar->str_val;
            }
            if (const JsonVal* mc = item.find("min_channels")) {
                if (mc->type != JsonVal::Type::Number || !mc->is_int || mc->int_val < 2) {
                    return fail(ctx + ".min_channels must be an integer >= 2");
                }
                ca.min_channels = static_cast<int>(mc->int_val);
            }
            if (const JsonVal* rv = item.find("roles")) {
                if (rv->type != JsonVal::Type::Array) return fail(ctx + ".roles must be an array");
                for (std::size_t ri = 0; ri < rv->arr_val.size(); ++ri) {
                    const JsonVal& robj = rv->arr_val[ri];
                    const std::string rctx = ctx + ".roles[" + std::to_string(ri) + "]";
                    if (robj.type != JsonVal::Type::Object) return fail(rctx + " must be an object");
                    if (!check_allowed_keys(robj, {"role", "offset_um", "rotation_deg", "side"},
                                            rctx, err)) {
                        return fail(err);
                    }
                    ChannelArrayMemberRole role;
                    const JsonVal* rn = robj.find("role");
                    if (!rn || rn->type != JsonVal::Type::String || rn->str_val.empty()) {
                        return fail(rctx + ".role must be a non-empty string");
                    }
                    role.role = rn->str_val;
                    if (const JsonVal* off = robj.find("offset_um")) {
                        if (!parse_vec2(*off, rctx + ".offset_um", role.offset_um)) return fail(err);
                    }
                    if (const JsonVal* rot = robj.find("rotation_deg")) {
                        if (rot->type != JsonVal::Type::Number || !std::isfinite(rot->num_val)) {
                            return fail(rctx + ".rotation_deg must be a finite number");
                        }
                        role.rotation_deg = rot->num_val;
                    }
                    if (const JsonVal* sd = robj.find("side")) {
                        if (sd->type != JsonVal::Type::String) {
                            return fail(rctx + ".side must be a string");
                        }
                        auto ps = parse_channel_array_side(sd->str_val);
                        if (!ps) return fail(rctx + ".side must be 'any', 'front', or 'back'");
                        role.side = *ps;
                    }
                    ca.roles.push_back(std::move(role));
                }
            }
            if (const JsonVal* sv_arr = item.find("slices")) {
                if (sv_arr->type != JsonVal::Type::Array) {
                    return fail(ctx + ".slices must be an array");
                }
                for (std::size_t si = 0; si < sv_arr->arr_val.size(); ++si) {
                    const JsonVal& sobj = sv_arr->arr_val[si];
                    const std::string sctx = ctx + ".slices[" + std::to_string(si) + "]";
                    if (sobj.type != JsonVal::Type::Object) return fail(sctx + " must be an object");
                    if (!check_allowed_keys(sobj, {"channel", "refs", "anchor_ref", "anchor_pin"},
                                            sctx, err)) {
                        return fail(err);
                    }
                    ChannelArraySlice sl;
                    sl.channel_index = static_cast<int>(si);
                    if (const JsonVal* ch = sobj.find("channel")) {
                        if (ch->type != JsonVal::Type::Number || !ch->is_int || ch->int_val < 0) {
                            return fail(sctx + ".channel must be a non-negative integer");
                        }
                        sl.channel_index = static_cast<int>(ch->int_val);
                    }
                    const JsonVal* refs_v = sobj.find("refs");
                    if (!refs_v || !parse_string_list(*refs_v, sctx + ".refs", sl.refs, err)) {
                        return fail(refs_v ? err : (sctx + " requires 'refs' array"));
                    }
                    if (const JsonVal* ar = sobj.find("anchor_ref")) {
                        if (ar->type != JsonVal::Type::String) {
                            return fail(sctx + ".anchor_ref must be a string");
                        }
                        sl.anchor_ref = ar->str_val;
                    }
                    if (const JsonVal* ap = sobj.find("anchor_pin")) {
                        if (ap->type != JsonVal::Type::String) {
                            return fail(sctx + ".anchor_pin must be a string");
                        }
                        sl.anchor_pin = ap->str_val;
                    }
                    ca.slices.push_back(std::move(sl));
                }
            }
            if (!parse_floorplan_source(item, ctx, ca.source, err)) return fail(err);
            spec.channel_arrays.push_back(std::move(ca));
        }
    }

    if (const JsonVal* intent = root.find("intent")) {
        if (!parse_intent(*intent, spec.intent, err)) return fail(err);
    }

    if (!validate_floorplan(spec, &err)) return fail(err);
    out = std::move(spec);
    return true;
}

std::string format_floorplan_json(const FloorplanSpec& spec) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << spec.schema_version << ",\n";

    os << "  \"blocks\": [";
    for (std::size_t i = 0; i < spec.blocks.size(); ++i) {
        const FloorplanBlock& blk = spec.blocks[i];
        os << (i == 0 ? "\n" : ",\n") << "    {\n";
        os << "      \"name\": " << json_escape(blk.name);
        if (!blk.domain.empty()) {
            os << ",\n      \"domain\": " << json_escape(blk.domain);
        }
        if (!blk.source.empty()) {
            os << ",\n      \"source\": " << json_escape(blk.source);
        }
        if (!blk.refs.empty()) {
            os << ",\n      \"refs\": ";
            write_json_string_array(os, blk.refs);
        }
        if (!blk.ref_globs.empty()) {
            os << ",\n      \"ref_globs\": ";
            write_json_string_array(os, blk.ref_globs);
        }
        if (!blk.sheet_names.empty()) {
            os << ",\n      \"sheet_names\": ";
            write_json_string_array(os, blk.sheet_names);
        }
        if (!blk.group_names.empty()) {
            os << ",\n      \"group_names\": ";
            write_json_string_array(os, blk.group_names);
        }
        os << ",\n      \"cohesion_weight\": ";
        write_exact_json_double(os, blk.cohesion_weight);
        if (blk.region_weight != 1.0) {
            os << ",\n      \"region_weight\": ";
            write_exact_json_double(os, blk.region_weight);
        }
        if (blk.preferred_side != PlacerSidePreference::Any) {
            os << ",\n      \"preferred_side\": " << json_escape(placer_side_preference_name(blk.preferred_side));
        }
        if (blk.target_box_um) {
            os << ",\n      \"target_box_um\": ";
            write_json_box(os, *blk.target_box_um);
        }
        if (blk.hard_fence_um) {
            os << ",\n      \"hard_fence_um\": ";
            write_json_box(os, *blk.hard_fence_um);
            if (!blk.hard_fence_exclusive) {
                os << ",\n      \"hard_fence_exclusive\": false";
            }
        }
        os << "\n    }";
    }
    os << (spec.blocks.empty() ? "],\n" : "\n  ],\n");

    os << "  \"keep_away\": [";
    for (std::size_t i = 0; i < spec.keep_away.size(); ++i) {
        const FloorplanKeepAway& ka = spec.keep_away[i];
        os << (i == 0 ? "\n" : ",\n") << "    {";
        os << "\"block_a\": " << json_escape(ka.block_a)
           << ", \"block_b\": " << json_escape(ka.block_b)
           << ", \"min_distance_um\": ";
        write_exact_json_double(os, ka.min_distance_um);
        os << ", \"weight\": ";
        write_exact_json_double(os, ka.weight);
        os << ", \"hard\": " << (ka.hard ? "true" : "false");
        if (!ka.source.empty()) {
            os << ", \"source\": " << json_escape(ka.source);
        }
        os << "}";
    }
    os << (spec.keep_away.empty() ? "],\n" : "\n  ],\n");

    os << "  \"adjacency\": [";
    for (std::size_t i = 0; i < spec.adjacency.size(); ++i) {
        const FloorplanAdjacency& adj = spec.adjacency[i];
        os << (i == 0 ? "\n" : ",\n") << "    {";
        os << "\"block_a\": " << json_escape(adj.block_a)
           << ", \"block_b\": " << json_escape(adj.block_b)
           << ", \"weight\": ";
        write_exact_json_double(os, adj.weight);
        if (adj.max_distance_um > 0.0) {
            os << ", \"max_distance_um\": ";
            write_exact_json_double(os, adj.max_distance_um);
        }
        if (!adj.source.empty()) {
            os << ", \"source\": " << json_escape(adj.source);
        }
        os << "}";
    }
    os << (spec.adjacency.empty() ? "],\n" : "\n  ],\n");

    os << "  \"part_rules\": [";
    for (std::size_t i = 0; i < spec.part_rules.size(); ++i) {
        const FloorplanPartRule& pr = spec.part_rules[i];
        os << (i == 0 ? "\n" : ",\n") << "    {";
        os << "\"ref\": " << json_escape(pr.ref);
        if (!pr.source.empty()) {
            os << ", \"source\": " << json_escape(pr.source);
        }
        if (pr.fixed_point_um) {
            os << ", \"fixed_point_mm\": [";
            write_exact_json_double(os, pr.fixed_point_um->x / 1000.0);
            os << ", ";
            write_exact_json_double(os, pr.fixed_point_um->y / 1000.0);
            os << "]";
        }
        if (!pr.board_edge.empty()) {
            os << ", \"board_edge\": " << json_escape(pr.board_edge);
        }
        if (!pr.board_edge.empty() || pr.edge_margin_mm != 2.0) {
            os << ", \"edge_margin_mm\": ";
            write_exact_json_double(os, pr.edge_margin_mm);
        }
        if (!pr.attach_to_part.empty()) {
            os << ", \"attach_to_part\": " << json_escape(pr.attach_to_part);
        }
        if (!pr.attach_to_pin.empty()) {
            os << ", \"attach_to_pin\": " << json_escape(pr.attach_to_pin);
        }
        if (pr.max_distance_mm > 0.0) {
            os << ", \"max_distance_mm\": ";
            write_exact_json_double(os, pr.max_distance_mm);
        }
        if (pr.source_page > 0) {
            os << ", \"source_page\": " << pr.source_page;
        }
        os << "}";
    }
    os << (spec.part_rules.empty() ? "]" : "\n  ]");

    if (!spec.pin_rules.empty()) {
        os << ",\n  \"pin_rules\": [";
        for (const auto& rule : spec.pin_rules) {
            os << (&rule == &spec.pin_rules.front() ? "" : ",") << "\n    {\"ref\": " << json_escape(rule.ref);
            if (rule.target.empty()) os << ", \"remove\": true";
            else os << ", \"target\": " << json_escape(rule.target) << ", \"pin\": " << json_escape(rule.pin);
            if (rule.limit_mm > 0.0) {
                os << ", \"limit_mm\": ";
                write_exact_json_double(os, rule.limit_mm);
            }
            os << "}";
        }
        os << "\n  ]";
    }

    if (!spec.connectors.empty()) {
        os << ",\n  \"connectors\": [";
        for (std::size_t i = 0; i < spec.connectors.size(); ++i) {
            const FloorplanConnector& c = spec.connectors[i];
            os << (i == 0 ? "\n" : ",\n") << "    {";
            os << "\"ref\": " << json_escape(c.ref) << ", \"edge\": " << json_escape(c.edge);
            if (c.angle_deg) os << ", \"angle_deg\": " << *c.angle_deg;
            if (!c.source.empty()) os << ", \"source\": " << json_escape(c.source);
            os << "}";
        }
        os << "\n  ]";
    }

    if (!spec.channel_arrays.empty()) {
        os << ",\n  \"channel_arrays\": [";
        for (std::size_t i = 0; i < spec.channel_arrays.size(); ++i) {
            const FloorplanChannelArray& ca = spec.channel_arrays[i];
            os << (i == 0 ? "\n" : ",\n") << "    {\n";
            os << "      \"name\": " << json_escape(ca.name)
               << ",\n      \"mode\": " << json_escape(channel_array_mode_name(ca.mode))
               << ",\n      \"layout\": " << json_escape(channel_array_layout_name(ca.layout))
               << ",\n      \"columns\": " << ca.columns
               << ",\n      \"pitch_x_um\": ";
            write_exact_json_double(os, ca.pitch_x_um);
            os << ",\n      \"pitch_y_um\": ";
            write_exact_json_double(os, ca.pitch_y_um);
            if (ca.origin_um) {
                os << ",\n      \"origin_um\": [";
                write_exact_json_double(os, ca.origin_um->x);
                os << ", ";
                write_exact_json_double(os, ca.origin_um->y);
                os << "]";
            }
            os << ",\n      \"soft_weight\": ";
            write_exact_json_double(os, ca.soft_weight);
            os << ",\n      \"auto_discover\": " << (ca.auto_discover ? "true" : "false");
            if (!ca.anchor_ref.empty()) {
                os << ",\n      \"anchor_ref\": " << json_escape(ca.anchor_ref);
            }
            os << ",\n      \"min_channels\": " << ca.min_channels;
            if (!ca.source.empty()) {
                os << ",\n      \"source\": " << json_escape(ca.source);
            }
            os << ",\n      \"roles\": [";
            for (std::size_t ri = 0; ri < ca.roles.size(); ++ri) {
                const auto& r = ca.roles[ri];
                os << (ri == 0 ? "\n" : ",\n") << "        {\"role\": " << json_escape(r.role)
                   << ", \"offset_um\": [";
                write_exact_json_double(os, r.offset_um.x);
                os << ", ";
                write_exact_json_double(os, r.offset_um.y);
                os << "], \"rotation_deg\": ";
                write_exact_json_double(os, r.rotation_deg);
                os << ", \"side\": " << json_escape(channel_array_side_name(r.side)) << "}";
            }
            os << (ca.roles.empty() ? "],\n" : "\n      ],\n");
            os << "      \"slices\": [";
            for (std::size_t si = 0; si < ca.slices.size(); ++si) {
                const auto& sl = ca.slices[si];
                os << (si == 0 ? "\n" : ",\n") << "        {\"channel\": " << sl.channel_index
                   << ", \"refs\": ";
                write_json_string_array(os, sl.refs);
                if (!sl.anchor_ref.empty()) os << ", \"anchor_ref\": " << json_escape(sl.anchor_ref);
                if (!sl.anchor_pin.empty()) os << ", \"anchor_pin\": " << json_escape(sl.anchor_pin);
                os << "}";
            }
            os << (ca.slices.empty() ? "]\n    }" : "\n      ]\n    }");
        }
        os << "\n  ]";
    }

    if (!spec.intent.empty()) {
        os << ",\n  \"intent\": {\n";
        bool first_intent = true;
        auto sep = [&]() {
            if (!first_intent) os << ",\n";
            first_intent = false;
        };
        if (!spec.intent.hot_loops.empty()) {
            sep();
            os << "    \"hot_loops\": [";
            for (std::size_t i = 0; i < spec.intent.hot_loops.size(); ++i) {
                const auto& l = spec.intent.hot_loops[i];
                os << (i == 0 ? "\n" : ",\n") << "      {\"name\": " << json_escape(l.name)
                   << ", \"contacts\": [";
                for (std::size_t k = 0; k < l.contacts.size(); ++k) {
                    if (k > 0) os << ", ";
                    os << "{\"ref\": " << json_escape(l.contacts[k].reference)
                       << ", \"net\": " << json_escape(l.contacts[k].net) << "}";
                }
                os << "]";
                if (l.max_area_mm2 >= 0.0) {
                    os << ", \"max_area_mm2\": ";
                    write_exact_json_double(os, l.max_area_mm2);
                }
                os << "}";
            }
            os << "\n    ]";
        }
        if (!spec.intent.chains.empty()) {
            sep();
            os << "    \"chains\": [";
            for (std::size_t i = 0; i < spec.intent.chains.size(); ++i) {
                const auto& ch = spec.intent.chains[i];
                os << (i == 0 ? "\n" : ",\n") << "      {\"name\": " << json_escape(ch.name)
                   << ", \"refs\": ";
                write_json_string_array(os, ch.references);
                if (ch.max_detour_ratio >= 0.0) {
                    os << ", \"max_detour_ratio\": ";
                    write_exact_json_double(os, ch.max_detour_ratio);
                }
                os << "}";
            }
            os << "\n    ]";
        }
        if (!spec.intent.crystal_min_edge_mm.empty()) {
            sep();
            os << "    \"crystal_min_edge_mm\": {";
            for (std::size_t i = 0; i < spec.intent.crystal_min_edge_mm.size(); ++i) {
                if (i > 0) os << ", ";
                os << json_escape(spec.intent.crystal_min_edge_mm[i].first) << ": ";
                write_exact_json_double(os, spec.intent.crystal_min_edge_mm[i].second);
            }
            os << "}";
        }
        if (!spec.intent.radio_max_edge_mm.empty()) {
            sep();
            os << "    \"radio_max_edge_mm\": {";
            for (std::size_t i = 0; i < spec.intent.radio_max_edge_mm.size(); ++i) {
                if (i > 0) os << ", ";
                os << json_escape(spec.intent.radio_max_edge_mm[i].first) << ": ";
                write_exact_json_double(os, spec.intent.radio_max_edge_mm[i].second);
            }
            os << "}";
        }
        if (!spec.intent.rows.empty()) {
            sep();
            os << "    \"rows\": [";
            for (const auto& row : spec.intent.rows) {
                os << (&row == &spec.intent.rows.front() ? "\n" : ",\n") << "      {\"name\": " << json_escape(row.name)
                   << ", \"origin_mm\": [";
                write_exact_json_double(os, row.origin_mm.x);
                os << ", ";
                write_exact_json_double(os, row.origin_mm.y);
                os << "], \"axis_deg\": ";
                write_exact_json_double(os, row.axis_deg);
                os << ", \"datum\": " << json_escape(row.datum) << ", \"pitch_mm\": ";
                write_exact_json_double(os, row.pitch_mm);
                os << ", \"tolerance_mm\": ";
                write_exact_json_double(os, row.tolerance_mm);
                os << ", \"slots\": [";
                for (const auto& slot : row.slots) {
                    if (&slot != &row.slots.front()) os << ", ";
                    if (slot.reference.empty()) os << "{\"vacant\": " << json_escape(slot.vacancy) << "}";
                    else os << "{\"ref\": " << json_escape(slot.reference) << "}";
                }
                os << "]}";
            }
            os << "\n    ]";
        }
        if (!spec.intent.blocks.empty()) {
            sep();
            os << "    \"blocks\": [";
            for (std::size_t i = 0; i < spec.intent.blocks.size(); ++i) {
                const auto& b = spec.intent.blocks[i];
                os << (i == 0 ? "\n" : ",\n") << "      {\"name\": " << json_escape(b.name)
                   << ", \"refs\": ";
                write_json_string_array(os, b.members);
                os << ", \"foreign_refs\": ";
                write_json_string_array(os, b.foreign_parts);
                os << "}";
            }
            os << "\n    ]";
        }
        os << "\n  }";
    }

    os << "\n}\n";
    return os.str();
}

bool validate_floorplan(const FloorplanSpec& spec, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (spec.schema_version != kPlacerFloorplanSchemaVersion) {
        return fail("floorplan schema_version must be " +
                    std::to_string(kPlacerFloorplanSchemaVersion));
    }
    std::set<std::string> row_names;
    for (const auto& row : spec.intent.rows) {
        if (row.name.empty() || !row_names.insert(row.name).second)
            return fail("intent.rows requires a unique name for each row");
        if (const auto problem = row.problem(); !problem.empty())
            return fail("intent.rows '" + row.name + "': " + problem);
    }
    std::set<std::string> connector_refs;
    for (const auto& c : spec.connectors) {
        if (c.ref.empty() || !connector_refs.insert(c.ref).second) {
            return fail("empty or duplicate connector reference '" + c.ref + "'");
        }
        if (c.edge != "none" && std::find(kEdges.begin(), kEdges.end(), c.edge) == kEdges.end()) {
            return fail("invalid connector edge for '" + c.ref + "'");
        }
        if (c.angle_deg && (c.edge == "none" || *c.angle_deg < 0 ||
                            *c.angle_deg > 270 || *c.angle_deg % 90 != 0)) {
            return fail("invalid connector angle for '" + c.ref + "'");
        }
        if (!c.source.empty() && !is_valid_floorplan_source(c.source)) {
            return fail("connector '" + c.ref + "' has invalid source '" + c.source + "'");
        }
    }
    std::set<std::string> names;
    for (const auto& blk : spec.blocks) {
        if (blk.name.empty()) return fail("floorplan block has empty name");
        if (!names.insert(blk.name).second) {
            return fail("duplicate floorplan block name '" + blk.name + "'");
        }
        if (!blk.source.empty() && !is_valid_floorplan_source(blk.source)) {
            return fail("block '" + blk.name + "' has invalid source '" + blk.source + "'");
        }
        if (!std::isfinite(blk.cohesion_weight) || blk.cohesion_weight < 0.0) {
            return fail("block '" + blk.name + "' has invalid cohesion_weight");
        }
        if (!std::isfinite(blk.region_weight) || blk.region_weight < 0.0) {
            return fail("block '" + blk.name + "' has invalid region_weight");
        }
        if (blk.target_box_um) {
            const Box tb = blk.target_box_um->to_box();
            if (!is_finite_box(tb) || !(tb.x1 > tb.x0) || !(tb.y1 > tb.y0)) {
                return fail("block '" + blk.name + "' has invalid target_box_um");
            }
        }
        if (blk.hard_fence_um) {
            const Box fb = blk.hard_fence_um->to_box();
            if (!is_finite_box(fb) || !(fb.x1 > fb.x0) || !(fb.y1 > fb.y0)) {
                return fail("block '" + blk.name + "' has invalid hard_fence_um");
            }
        }
        auto check_poly = [&](const std::vector<Vec2>& poly, const char* label) -> bool {
            if (poly.empty()) return true;
            if (poly.size() < 3) return false;
            for (const Vec2& pt : poly) {
                if (!is_finite_vec(pt)) return false;
            }
            (void)label;
            return std::abs(polygon_signed_area(poly)) > kCoordEps;
        };
        if (!check_poly(blk.target_polygon_um, "target_polygon_um")) {
            return fail("block '" + blk.name + "' has invalid target_polygon_um");
        }
        if (!check_poly(blk.hard_fence_polygon_um, "hard_fence_polygon_um")) {
            return fail("block '" + blk.name + "' has invalid hard_fence_polygon_um");
        }
    }
    for (const auto& ka : spec.keep_away) {
        if (ka.block_a == ka.block_b) {
            return fail("keep_away cannot reference the same block '" + ka.block_a + "' twice");
        }
        if (names.find(ka.block_a) == names.end()) {
            return fail("keep_away references unknown block '" + ka.block_a + "'");
        }
        if (names.find(ka.block_b) == names.end()) {
            return fail("keep_away references unknown block '" + ka.block_b + "'");
        }
        if (!std::isfinite(ka.min_distance_um) || !(ka.min_distance_um > 0.0)) {
            return fail("keep_away between '" + ka.block_a + "' and '" + ka.block_b +
                        "' requires min_distance_um > 0");
        }
        if (!std::isfinite(ka.weight) || ka.weight < 0.0) {
            return fail("keep_away between '" + ka.block_a + "' and '" + ka.block_b +
                        "' requires weight >= 0");
        }
        if (!ka.source.empty() && !is_valid_floorplan_source(ka.source)) {
            return fail("keep_away between '" + ka.block_a + "' and '" + ka.block_b +
                        "' has invalid source '" + ka.source + "'");
        }
    }
    for (const auto& adj : spec.adjacency) {
        if (adj.block_a == adj.block_b) {
            return fail("adjacency cannot reference the same block '" + adj.block_a + "' twice");
        }
        if (names.find(adj.block_a) == names.end()) {
            return fail("adjacency references unknown block '" + adj.block_a + "'");
        }
        if (names.find(adj.block_b) == names.end()) {
            return fail("adjacency references unknown block '" + adj.block_b + "'");
        }
        if (!std::isfinite(adj.weight) || !(adj.weight > 0.0)) {
            return fail("adjacency between '" + adj.block_a + "' and '" + adj.block_b +
                        "' requires weight > 0");
        }
        if (!std::isfinite(adj.max_distance_um) || adj.max_distance_um < 0.0) {
            return fail("adjacency between '" + adj.block_a + "' and '" + adj.block_b +
                        "' requires max_distance_um >= 0");
        }
        if (!adj.source.empty() && !is_valid_floorplan_source(adj.source)) {
            return fail("adjacency between '" + adj.block_a + "' and '" + adj.block_b +
                        "' has invalid source '" + adj.source + "'");
        }
    }
    for (const auto& pr : spec.part_rules) {
        if (pr.ref.empty()) return fail("part_rules entry requires non-empty ref");
        if (!pr.board_edge.empty()) {
            const std::string& e = pr.board_edge;
            if (e != "north" && e != "south" && e != "east" && e != "west" && e != "any") {
                return fail("part_rules '" + pr.ref + "' has invalid board_edge '" + e + "'");
            }
        }
        if (!std::isfinite(pr.edge_margin_mm) || pr.edge_margin_mm < 0.0) {
            return fail("part_rules '" + pr.ref + "' requires edge_margin_mm >= 0");
        }
        if (!std::isfinite(pr.max_distance_mm) || pr.max_distance_mm < 0.0) {
            return fail("part_rules '" + pr.ref + "' requires max_distance_mm >= 0");
        }
        if (!pr.source.empty() && !is_valid_floorplan_source(pr.source)) {
            return fail("part_rules '" + pr.ref + "' has invalid source '" + pr.source + "'");
        }
    }
    for (const auto& ca : spec.channel_arrays) {
        if (!ca.source.empty() && !is_valid_floorplan_source(ca.source)) {
            return fail("channel_array '" + ca.name + "' has invalid source '" + ca.source + "'");
        }
    }

    if (!spec.channel_arrays.empty() && !validate_channel_arrays(spec.channel_arrays, error)) {
        return false;
    }
    return true;
}

FloorplanFeasibilityResult check_floorplan_feasibility(const PlacerBoard& board,
                                                       const FloorplanSpec& spec,
                                                       const PlacerOptions& options) {
    FloorplanFeasibilityResult res;
    res.resolved_block_members.resize(spec.blocks.size());

    std::string err;
    if (!validate_floorplan(spec, &err)) {
        res.ok = false;
        res.diagnostics.push_back({"invalid_floorplan", "", err, true});
        return res;
    }
    if (!board.has_valid_outline()) {
        res.ok = false;
        res.diagnostics.push_back({"invalid_outline", "", "board outline is missing or degenerate", true});
        return res;
    }

    auto add_diag = [&](std::string code, std::string block_name, std::string detail,
                        bool fatal = true) {
        if (fatal) res.ok = false;
        res.diagnostics.push_back({std::move(code), std::move(block_name), std::move(detail), fatal});
    };

    const PlacerIdentityTable ids = resolve_placer_identities(board);

    for (const auto& c : spec.connectors) {
        const PartMatch m = resolve_part_selector(ids, c.ref);
        if (m.kind == PartMatchKind::NotFound) {
            add_diag("unresolved_ref", "", "unknown connector '" + c.ref + "'");
        } else if (m.kind == PartMatchKind::Ambiguous) {
            add_diag("ambiguous_ref", "",
                     "connector rule for shared reference '" + c.ref +
                         "' is ambiguous and applied to no part; conflicting UUIDs: " +
                         format_uuid_list(m.match_uuids),
                     /*fatal=*/false);
        } else if (c.edge != "none") {
            const auto& p = board.parts[m.index];
            if (!p.locked && p.pins.empty() && (options.mode == PlacerMode::All ||
                (options.mode == PlacerMode::Missing && !is_part_on_board(board, p)))) {
                add_diag("missing_copper", "", "connector '" + c.ref + "' has no copper pads");
            }
        }
    }

    for (std::size_t i = 0; i < spec.part_rules.size(); ++i) {
        const auto& pr = spec.part_rules[i];
        const PartMatch rm = resolve_part_selector(ids, pr.ref);
        if (rm.kind == PartMatchKind::Ambiguous) {
            add_diag("ambiguous_ref", "",
                     "part_rules[" + std::to_string(i) + "] for shared reference '" + pr.ref +
                         "' is ambiguous and applied to no part; conflicting UUIDs: " +
                         format_uuid_list(rm.match_uuids),
                     /*fatal=*/false);
        }
        if (!pr.attach_to_part.empty()) {
            const PartMatch am = resolve_part_selector(ids, pr.attach_to_part);
            if (am.kind == PartMatchKind::Ambiguous) {
                add_diag("ambiguous_ref", "",
                         "part_rules[" + std::to_string(i) + "] attach_to_part '" + pr.attach_to_part +
                             "' is ambiguous and applied to no part; conflicting UUIDs: " +
                             format_uuid_list(am.match_uuids),
                         /*fatal=*/false);
            }
        }
    }

    std::vector<std::set<std::size_t>> block_member_indices(spec.blocks.size());

    // 1. Resolve part selectors and flag unresolved/ambiguous refs, globs, sheets, and groups.
    for (std::size_t bi = 0; bi < spec.blocks.size(); ++bi) {
        const auto& blk = spec.blocks[bi];
        for (const auto& r : blk.refs) {
            const PartMatch m = resolve_part_selector(ids, r);
            if (m.kind == PartMatchKind::NotFound) {
                add_diag("unresolved_ref", blk.name,
                         "block '" + blk.name + "' references unknown part '" + r + "'");
            } else if (m.kind == PartMatchKind::Ambiguous) {
                add_diag("ambiguous_ref", blk.name,
                         "block '" + blk.name + "' references shared reference '" + r +
                             "' (ambiguous; applied to no part; conflicting UUIDs: " +
                             format_uuid_list(m.match_uuids) + ")",
                         /*fatal=*/false);
            } else {
                block_member_indices[bi].insert(m.index);
            }
        }
        for (const auto& g : blk.ref_globs) {
            int hits = 0;
            for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
                const auto& p = board.parts[pi];
                if (!p.ref.empty() && glob_match(g, p.ref, false)) {
                    block_member_indices[bi].insert(pi);
                    ++hits;
                }
            }
            if (hits == 0) {
                add_diag("unresolved_glob", blk.name,
                         "block '" + blk.name + "' ref_glob '" + g + "' matched no parts");
            }
        }
        for (const auto& sh : blk.sheet_names) {
            int hits = 0;
            for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
                const auto& p = board.parts[pi];
                const bool hit = blk.from_rule_area
                                     ? rule_area_sheet_matches(sh, p.sheet_name)
                                     : (!p.sheet_name.empty() && glob_match(sh, p.sheet_name, false));
                if (hit) {
                    block_member_indices[bi].insert(pi);
                    ++hits;
                }
            }
            if (hits == 0) {
                add_diag("unresolved_sheet", blk.name,
                         "block '" + blk.name + "' sheet_name '" + sh + "' matched no parts");
            }
        }
        for (const auto& gn : blk.group_names) {
            int hits = 0;
            for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
                const auto& p = board.parts[pi];
                for (const auto& pg : p.group_names) {
                    if (blk.from_rule_area ? (gn == pg) : glob_match(gn, pg, false)) {
                        block_member_indices[bi].insert(pi);
                        ++hits;
                        break;
                    }
                }
            }
            if (hits == 0) {
                add_diag("unresolved_group", blk.name,
                         "block '" + blk.name + "' group_name '" + gn + "' matched no parts");
            }
        }
        for (const auto& cc : blk.component_classes) {
            for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
                const auto& p = board.parts[pi];
                if (std::find(p.component_classes.begin(), p.component_classes.end(), cc) !=
                    p.component_classes.end()) {
                    block_member_indices[bi].insert(pi);
                }
            }
        }
        for (std::size_t pi : block_member_indices[bi]) {
            res.resolved_block_members[bi].push_back(ids.parts[pi].display);
        }
        std::sort(res.resolved_block_members[bi].begin(), res.resolved_block_members[bi].end());
    }

    const Box ob = board.outline_bbox();

    // 2. Hard-fence capacity, single-part fit, and fixed-part conflicts.
    for (std::size_t bi = 0; bi < spec.blocks.size(); ++bi) {
        const auto& blk = spec.blocks[bi];
        const bool has_poly = blk.hard_fence_polygon_um.size() >= 3;
        if ((!has_poly && !blk.hard_fence_um) || block_member_indices[bi].empty()) continue;
        const Box fb = has_poly ? polygon_bbox(blk.hard_fence_polygon_um) : blk.hard_fence_um->to_box();
        if (!boxes_strictly_overlap(fb, ob)) {
            add_diag("fence_outside_outline", blk.name,
                     "hard fence of block '" + blk.name + "' lies outside the board outline");
            continue;
        }
        const double fw = fb.x1 - fb.x0;
        const double fh = fb.y1 - fb.y0;
        const double fence_area =
            has_poly ? region_poly_area(blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)
                     : (fw * fh);

        double front_area = 0.0;
        double back_area = 0.0;
        double flex_area = 0.0;
        const bool block_allows_both =
            !(blk.hard_side && blk.preferred_side != PlacerSidePreference::Any);
        for (std::size_t pi : block_member_indices[bi]) {
            const auto& part = board.parts[pi];
            const double pw = part.local_courtyard_um.x1 - part.local_courtyard_um.x0;
            const double ph = part.local_courtyard_um.y1 - part.local_courtyard_um.y0;
            bool fits_any_rot = false;
            for (int ang : effective_allowed_rotations(part)) {
                const double rw = (ang == 90 || ang == 270) ? ph : pw;
                const double rh = (ang == 90 || ang == 270) ? pw : ph;
                if (rw <= fw + kCoordEps && rh <= fh + kCoordEps && pw * ph <= fence_area + kCoordEps) {
                    fits_any_rot = true;
                    break;
                }
            }
            if (!fits_any_rot) {
                add_diag("member_too_large_for_fence", blk.name,
                         "part '" + ids.parts[pi].display + "' courtyard exceeds hard fence of block '" +
                             blk.name + "' in all permitted rotations");
            }
            const double eff_area = pw * ph;
            if (part_has_through_hole(part)) {
                front_area += eff_area;
                back_area += eff_area;
            } else if (options.allow_side_flip && part.allow_side_flip && !part.locked && block_allows_both) {
                flex_area += eff_area;
            } else {
                const bool front = block_allows_both ? part.side == PlacerSide::Front
                                                     : blk.preferred_side == PlacerSidePreference::Front;
                (front ? front_area : back_area) += eff_area;
            }
        }
        const double total_capacity =
            (options.allow_side_flip && block_allows_both) ? (2.0 * fence_area) : fence_area;
        const bool overfull =
            (front_area > fence_area + kCoordEps) || (back_area > fence_area + kCoordEps) ||
            (front_area + back_area + flex_area > total_capacity + kCoordEps);
        if (overfull) {
            add_diag("overfull_hard_fence", blk.name,
                     "sum of member courtyard areas exceeds hard fence area of block '" +
                         blk.name + "'");
        }

        // Fixed/locked part conflicts with hard fences.
        for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
            const auto& part = board.parts[pi];
            const bool is_fixed =
                part.locked || is_static_unconnected_part(board, ids, pi, &spec) ||
                (options.mode == PlacerMode::Off) ||
                (options.mode == PlacerMode::Missing && is_part_on_board(board, part));
            if (!is_fixed) continue;
            const bool is_mem = block_member_indices[bi].count(pi) > 0;
            const Box pcw = placer_part_courtyard_world(part);
            if (is_mem) {
                const bool inside_ok =
                    has_poly ? box_in_region_poly(pcw, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)
                             : box_inside_box(pcw, fb);
                const bool side_ok = !blk.hard_side || part_side_matches_pref(part.side, blk.preferred_side);
                if (!inside_ok || !side_ok) {
                    add_diag("fixed_part_fence_conflict", blk.name,
                             "fixed/locked member '" + ids.parts[pi].display +
                                 "' lies outside hard fence of block '" + blk.name + "'");
                }
            } else if (blk.hard_fence_exclusive) {
                const bool hits =
                    has_poly ? box_hits_region_poly(pcw, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)
                             : boxes_strictly_overlap(pcw, fb);
                if (hits) {
                    add_diag("fixed_part_fence_conflict", blk.name,
                             "fixed/locked non-member '" + ids.parts[pi].display +
                                 "' intrudes into exclusive hard fence of block '" + blk.name + "'");
                }
            }
        }
    }

    // 3. Mutually contradictory hard fences.
    for (std::size_t i = 0; i < spec.blocks.size(); ++i) {
        if (!spec.blocks[i].hard_fence_um || block_member_indices[i].empty()) continue;
        const Box fi = spec.blocks[i].hard_fence_um->to_box();
        for (std::size_t j = i + 1; j < spec.blocks.size(); ++j) {
            if (!spec.blocks[j].hard_fence_um || block_member_indices[j].empty()) continue;
            const Box fj = spec.blocks[j].hard_fence_um->to_box();
            const bool fences_overlap = boxes_strictly_overlap(fi, fj);

            // Shared member in disjoint fences or opposite hard sides is impossible.
            std::vector<std::size_t> shared;
            std::set_intersection(block_member_indices[i].begin(), block_member_indices[i].end(),
                                  block_member_indices[j].begin(), block_member_indices[j].end(),
                                  std::back_inserter(shared));
            if (!shared.empty() && !fences_overlap) {
                add_diag("contradictory_hard_fences", spec.blocks[i].name,
                         "part '" + ids.parts[shared.front()].display + "' belongs to disjoint hard fences '" +
                             spec.blocks[i].name + "' and '" + spec.blocks[j].name + "'");
            }
            if (!shared.empty() && spec.blocks[i].hard_side && spec.blocks[j].hard_side &&
                spec.blocks[i].preferred_side != PlacerSidePreference::Any &&
                spec.blocks[j].preferred_side != PlacerSidePreference::Any &&
                spec.blocks[i].preferred_side != spec.blocks[j].preferred_side) {
                add_diag("contradictory_hard_fences", spec.blocks[i].name,
                         "part '" + ids.parts[shared.front()].display + "' requires opposite board sides in '" +
                             spec.blocks[i].name + "' and '" + spec.blocks[j].name + "'");
            }
            // Overlapping exclusive fences with non-identical membership contradict exclusivity.
            if (fences_overlap &&
                (spec.blocks[i].hard_fence_exclusive || spec.blocks[j].hard_fence_exclusive) &&
                block_member_indices[i] != block_member_indices[j]) {
                // Check whether either block has a member that cannot fit in the non-overlapping
                // remainder or simply reject overlapping exclusive fences cleanly.
                add_diag("contradictory_hard_fences", spec.blocks[i].name,
                         "exclusive hard fences '" + spec.blocks[i].name + "' and '" +
                             spec.blocks[j].name + "' overlap with differing membership");
            }
        }
    }

    // 4. Hard keep_away contradiction with hard fences that are too close even at farthest corners.
    std::map<std::string, std::size_t> name_to_bi;
    for (std::size_t bi = 0; bi < spec.blocks.size(); ++bi) {
        name_to_bi[spec.blocks[bi].name] = bi;
    }
    for (const auto& ka : spec.keep_away) {
        if (!ka.hard) continue;
        const auto& ba = spec.blocks[name_to_bi[ka.block_a]];
        const auto& bb = spec.blocks[name_to_bi[ka.block_b]];
        if (ba.hard_fence_um && bb.hard_fence_um) {
            const Box fa = ba.hard_fence_um->to_box();
            const Box fb = bb.hard_fence_um->to_box();
            const double max_dx = std::max(std::abs(fa.x1 - fb.x0), std::abs(fb.x1 - fa.x0));
            const double max_dy = std::max(std::abs(fa.y1 - fb.y0), std::abs(fb.y1 - fa.y0));
            const double max_possible = std::sqrt(max_dx * max_dx + max_dy * max_dy);
            if (max_possible < ka.min_distance_um - kCoordEps) {
                add_diag("contradictory_hard_fences", ba.name,
                         "hard fences of '" + ba.name + "' and '" + bb.name +
                             "' cannot satisfy hard keep_away distance");
            }
        }
    }

    // 5. Optional per-side board utilization gate (62% warn, 95% refuse; Plan item 115).
    if (options.enable_utilization_gate) {
        BoardUtilizationThresholds ut;
        ut.warn_ratio = options.utilization_warn_ratio;
        ut.refuse_ratio = options.utilization_refuse_ratio;
        const BoardUtilizationGateReport ug = evaluate_board_utilization_gate(board, ut);
        auto emit_side = [&](const SideUtilizationReport& sr, const char* label) {
            if (sr.status == BoardUtilizationStatus::Refuse) {
                add_diag("placement.utilization_refuse", label, sr.reason, /*fatal=*/true);
            } else if (sr.status == BoardUtilizationStatus::Warn) {
                add_diag("placement.utilization_warn", label, sr.reason, /*fatal=*/false);
            }
        };
        emit_side(ug.front, "front");
        emit_side(ug.back, "back");
    }

    // 6. Channel-array resolution feasibility (plan item 195).
    if (!spec.channel_arrays.empty()) {
        for (const auto& ca : spec.channel_arrays) {
            for (const auto& sl : ca.slices) {
                for (const auto& r : sl.refs) {
                    const PartMatch m = resolve_part_selector(ids, r);
                    if (m.kind == PartMatchKind::Ambiguous) {
                        add_diag("ambiguous_ref", ca.name,
                                 "channel_array '" + ca.name + "' references shared reference '" + r +
                                     "' (ambiguous; applied to no part; conflicting UUIDs: " +
                                     format_uuid_list(m.match_uuids) + ")",
                                 /*fatal=*/false);
                    }
                }
            }
        }
        std::vector<ResolvedChannelArray> resolved;
        std::string ca_err;
        if (!resolve_channel_arrays(board, spec, options, resolved, &ca_err)) {
            add_diag("invalid_channel_array", "", ca_err);
        }
    }

    return res;
}

// --- Board validation, geometry helpers, and reference-free withholding ---

bool validate_placer_board(const PlacerBoard& board, const PlacerOptions& options,
                           std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (!board.has_valid_outline()) {
        return fail("board outline must have at least 3 finite vertices with positive area");
    }
    if (!std::isfinite(options.courtyard_margin_um) || options.courtyard_margin_um < 0.0) {
        return fail("courtyard_margin_um must be finite and >= 0");
    }
    if (!std::isfinite(options.placement_grid_um) || options.placement_grid_um < 0.0) {
        return fail("placement_grid_um must be finite and >= 0");
    }
    if (!std::isfinite(options.copper_to_edge_um) || options.copper_to_edge_um < 0.0) {
        return fail("copper_to_edge_um must be finite and >= 0");
    }
    if (!std::isfinite(options.connector_plug_clearance_um) || options.connector_plug_clearance_um < 0.0) {
        return fail("connector_plug_clearance_um must be finite and >= 0");
    }
    if (!std::isfinite(options.outline_margin_um) || options.outline_margin_um < 0.0) {
        return fail("outline_margin_um must be finite and >= 0");
    }
    if (!std::isfinite(options.density_weight) || options.density_weight < 0.0 ||
        !std::isfinite(options.outline_weight) || options.outline_weight < 0.0 ||
        !std::isfinite(options.lse_gamma_um) || !(options.lse_gamma_um > 0.0)) {
        return fail("global placement weights must be finite and non-negative (lse_gamma_um > 0)");
    }
    if (!std::isfinite(options.crossing_weight) || options.crossing_weight < 0.0 ||
        !std::isfinite(options.pin_side_weight) || options.pin_side_weight < 0.0) {
        return fail("refinement weights must be finite and non-negative");
    }
    if (options.max_global_iters < 0 || options.max_swap_passes < 0 || options.num_seeds < 1 ||
        options.max_blocker_relocations < 0) {
        return fail("iteration counts and num_seeds must be valid non-negative integers");
    }

    for (std::size_t i = 0; i < board.cutouts_um.size(); ++i) {
        const auto& c = board.cutouts_um[i];
        if (c.size() < 3) return fail("cutout " + std::to_string(i) + " has fewer than 3 vertices");
        for (const Vec2& p : c) {
            if (!is_finite_vec(p)) return fail("cutout contains non-finite coordinate");
        }
    }
    for (const auto& ko : board.keepouts) {
        for (const auto& ring : ko.cutouts_um) {
            if (ring.size() < 3 || !std::all_of(ring.begin(), ring.end(), is_finite_vec)) {
                return fail("keepout '" + ko.name + "' has an invalid cutout");
            }
        }
        if (ko.polygon_um.size() >= 3) {
            for (const Vec2& p : ko.polygon_um) {
                if (!is_finite_vec(p)) return fail("keepout polygon contains non-finite coordinate");
            }
        } else if (!is_finite_box(ko.box_um) || ko.box_um.x1 < ko.box_um.x0 ||
                   ko.box_um.y1 < ko.box_um.y0) {
            return fail("keepout '" + ko.name + "' has invalid box or polygon");
        }
    }
    for (const auto& net : board.nets) {
        if (!std::isfinite(net.weight) || net.weight < 0.0) {
            return fail("net '" + net.name + "' has invalid weight");
        }
        if (!std::isfinite(net.min_clearance_um) || net.min_clearance_um < 0.0) {
            return fail("net '" + net.name + "' has invalid min_clearance_um");
        }
    }

    const PlacerIdentityTable ids = resolve_placer_identities(board);
    for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
        const auto& part = board.parts[pi];
        const std::string& label = ids.parts[pi].display;
        if (!is_finite_vec(part.pos_um) || !std::isfinite(part.angle_deg)) {
            return fail("part '" + label + "' has non-finite pose");
        }
        if (!is_finite_box(part.local_body_um) || !is_finite_box(part.local_copper_um)) {
            return fail("part '" + label + "' has non-finite body or copper bounds");
        }
        if (!is_finite_box(part.local_courtyard_um) ||
            part.local_courtyard_um.x1 < part.local_courtyard_um.x0 ||
            part.local_courtyard_um.y1 < part.local_courtyard_um.y0) {
            return fail("part '" + label + "' has invalid local_courtyard_um");
        }
        for (const auto& lko : part.local_keepouts_um) {
            if (!is_finite_box(lko) || lko.x1 < lko.x0 || lko.y1 < lko.y0) {
                return fail("part '" + label + "' has invalid local_keepouts_um");
            }
        }
        for (const auto& pin : part.pins) {
            if (!is_finite_vec(pin.local_pos_um) || !std::isfinite(pin.pad_radius_um) ||
                pin.pad_radius_um < 0.0) {
                return fail("part '" + label + "' pin '" + pin.name + "' has invalid geometry");
            }
        }
    }
    return true;
}

Vec2 placer_part_pin_world(const PlacerPart& part, const PlacerPin& pin) {
    return transform_local_point(part, pin.local_pos_um);
}

Shape placer_part_body_world(const PlacerPart& part) {
    const Box& body = part.local_body_um.empty() ? part.local_courtyard_um : part.local_body_um;
    return Shape::polygon(oriented_box_corners(part, body));
}

Box placer_part_courtyard_world(const PlacerPart& part) {
    return transform_local_box(part, part.local_courtyard_um);
}

double placer_courtyard_gap_um(const PlacerPart& a, const PlacerPart& b) {
    return box_box_distance(placer_part_courtyard_world(a), placer_part_courtyard_world(b));
}

std::vector<Box> placer_part_keepouts_world(const PlacerPart& part) {
    std::vector<Box> out;
    out.reserve(part.local_keepouts_um.size());
    for (const Box& lb : part.local_keepouts_um) {
        out.push_back(transform_local_box(part, lb));
    }
    return out;
}

bool is_part_on_board(const PlacerBoard& board, const PlacerPart& part) {
    if (!board.has_valid_outline()) return false;
    if (part.pins.empty()) {
        const Box cw = placer_part_courtyard_world(part);
        if (!box_inside_polygon(cw, board.outline_um, 0.0)) return false;
        for (const auto& cut : board.cutouts_um) {
            if (box_intersects_polygon(cw, cut)) return false;
        }
        return true;
    }
    // Containment of the pad bounds is sufficient even when the disk
    // approximation of a long pad crosses the edge.
    if (!part.local_copper_um.empty() && copper_bounds_inside(board, part, 2 * kCoordEps)) return true;
    for (const auto& pin : part.pins) {
        const Vec2 wp = placer_part_pin_world(part, pin);
        if (!pad_inside_polygon(wp, pin.pad_radius_um, board.outline_um)) return false;
        for (const auto& cut : board.cutouts_um) {
            if (pad_hits_polygon(wp, pin.pad_radius_um, cut)) return false;
        }
    }
    return true;
}

std::vector<std::string> classify_movable_parts(const PlacerBoard& board, PlacerMode mode) {
    std::vector<std::string> refs;
    if (mode == PlacerMode::Off) return refs;
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    const std::vector<std::uint8_t> mask = classify_movable_mask(board, mode);
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        if (mask[i]) refs.push_back(ids.parts[i].display);
    }
    std::sort(refs.begin(), refs.end());
    return refs;
}

void withhold_movable_coordinates(PlacerBoard& board, PlacerMode mode) {
    if (mode == PlacerMode::Off || board.parts.empty()) return;
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    const std::vector<std::uint8_t> mask = classify_movable_mask(board, mode);
    std::vector<int> movable_indices;
    for (int i = 0; i < static_cast<int>(board.parts.size()); ++i) {
        if (mask[static_cast<std::size_t>(i)]) {
            movable_indices.push_back(i);
        }
    }
    if (movable_indices.empty()) return;
    std::sort(movable_indices.begin(), movable_indices.end(), [&](int a, int b) {
        const auto sa = static_cast<std::size_t>(a);
        const auto sb = static_cast<std::size_t>(b);
        if (board.parts[sa].ref != board.parts[sb].ref) {
            return board.parts[sa].ref < board.parts[sb].ref;
        }
        return ids.parts[sa].key < ids.parts[sb].key;
    });

    const Box ob = board.outline_bbox();
    double max_span = 2000.0;
    for (int idx : movable_indices) {
        const auto& cw = board.parts[static_cast<std::size_t>(idx)].local_courtyard_um;
        max_span = std::max({max_span, cw.x1 - cw.x0, cw.y1 - cw.y0});
    }
    const double pitch = std::ceil((max_span + 1500.0) / 1000.0) * 1000.0;
    const double base_x = (ob.empty() ? 0.0 : ob.x1) + std::max(5000.0, pitch);
    const double base_y = ob.empty() ? 0.0 : ob.y0;
    const int cols = std::max(1, static_cast<int>(std::ceil(std::sqrt(
                                     static_cast<double>(movable_indices.size())))));

    for (std::size_t k = 0; k < movable_indices.size(); ++k) {
        auto& part = board.parts[static_cast<std::size_t>(movable_indices[k])];
        const int col = static_cast<int>(k) % cols;
        const int row = static_cast<int>(k) / cols;
        part.pos_um = {base_x + static_cast<double>(col) * pitch,
                       base_y + static_cast<double>(row) * pitch};
        const auto rots = effective_allowed_rotations(part);
        part.angle_deg = static_cast<double>(rots.front());
    }
}

double compute_decoupling_cost(const PlacerBoard& board, const FloorplanSpec& floorplan) {
    double cost = 0.0;
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    for (const DecouplingTerm& term : resolve_decoupling(board, floorplan, ids)) cost += decoupling_cost(board, term);
    return cost;
}

double compute_weighted_hpwl(const PlacerBoard& board) {
    PlacerOptions dummy_opts;
    FloorplanSpec empty_fp;
    dummy_opts.mode = PlacerMode::Off;  // HPWL does not use connector rules.
    const CanonicalProblem cp = build_canonical_problem(board, empty_fp, dummy_opts);
    return compute_weighted_hpwl_canon(board, cp);
}

// --- Hard-constraint legality verifier ---

double placer_pair_gap_um(const PlacerBoard& board, const PlacerPart& a, const PlacerPart& b,
                          const PlacerOptions& options) {
    const bool fixed = a.locked && b.locked;
    const double option = fixed ? 0.0 : options.courtyard_margin_um;
    // KiCad compares only the courtyards on the same side.
    if (!board.rules || a.side != b.side) return option;
    const bool back = a.side == PlacerSide::Back;
    if (fixed) return board.rules->overlap_is_no_error(a.rule_class, b.rule_class, back) ? -1.0 : option;
    return std::max(option, board.rules->pair_gap_um(a.rule_class, b.rule_class, back));
}

double placer_edge_rule_um(const PlacerBoard& board, const PlacerPart& part) {
    return board.rules ? board.rules->edge_gap_um(part.rule_class, part.side == PlacerSide::Back) : 0.0;
}

PlacerLegalityReport verify_placement_legality(const PlacerBoard& board,
                                               const FloorplanSpec& floorplan,
                                               const PlacerOptions& options,
                                               const PlacerBoard* reference_board) {
    PlacerLegalityReport rep;
    auto add_v = [&](PlacerViolationKind kind, std::string pa, std::string pb, std::string detail) {
        rep.ok = false;
        switch (kind) {
            case PlacerViolationKind::OutOfBounds: ++rep.out_of_bounds_count; break;
            case PlacerViolationKind::CutoutCollision: ++rep.cutout_collision_count; break;
            case PlacerViolationKind::KeepoutCollision: ++rep.keepout_collision_count; break;
            case PlacerViolationKind::HardFenceViolation: ++rep.hard_fence_violation_count; break;
            case PlacerViolationKind::CourtyardOverlap: ++rep.courtyard_overlap_count; break;
            case PlacerViolationKind::CourtyardGap: ++rep.courtyard_gap_count; break;
            case PlacerViolationKind::LockedPartMoved: ++rep.locked_part_moved_count; break;
            case PlacerViolationKind::ClearanceViolation: ++rep.clearance_violation_count; break;
        }
        rep.violations.push_back({kind, std::move(pa), std::move(pb), std::move(detail)});
    };

    if (!board.has_valid_outline()) {
        add_v(PlacerViolationKind::OutOfBounds, "", "", "board outline is missing or degenerate");
        return rep;
    }

    const CanonicalProblem cp = build_canonical_problem(board, floorplan, options, reference_board);
    const int n = static_cast<int>(board.parts.size());

    if (!cp.connector_constraints.part_rules.empty()) {
        const auto checks = evaluate_part_floorplan_rules(board, cp.connector_constraints);
        for (const auto& finding : checks.findings) {
            add_v(PlacerViolationKind::HardFenceViolation, finding.ref, "", finding.detail);
        }
    }

    // 1. Check locked / fixed parts did not move against reference_board.
    if (reference_board != nullptr) {
        const PlacerIdentityTable ref_ids = resolve_placer_identities(*reference_board);
        std::map<std::string, const PlacerPart*> ref_parts;
        for (std::size_t i = 0; i < reference_board->parts.size(); ++i) {
            ref_parts[ref_ids.parts[i].key] = &reference_board->parts[i];
        }
        for (int ci = 0; ci < n; ++ci) {
            const auto orig_idx = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
            const auto& part = board.parts[orig_idx];
            const auto it = ref_parts.find(cp.ids.parts[orig_idx].key);
            if (it == ref_parts.end()) continue;
            const PlacerPart& rp = *it->second;
            const bool must_stay_fixed =
                rp.locked || cp.static_unconnected[static_cast<std::size_t>(ci)] != 0 ||
                cp.stayed_fiducial[static_cast<std::size_t>(ci)] != 0 ||
                cp.local_fiducial[static_cast<std::size_t>(ci)] != 0 ||
                (options.mode == PlacerMode::Off) ||
                (options.mode == PlacerMode::Missing && is_part_on_board(*reference_board, rp));
            if (must_stay_fixed) {
                const bool moved =
                    (std::abs(part.pos_um.x - rp.pos_um.x) > 1e-9) ||
                    (std::abs(part.pos_um.y - rp.pos_um.y) > 1e-9) ||
                    (std::abs(normalize_angle_deg(part.angle_deg) -
                              normalize_angle_deg(rp.angle_deg)) > 1e-9) ||
                    (part.side != rp.side);
                if (moved) {
                    const std::string& label = cp.ids.parts[orig_idx].display;
                    add_v(PlacerViolationKind::LockedPartMoved, label, "",
                          "fixed/locked part '" + label + "' moved from reference pose");
                }
            }
        }
    }

    std::vector<Box> world_cw(static_cast<std::size_t>(n));
    std::vector<std::vector<Box>> world_lko(static_cast<std::size_t>(n));
    for (int ci = 0; ci < n; ++ci) {
        const auto& part =
            board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
        world_cw[static_cast<std::size_t>(ci)] = placer_part_courtyard_world(part);
        world_lko[static_cast<std::size_t>(ci)] = placer_part_keepouts_world(part);
    }

    if (options.height_limits) {
        for (std::size_t i = 0; i < board.parts.size(); ++i) {
            const auto& part = board.parts[i];
            if (!height_pose_allowed(part, *options.height_limits))
                add_v(PlacerViolationKind::HardFenceViolation, cp.ids.parts[i].display, "",
                      options.height_limits->at(part).mm ? "Part above the height limit." : "Part height unknown.");
        }
    }

    // 2. Per-part checks: outline, cutouts, board keepouts, hard fences.
    for (int ci = 0; ci < n; ++ci) {
        const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        const auto& part = board.parts[orig_i];
        const std::string& label = cp.ids.parts[orig_i].display;
        const Box& cw = world_cw[static_cast<std::size_t>(ci)];

        const auto connector = cp.connectors.find(static_cast<std::size_t>(ci));
        const bool at_edge = connector != cp.connectors.end() && !connector->second.report.edge.empty();
        const bool fixed_connector = cp.fixed_connectors.contains(static_cast<std::size_t>(ci));
        // Frame-mounted global fiducials kept via --fiducials stay are allowed to remain outside Edge.Cuts.
        const bool allow_stayed_offboard = cp.stayed_fiducial[static_cast<std::size_t>(ci)] != 0;
        // As in is_part_on_board, complete copper bounds can prove a long pad fits.
        // Only a recognized connector gets the separate body-overhang allowance.
        const bool fixed_copper_inside = !cp.movable[static_cast<std::size_t>(ci)] &&
                                         !part.local_copper_um.empty() &&
                                         copper_bounds_inside(board, part, 2 * kCoordEps);
        bool pad_oob = false;
        bool pad_cut = false;
        if (!at_edge && !fixed_copper_inside && !allow_stayed_offboard) {
            for (const auto& pin : part.pins) {
                const Vec2 wp = placer_part_pin_world(part, pin);
                if (!pad_oob && !pad_inside_polygon(wp, pin.pad_radius_um, board.outline_um)) {
                    pad_oob = true;
                    add_v(PlacerViolationKind::OutOfBounds, label, "",
                          "pad '" + pin.name + "' of '" + label + "' lies outside board outline");
                }
                if (!pad_cut) {
                    for (const auto& cut : board.cutouts_um) {
                        if (pad_hits_polygon(wp, pin.pad_radius_um, cut)) {
                            pad_cut = true;
                            add_v(PlacerViolationKind::CutoutCollision, label, "",
                                  "pad '" + pin.name + "' of '" + label + "' collides with board cutout");
                            break;
                        }
                    }
                }
            }
        }
        // The check of the placed board compares a fixed part or a connector with the edge rule.
        const double edge_rule = !at_edge && !fixed_connector && cp.movable[static_cast<std::size_t>(ci)]
                                     ? placer_edge_rule_um(board, part) : 0.0;
        const double edge_margin = std::max(
            cp.movable[static_cast<std::size_t>(ci)] ? options.outline_margin_um : 0.0, edge_rule);
        const bool connector_ok = connector == cp.connectors.end() ||
            connector_pose_ok(board, part, connector->second, options, cw) ||
            std::any_of(connector->second.fallbacks.begin(), connector->second.fallbacks.end(),
                        [&](const ConnectorRule& rule) { return connector_pose_ok(board, part, rule, options, cw); });
        if (!connector_ok) {
            add_v(PlacerViolationKind::ClearanceViolation, label, "",
                  part.copper_bounds_complete
                      ? "connector violates the required edge, angle or copper clearance"
                      : "unsupported pad geometry prevents the connector clearance check");
        }
        if (!pad_oob && !allow_stayed_offboard &&
            (edge_rule > 0.0 || (!at_edge && !fixed_connector && !part.allow_body_overhang &&
            (part.pins.empty() || options.require_courtyard_in_outline)))) {
            if (!box_inside_polygon(cw, board.outline_um, edge_margin)) {
                add_v(PlacerViolationKind::OutOfBounds, label, "",
                      box_inside_polygon(cw, board.outline_um, 0.0)
                          ? "gap between the courtyard of '" + label + "' and the board edge is less than " +
                                gap_text(edge_margin)
                          : "courtyard of '" + label + "' extends outside board outline");
            }
        }
        if (!pad_cut) {
            for (const auto& cut : board.cutouts_um) {
                if (box_intersects_polygon(cw, cut)) {
                    add_v(PlacerViolationKind::CutoutCollision, label, "",
                          "courtyard of '" + label + "' intersects board cutout");
                    break;
                }
                if (box_near_polygon(cw, cut, edge_rule)) {
                    add_v(PlacerViolationKind::CutoutCollision, label, "",
                          "gap between the courtyard of '" + label + "' and a board cutout is less than " +
                              gap_text(edge_rule));
                    break;
                }
            }
        }
        for (const auto& ko : board.keepouts) {
            if (!keepout_applies_to_part(ko, part)) continue;
            if (part_hits_keepout(part, cw, ko)) {
                add_v(PlacerViolationKind::KeepoutCollision, label, ko.name,
                      "part '" + label + "' collides with keepout '" + ko.name + "'");
            }
        }
        for (const auto& cb : cp.blocks) {
            const auto& blk = floorplan.blocks[static_cast<std::size_t>(cb.spec_idx)];
            const bool has_poly = blk.hard_fence_polygon_um.size() >= 3;
            if ((!has_poly && !blk.hard_fence_um &&
                 !(blk.hard_side && blk.preferred_side != PlacerSidePreference::Any)) ||
                cb.members.empty()) {
                continue;
            }
            if (cb.is_member[static_cast<std::size_t>(ci)]) {
                if (blk.hard_side && !part_side_matches_pref(part.side, blk.preferred_side)) {
                    add_v(PlacerViolationKind::HardFenceViolation, label, blk.name,
                          "member '" + label + "' is on the wrong side for '" + blk.name + "'");
                }
                const bool inside_ok =
                    has_poly ? box_in_region_poly(cw, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)
                             : (!blk.hard_fence_um || box_inside_box(cw, blk.hard_fence_um->to_box()));
                if (!inside_ok) {
                    add_v(PlacerViolationKind::HardFenceViolation, label, blk.name,
                          "member '" + label + "' lies outside hard fence '" + blk.name + "'");
                }
            } else if (blk.hard_fence_exclusive) {
                const bool hits =
                    has_poly ? box_hits_region_poly(cw, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)
                             : (blk.hard_fence_um && boxes_strictly_overlap(cw, blk.hard_fence_um->to_box()));
                if (hits) {
                    add_v(PlacerViolationKind::HardFenceViolation, label, blk.name,
                          "non-member '" + label + "' intrudes into exclusive hard fence '" +
                              blk.name + "'");
                }
            }
        }
    }

    // 3. Pairwise checks: courtyard overlap, footprint-owned local keepouts, hard keep_away,
    //    and inter-net pad clearance.
    std::map<std::string, double> net_clr;
    for (const auto& net : cp.nets) {
        if (net.min_clearance_um > 0.0) net_clr[net.name] = net.min_clearance_um;
    }

    for (int ci = 0; ci < n; ++ci) {
        const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        const auto& pa = board.parts[orig_i];
        const std::string& label_a = cp.ids.parts[orig_i].display;
        const Box& ba = world_cw[static_cast<std::size_t>(ci)];
        for (int cj = ci + 1; cj < n; ++cj) {
            const auto orig_j = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(cj)]);
            const auto& pb = board.parts[orig_j];
            const std::string& label_b = cp.ids.parts[orig_j].display;
            const Box& bb = world_cw[static_cast<std::size_t>(cj)];

            if (pa.side != pb.side && options.check_opposite_side_pth_overlap) {
                const bool allowed_pair = std::any_of(
                    options.allowed_opposite_side_overlaps.begin(),
                    options.allowed_opposite_side_overlaps.end(),
                    [&](const auto& entry) {
                        return (entry.first == pa.ref && entry.second == pb.ref) ||
                               (entry.first == pb.ref && entry.second == pa.ref);
                    });
                if (!allowed_pair) {
                    const double margin = std::max(0.0, options.opposite_side_pth_margin_um);
                    auto pth_overlaps_opposite = [&](const PlacerPart& pth_part, const Box& opp_cw) {
                        for (const auto& pin : pth_part.pins) {
                            if (!pin.through_hole) continue;
                            const Vec2 w = placer_part_pin_world(pth_part, pin);
                            const double r = std::max(0.0, pin.pad_radius_um);
                            const Box pad_box{w.x - r, w.y - r, w.x + r, w.y + r};
                            if (boxes_violate_margin(pad_box, opp_cw, margin)) {
                                return true;
                            }
                        }
                        return false;
                    };
                    if (pth_overlaps_opposite(pa, bb) || pth_overlaps_opposite(pb, ba)) {
                        add_v(PlacerViolationKind::CourtyardOverlap, label_a, label_b,
                              "opposite-side PTH pad of '" + label_a + "' / '" + label_b +
                                  "' violates opposite-side overlap margin");
                    }
                }
            } else if (parts_share_side(pa, pb)) {
                double req_margin = placer_pair_gap_um(board, pa, pb, options);
                const bool both_fixed_with_static =
                    !cp.movable[static_cast<std::size_t>(ci)] &&
                    !cp.movable[static_cast<std::size_t>(cj)] &&
                    (cp.static_unconnected[static_cast<std::size_t>(ci)] ||
                     cp.static_unconnected[static_cast<std::size_t>(cj)]);
                if (both_fixed_with_static) req_margin = 0.0;
                if (boxes_violate_margin(ba, bb, req_margin)) {
                    const bool overlap = boxes_strictly_overlap(ba, bb);
                    if (overlap) {
                        rep.courtyard_overlap_area_um2 +=
                            (std::min(ba.x1, bb.x1) - std::max(ba.x0, bb.x0)) *
                            (std::min(ba.y1, bb.y1) - std::max(ba.y0, bb.y0));
                    }
                    const std::string who = "courtyards of '" + label_a + "' and '" + label_b + "'";
                    if (overlap) {
                        add_v(PlacerViolationKind::CourtyardOverlap, label_a, label_b, who + " overlap");
                    } else {
                        add_v(PlacerViolationKind::CourtyardGap, label_a, label_b,
                              "gap between the " + who + " is " + gap_text(box_box_distance(ba, bb)) +
                                  ", less than " + gap_text(req_margin) + " (" +
                                  pair_gap_source(board, pa, pb, options) + ")");
                    }
                }

                // Footprint-owned keepout checks (both directions).
                auto check_lko = [&](const std::string& owner_label, const std::vector<Box>& owner_kos,
                                     const PlacerPart& intruder, const std::string& intruder_label,
                                     const Box& intruder_cw) {
                    for (const Box& lko : owner_kos) {
                        bool hit = boxes_strictly_overlap(intruder_cw, lko);
                        if (!hit) {
                            const auto poly = box_to_polygon(lko);
                            for (const auto& pin : intruder.pins) {
                                if (pad_hits_polygon(placer_part_pin_world(intruder, pin),
                                                     pin.pad_radius_um, poly)) {
                                    hit = true;
                                    break;
                                }
                            }
                        }
                        if (hit) {
                            add_v(PlacerViolationKind::KeepoutCollision, intruder_label, owner_label,
                                  "part '" + intruder_label +
                                      "' intrudes into footprint keepout owned by '" + owner_label +
                                      "'");
                            break;
                        }
                    }
                };
                check_lko(label_a, world_lko[static_cast<std::size_t>(ci)], pb, label_b, bb);
                check_lko(label_b, world_lko[static_cast<std::size_t>(cj)], pa, label_a, ba);

                // Inter-net pad clearance checks.
                if (!net_clr.empty()) {
                    bool clr_reported = false;
                    for (const auto& p1 : pa.pins) {
                        if (p1.net_name.empty()) continue;
                        const auto it1 = net_clr.find(p1.net_name);
                        const double c1 = (it1 != net_clr.end()) ? it1->second : 0.0;
                        const Vec2 w1 = placer_part_pin_world(pa, p1);
                        for (const auto& p2 : pb.pins) {
                            if (p2.net_name.empty() || p2.net_name == p1.net_name) continue;
                            const auto it2 = net_clr.find(p2.net_name);
                            const double c2 = (it2 != net_clr.end()) ? it2->second : 0.0;
                            const double req = std::max(c1, c2);
                            if (req <= 0.0) continue;
                            const Vec2 w2 = placer_part_pin_world(pb, p2);
                            const double gap = norm(w1 - w2) - p1.pad_radius_um - p2.pad_radius_um;
                            if (gap < req - kCoordEps) {
                                add_v(PlacerViolationKind::ClearanceViolation, label_a, label_b,
                                      "pads of nets '" + p1.net_name + "' and '" + p2.net_name +
                                          "' violate inter-net clearance floor");
                                clr_reported = true;
                                break;
                            }
                        }
                        if (clr_reported) break;
                    }
                }
            }

            // Hard keep_away check.
            for (const auto& ka : floorplan.keep_away) {
                if (!ka.hard) continue;
                const auto it_a = cp.block_name_to_idx.find(ka.block_a);
                const auto it_b = cp.block_name_to_idx.find(ka.block_b);
                if (it_a == cp.block_name_to_idx.end() || it_b == cp.block_name_to_idx.end()) {
                    continue;
                }
                const auto& ma = cp.blocks[static_cast<std::size_t>(it_a->second)].is_member;
                const auto& mb = cp.blocks[static_cast<std::size_t>(it_b->second)].is_member;
                const bool pair_matches =
                    (ma[static_cast<std::size_t>(ci)] && mb[static_cast<std::size_t>(cj)]) ||
                    (mb[static_cast<std::size_t>(ci)] && ma[static_cast<std::size_t>(cj)]);
                if (pair_matches && box_box_distance(ba, bb) < ka.min_distance_um - kCoordEps) {
                    add_v(PlacerViolationKind::HardFenceViolation, label_a, label_b,
                          "hard keep_away between '" + ka.block_a + "' and '" + ka.block_b +
                              "' violated");
                }
            }
        }
    }

    return rep;
}

// --- Stage 1: Deterministic analytical global placer ---

bool run_global_placement(PlacerBoard& board, const FloorplanSpec& floorplan,
                          const PlacerOptions& options, int* iters_run, std::string* error,
                          PlacementPairCounts* counts) {
    if (counts) counts->density = 0;
    if (iters_run) *iters_run = 0;
    if (!validate_placer_board(board, options, error)) return false;
    if (!floorplan.empty()) {
        std::string fperr;
        if (!validate_floorplan(floorplan, &fperr)) {
            if (error) *error = fperr;
            return false;
        }
    }
    if (options.mode == PlacerMode::Off) return true;

    const CanonicalProblem cp = build_canonical_problem(board, floorplan, options);
    const int n = static_cast<int>(board.parts.size());
    int movable_count = 0;
    for (int ci = 0; ci < n; ++ci) {
        if (cp.movable[static_cast<std::size_t>(ci)]) ++movable_count;
    }
    if (movable_count == 0) return true;

    std::vector<ResolvedChannelArray> resolved_arrays;
    std::map<std::size_t, int> orig_to_canon_map;
    if (!floorplan.channel_arrays.empty()) {
        if (!resolve_channel_arrays(board, floorplan, options, resolved_arrays, error)) {
            return false;
        }
        for (int ci = 0; ci < n; ++ci) {
            orig_to_canon_map[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])] = ci;
        }
    }

    // Reference-free deterministic initialization: never reads movable parts' input (x, y, angle).
    SplitMix64 rng(options.seed ^ 0xA5A5F0F012345678ULL);
    for (int ci = 0; ci < n; ++ci) {
        if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
        PlacerPart& part =
            board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])];
        const auto rots = effective_allowed_rotations(part);
        part.angle_deg = static_cast<double>(rots.front());

        // Pick deterministic seed center: hard fence -> soft target region -> fixed neighbors -> board interior.
        Vec2 init_pos = cp.outline_interior;
        bool anchored = false;
        for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
            const auto& blk = floorplan.blocks[static_cast<std::size_t>(
                cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
            if (blk.hard_fence_polygon_um.size() >= 3) {
                init_pos = region_poly_interior_point(blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um);
                anchored = true;
                break;
            }
            if (blk.hard_fence_um) {
                init_pos = {0.5 * (blk.hard_fence_um->x0_um + blk.hard_fence_um->x1_um),
                            0.5 * (blk.hard_fence_um->y0_um + blk.hard_fence_um->y1_um)};
                anchored = true;
                break;
            }
        }
        if (!anchored) {
            for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
                const auto& blk = floorplan.blocks[static_cast<std::size_t>(
                    cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
                if (blk.target_polygon_um.size() >= 3) {
                    init_pos = region_poly_interior_point(blk.target_polygon_um, blk.target_cutouts_um);
                    anchored = true;
                    break;
                }
                if (blk.target_box_um) {
                    init_pos = {0.5 * (blk.target_box_um->x0_um + blk.target_box_um->x1_um),
                                0.5 * (blk.target_box_um->y0_um + blk.target_box_um->y1_um)};
                    anchored = true;
                    break;
                }
            }
        }
        if (!anchored) {
            double wx = 0.0, wy = 0.0, wt = 0.0;
            for (int ni : cp.part_nets[static_cast<std::size_t>(ci)]) {
                const auto& net = cp.nets[static_cast<std::size_t>(ni)];
                if (net.weight <= 0.0) continue;
                for (const auto& pr : net.pins) {
                    if (cp.movable[static_cast<std::size_t>(pr.part_idx)]) continue;
                    const auto& fp = board.parts[static_cast<std::size_t>(
                        cp.canon_to_orig[static_cast<std::size_t>(pr.part_idx)])];
                    const Vec2 wp = placer_part_pin_world(fp, fp.pins[static_cast<std::size_t>(pr.pin_idx)]);
                    wx += net.weight * wp.x;
                    wy += net.weight * wp.y;
                    wt += net.weight;
                }
            }
            if (wt > 0.0) {
                init_pos = {wx / wt, wy / wt};
            }
        }

        // Start a decoupling capacitor at its pin if the IC cannot move.
        if (const DecouplingTerm* pull = cp.pull_of(ci); pull && !anchored) {
            const auto ic_ci = static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(pull->ic)]);
            const PlacerPart& ic = board.parts[static_cast<std::size_t>(pull->ic)];
            if (!cp.movable[ic_ci]) {
                init_pos = placer_part_pin_world(ic, ic.pins[static_cast<std::size_t>(pull->ic_supply.front())]);
            }
        }

        // Apply preferred side if side flip is permitted (globally or by a placement rule area).
        if (part.allow_side_flip) {
            for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
                const auto& blk = floorplan.blocks[static_cast<std::size_t>(
                    cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
                if (!options.allow_side_flip && !blk.from_rule_area && !blk.hard_side) continue;
                if (blk.preferred_side == PlacerSidePreference::Front) {
                    part.side = PlacerSide::Front;
                    break;
                }
                if (blk.preferred_side == PlacerSidePreference::Back) {
                    part.side = PlacerSide::Back;
                    break;
                }
            }
        }

        const double jitter = 0.06 * cp.board_span;
        init_pos.x += rng.next_signed_unit() * jitter;
        init_pos.y += rng.next_signed_unit() * jitter;
        const Box bounds = feasible_search_bounds(board, floorplan, cp, ci);
        part.pos_um.x = std::clamp(init_pos.x, bounds.x0, bounds.x1);
        part.pos_um.y = std::clamp(init_pos.y, bounds.y0, bounds.y1);
        const bool is_edge_conn_init =
            cp.connectors.find(static_cast<std::size_t>(ci)) != cp.connectors.end() &&
            !cp.connectors.at(static_cast<std::size_t>(ci)).report.edge.empty();
        const bool is_unpulled_init = cp.part_nets[static_cast<std::size_t>(ci)].empty();
        if (!is_edge_conn_init && !part.allow_body_overhang &&
            (is_unpulled_init || !point_in_polygon(part.pos_um, board.outline_um))) {
            const double init_edge_m =
                is_unpulled_init ? std::max(options.outline_margin_um, placer_edge_rule_um(board, part)) : 0.0;
            if (!box_inside_polygon(placer_part_courtyard_world(part), board.outline_um, init_edge_m)) {
                const Vec2 start_p = part.pos_um;
                part.pos_um = cp.outline_interior;
                if (box_inside_polygon(placer_part_courtyard_world(part), board.outline_um, init_edge_m)) {
                    double lo = 0.0, hi = 1.0;
                    for (int bs = 0; bs < 14; ++bs) {
                        const double mid = 0.5 * (lo + hi);
                        part.pos_um = start_p + (cp.outline_interior - start_p) * mid;
                        if (box_inside_polygon(placer_part_courtyard_world(part), board.outline_um, init_edge_m)) {
                            hi = mid;
                        } else {
                            lo = mid;
                        }
                    }
                    part.pos_um = start_p + (cp.outline_interior - start_p) * hi;
                } else {
                    part.pos_um = cp.outline_interior;
                }
            }
        }
    }

    // Seed explicit-origin Soft/Hard channel arrays at their nominal slots so connected
    // anchors/expanders co-locate cleanly during Stage 1.
    for (const auto& arr : resolved_arrays) {
        if (arr.mode == ChannelArrayMode::Free) continue;
        if (!arr.requested_origin_um) continue;
        for (const auto& slot : arr.slots) {
            const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
            if (m.kind != PartMatchKind::Unique) continue;
            const auto it = orig_to_canon_map.find(m.index);
            if (it == orig_to_canon_map.end() || !cp.movable[static_cast<std::size_t>(it->second)]) {
                continue;
            }
            PlacerPart& p = board.parts[static_cast<std::size_t>(
                cp.canon_to_orig[static_cast<std::size_t>(it->second)])];
            const Vec2 pos = *arr.requested_origin_um + slot.local_slot_offset_um;
            const Box bounds = feasible_search_bounds(board, floorplan, cp, it->second);
            p.pos_um = {std::clamp(pos.x, bounds.x0, bounds.x1),
                        std::clamp(pos.y, bounds.y0, bounds.y1)};
            const auto rotations = effective_allowed_rotations(p);
            if (std::find(rotations.begin(), rotations.end(), slot.rotation_deg) != rotations.end()) {
                p.angle_deg = slot.rotation_deg;
            }
        }
    }

    // Precompute sorted keepout/cutout boxes for deterministic force summation.
    struct ObstacleBox {
        Box box;
        PlacerSidePreference side;
        const std::vector<std::vector<Vec2>>* cutouts = nullptr;
    };
    std::vector<ObstacleBox> obstacle_boxes;
    for (const auto& cut : board.cutouts_um) {
        obstacle_boxes.push_back({polygon_bbox(cut), PlacerSidePreference::Any});
    }
    for (const auto& ko : board.keepouts) {
        obstacle_boxes.push_back(
            {polygon_bbox(keepout_polygon(ko)),
             ko.kind == PlacerKeepoutKind::Cutout ? PlacerSidePreference::Any : ko.side, &ko.cutouts_um});
    }
    std::sort(obstacle_boxes.begin(), obstacle_boxes.end(), [](const ObstacleBox& a, const ObstacleBox& b) {
        if (a.box.x0 != b.box.x0) return a.box.x0 < b.box.x0;
        if (a.box.y0 != b.box.y0) return a.box.y0 < b.box.y0;
        if (a.box.x1 != b.box.x1) return a.box.x1 < b.box.x1;
        return a.box.y1 < b.box.y1;
    });

    std::vector<Vec2> vel(static_cast<std::size_t>(n), Vec2{0.0, 0.0});
    std::vector<Vec2> grad(static_cast<std::size_t>(n), Vec2{0.0, 0.0});
    std::vector<Box> cw(static_cast<std::size_t>(n));
    const int total_iters = options.max_global_iters;

    for (int iter = 0; iter < total_iters; ++iter) {
        if (iters_run) *iters_run = iter;
        if (options.cancelled()) return false;
        const double progress =
            (total_iters > 1) ? static_cast<double>(iter) / static_cast<double>(total_iters - 1)
                              : 1.0;
        const double gamma = std::max(
            200.0, std::min(options.lse_gamma_um, cp.board_span * 0.25) * (1.0 - 0.65 * progress) +
                       0.02 * cp.board_span * (1.0 - progress));
        const double inv_gamma = 1.0 / gamma;

        for (int ci = 0; ci < n; ++ci) {
            grad[static_cast<std::size_t>(ci)] = {0.0, 0.0};
            cw[static_cast<std::size_t>(ci)] = placer_part_courtyard_world(
                board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])]);
        }

        // 1. Weighted LogSumExp + early quadratic star-model wirelength gradient over exact pins.
        const double quad_blend = 0.20 * (1.0 - progress);
        for (const auto& net : cp.nets) {
            const std::size_t m = net.pins.size();
            if (m < 2 || net.weight <= 0.0) continue;
            std::vector<double> coords(2 * m);
            auto xs = std::span(coords).first(m);
            auto ys = std::span(coords).last(m);
            double min_x = std::numeric_limits<double>::infinity();
            double max_x = -std::numeric_limits<double>::infinity();
            double min_y = std::numeric_limits<double>::infinity();
            double max_y = -std::numeric_limits<double>::infinity();
            double sum_x = 0.0;
            double sum_y = 0.0;
            for (std::size_t k = 0; k < m; ++k) {
                const auto& pr = net.pins[k];
                const auto& part = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(pr.part_idx)])];
                const Vec2 wp =
                    placer_part_pin_world(part, part.pins[static_cast<std::size_t>(pr.pin_idx)]);
                xs[k] = wp.x;
                ys[k] = wp.y;
                min_x = std::min(min_x, wp.x);
                max_x = std::max(max_x, wp.x);
                min_y = std::min(min_y, wp.y);
                max_y = std::max(max_y, wp.y);
                sum_x += wp.x;
                sum_y += wp.y;
            }
            const double mean_x = sum_x / static_cast<double>(m);
            const double mean_y = sum_y / static_cast<double>(m);

            std::vector<double> ex_pos(m), ex_neg(m), ey_pos(m), ey_neg(m);
            double sum_ex_pos = 0.0, sum_ex_neg = 0.0, sum_ey_pos = 0.0, sum_ey_neg = 0.0;
            for (std::size_t k = 0; k < m; ++k) {
                ex_pos[k] = std::exp(std::clamp((xs[k] - max_x) * inv_gamma, -60.0, 0.0));
                ex_neg[k] = std::exp(std::clamp((min_x - xs[k]) * inv_gamma, -60.0, 0.0));
                ey_pos[k] = std::exp(std::clamp((ys[k] - max_y) * inv_gamma, -60.0, 0.0));
                ey_neg[k] = std::exp(std::clamp((min_y - ys[k]) * inv_gamma, -60.0, 0.0));
                sum_ex_pos += ex_pos[k];
                sum_ex_neg += ex_neg[k];
                sum_ey_pos += ey_pos[k];
                sum_ey_neg += ey_neg[k];
            }

            const double inv_span = 1.0 / cp.board_span;
            detail::star_gradient(xs, mean_x, quad_blend, inv_span);
            detail::star_gradient(ys, mean_y, quad_blend, inv_span);
            for (std::size_t k = 0; k < m; ++k) {
                const int ci = net.pins[k].part_idx;
                if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
                const double gx = net.weight * ((ex_pos[k] / sum_ex_pos) - (ex_neg[k] / sum_ex_neg) +
                                                xs[k]);
                const double gy = net.weight * ((ey_pos[k] / sum_ey_pos) - (ey_neg[k] / sum_ey_neg) +
                                                ys[k]);
                grad[static_cast<std::size_t>(ci)].x += gx;
                grad[static_cast<std::size_t>(ci)].y += gy;
            }
        }

        // 2. Floorplan block cohesion, soft target region pull, and exclusive fence repulsion.
        std::vector<Vec2> block_centroids(cp.blocks.size(), Vec2{0.0, 0.0});
        for (std::size_t bi = 0; bi < cp.blocks.size(); ++bi) {
            const auto& cb = cp.blocks[bi];
            const auto& blk = floorplan.blocks[static_cast<std::size_t>(cb.spec_idx)];
            if (!cb.members.empty()) {
                Vec2 sum{0.0, 0.0};
                for (int ci : cb.members) {
                    const auto& p = board.parts[static_cast<std::size_t>(
                        cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                    sum.x += p.pos_um.x;
                    sum.y += p.pos_um.y;
                }
                const double inv_m = 1.0 / static_cast<double>(cb.members.size());
                block_centroids[bi] = {sum.x * inv_m, sum.y * inv_m};

                for (int ci : cb.members) {
                    if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
                    const auto& p = board.parts[static_cast<std::size_t>(
                        cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                    if (cb.members.size() >= 2 && blk.cohesion_weight > 0.0) {
                        const Vec2 diff = p.pos_um - block_centroids[bi];
                        const double d = norm(diff);
                        const double scale = 0.65 * blk.cohesion_weight / (d + 0.05 * cp.board_span);
                        grad[static_cast<std::size_t>(ci)].x += diff.x * scale;
                        grad[static_cast<std::size_t>(ci)].y += diff.y * scale;
                    }
                    if (blk.target_polygon_um.size() >= 3 && blk.region_weight > 0.0) {
                        const double rw = 2.0 * blk.region_weight / (0.08 * cp.board_span);
                        if (!point_in_region_poly(p.pos_um, blk.target_polygon_um, blk.target_cutouts_um)) {
                            const Vec2 closest = closest_point_on_region_poly(
                                p.pos_um, blk.target_polygon_um, blk.target_cutouts_um);
                            const Vec2 diff = p.pos_um - closest;
                            const double d = norm(diff);
                            const double unit_scale =
                                (2.5 * blk.region_weight) / (d + 0.01 * cp.board_span);
                            grad[static_cast<std::size_t>(ci)].x += diff.x * (rw + unit_scale);
                            grad[static_cast<std::size_t>(ci)].y += diff.y * (rw + unit_scale);
                        } else if (!box_in_region_poly(cw[static_cast<std::size_t>(ci)],
                                                       blk.target_polygon_um, blk.target_cutouts_um)) {
                            const Vec2 interior = region_poly_interior_point(
                                blk.target_polygon_um, blk.target_cutouts_um);
                            const Vec2 to_in = p.pos_um - interior;
                            const double d = norm(to_in);
                            if (d > kCoordEps) {
                                grad[static_cast<std::size_t>(ci)].x += (to_in.x / d) * 1.0 * blk.region_weight;
                                grad[static_cast<std::size_t>(ci)].y += (to_in.y / d) * 1.0 * blk.region_weight;
                            }
                        }
                    } else if (blk.target_box_um && blk.region_weight > 0.0) {
                        const Box tb = blk.target_box_um->to_box();
                        const double rw = 2.0 * blk.region_weight / (0.08 * cp.board_span);
                        if (p.pos_um.x < tb.x0) {
                            grad[static_cast<std::size_t>(ci)].x += (p.pos_um.x - tb.x0) * rw;
                        } else if (p.pos_um.x > tb.x1) {
                            grad[static_cast<std::size_t>(ci)].x += (p.pos_um.x - tb.x1) * rw;
                        }
                        if (p.pos_um.y < tb.y0) {
                            grad[static_cast<std::size_t>(ci)].y += (p.pos_um.y - tb.y0) * rw;
                        } else if (p.pos_um.y > tb.y1) {
                            grad[static_cast<std::size_t>(ci)].y += (p.pos_um.y - tb.y1) * rw;
                        }
                    }
                }
            }

            // Repel non-member movable parts from exclusive hard fences.
            if (blk.hard_fence_um && blk.hard_fence_exclusive && !cb.members.empty()) {
                const Box fb = blk.hard_fence_um->to_box();
                for (int ci = 0; ci < n; ++ci) {
                    if (!cp.movable[static_cast<std::size_t>(ci)] ||
                        cb.is_member[static_cast<std::size_t>(ci)]) {
                        continue;
                    }
                    const Box& b = cw[static_cast<std::size_t>(ci)];
                    const double ox = std::min(b.x1, fb.x1) - std::max(b.x0, fb.x0);
                    const double oy = std::min(b.y1, fb.y1) - std::max(b.y0, fb.y0);
                    if (ox > 0.0 && oy > 0.0) {
                        const Vec2 bc{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
                        const Vec2 fc{0.5 * (fb.x0 + fb.x1), 0.5 * (fb.y0 + fb.y1)};
                        const double push = 3.5;
                        if (ox <= oy) {
                            grad[static_cast<std::size_t>(ci)].x += (bc.x >= fc.x ? -push : push);
                        } else {
                            grad[static_cast<std::size_t>(ci)].y += (bc.y >= fc.y ? -push : push);
                        }
                    }
                }
            }
        }

        // 3. Inter-block adjacency pull.
        for (const auto& adj : floorplan.adjacency) {
            const auto it_a = cp.block_name_to_idx.find(adj.block_a);
            const auto it_b = cp.block_name_to_idx.find(adj.block_b);
            if (it_a == cp.block_name_to_idx.end() || it_b == cp.block_name_to_idx.end()) continue;
            const auto& ma = cp.blocks[static_cast<std::size_t>(it_a->second)].members;
            const auto& mb = cp.blocks[static_cast<std::size_t>(it_b->second)].members;
            if (ma.empty() || mb.empty()) continue;
            const Vec2 diff = block_centroids[static_cast<std::size_t>(it_a->second)] -
                              block_centroids[static_cast<std::size_t>(it_b->second)];
            const double d = norm(diff);
            if (d > adj.max_distance_um + kCoordEps) {
                const Vec2 dir = diff * (1.0 / d);
                const double mag = 0.8 * adj.weight;
                for (int ci : ma) {
                    if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
                    grad[static_cast<std::size_t>(ci)].x += mag * dir.x;
                    grad[static_cast<std::size_t>(ci)].y += mag * dir.y;
                }
                for (int ci : mb) {
                    if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
                    grad[static_cast<std::size_t>(ci)].x -= mag * dir.x;
                    grad[static_cast<std::size_t>(ci)].y -= mag * dir.y;
                }
            }
        }

        // 4. Inter-block keep_away smooth repulsion.
        for (const auto& ka : floorplan.keep_away) {
            const auto it_a = cp.block_name_to_idx.find(ka.block_a);
            const auto it_b = cp.block_name_to_idx.find(ka.block_b);
            if (it_a == cp.block_name_to_idx.end() || it_b == cp.block_name_to_idx.end()) continue;
            const auto& ma = cp.blocks[static_cast<std::size_t>(it_a->second)].members;
            const auto& mb = cp.blocks[static_cast<std::size_t>(it_b->second)].members;
            for (int ca : ma) {
                const Box& ba = cw[static_cast<std::size_t>(ca)];
                const Vec2 pca{0.5 * (ba.x0 + ba.x1), 0.5 * (ba.y0 + ba.y1)};
                for (int cb_part : mb) {
                    if (ca == cb_part) continue;
                    const Box& bb = cw[static_cast<std::size_t>(cb_part)];
                    const double dist = box_box_distance(ba, bb);
                    if (dist < ka.min_distance_um) {
                        const Vec2 pcb{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
                        Vec2 sep = pca - pcb;
                        const double slen = norm(sep);
                        if (slen > kCoordEps) {
                            sep = sep * (1.0 / slen);
                        } else {
                            sep = (ca < cb_part) ? Vec2{-1.0, 0.0} : Vec2{1.0, 0.0};
                        }
                        const double deficit =
                            (ka.min_distance_um - dist) / std::max(ka.min_distance_um, 100.0);
                        const double force =
                            ka.weight * (1.5 + 3.0 * deficit) * (0.6 + 0.8 * progress);
                        if (cp.movable[static_cast<std::size_t>(ca)]) {
                            grad[static_cast<std::size_t>(ca)].x -= force * sep.x;
                            grad[static_cast<std::size_t>(ca)].y -= force * sep.y;
                        }
                        if (cp.movable[static_cast<std::size_t>(cb_part)]) {
                            grad[static_cast<std::size_t>(cb_part)].x += force * sep.x;
                            grad[static_cast<std::size_t>(cb_part)].y += force * sep.y;
                        }
                    }
                }
            }
        }

        // 4b. Opt-in channel-array soft slot attraction and hard-macro relative cohesion.
        for (const auto& arr : resolved_arrays) {
            if (arr.mode == ChannelArrayMode::Free || arr.slots.empty()) continue;
            if (arr.mode == ChannelArrayMode::Soft && arr.soft_weight > 0.0) {
                const double kw = arr.soft_weight / (0.10 * cp.board_span);
                for (const auto& slot : arr.slots) {
                    const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
                    if (m.kind != PartMatchKind::Unique) continue;
                    const auto it = orig_to_canon_map.find(m.index);
                    if (it == orig_to_canon_map.end() ||
                        !cp.movable[static_cast<std::size_t>(it->second)]) {
                        continue;
                    }
                    const int ci = it->second;
                    const auto& p = board.parts[static_cast<std::size_t>(
                        cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                    const Vec2 target = arr.resolved_origin_um + slot.local_slot_offset_um;
                    grad[static_cast<std::size_t>(ci)].x += (p.pos_um.x - target.x) * kw;
                    grad[static_cast<std::size_t>(ci)].y += (p.pos_um.y - target.y) * kw;
                }
            } else if (arr.mode == ChannelArrayMode::Hard) {
                Vec2 anchor_origin{0.0, 0.0};
                if (arr.requested_origin_um) {
                    anchor_origin = *arr.requested_origin_um;
                } else {
                    double sx = 0.0, sy = 0.0;
                    int cnt = 0;
                    for (const auto& slot : arr.slots) {
                        const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
                        if (m.kind != PartMatchKind::Unique) continue;
                        const auto it = orig_to_canon_map.find(m.index);
                        if (it == orig_to_canon_map.end()) continue;
                        const auto& p = board.parts[static_cast<std::size_t>(
                            cp.canon_to_orig[static_cast<std::size_t>(it->second)])];
                        sx += p.pos_um.x - slot.local_slot_offset_um.x;
                        sy += p.pos_um.y - slot.local_slot_offset_um.y;
                        ++cnt;
                    }
                    if (cnt > 0) {
                        anchor_origin = {sx / static_cast<double>(cnt),
                                         sy / static_cast<double>(cnt)};
                    }
                }
                const double kw = 2.5 / (0.10 * cp.board_span);
                for (const auto& slot : arr.slots) {
                    const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
                    if (m.kind != PartMatchKind::Unique) continue;
                    const auto it = orig_to_canon_map.find(m.index);
                    if (it == orig_to_canon_map.end() ||
                        !cp.movable[static_cast<std::size_t>(it->second)]) {
                        continue;
                    }
                    const int ci = it->second;
                    const auto& p = board.parts[static_cast<std::size_t>(
                        cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                    const Vec2 target = anchor_origin + slot.local_slot_offset_um;
                    grad[static_cast<std::size_t>(ci)].x += (p.pos_um.x - target.x) * kw;
                    grad[static_cast<std::size_t>(ci)].y += (p.pos_um.y - target.y) * kw;
                }
            }
        }

        // 4c. Pull each decoupling capacitor to its supply pin. The IC does not move.
        for (const DecouplingTerm& term : cp.decoupling) {
            if (term.weight <= 0.0) continue;
            const Vec2 diff = decoupling_distance(board, term).pull;
            const double scale = term.weight / (norm(diff) + 0.05 * cp.board_span);
            Vec2& g = grad[static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(term.cap)])];
            g.x += diff.x * scale;
            g.y += diff.y * scale;
        }

        // 5. Smooth pairwise courtyard-density spreading (ramping up across iterations).
        const double density_scale = options.density_weight * (0.25 + 2.75 * progress * progress);
        const auto pad_inflate = [&](const PlacerPart& part) {
            const double rule = board.rules ? board.rules->widest_gap_um(part.rule_class) : 0.0;
            return 0.5 * std::max(options.courtyard_margin_um, rule) + 150.0 * (1.0 - progress);
        };
        if (density_scale > 0.0) {
            PlacementGrid density(cp);
            for (int ci = 0; ci < n; ++ci)
                density.update(ci, cw[static_cast<std::size_t>(ci)].inflated(pad_inflate(
                    board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])])));
            for (int ci = 0; ci < n; ++ci) {
                if (options.cancelled()) return false;
                const auto& pa = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                const Box ba = cw[static_cast<std::size_t>(ci)].inflated(pad_inflate(pa));
                const Vec2 ca_c{0.5 * (ba.x0 + ba.x1), 0.5 * (ba.y0 + ba.y1)};
                for (int cj : density.query(ba)) {
                    if (cj <= ci) continue;
                    if (counts) ++counts->density;
                    if (!cp.movable[static_cast<std::size_t>(ci)] &&
                        !cp.movable[static_cast<std::size_t>(cj)]) {
                        continue;
                    }
                    const auto& pb = board.parts[static_cast<std::size_t>(
                        cp.canon_to_orig[static_cast<std::size_t>(cj)])];
                    if (!parts_share_side(pa, pb)) continue;
                    const Box bb = cw[static_cast<std::size_t>(cj)].inflated(pad_inflate(pb));
                    const double ox = std::min(ba.x1, bb.x1) - std::max(ba.x0, bb.x0);
                    const double oy = std::min(ba.y1, bb.y1) - std::max(ba.y0, bb.y0);
                    if (ox <= 0.0 || oy <= 0.0) continue;

                    const Vec2 cb_c{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
                    Vec2 sep = ca_c - cb_c;
                    const double slen = norm(sep);
                    if (slen > kCoordEps) {
                        sep = sep * (1.0 / slen);
                    } else {
                        sep = {1.0, 0.0};
                    }
                    const double ref_dim =
                        std::max(500.0, 0.25 * ((ba.x1 - ba.x0) + (bb.x1 - bb.x0) +
                                                (ba.y1 - ba.y0) + (bb.y1 - bb.y0)));
                    const double mag = density_scale * std::min(3.5, std::min(ox, oy) / ref_dim + 0.35);
                    if (cp.movable[static_cast<std::size_t>(ci)]) {
                        grad[static_cast<std::size_t>(ci)].x -= mag * sep.x;
                        grad[static_cast<std::size_t>(ci)].y -= mag * sep.y;
                    }
                    if (cp.movable[static_cast<std::size_t>(cj)]) {
                        grad[static_cast<std::size_t>(cj)].x += mag * sep.x;
                        grad[static_cast<std::size_t>(cj)].y += mag * sep.y;
                    }
                }
            }
        }

        // 6. Cutout, keepout, and outline containment penalties.
        for (int ci = 0; ci < n; ++ci) {
            if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
            const auto& part = board.parts[static_cast<std::size_t>(
                cp.canon_to_orig[static_cast<std::size_t>(ci)])];
            const Box& b = cw[static_cast<std::size_t>(ci)];
            const Vec2 bc{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
            for (const auto& obs : obstacle_boxes) {
                if (obs.side == PlacerSidePreference::Front && part.side != PlacerSide::Front &&
                    !part_has_through_hole(part)) {
                    continue;
                }
                if (obs.side == PlacerSidePreference::Back && part.side != PlacerSide::Back &&
                    !part_has_through_hole(part)) {
                    continue;
                }
                if (obs.cutouts && std::any_of(obs.cutouts->begin(), obs.cutouts->end(), [&](const auto& ring) {
                        return box_inside_polygon(b, ring, 0.0);
                    })) {
                    continue;
                }
                const double ox = std::min(b.x1, obs.box.x1) - std::max(b.x0, obs.box.x0);
                const double oy = std::min(b.y1, obs.box.y1) - std::max(b.y0, obs.box.y0);
                if (ox > 0.0 && oy > 0.0) {
                    const Vec2 oc{0.5 * (obs.box.x0 + obs.box.x1), 0.5 * (obs.box.y0 + obs.box.y1)};
                    if (ox <= oy) {
                        grad[static_cast<std::size_t>(ci)].x += (bc.x >= oc.x ? -3.0 : 3.0);
                    } else {
                        grad[static_cast<std::size_t>(ci)].y += (bc.y >= oc.y ? -3.0 : 3.0);
                    }
                }
            }
            if (options.outline_weight > 0.0) {
                const Box& ob = cp.outline_bbox;
                const double ow = options.outline_weight / (0.05 * cp.board_span);
                const double m = std::max(options.outline_margin_um, placer_edge_rule_um(board, part));
                if (b.x0 < ob.x0 + m) grad[static_cast<std::size_t>(ci)].x += (b.x0 - (ob.x0 + m)) * ow;
                if (b.x1 > ob.x1 - m) grad[static_cast<std::size_t>(ci)].x += (b.x1 - (ob.x1 - m)) * ow;
                if (b.y0 < ob.y0 + m) grad[static_cast<std::size_t>(ci)].y += (b.y0 - (ob.y0 + m)) * ow;
                if (b.y1 > ob.y1 - m) grad[static_cast<std::size_t>(ci)].y += (b.y1 - (ob.y1 - m)) * ow;
                if (!point_in_polygon(bc, board.outline_um)) {
                    const Vec2 to_c = cp.outline_interior - bc;
                    const double d = norm(to_c);
                    if (d > kCoordEps) {
                        grad[static_cast<std::size_t>(ci)].x -= options.outline_weight * to_c.x / d;
                        grad[static_cast<std::size_t>(ci)].y -= options.outline_weight * to_c.y / d;
                    }
                }
                // Unpulled (zero-net) movable parts have no wirelength gradient, so add a gentle
                // inward containment pull if density pushes their courtyard against Edge.Cuts.
                if (cp.part_nets[static_cast<std::size_t>(ci)].empty() &&
                    !part.allow_body_overhang && !box_inside_polygon(b, board.outline_um, m)) {
                    const Vec2 to_c = cp.outline_interior - bc;
                    const double d = norm(to_c);
                    if (d > kCoordEps) {
                        grad[static_cast<std::size_t>(ci)].x -= (options.outline_weight * 1.5) * to_c.x / d;
                        grad[static_cast<std::size_t>(ci)].y -= (options.outline_weight * 1.5) * to_c.y / d;
                    }
                }
            }
        }

        // 7. Damped momentum position update with bounded step and hard-fence projection.
        const double max_step = cp.board_span * (0.075 * (1.0 - progress) + 0.005 * progress);
        const double step_gain = cp.board_span * (0.045 * (1.0 - 0.85 * progress));
        for (int ci = 0; ci < n; ++ci) {
            if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
            Vec2 delta{-grad[static_cast<std::size_t>(ci)].x * step_gain,
                       -grad[static_cast<std::size_t>(ci)].y * step_gain};
            const double dlen = norm(delta);
            if (dlen > max_step && dlen > kCoordEps) {
                delta = delta * (max_step / dlen);
            }
            vel[static_cast<std::size_t>(ci)].x =
                0.55 * vel[static_cast<std::size_t>(ci)].x + delta.x;
            vel[static_cast<std::size_t>(ci)].y =
                0.55 * vel[static_cast<std::size_t>(ci)].y + delta.y;
            const double vlen = norm(vel[static_cast<std::size_t>(ci)]);
            if (vlen > max_step && vlen > kCoordEps) {
                vel[static_cast<std::size_t>(ci)] =
                    vel[static_cast<std::size_t>(ci)] * (max_step / vlen);
            }

            PlacerPart& part = board.parts[static_cast<std::size_t>(
                cp.canon_to_orig[static_cast<std::size_t>(ci)])];
            part.pos_um.x += vel[static_cast<std::size_t>(ci)].x;
            part.pos_um.y += vel[static_cast<std::size_t>(ci)].y;
            if (!cp.part_bounds.empty()) apply_part_bounds(board, cp, ci, true);

            const Box bounds = feasible_search_bounds(board, floorplan, cp, ci);
            const Box cur_cw = placer_part_courtyard_world(part);
            const double left_ext = part.pos_um.x - cur_cw.x0;
            const double right_ext = cur_cw.x1 - part.pos_um.x;
            const double bot_ext = part.pos_um.y - cur_cw.y0;
            const double top_ext = cur_cw.y1 - part.pos_um.y;
            const auto conn_it = cp.connectors.find(static_cast<std::size_t>(ci));
            const bool is_edge_conn = conn_it != cp.connectors.end() && !conn_it->second.report.edge.empty();
            const bool is_unpulled = cp.part_nets[static_cast<std::size_t>(ci)].empty();
            const double edge_m = is_edge_conn ? 0.0 : std::max(options.outline_margin_um, placer_edge_rule_um(board, part));
            const double inset_m = (is_unpulled && !is_edge_conn && !part.allow_body_overhang) ? edge_m : 0.0;
            const double min_x = bounds.x0 + inset_m + left_ext;
            const double max_x = bounds.x1 - inset_m - right_ext;
            const double min_y = bounds.y0 + inset_m + bot_ext;
            const double max_y = bounds.y1 - inset_m - top_ext;
            if (min_x <= max_x) {
                part.pos_um.x = std::clamp(part.pos_um.x, min_x, max_x);
            } else {
                part.pos_um.x = 0.5 * (bounds.x0 + bounds.x1);
            }
            if (min_y <= max_y) {
                part.pos_um.y = std::clamp(part.pos_um.y, min_y, max_y);
            } else {
                part.pos_um.y = 0.5 * (bounds.y0 + bounds.y1);
            }
            if (!is_edge_conn && !part.allow_body_overhang &&
                (is_unpulled || !point_in_polygon(part.pos_um, board.outline_um))) {
                const double proj_m = is_unpulled ? edge_m : 0.0;
                if (!box_inside_polygon(placer_part_courtyard_world(part), board.outline_um, proj_m)) {
                    const Vec2 start_p = part.pos_um;
                    part.pos_um = cp.outline_interior;
                    if (box_inside_polygon(placer_part_courtyard_world(part), board.outline_um, proj_m)) {
                        double lo = 0.0, hi = 1.0;
                        for (int bs = 0; bs < 14; ++bs) {
                            const double mid = 0.5 * (lo + hi);
                            part.pos_um = start_p + (cp.outline_interior - start_p) * mid;
                            if (box_inside_polygon(placer_part_courtyard_world(part), board.outline_um, proj_m)) {
                                hi = mid;
                            } else {
                                lo = mid;
                            }
                        }
                        part.pos_um = start_p + (cp.outline_interior - start_p) * hi;
                    } else {
                        part.pos_um = cp.outline_interior;
                    }
                    vel[static_cast<std::size_t>(ci)] = {0.0, 0.0};
                }
            }
            for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
                const auto& blk = floorplan.blocks[static_cast<std::size_t>(
                    cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
                if (blk.hard_fence_polygon_um.size() >= 3 &&
                    !point_in_region_poly(part.pos_um, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)) {
                    part.pos_um = closest_point_on_region_poly(
                        part.pos_um, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um);
                }
            }
        }

        // Periodic quarter-turn orientation optimization during global placement.
        if (options.quarter_turns_only && total_iters >= 6 &&
            (iter == total_iters / 3 || iter == (2 * total_iters) / 3)) {
            for (int ci = 0; ci < n; ++ci) {
                if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
                PlacerPart& part = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                const auto rots = effective_allowed_rotations(part);
                if (rots.size() <= 1) continue;
                const DecouplingTerm* pull = cp.pull_of(ci);
                const auto cost = [&] {
                    return compute_incident_hpwl(board, cp, ci) + (pull ? cp.pin_cost(board, ci) : 0.0);
                };
                double best_ang = part.angle_deg;
                double best_hpwl = cost();
                for (int ang : rots) {
                    part.angle_deg = static_cast<double>(ang);
                    const double h = cost();
                    if (h + 1e-6 < best_hpwl) {
                        best_hpwl = h;
                        best_ang = static_cast<double>(ang);
                    }
                }
                part.angle_deg = best_ang;
            }
        }
    }

    if (iters_run) *iters_run = total_iters;
    return true;
}

// --- Stage 2: Hard-constraint legalizer ---

namespace {

// Nearest is the usual pass. The other two run only when a part has no slot.
// Exact adds the exact slot search. Repack puts all movable parts down again, lowest first.
enum class LegalizeStage { Nearest, Exact, Repack };

const char* legalize_stage_name(LegalizeStage stage) {
    switch (stage) {
        case LegalizeStage::Nearest: return "nearest";
        case LegalizeStage::Exact: return "exact";
        case LegalizeStage::Repack: return "repack";
    }
    return "unknown";
}

struct LegalizeDetails {
    LegalizeStage stage = LegalizeStage::Nearest;
    ConnectorRules connectors;  // the rules that the poses obey
    std::vector<ResolvedChannelArray> arrays;
    std::vector<PlacerUnplacedPart> no_position;
    bool decoupling_released = false;
    bool layout_released = false;
};

bool legalize_pass(PlacerBoard& board, const FloorplanSpec& floorplan,
                   const PlacerOptions& options, const PlacerBoard& staged_reference,
                   LegalizeStage stage, std::vector<std::string>* unplaced_parts,
                   int* blockers_relocated, std::string* error, PlacementPairCounts* counts,
                   LegalizeDetails& details) {
    details = {};
    details.stage = stage;
    if (unplaced_parts) unplaced_parts->clear();
    if (blockers_relocated) *blockers_relocated = 0;
    if (!validate_placer_board(board, options, error)) return false;
    if (options.mode == PlacerMode::Off) return true;

    CanonicalProblem cp = build_canonical_problem(board, floorplan, options, &staged_reference);
    const int n = static_cast<int>(board.parts.size());

    // Save target poses from global placement, and index staged fallback poses by unique key.
    std::vector<Vec2> target_pos(static_cast<std::size_t>(n));
    std::vector<double> target_ang(static_cast<std::size_t>(n));
    std::vector<PlacerSide> target_side(static_cast<std::size_t>(n));
    const PlacerIdentityTable staged_ids = resolve_placer_identities(staged_reference);
    std::map<std::string, PlacerPart> staged_map;
    for (std::size_t i = 0; i < staged_reference.parts.size(); ++i) {
        staged_map[staged_ids.parts[i].key] = staged_reference.parts[i];
    }

    std::vector<std::uint8_t> active_mask(static_cast<std::size_t>(n), std::uint8_t{0});
    PlacementGrid index(cp);
    auto activate = [&](int id) {
        const auto i = static_cast<std::size_t>(id);
        index.update(id, collision_bounds(board.parts[static_cast<std::size_t>(cp.canon_to_orig[i])]));
        active_mask[i] = std::uint8_t{1};
    };

    const auto stage_part = [&](int id) {
        if (!options.fast_legalize) return activate(id);
        index.stage(id);
        active_mask[static_cast<std::size_t>(id)] = 1;
    };

    std::vector<ResolvedChannelArray> resolved_arrays;
    std::vector<std::uint8_t> hard_array_member(static_cast<std::size_t>(n), std::uint8_t{0});
    if (!floorplan.channel_arrays.empty()) {
        if (!resolve_channel_arrays(board, floorplan, options, resolved_arrays, error)) {
            return false;
        }
        for (const auto& arr : resolved_arrays) {
            if (arr.mode != ChannelArrayMode::Hard) continue;
            for (const auto& slot : arr.slots) {
                const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
                if (m.kind == PartMatchKind::Unique) {
                    const int ci = cp.orig_to_canon[m.index];
                    hard_array_member[static_cast<std::size_t>(ci)] = std::uint8_t{1};
                }
            }
        }
    }

    std::vector<int> movable_order;
    std::vector<std::string> active_keys;
    for (int ci = 0; ci < n; ++ci) {
        const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        const auto& part = board.parts[orig_i];
        target_pos[static_cast<std::size_t>(ci)] = part.pos_um;
        target_ang[static_cast<std::size_t>(ci)] = part.angle_deg;
        target_side[static_cast<std::size_t>(ci)] = part.side;
        if (cp.movable[static_cast<std::size_t>(ci)]) {
            if (!hard_array_member[static_cast<std::size_t>(ci)]) {
                movable_order.push_back(ci);
            }
        } else {
            activate(ci);
            active_keys.push_back(cp.ids.parts[orig_i].key);
        }
    }

    std::vector<int> unplaced_canon;

    // Legalize Hard channel arrays first as pitch- and rotation-locked macros so all
    // remaining movable parts legalize cleanly around them.
    for (auto& arr : resolved_arrays) {
        if (arr.mode != ChannelArrayMode::Hard) continue;
        std::string ca_err;
        if (legalize_hard_channel_array(board, floorplan, options, arr, active_keys, &ca_err)) {
            for (const auto& slot : arr.slots) {
                const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
                if (m.kind == PartMatchKind::Unique) {
                    activate(cp.orig_to_canon[m.index]);
                    active_keys.push_back(cp.ids.parts[m.index].key);
                }
            }
        } else {
            if (error && error->empty()) *error = ca_err;
            for (const auto& slot : arr.slots) {
                const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
                if (m.kind == PartMatchKind::Unique) {
                    const int ci = cp.orig_to_canon[m.index];
                    auto& part = board.parts[m.index];
                    const auto sit = staged_map.find(cp.ids.parts[m.index].key);
                    if (sit != staged_map.end()) {
                        part.pos_um = sit->second.pos_um;
                        part.angle_deg = sit->second.angle_deg;
                        part.side = sit->second.side;
                    }
                    unplaced_canon.push_back(ci);
                }
            }
        }
    }
    details.arrays = resolved_arrays;

    // Place hard-fenced parts first, then edge connectors, then use area and reference.
    auto is_hard_fenced = [&](int ci) {
        for (int bi : cp.part_blocks[static_cast<std::size_t>(ci)]) {
            const auto& blk = floorplan.blocks[static_cast<std::size_t>(
                cp.blocks[static_cast<std::size_t>(bi)].spec_idx)];
            if (blk.hard_fence_um) return true;
        }
        return false;
    };
    auto part_area = [&](int ci) {
        const auto& cw =
            board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)])]
                .local_courtyard_um;
        return (cw.x1 - cw.x0) * (cw.y1 - cw.y0);
    };
    // A decoupling capacitor comes directly after its IC, before other parts use the space.
    // A capacitor that is larger than the IC keeps its own position in the order.
    auto order_area = [&](int ci) {
        const DecouplingTerm* pull = cp.pull_of(ci);
        if (!pull) return part_area(ci);
        return std::max(part_area(ci), part_area(cp.orig_to_canon[static_cast<std::size_t>(pull->ic)]));
    };
    auto order_group = [&](int ci) {
        const DecouplingTerm* pull = cp.pull_of(ci);
        return pull ? std::pair(cp.orig_to_canon[static_cast<std::size_t>(pull->ic)], pull->rule + 1)
                    : std::pair(ci, 0);
    };
    const auto priority = [&](int ci) {
        const auto it = cp.part_bounds.find(ci);
        if (it == cp.part_bounds.end()) return 0;
        if (!it->second.points.empty()) return 3;
        return it->second.edges.empty() ? 1 : 2;
    };
    std::sort(movable_order.begin(), movable_order.end(), [&](int a, int b) {
        const bool fa = is_hard_fenced(a);
        const bool fb = is_hard_fenced(b);
        if (fa != fb) return fa;
        const auto edge_a = cp.connectors.find(static_cast<std::size_t>(a));
        const auto edge_b = cp.connectors.find(static_cast<std::size_t>(b));
        const bool fixed_a = edge_a != cp.connectors.end() && !edge_a->second.report.edge.empty();
        const bool fixed_b = edge_b != cp.connectors.end() && !edge_b->second.report.edge.empty();
        if (fixed_a != fixed_b) return fixed_a;
        if (priority(a) != priority(b)) return priority(a) > priority(b);
        if (cp.in_layout(a) != cp.in_layout(b)) return cp.in_layout(a);
        if (cp.in_layout(a)) {
            return cp.layout_order[static_cast<std::size_t>(a)] < cp.layout_order[static_cast<std::size_t>(b)];
        }
        const double aa = order_area(a);
        const double ab = order_area(b);
        if (std::abs(aa - ab) > 1e-6) return aa > ab;
        return order_group(a) < order_group(b);
    });

    // Count the positions of the source that are legal round this pose of the IC.
    const auto count_layout = [&](int ic, const LegalPoseCandidate& pose) {
        PlacerPart& part = board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ic)])];
        const PlacerPart saved_ic = part;
        part.pos_um = pose.pos;
        part.angle_deg = pose.angle;
        part.side = pose.side;
        stage_part(ic);
        std::vector<std::pair<int, PlacerPart>> moved;
        for (const LayoutTerm& term : cp.layout) {
            const int id = cp.orig_to_canon[static_cast<std::size_t>(term.part)];
            if (cp.canon_to_orig[static_cast<std::size_t>(ic)] != term.ic || active_mask[static_cast<std::size_t>(id)]) continue;
            if (!floorplan.layout.targets[static_cast<std::size_t>(term.target)].exact) continue;
            const LegalPoseCandidate slot =
                find_layout_slot(board, floorplan, options, cp, term, active_mask, &index, counts, true);
            if (!slot.found) continue;
            PlacerPart& member = board.parts[static_cast<std::size_t>(term.part)];
            moved.emplace_back(id, member);
            member.pos_um = slot.pos;
            member.angle_deg = slot.angle;
            member.side = slot.side;
            stage_part(id);
        }
        for (const auto& [id, saved] : moved) {
            board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(id)])] = saved;
            active_mask[static_cast<std::size_t>(id)] = std::uint8_t{0};
        }
        index.end_trial();
        part = saved_ic;
        active_mask[static_cast<std::size_t>(ic)] = std::uint8_t{0};
        return moved.size();
    };
    // Move an IC to the nearest pose that has space for all positions of the source.
    const auto make_layout_space = [&](int ic, const LegalPoseCandidate& nearest) {
        std::size_t wanted = 0;
        for (const LayoutTerm& term : cp.layout) {
            const int id = cp.orig_to_canon[static_cast<std::size_t>(term.part)];
            wanted += cp.canon_to_orig[static_cast<std::size_t>(ic)] == term.ic &&
                      !active_mask[static_cast<std::size_t>(id)] &&
                      floorplan.layout.targets[static_cast<std::size_t>(term.target)].exact;
        }
        LegalPoseCandidate best = nearest;
        std::size_t most = wanted == 0 ? 0 : count_layout(ic, nearest);
        if (most >= wanted) return best;
        PlacerPart& part = board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ic)])];
        const PoseGuard guard(part);
        part.side = nearest.side;
        const Box bounds = feasible_search_bounds(board, floorplan, cp, ic);
        const double grid = options.placement_grid_um > kCoordEps ? options.placement_grid_um : 1.0;
        const double span = std::max(bounds.x1 - bounds.x0, bounds.y1 - bounds.y0);
        std::vector<LegalPoseCandidate> poses;
        // Small steps near the pose, then steps that reach the complete board.
        constexpr int kRings = 24;
        for (const double step : {grid, grid * std::ceil(span / (kRings * grid))}) {
            for (int dy = -kRings; dy <= kRings; ++dy) {
                for (int dx = -kRings; dx <= kRings; ++dx) {
                    const Vec2 pos{nearest.pos.x + dx * step, nearest.pos.y + dy * step};
                    if (pos.x < bounds.x0 || pos.x > bounds.x1 || pos.y < bounds.y0 || pos.y > bounds.y1) continue;
                    for (const int angle : effective_allowed_rotations(part)) {
                        const double turn = angle_between_deg(static_cast<double>(angle), nearest.angle);
                        poses.push_back({true, pos, static_cast<double>(angle), nearest.side, norm(pos - nearest.pos), turn});
                    }
                }
            }
        }
        std::sort(poses.begin(), poses.end(), [](const LegalPoseCandidate& a, const LegalPoseCandidate& b) {
            const auto key = [](const LegalPoseCandidate& c) {
                return std::tuple(std::round(c.cost * 1e3), std::round(c.disp * 1e3), c.angle, c.pos.y, c.pos.x);
            };
            return key(a) < key(b);
        });
        int tries = 0;
        for (const LegalPoseCandidate& pose : poses) {
            part.pos_um = pose.pos;
            part.angle_deg = pose.angle;
            if (apply_part_bounds(board, cp, ic, false, &active_mask) > kCoordEps) continue;
            if (!is_part_pose_legal(board, floorplan, options, cp, ic, active_mask, &index, counts)) continue;
            const std::size_t count = count_layout(ic, pose);
            if (count > most) {
                most = count;
                best = pose;
            }
            if (most >= wanted || ++tries >= 4000) break;
        }
        return best;
    };

    bool exact = stage != LegalizeStage::Nearest;
    // A connector keeps the rule that gave it a slot. Later moves must obey that rule.
    auto find_slot = [&](int id) {
        const auto i = static_cast<std::size_t>(id);
        LegalPoseCandidate slot;
        if (stage != LegalizeStage::Repack) {
            const LayoutTerm* term = cp.layout_of(id);
            if (term && active_mask[static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(term->ic)])]) {
                slot = find_layout_slot(board, floorplan, options, cp, *term, active_mask, &index, counts);
                if (slot.found) return slot;
            }
            if (cp.pull_of(id)) {
                slot = find_decoupling_slot(board, floorplan, options, cp, id, active_mask, &index, counts);
                if (slot.found) return slot;
            }
            slot = find_best_legal_slot(board, floorplan, options, cp, id, target_pos[i], target_ang[i],
                                        target_side[i], active_mask, index, counts);
            if (slot.found) {
                if (const auto it = cp.connectors.find(i);
                    it != cp.connectors.end() && it->second.follows_arc) {
                    it->second.report.angle_deg = slot.angle;
                    it->second.side = slot.side;
                }
            }
        }
        if (slot.found || !exact) return slot;
        const auto order = stage == LegalizeStage::Repack ? SlotOrder::Pack : SlotOrder::Nearest;
        const auto it = cp.connectors.find(i);
        if (it == cp.connectors.end() || it->second.report.edge.empty()) {
            return find_exact_slot(board, floorplan, options, cp, id, target_pos[i], target_ang[i],
                                   active_mask, index, counts, order);
        }
        const ConnectorRule selected = it->second;
        for (const ConnectorRule& rule : selected.fallbacks) {
            it->second = rule;
            slot = rule.follows_arc
                       ? find_arc_edge_slot(board, floorplan, options, cp, id, target_pos[i], active_mask,
                                            index, counts, order)
                       : find_edge_slot(board, floorplan, options, cp, id, target_pos[i], active_mask,
                                        index, counts, order);
            if (slot.found) {
                if (rule.follows_arc) {
                    it->second.report.angle_deg = slot.angle;
                    it->second.side = slot.side;
                }
                return slot;
            }
        }
        it->second = selected;
        return slot;
    };

    int reloc_used = 0;
    const bool relocate = options.try_blocker_relocation && stage != LegalizeStage::Repack;

    for (int ci : movable_order) {
        if (options.cancelled()) return false;
        LegalPoseCandidate best = find_slot(ci);
        if (options.cancelled()) return false;
        if (best.found && cp.in_layout(ci) && !cp.layout_of(ci) && stage != LegalizeStage::Repack) {
            best = make_layout_space(ci, best);
        }

        if (best.found) {
            PlacerPart& part = board.parts[static_cast<std::size_t>(
                cp.canon_to_orig[static_cast<std::size_t>(ci)])];
            part.pos_um = best.pos;
            part.angle_deg = best.angle;
            part.side = best.side;
            activate(ci);
            continue;
        }

        // Stage 3: Bounded movable-blocker relocation.
        bool placed_via_reloc = false;
        if (relocate && reloc_used < options.max_blocker_relocations) {
            std::vector<int> placed_movables;
            for (int cj : movable_order) {
                if (cj == ci || !active_mask[static_cast<std::size_t>(cj)] || cp.in_layout(cj)) continue;
                placed_movables.push_back(cj);
            }
            std::sort(placed_movables.begin(), placed_movables.end(), [&](int a, int b) {
                const auto& pa = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(a)])];
                const auto& pb = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(b)])];
                const double da = norm(pa.pos_um - target_pos[static_cast<std::size_t>(ci)]);
                const double db = norm(pb.pos_um - target_pos[static_cast<std::size_t>(ci)]);
                if (std::abs(da - db) > 1e-6) return da < db;
                return a < b;
            });

            for (int blk_ci : placed_movables) {
                if (options.cancelled()) return false;
                if (reloc_used >= options.max_blocker_relocations) break;
                PlacerPart& blocker = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(blk_ci)])];
                const Vec2 b_saved_pos = blocker.pos_um;
                const double b_saved_ang = blocker.angle_deg;
                const PlacerSide b_saved_side = blocker.side;

                active_mask[static_cast<std::size_t>(blk_ci)] = std::uint8_t{0};
                const Box b_bounds = feasible_search_bounds(board, floorplan, cp, blk_ci);
                const Box b_cw = placer_part_courtyard_world(blocker);
                const double b_hw = 0.5 * (b_cw.x1 - b_cw.x0);
                const double b_hh = 0.5 * (b_cw.y1 - b_cw.y0);
                const std::array<Vec2, 4> push_targets = {{
                    {b_bounds.x0 + b_hw, b_saved_pos.y},
                    {b_bounds.x1 - b_hw, b_saved_pos.y},
                    {b_saved_pos.x, b_bounds.y0 + b_hh},
                    {b_saved_pos.x, b_bounds.y1 - b_hh},
                }};

                for (const Vec2& pt : push_targets) {
                    LegalPoseCandidate slot_b = find_best_legal_slot(
                        board, floorplan, options, cp, blk_ci, pt, b_saved_ang, b_saved_side,
                        active_mask, index, counts);
                    if (!slot_b.found) continue;
                    blocker.pos_um = slot_b.pos;
                    blocker.angle_deg = slot_b.angle;
                    blocker.side = slot_b.side;
                    stage_part(blk_ci);

                    const LegalPoseCandidate slot_i = find_slot(ci);
                    index.end_trial();
                    if (slot_i.found) {
                        if (options.fast_legalize) activate(blk_ci);
                        PlacerPart& part_i = board.parts[static_cast<std::size_t>(
                            cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                        part_i.pos_um = slot_i.pos;
                        part_i.angle_deg = slot_i.angle;
                        part_i.side = slot_i.side;
                        activate(ci);
                        ++reloc_used;
                        placed_via_reloc = true;
                        break;
                    }
                    active_mask[static_cast<std::size_t>(blk_ci)] = std::uint8_t{0};
                }
                if (placed_via_reloc) break;
                blocker.pos_um = b_saved_pos;
                blocker.angle_deg = b_saved_ang;
                blocker.side = b_saved_side;
                if (options.fast_legalize) active_mask[static_cast<std::size_t>(blk_ci)] = 1;
                else activate(blk_ci);
            }
        }

        if (!placed_via_reloc) {
            // Restore staged input pose for unplaceable part and record its canonical index.
            const auto orig_i = static_cast<std::size_t>(
                cp.canon_to_orig[static_cast<std::size_t>(ci)]);
            PlacerPart& part = board.parts[orig_i];
            const auto it = staged_map.find(cp.ids.parts[orig_i].key);
            if (it != staged_map.end()) {
                part.pos_um = it->second.pos_um;
                part.angle_deg = it->second.angle_deg;
                part.side = it->second.side;
            }
            unplaced_canon.push_back(ci);
        }
    }

    std::sort(unplaced_canon.begin(), unplaced_canon.end());
    unplaced_canon.erase(std::unique(unplaced_canon.begin(), unplaced_canon.end()),
                         unplaced_canon.end());
    std::vector<std::string> unplaced;
    unplaced.reserve(unplaced_canon.size());
    for (int ci : unplaced_canon) {
        const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        unplaced.push_back(cp.ids.parts[orig_i].display);
    }
    std::sort(unplaced.begin(), unplaced.end());
    if (unplaced_parts) *unplaced_parts = unplaced;
    if (blockers_relocated) *blockers_relocated = reloc_used;

    details.connectors = cp.connectors;

    // Give a reason for each unplaced part. Search again with only the fixed parts.
    exact = true;
    for (std::size_t j = 0; j < active_mask.size(); ++j) {
        active_mask[j] = static_cast<std::uint8_t>(!cp.movable[j]);
    }
    for (int ci : unplaced_canon) {
        const auto i = static_cast<std::size_t>(ci);
        const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[i]);
        const std::string& label = cp.ids.parts[orig_i].display;
        if (hard_array_member[i]) {
            details.no_position.push_back({label, "the fixed channel array has no legal position"});
            continue;
        }
        const auto it = cp.connectors.find(i);
        std::string where = "the board";
        if (it != cp.connectors.end() && !it->second.report.edge.empty()) {
            where = it->second.fallbacks.size() == 1 ? "the " + it->second.report.edge + " edge" : "a board edge";
        }
        details.no_position.push_back(
            {label, find_slot(ci).found
                        ? "fits on " + where + " alone, but not with the other movable parts"
                        : "no legal position on " + where + " with only the fixed parts"});
    }
    return unplaced.empty();
}

// Trial boards have the same part order and geometry as the input. Keep
// references to the input intact, even when a pass finds no legal site.
void publish_poses(PlacerBoard& output, const PlacerBoard& trial) {
    for (std::size_t i = 0; i < trial.parts.size(); ++i) {
        auto& dst = output.parts[i];
        const auto& src = trial.parts[i];
        if (same_position(dst.pos_um, src.pos_um) && same_bits(dst.angle_deg, src.angle_deg) &&
            dst.side == src.side) continue;
        dst.pos_um = src.pos_um;
        dst.angle_deg = src.angle_deg;
        dst.side = src.side;
    }
}

// Keep the usual result if it is complete. If not, keep the pass that places the most
// parts. The earlier pass wins a tie.
bool legalize_placement_impl(PlacerBoard& output, const FloorplanSpec& floorplan,
                             const PlacerOptions& options, const PlacerBoard& staged_reference,
                             std::vector<std::string>* unplaced_parts, int* blockers_relocated,
                             std::string* error, PlacementPairCounts* counts,
                             LegalizeDetails* out_details) {
    if (counts) {
        counts->legalizer = 0;
        counts->sites_pruned = 0;
    }
    // We already need a copy for retries. In fast mode use that copy as
    // the per-start trial board and leave the input at the original poses.
    PlacerBoard copy = output;
    PlacerBoard& board = options.fast_legalize ? copy : output;
    const PlacerBoard& targets = options.fast_legalize ? output : copy;
    // The public API also accepts the board itself as the fallback reference.
    const auto& reference = &staged_reference == &output ? board : staged_reference;
    const std::string prior_error = error ? *error : std::string();
    std::vector<std::string> unplaced;
    int relocated = 0;
    LegalizeDetails details;
    bool ok = legalize_pass(board, floorplan, options, reference, LegalizeStage::Nearest,
                            &unplaced, &relocated, error, counts, details);
    for (LegalizeStage stage : {LegalizeStage::Exact, LegalizeStage::Repack}) {
        if (unplaced.empty()) break;
        PlacerBoard trial = targets;
        std::vector<std::string> trial_unplaced;
        int trial_relocated = 0;
        std::string trial_error = prior_error;
        LegalizeDetails trial_details;
        const bool trial_ok =
            legalize_pass(trial, floorplan, options, reference, stage, &trial_unplaced,
                          &trial_relocated, &trial_error, counts, trial_details);
        if (trial_unplaced.size() >= unplaced.size()) continue;
        board = std::move(trial);
        unplaced = std::move(trial_unplaced);
        relocated = trial_relocated;
        if (error) *error = trial_error;
        details = std::move(trial_details);
        ok = trial_ok;
    }
    // The decoupling rule and the datasheet layout must not cost a part its position. Try again
    // without the layout, and then without the rule.
    const bool with_layout = !floorplan.layout.targets.empty();
    if (!unplaced.empty() && (with_layout || !floorplan.decoupling.rules.empty())) {
        FloorplanSpec plain = floorplan;
        if (with_layout) plain.layout = {};
        else plain.decoupling = {};
        PlacerBoard trial = targets;
        std::vector<std::string> trial_unplaced;
        int trial_relocated = 0;
        std::string trial_error = prior_error;
        LegalizeDetails trial_details;
        const bool trial_ok = legalize_placement_impl(trial, plain, options, reference, &trial_unplaced,
                                                      &trial_relocated, &trial_error, nullptr, &trial_details);
        if (trial_unplaced.size() < unplaced.size()) {
            board = std::move(trial);
            unplaced = std::move(trial_unplaced);
            relocated = trial_relocated;
            if (error) *error = trial_error;
            details = std::move(trial_details);
            if (with_layout) details.layout_released = true;
            else details.decoupling_released = true;
            ok = trial_ok;
        }
    }
    if (unplaced_parts) *unplaced_parts = std::move(unplaced);
    if (blockers_relocated) *blockers_relocated = relocated;
    if (options.fast_legalize) publish_poses(output, copy);
    if (out_details) *out_details = std::move(details);
    return ok;
}

}  // namespace

bool legalize_placement(PlacerBoard& board, const FloorplanSpec& floorplan,
                        const PlacerOptions& options, const PlacerBoard& staged_reference,
                        std::vector<std::string>* unplaced_parts, int* blockers_relocated,
                        std::string* error, PlacementPairCounts* counts) {
    return legalize_placement_impl(board, floorplan, options, staged_reference, unplaced_parts,
                                   blockers_relocated, error, counts, nullptr);
}

// --- Stage 3: Deterministic post-legalization local refiner ---

namespace {

BusPlan placement_buses(const PlacerBoard& board, const CanonicalProblem& cp) {
    std::vector<BusNetInput> inputs;
    for (const auto& net : cp.nets) {
        BusNetInput input;
        input.net_id = static_cast<int>(inputs.size());
        input.net_name = net.name;
        for (const auto& pr : net.pins) {
            const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(pr.part_idx)]);
            const auto& part = board.parts[orig_i];
            const auto& pin = part.pins[static_cast<std::size_t>(pr.pin_idx)];
            input.pads.push_back({cp.ids.parts[orig_i].key, pin.name, placer_part_pin_world(part, pin)});
        }
        inputs.push_back(std::move(input));
    }
    return cluster_buses(inputs);
}

std::vector<PlacerBusCrossings> crossing_report(const BusPlan& plan) {
    std::vector<PlacerBusCrossings> rows;
    for (const auto& cluster : plan.clusters) {
        PlacerBusCrossings row;
        row.name = cluster.name;
        row.before = row.after = cluster.segment_crossings_before;
        for (const auto& member : cluster.members) row.nets.push_back(member.net_name);
        std::sort(row.nets.begin(), row.nets.end());
        rows.push_back(std::move(row));
    }
    return rows;
}

bool equal_bus_parts(const PlacerPart& a, const PlacerPart& b) {
    auto same_box = [](const Box& x, const Box& y) {
        return x.x0 == y.x0 && x.x1 == y.x1 && x.y0 == y.y0 && x.y1 == y.y1;
    };
    if (a.footprint.empty() || a.footprint != b.footprint || a.value != b.value ||
        a.side != b.side || a.angle_deg != b.angle_deg ||
        !a.group_names.empty() || !b.group_names.empty() ||
        !same_box(a.local_courtyard_um, b.local_courtyard_um) ||
        !same_box(a.local_body_um, b.local_body_um) ||
        !same_box(a.local_copper_um, b.local_copper_um) ||
        a.local_keepouts_um.size() != b.local_keepouts_um.size() ||
        !std::equal(a.local_keepouts_um.begin(), a.local_keepouts_um.end(),
                    b.local_keepouts_um.begin(), same_box) ||
        a.pins.size() != b.pins.size()) return false;
    // Net assignments stay with the part. Check the physical pad pattern only.
    for (std::size_t i = 0; i < a.pins.size(); ++i) {
        const auto& x = a.pins[i];
        const auto& y = b.pins[i];
        if (x.name != y.name || x.local_pos_um.x != y.local_pos_um.x ||
            x.local_pos_um.y != y.local_pos_um.y || x.pad_radius_um != y.pad_radius_um ||
            x.through_hole != y.through_hole) return false;
    }
    return true;
}

PlacerRefineStats refine_bus_pairs(PlacerBoard& board, const FloorplanSpec& floorplan,
                                    const PlacerOptions& options, const CanonicalProblem& cp,
                                    const PlacerBoard* reference_board) {
    PlacerRefineStats stats;
    const auto plan = placement_buses(board, cp);
    auto& rows = stats.bus_airline_crossings;
    rows = crossing_report(plan);
    if (rows.empty() || options.bus_swap_pairs->empty() || options.max_swap_passes <= 0 ||
        options.mode == PlacerMode::Off) return stats;

    // Keep the original clusters and pad identities. A move must not score a gain
    // because a net left a cluster. Use the original pose to avoid cumulative drift.
    std::map<std::string, int> key_to_orig;
    std::vector<Vec2> origins(board.parts.size());
    for (int i : cp.canon_to_orig) {
        key_to_orig.emplace(cp.ids.parts[static_cast<std::size_t>(i)].key, i);
        origins[static_cast<std::size_t>(i)] = board.parts[static_cast<std::size_t>(i)].pos_um;
    }
    std::set<std::pair<int, int>> pairs;
    for (const auto& pair : *options.bus_swap_pairs) {
        const PartMatch ma = resolve_part_selector(cp.ids, pair.ref_a);
        const PartMatch mb = resolve_part_selector(cp.ids, pair.ref_b);
        if (ma.kind == PartMatchKind::Ambiguous || mb.kind == PartMatchKind::Ambiguous) {
            // An ambiguous part reference stops all bus swaps.
            return stats;
        }
        if (ma.kind != PartMatchKind::Unique || mb.kind != PartMatchKind::Unique ||
            ma.index == mb.index) continue;
        const int i = cp.orig_to_canon[ma.index], j = cp.orig_to_canon[mb.index];
        if (!cp.movable[static_cast<std::size_t>(i)] || !cp.movable[static_cast<std::size_t>(j)] ||
            cp.in_layout(i) || cp.in_layout(j)) continue;
        if (equal_bus_parts(board.parts[ma.index], board.parts[mb.index]))
            pairs.insert(std::minmax(i, j));
    }

    if (pairs.empty()) return stats;
    auto update_pad = [&](BusEndpointPad& pad, const BusEndpointPad& original) {
        const int i = key_to_orig.at(original.ref);
        pad.pos_um = original.pos_um + (board.parts[static_cast<std::size_t>(i)].pos_um -
                                        origins[static_cast<std::size_t>(i)]);
    };
    // Reuse the member storage across trials. Do not copy lane waypoints per pair.
    auto trial = plan.clusters;
    std::int64_t total = 0;
    for (const auto& row : rows) total += row.before;
    std::vector<int> counts(rows.size());
    for (int pass = 0; pass < options.max_swap_passes && total > 0; ++pass) {
        ++stats.passes;
        bool improved = false;
        for (auto [i, j] : pairs) {
            const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(i)]);
            const auto orig_j = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(j)]);
            auto& a = board.parts[orig_i];
            auto& b = board.parts[orig_j];
            const std::string& key_a = cp.ids.parts[orig_i].key;
            const std::string& key_b = cp.ids.parts[orig_j].key;
            std::swap(a.pos_um, b.pos_um);
            std::int64_t next = 0;
            bool shared_bus = false;
            for (std::size_t k = 0; k < rows.size(); ++k) {
                auto& members = trial[k].members;
                bool has_a = false, has_b = false;
                for (std::size_t n = 0; n < members.size(); ++n) {
                    auto& m = members[n];
                    const auto& original = plan.clusters[k].members[n];
                    has_a |= m.start_pad.ref == key_a || m.end_pad.ref == key_a;
                    has_b |= m.start_pad.ref == key_b || m.end_pad.ref == key_b;
                    update_pad(m.start_pad, original.start_pad);
                    update_pad(m.end_pad, original.end_pad);
                }
                shared_bus |= has_a && has_b;
                counts[k] = count_bus_segment_crossings(members);
                next += counts[k];
            }
            if (!shared_bus || next >= total ||
                apply_part_bounds(board, cp, i, false) > kCoordEps ||
                apply_part_bounds(board, cp, j, false) > kCoordEps ||
                !verify_placement_legality(board, floorplan, options, reference_board).ok) {
                std::swap(a.pos_um, b.pos_um);
                continue;
            }
            stats.bus_swap_eco.push_back(
                {cp.ids.parts[orig_i].display, cp.ids.parts[orig_j].display,
                 b.pos_um, a.pos_um, total, next});
            for (std::size_t k = 0; k < rows.size(); ++k) rows[k].after = counts[k];
            total = next;
            ++stats.swaps_improved;
            improved = true;
            if (total == 0) break;
        }
        if (!improved) break;
    }
    return stats;
}

PlacerRefineStats refine_placement_impl(
    PlacerBoard& output, const FloorplanSpec& floorplan, const PlacerOptions& options,
    const PlacerBoard* reference_board,
    const std::vector<ResolvedChannelArray>* resolved_arrays = nullptr,
    const ConnectorRules* connectors = nullptr) {
    PlacerRefineStats stats;
    // Net costs and hard constraints read the same private board. Reuse
    // its geometry for all proposals and publish only the accepted poses.
    std::optional<PlacerBoard> trial;
    if (options.fast_legalize && options.max_swap_passes > 0 && options.mode != PlacerMode::Off)
        trial.emplace(output);
    PlacerBoard& board = trial ? *trial : output;
    if (options.bus_swap_pairs) {
        if (!validate_placer_board(board, options) || !validate_floorplan(floorplan)) return stats;
        auto cp = build_canonical_problem(board, floorplan, options, reference_board);
        if (connectors) cp.connectors = *connectors;
        stats = refine_bus_pairs(board, floorplan, options, cp, reference_board);
        if (trial) publish_poses(output, board);
        return stats;
    }
    if (options.mode == PlacerMode::Off || options.max_swap_passes <= 0) return stats;
    if (!board.has_valid_outline()) return stats;
    const bool weighted = options.crossing_weight != 0.0 || options.pin_side_weight != 0.0;
    if (weighted && (!validate_placer_board(board, options) || !validate_floorplan(floorplan) ||
                     !verify_placement_legality(board, floorplan, options, reference_board).ok)) return stats;

    CanonicalProblem cp = build_canonical_problem(board, floorplan, options, reference_board);
    if (connectors) cp.connectors = *connectors;
    const int n = static_cast<int>(board.parts.size());
    std::vector<std::uint8_t> all_active(static_cast<std::size_t>(n), std::uint8_t{1});

    std::vector<ResolvedChannelArray> local_resolved;
    const std::vector<ResolvedChannelArray>* active_arrays = resolved_arrays;
    if (!active_arrays && !floorplan.channel_arrays.empty()) {
        if (resolve_channel_arrays(board, floorplan, options, local_resolved)) {
            active_arrays = &local_resolved;
        }
    }
    std::vector<std::uint8_t> hard_locked(static_cast<std::size_t>(n), std::uint8_t{0});
    if (active_arrays) {
        for (const auto& arr : *active_arrays) {
            if (arr.mode != ChannelArrayMode::Hard) continue;
            for (const auto& slot : arr.slots) {
                const PartMatch m = resolve_part_selector(cp.ids, slot.ref);
                if (m.kind == PartMatchKind::Unique) {
                    hard_locked[static_cast<std::size_t>(cp.orig_to_canon[m.index])] = std::uint8_t{1};
                }
            }
        }
    }

    std::vector<int> movables;
    for (int ci = 0; ci < n; ++ci) {
        if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
        if (hard_locked[static_cast<std::size_t>(ci)] || cp.in_layout(ci)) continue;
        movables.push_back(ci);
    }
    if (movables.empty()) return stats;

    const double grid = (options.placement_grid_um > kCoordEps) ? options.placement_grid_um : 250.0;
    std::optional<PlacerCrossingCost> bus_cost;
    if (weighted) {
        const auto plan = placement_buses(board, cp);
        bus_cost.emplace(board, cp.ids, plan);
        stats.bus_airline_crossings = crossing_report(plan);
    }
    const auto objective = [&](std::vector<PlacerBusCrossings>* report = nullptr) {
        const double base = evaluate_full_objective(board, floorplan, cp, active_arrays);
        return bus_cost ? bus_cost->evaluate(board, options, report).cost(base, options) : base;
    };
    double cur_obj = objective(&stats.bus_airline_crossings);
    for (auto& row : stats.bus_airline_crossings) row.before = row.after;
    const auto improves = [&](double candidate, double best) {
        return candidate + 1e-4 < best &&
               (!weighted || verify_placement_legality(board, floorplan, options, reference_board).ok);
    };
    const auto legal_probe = [&](int ci, PlacementGrid* grid_index = nullptr) {
        return apply_part_bounds(board, cp, ci, false) <= kCoordEps &&
               is_part_pose_legal(board, floorplan, options, cp, ci, all_active, grid_index);
    };

    for (int pass = 0; pass < options.max_swap_passes; ++pass) {
        ++stats.passes;
        bool improved = false;

        // 1. Quarter-turn rotation (and optional side-flip) optimization.
        for (int ci : movables) {
            if (options.cancelled()) return stats;
            PlacerPart& part = board.parts[static_cast<std::size_t>(
                cp.canon_to_orig[static_cast<std::size_t>(ci)])];
            const double orig_ang = part.angle_deg;
            const PlacerSide orig_side = part.side;
            double best_ang = orig_ang;
            PlacerSide best_side = orig_side;
            double best_obj = cur_obj;

            const auto sides = allowed_sides_for_part(cp, floorplan, ci, part, options);
            const auto rots = effective_allowed_rotations(part);
            for (PlacerSide s : sides) {
                for (int ang : rots) {
                    if (s == orig_side && std::abs(static_cast<double>(ang) - orig_ang) < 1e-6) {
                        continue;
                    }
                    part.side = s;
                    part.angle_deg = static_cast<double>(ang);
                    if (!legal_probe(ci)) {
                        continue;
                    }
                    const double cand_obj = objective();
                    if (improves(cand_obj, best_obj)) {
                        best_obj = cand_obj;
                        best_ang = static_cast<double>(ang);
                        best_side = s;
                    }
                }
            }
            part.angle_deg = best_ang;
            part.side = best_side;
            if (best_obj + 1e-4 < cur_obj) {
                cur_obj = best_obj;
                ++stats.rotations_improved;
                improved = true;
            }
        }

        // 2. Single-part legal nudge moves toward pin median and cardinal steps.
        for (int ci : movables) {
            if (options.cancelled()) return stats;
            PlacerPart& part = board.parts[static_cast<std::size_t>(
                cp.canon_to_orig[static_cast<std::size_t>(ci)])];
            const Vec2 orig_pos = part.pos_um;
            const double orig_ang = part.angle_deg;
            const Box bounds = feasible_search_bounds(board, floorplan, cp, ci);

            std::vector<Vec2> probes;
            // Pin-centroid pull probe.
            double sx = 0.0, sy = 0.0, sw = 0.0;
            for (int ni : cp.part_nets[static_cast<std::size_t>(ci)]) {
                const auto& net = cp.nets[static_cast<std::size_t>(ni)];
                if (net.weight <= 0.0) continue;
                for (const auto& pr : net.pins) {
                    if (pr.part_idx == ci) continue;
                    const auto& other = board.parts[static_cast<std::size_t>(
                        cp.canon_to_orig[static_cast<std::size_t>(pr.part_idx)])];
                    const Vec2 wp =
                        placer_part_pin_world(other, other.pins[static_cast<std::size_t>(pr.pin_idx)]);
                    sx += net.weight * wp.x;
                    sy += net.weight * wp.y;
                    sw += net.weight;
                }
            }
            if (sw > 0.0) {
                const Vec2 ideal{sx / sw, sy / sw};
                probes.push_back({snap_to_grid(std::clamp(ideal.x, bounds.x0, bounds.x1), grid),
                                  snap_to_grid(std::clamp(ideal.y, bounds.y0, bounds.y1), grid)});
                const Vec2 mid{0.5 * (orig_pos.x + ideal.x), 0.5 * (orig_pos.y + ideal.y)};
                probes.push_back({snap_to_grid(std::clamp(mid.x, bounds.x0, bounds.x1), grid),
                                  snap_to_grid(std::clamp(mid.y, bounds.y0, bounds.y1), grid)});
            }

            const double scales[3] = {grid, 2.0 * grid, 4.0 * grid};
            const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (double sc : scales) {
                for (const auto& d : dirs) {
                    const Vec2 p{orig_pos.x + d[0] * sc, orig_pos.y + d[1] * sc};
                    if (p.x >= bounds.x0 - kCoordEps && p.x <= bounds.x1 + kCoordEps &&
                        p.y >= bounds.y0 - kCoordEps && p.y <= bounds.y1 + kCoordEps) {
                        probes.push_back(p);
                    }
                }
            }

            if (cp.pull_of(ci)) {
                const LegalPoseCandidate slot = find_decoupling_slot(
                    board, floorplan, options, cp, ci, all_active, nullptr, nullptr, cp.pin_cost(board, ci));
                if (slot.found) probes.push_back(slot.pos);
            }

            Vec2 best_pos = orig_pos;
            double best_ang = orig_ang;
            double best_obj = cur_obj;
            const auto rots = effective_allowed_rotations(part);
            for (const Vec2& p : probes) {
                if (std::abs(p.x - orig_pos.x) < 1e-6 && std::abs(p.y - orig_pos.y) < 1e-6) {
                    continue;
                }
                part.pos_um = p;
                for (int ang : rots) {
                    part.angle_deg = static_cast<double>(ang);
                    if (!legal_probe(ci)) {
                        continue;
                    }
                    const double cand_obj = objective();
                    if (improves(cand_obj, best_obj)) {
                        best_obj = cand_obj;
                        best_pos = p;
                        best_ang = static_cast<double>(ang);
                    }
                }
            }
            part.pos_um = best_pos;
            part.angle_deg = best_ang;
            if (best_obj + 1e-4 < cur_obj) {
                cur_obj = best_obj;
                ++stats.nudges_improved;
                improved = true;
            }
        }

        // 3. Bounded pairwise same-side / compatible-size swaps.
        std::optional<PlacementGrid> swap_grid;
        const auto index_part = [&](int id) {
            const auto orig = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(id)]);
            swap_grid->update(id, collision_bounds(board.parts[orig]));
        };
        if (trial) {
            swap_grid.emplace(cp);
            for (int id = 0; id < n; ++id) index_part(id);
        }
        const std::size_t m_sz = movables.size();
        int swaps_checked = 0;
        constexpr int kMaxSwapPairsPerPass = 2000;
        for (std::size_t a = 0; a < m_sz && swaps_checked < kMaxSwapPairsPerPass; ++a) {
            const int ci = movables[a];
            PlacerPart& pa = board.parts[static_cast<std::size_t>(
                cp.canon_to_orig[static_cast<std::size_t>(ci)])];
            for (std::size_t b = a + 1; b < m_sz && swaps_checked < kMaxSwapPairsPerPass; ++b) {
                if (options.cancelled()) return stats;
                const int cj = movables[b];
                PlacerPart& pb = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(cj)])];
                if (pa.side != pb.side &&
                    !(options.allow_side_flip && pa.allow_side_flip && pb.allow_side_flip)) {
                    continue;
                }
                ++swaps_checked;
                if (swap_grid) {
                    swap_grid->stage(ci);
                    swap_grid->stage(cj);
                }

                const Vec2 pos_a = pa.pos_um;
                const Vec2 pos_b = pb.pos_um;
                const double ang_a = pa.angle_deg;
                const double ang_b = pb.angle_deg;
                const PlacerSide side_a = pa.side;
                const PlacerSide side_b = pb.side;

                pa.pos_um = pos_b;
                pb.pos_um = pos_a;
                pa.side = side_b;
                pb.side = side_a;

                // Evaluate best legal rotation combination for the swapped pair.
                double best_obj = cur_obj;
                double best_aa = ang_a;
                double best_ab = ang_b;
                bool swap_ok = false;

                const auto rots_a = effective_allowed_rotations(pa);
                const auto rots_b = effective_allowed_rotations(pb);
                for (int ra : rots_a) {
                    pa.angle_deg = static_cast<double>(ra);
                    for (int rb : rots_b) {
                        pb.angle_deg = static_cast<double>(rb);
                        auto* grid_index = swap_grid ? &*swap_grid : nullptr;
                        if (!legal_probe(ci, grid_index) || !legal_probe(cj, grid_index)) {
                            continue;
                        }
                        const double cand_obj = objective();
                        if (improves(cand_obj, best_obj)) {
                            best_obj = cand_obj;
                            best_aa = static_cast<double>(ra);
                            best_ab = static_cast<double>(rb);
                            swap_ok = true;
                        }
                    }
                }

                if (swap_grid) swap_grid->end_trial();
                if (swap_ok) {
                    pa.angle_deg = best_aa;
                    pb.angle_deg = best_ab;
                    if (swap_grid) {
                        index_part(ci);
                        index_part(cj);
                    }
                    cur_obj = best_obj;
                    ++stats.swaps_improved;
                    improved = true;
                } else {
                    pa.pos_um = pos_a;
                    pb.pos_um = pos_b;
                    pa.angle_deg = ang_a;
                    pb.angle_deg = ang_b;
                    pa.side = side_a;
                    pb.side = side_b;
                }
            }
        }

        if (!improved) break;
    }

    // The full-board objective can move a capacitor just outside its pin limit.
    // Prefer a legal position inside it if that also reduces the pin/ground/escape cost.
    for (int ci : movables) {
        if (options.cancelled()) return stats;
        if (!cp.pull_of(ci)) continue;
        for (auto k : cp.part_decoupling[static_cast<std::size_t>(ci)]) {
            const auto& pull = cp.decoupling[k];
            if (decoupling_distance(board, pull).supply <= pull.limit_um + kCoordEps) continue;
            const auto slot = find_decoupling_slot(board, floorplan, options, cp, ci, all_active, nullptr, nullptr,
                                                   cp.pin_cost(board, ci), pull.limit_um, &pull);
            if (!slot.found) continue;
            auto& cap = board.parts[static_cast<std::size_t>(pull.cap)];
            const auto original = std::make_tuple(cap.pos_um, cap.angle_deg, cap.side);
            cap.pos_um = slot.pos;
            cap.angle_deg = slot.angle;
            cap.side = slot.side;
            if (weighted) {
                const double candidate = objective();
                if (!improves(candidate, cur_obj)) {
                    std::tie(cap.pos_um, cap.angle_deg, cap.side) = original;
                    continue;
                }
                cur_obj = candidate;
            }
            ++stats.nudges_improved;
        }
    }

    if (bus_cost) bus_cost->evaluate(board, options, &stats.bus_airline_crossings);
    if (trial) publish_poses(output, board);
    return stats;
}

}  // namespace

PlacerRefineStats refine_placement(PlacerBoard& board, const FloorplanSpec& floorplan,
                                   const PlacerOptions& options) {
    return refine_placement_impl(board, floorplan, options, nullptr);
}

// --- Multi-seed routing-score comparison & pipelines ---

bool placer_route_score_better(const PlacerRouteScore& a, const PlacerRouteScore& b) {
    if (a.legal != b.legal) return a.legal;
    if (a.new_drc_violations != b.new_drc_violations) {
        return a.new_drc_violations < b.new_drc_violations;
    }
    if (a.routed_connections != b.routed_connections) {
        return a.routed_connections > b.routed_connections;
    }
    if (a.vias != b.vias) return a.vias < b.vias;
    if (std::abs(a.wirelength_um - b.wirelength_um) > 1e-3) {
        return a.wirelength_um < b.wirelength_um;
    }
    return a.smooth_objective + 1e-6 < b.smooth_objective;
}

namespace {

void populate_block_and_keepaway_reports(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                         const CanonicalProblem& cp, PlacerReport& rep) {
    rep.blocks.clear();
    rep.keep_away.clear();

    for (const auto& cb : cp.blocks) {
        const auto& blk = floorplan.blocks[static_cast<std::size_t>(cb.spec_idx)];
        PlacerBlockReport br;
        br.name = blk.name;
        br.domain = blk.domain;
        br.member_count = static_cast<int>(cb.members.size());
        if (!cb.members.empty()) {
            Vec2 sum{0.0, 0.0};
            for (int ci : cb.members) {
                const auto& p = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                sum.x += p.pos_um.x;
                sum.y += p.pos_um.y;
            }
            const Vec2 cen{sum.x / static_cast<double>(cb.members.size()),
                           sum.y / static_cast<double>(cb.members.size())};
            double rad_sum = 0.0;
            int in_target = 0;
            for (int ci : cb.members) {
                const auto& p = board.parts[static_cast<std::size_t>(
                    cp.canon_to_orig[static_cast<std::size_t>(ci)])];
                const double r = norm(p.pos_um - cen);
                rad_sum += r;
                br.max_radius_um = std::max(br.max_radius_um, r);
                if (blk.target_polygon_um.size() >= 3) {
                    if (point_in_region_poly(p.pos_um, blk.target_polygon_um, blk.target_cutouts_um)) ++in_target;
                } else if (blk.target_box_um) {
                    if (blk.target_box_um->to_box().contains(p.pos_um)) ++in_target;
                }
                if (blk.hard_side && !part_side_matches_pref(p.side, blk.preferred_side)) {
                    br.hard_fence_satisfied = false;
                }
                if (blk.hard_fence_polygon_um.size() >= 3) {
                    if (!box_in_region_poly(placer_part_courtyard_world(p), blk.hard_fence_polygon_um,
                                            blk.hard_fence_cutouts_um)) {
                        br.hard_fence_satisfied = false;
                    }
                } else if (blk.hard_fence_um) {
                    if (!box_inside_box(placer_part_courtyard_world(p), blk.hard_fence_um->to_box())) {
                        br.hard_fence_satisfied = false;
                    }
                }
            }
            br.avg_radius_um = rad_sum / static_cast<double>(cb.members.size());
            if (blk.target_polygon_um.size() >= 3 || blk.target_box_um) {
                br.inside_target_ratio =
                    static_cast<double>(in_target) / static_cast<double>(cb.members.size());
            }
        }
        rep.blocks.push_back(std::move(br));
    }

    for (const auto& ka : floorplan.keep_away) {
        PlacerKeepAwayReport kr_rep;
        kr_rep.block_a = ka.block_a;
        kr_rep.block_b = ka.block_b;
        kr_rep.min_distance_um = ka.min_distance_um;
        const auto it_a = cp.block_name_to_idx.find(ka.block_a);
        const auto it_b = cp.block_name_to_idx.find(ka.block_b);
        double min_d = std::numeric_limits<double>::infinity();
        if (it_a != cp.block_name_to_idx.end() && it_b != cp.block_name_to_idx.end()) {
            const auto& ma = cp.blocks[static_cast<std::size_t>(it_a->second)].members;
            const auto& mb = cp.blocks[static_cast<std::size_t>(it_b->second)].members;
            for (int ca : ma) {
                const Box ba = placer_part_courtyard_world(
                    board.parts[static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ca)])]);
                for (int cb_part : mb) {
                    if (ca == cb_part) continue;
                    const Box bb = placer_part_courtyard_world(board.parts[static_cast<std::size_t>(
                        cp.canon_to_orig[static_cast<std::size_t>(cb_part)])]);
                    min_d = std::min(min_d, box_box_distance(ba, bb));
                }
            }
        }
        kr_rep.actual_min_distance_um = std::isfinite(min_d) ? min_d : ka.min_distance_um;
        kr_rep.satisfied = (kr_rep.actual_min_distance_um >= ka.min_distance_um - kCoordEps);
        rep.keep_away.push_back(std::move(kr_rep));
    }
}

}  // namespace

DecouplingReport evaluate_decoupling(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                     const PlacerOptions& options,
                                     const std::vector<std::string>& unplaced_parts,
                                     const PlacerBoard* reference_board) {
    DecouplingReport rep;
    rep.skipped = floorplan.decoupling.skipped;
    rep.pins_without_capacitor = floorplan.decoupling.pins_without_capacitor;
    std::sort(rep.skipped.begin(), rep.skipped.end(),
              [](const DecouplingSkip& a, const DecouplingSkip& b) { return std::tie(a.cap_ref, a.reason) < std::tie(b.cap_ref, b.reason); });
    const CanonicalProblem cp = build_canonical_problem(board, floorplan, options, reference_board);
    PlacerBoard work = board;
    const auto unplaced = [&](const std::string& ref) {
        return std::find(unplaced_parts.begin(), unplaced_parts.end(), ref) != unplaced_parts.end();
    };
    for (const DecouplingTerm& term : cp.decoupling) {
        DecouplingPlacement row;
        row.rule = floorplan.decoupling.rules[static_cast<std::size_t>(term.rule)];
        const DecouplingDistance d = decoupling_distance(board, term);
        row.distance_um = d.supply;
        if (std::isfinite(d.ground)) row.ground_distance_um = d.ground;
        const int ci = cp.orig_to_canon[static_cast<std::size_t>(term.cap)];
        const auto placed = [&] { return !unplaced(row.rule.cap_ref) && !unplaced(row.rule.ic_ref); };
        row.met = placed() && d.supply <= term.limit_um + kCoordEps;
        if (row.met) {
        } else if (!placed()) {
            row.reason = (unplaced(row.rule.cap_ref) ? row.rule.cap_ref : row.rule.ic_ref) + " has no legal position";
        } else if (!cp.pull_of(ci)) {
            row.reason = row.rule.pin_class.empty() ? "the capacitor is fixed" : "The part is fixed.";
        } else {
            // Search for a position inside the limit. First use all the parts, then only
            // the fixed parts and the IC.
            std::vector<std::uint8_t> active(board.parts.size(), std::uint8_t{1});
            const auto free_slot = [&] {
                return find_decoupling_slot(work, floorplan, options, cp, ci, active, nullptr, nullptr,
                                            std::numeric_limits<double>::infinity(), term.limit_um, &term).found;
            };
            if (free_slot()) {
                row.reason = "each free position inside the limit has a higher placement cost";
            } else {
                for (std::size_t j = 0; j < active.size(); ++j) active[j] = static_cast<std::uint8_t>(!cp.movable[j]);
                active[static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(term.ic)])] = std::uint8_t{1};
                if (free_slot()) {
                    row.reason = "other movable parts use the space inside the limit";
                } else {
                    work.rules.reset();
                    row.reason = "no legal position is inside the limit";
                    if (board.rules && free_slot()) {
                        row.reason = row.rule.pin_class.empty() ? "a gap rule of the board keeps the capacitor outside the limit"
                                                                : "A gap rule keeps the part outside the limit.";
                    }
                    work.rules = board.rules;
                }
            }
        }
        if (row.rule.pin_class.empty()) rep.capacitors.push_back(std::move(row));
        else rep.critical_parts.push_back(std::move(row));
    }
    std::sort(rep.capacitors.begin(), rep.capacitors.end(), [](const DecouplingPlacement& a, const DecouplingPlacement& b) {
        return a.rule.cap_ref < b.rule.cap_ref;
    });
    return rep;
}

LayoutPlacementReport evaluate_layout(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                      const PlacerOptions& options,
                                      const std::vector<std::string>& unplaced_parts,
                                      const PlacerBoard* reference_board) {
    LayoutPlacementReport rep;
    rep.matches = floorplan.layout.matches;
    const CanonicalProblem cp = build_canonical_problem(board, floorplan, options, reference_board);
    const auto unplaced = [&](const std::string& ref) {
        return std::find(unplaced_parts.begin(), unplaced_parts.end(), ref) != unplaced_parts.end();
    };
    for (const LayoutTerm& term : cp.layout) {
        LayoutPartResult row;
        row.target = floorplan.layout.targets[static_cast<std::size_t>(term.target)];
        const LayoutTarget& target = row.target;
        const PlacerPart& part = board.parts[static_cast<std::size_t>(term.part)];
        const PlacerPart& ic = board.parts[static_cast<std::size_t>(term.ic)];
        const auto ci = static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(term.part)]);
        row.fixed = !cp.movable[ci];
        row.placed = !unplaced(part.ref) && !unplaced(ic.ref);
        row.side_met = part.side == layout_side(ic, target);
        row.measurable = target.exact || target.limit_um.has_value();
        bool near = true;
        for (const LayoutTerm::Pull& pull : term.pulls) {
            const double d = pull_distance(board, term, pull);
            row.pulls.push_back({part.pins[static_cast<std::size_t>(pull.pad)].net_name,
                                 board.parts[static_cast<std::size_t>(pull.anchor)].ref, d});
            near = near && (!target.limit_um || d <= *target.limit_um + kCoordEps);
        }
        if (target.exact) {
            row.deviation_um = norm(transform_local_point(part, pads_center_um(part)) -
                                    transform_local_point(ic, target.offset_um));
            if (target.angle_deg) row.turn_error_deg = angle_between_deg(part.angle_deg, layout_angle(part, ic, target));
        }
        if (target.direction) row.direction_error_deg = direction_error_deg(part, ic, target);
        // The file of the board has a resolution of 1 nm. A difference of 1 um is a different position.
        const bool exact_met = !target.exact || (row.deviation_um < 1.0 && row.turn_error_deg.value_or(0.0) < 0.01);
        row.met = row.placed && row.side_met && near && exact_met;

        if (!row.placed) {
            row.constraints.push_back((unplaced(part.ref) ? part.ref : ic.ref) + " has no legal position");
        } else if (row.met) {
        } else if (row.fixed) {
            row.constraints.push_back(part.ref + " is fixed");
        } else {
            PlacerBoard work = board;
            PlacerPart& moved = work.parts[static_cast<std::size_t>(term.part)];
            if (!row.side_met) {
                const auto sides = effective_allowed_sides(part, options);
                if (std::find(sides.begin(), sides.end(), layout_side(ic, target)) == sides.end()) {
                    row.constraints.push_back(part.ref + " cannot change its side");
                }
            }
            if (!exact_met) {
                // Put the part on the position of the source, and read what the final check finds.
                if (row.constraints.empty()) moved.side = layout_side(ic, target);
                if (target.angle_deg) {
                    const double wanted = layout_angle(moved, ic, target);
                    const auto angles = layout_angles(moved, ic, target);
                    if (std::none_of(angles.begin(), angles.end(), [&](double a) { return angle_between_deg(a, wanted) < 1e-6; })) {
                        row.constraints.push_back(part.ref + " cannot have the angle of the source");
                    }
                    moved.angle_deg = wanted;
                }
                moved.pos_um = layout_position(moved, ic, target);
                const std::size_t before = row.constraints.size();
                for (const auto& v : verify_placement_legality(work, floorplan, options, reference_board).violations) {
                    if (v.part_a != part.ref && v.part_b != part.ref) continue;
                    if (std::find(row.constraints.begin(), row.constraints.end(), v.detail) == row.constraints.end()) {
                        row.constraints.push_back(v.detail);
                    }
                }
                if (row.constraints.size() == before && before == 0) {
                    row.constraints.push_back("another part had the position during the search. It is free now");
                }
            } else if (!near) {
                // Search inside the limit. First use all the parts, then only the fixed parts and the IC.
                std::vector<std::uint8_t> active(board.parts.size(), std::uint8_t{1});
                LayoutTerm only = term;
                FloorplanSpec relative = floorplan;
                relative.layout.targets[static_cast<std::size_t>(term.target)].exact = false;
                const auto free_slot = [&] {
                    return !only.pulls.empty() &&
                           find_layout_slot(work, relative, options, cp, only, active, nullptr, nullptr, false, *target.limit_um).found;
                };
                if (free_slot()) {
                    row.constraints.push_back("the free positions inside the limit are farther from the other pads");
                } else {
                    for (std::size_t j = 0; j < active.size(); ++j) active[j] = static_cast<std::uint8_t>(!cp.movable[j]);
                    active[static_cast<std::size_t>(cp.orig_to_canon[static_cast<std::size_t>(term.ic)])] = std::uint8_t{1};
                    if (free_slot()) {
                        row.constraints.push_back("other movable parts use the space inside the limit");
                    } else {
                        work.rules.reset();
                        row.constraints.push_back(board.rules && free_slot()
                                                      ? "a gap rule of the board keeps the part outside the limit"
                                                      : "no legal position is inside the limit");
                    }
                }
            }
        }
        rep.parts.push_back(std::move(row));
    }
    return rep;
}

namespace {

// Deterministic board-level global-fiducial corner/diagonal placement (Plan Item 1107).
// Strictly excludes IC-local fiducials (pad_prop_fiducial_loc) and locked/anchored parts.
void seed_global_fiducials(PlacerBoard& board, const FloorplanSpec& floorplan,
                           const PlacerOptions& options, const CanonicalProblem& cp,
                           std::vector<std::size_t>& pinned_orig_indices,
                           std::vector<FiducialPlacementDecision>& decisions) {
    pinned_orig_indices.clear();
    decisions.clear();
    if (!board.has_valid_outline()) return;

    const int n = static_cast<int>(board.parts.size());
    std::vector<int> front_mov;
    std::vector<int> back_mov;

    for (int ci = 0; ci < n; ++ci) {
        const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        const PlacerPart& part = board.parts[orig_i];
        const std::string& label = cp.ids.parts[orig_i].display;

        if (is_local_fiducial_part(part)) {
            decisions.push_back({label, part.side, "local", "excluded_local", "", part.pos_um, 0.0});
            continue;
        }
        if (!is_global_fiducial_part(part)) continue;

        if (part.locked) {
            decisions.push_back({label, part.side, "global", "skipped_locked", "", part.pos_um, 0.0});
            continue;
        }
        if (options.mode == PlacerMode::Off || options.fiducials_mode == FiducialPlacementMode::Stay) {
            decisions.push_back({label, part.side, "global", "stay", "", part.pos_um, 0.0});
            continue;
        }
        if (!cp.movable[static_cast<std::size_t>(ci)]) {
            decisions.push_back({label, part.side, "global", "stay", "", part.pos_um, 0.0});
            continue;
        }
        if (part.side == PlacerSide::Back) back_mov.push_back(ci);
        else front_mov.push_back(ci);
    }

    if (front_mov.empty() && back_mov.empty()) return;

    // Build obstacle mask of all fixed / non-movable parts (plus already-pinned fiducials).
    std::vector<std::uint8_t> base_active(static_cast<std::size_t>(n), std::uint8_t{0});
    PlacementGrid base_grid(cp);
    for (int ci = 0; ci < n; ++ci) {
        if (!cp.movable[static_cast<std::size_t>(ci)]) {
            base_active[static_cast<std::size_t>(ci)] = std::uint8_t{1};
            const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
            base_grid.update(ci, collision_bounds(board.parts[orig_i]));
        }
    }

    const Box ob = cp.outline_bbox;
    const double W = ob.x1 - ob.x0;
    const double H = ob.y1 - ob.y0;
    const double grid = (options.placement_grid_um > kCoordEps) ? options.placement_grid_um : 250.0;

    auto fiducial_pose_legal = [&](int ci, const std::vector<std::uint8_t>& active_mask,
                                   PlacementGrid& grid_idx) -> bool {
        if (!is_part_pose_legal(board, floorplan, options, cp, ci, active_mask, &grid_idx)) {
            return false;
        }
        const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        const PlacerPart& part = board.parts[orig_i];
        const double cu_edge = std::max({options.copper_to_edge_um, options.outline_margin_um,
                                         placer_edge_rule_um(board, part)});
        for (const auto& pin : part.pins) {
            const Vec2 wp = placer_part_pin_world(part, pin);
            const double pad_r = pin.pad_radius_um + cu_edge;
            if (!pad_inside_polygon(wp, pad_r, board.outline_um)) return false;
            for (const auto& cut : board.cutouts_um) {
                if (pad_hits_polygon(wp, pad_r, cut)) return false;
            }
        }
        return true;
    };

    struct CornerSite {
        bool found = false;
        Vec2 pos{0.0, 0.0};
        double angle = 0.0;
        double shift_um = std::numeric_limits<double>::infinity();
        double edge_dist_um = 0.0;
    };

    auto find_corner_site = [&](int ci, Vec2 target, const std::vector<std::uint8_t>& active_mask,
                                PlacementGrid& grid_idx) -> CornerSite {
        const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
        PlacerPart& part = board.parts[orig_i];
        const PoseGuard guard(part);
        const auto rots = effective_allowed_rotations(part);
        part.angle_deg = static_cast<double>(rots.front());

        CornerSite best;
        auto consider = [&](Vec2 p) {
            if (p.x < ob.x0 - kCoordEps || p.x > ob.x1 + kCoordEps ||
                p.y < ob.y0 - kCoordEps || p.y > ob.y1 + kCoordEps) {
                return;
            }
            part.pos_um = p;
            if (!fiducial_pose_legal(ci, active_mask, grid_idx)) return;
            const double shift = norm(p - target);
            const double ed = dist_point_polyline_closed(p, board.outline_um);
            if (!best.found || shift + 1e-6 < best.shift_um ||
                (std::abs(shift - best.shift_um) <= 1e-6 &&
                 std::tuple(p.y, p.x) < std::tuple(best.pos.y, best.pos.x))) {
                best.found = true;
                best.pos = p;
                best.angle = part.angle_deg;
                best.shift_um = shift;
                best.edge_dist_um = ed;
            }
        };

        const Vec2 snapped{snap_to_grid(target.x, grid), snap_to_grid(target.y, grid)};
        consider(snapped);
        consider(target);
        if (best.found) return best;

        const double max_rad = 0.48 * std::max(W, H);
        const int fine_rings = std::min(32, std::max(8, static_cast<int>(std::ceil(max_rad / grid))));
        bool stop_after_next = false;
        for (int ring = 1; ring <= fine_rings; ++ring) {
            const double d = static_cast<double>(ring) * grid;
            if (d > max_rad + grid) break;
            for (int i = -ring; i <= ring; ++i) {
                const double off = static_cast<double>(i) * grid;
                consider({snapped.x + off, snapped.y - d});
                consider({snapped.x + off, snapped.y + d});
            }
            for (int j = -ring + 1; j <= ring - 1; ++j) {
                const double off = static_cast<double>(j) * grid;
                consider({snapped.x - d, snapped.y + off});
                consider({snapped.x + d, snapped.y + off});
            }
            if (stop_after_next) break;
            if (best.found) stop_after_next = true;
        }
        if (best.found) return best;

        // Coarse fallback scan across the full board bounding box for highly constrained/concave boards.
        const double coarse = std::max(grid * 2.0, std::max(W, H) / 48.0);
        const int nx = std::max(1, static_cast<int>(std::ceil(W / coarse)));
        const int ny = std::max(1, static_cast<int>(std::ceil(H / coarse)));
        for (int iy = 0; iy <= ny; ++iy) {
            const double y = ob.y0 + static_cast<double>(iy) * coarse;
            for (int ix = 0; ix <= nx; ++ix) {
                const double x = ob.x0 + static_cast<double>(ix) * coarse;
                consider({x, y});
            }
        }
        return best;
    };

    struct CornerTarget {
        const char* name;
        Vec2 pos;
    };

    auto make_corners_for = [&](const std::vector<int>& side_fids) -> std::array<CornerTarget, 4> {
        double max_hw = 500.0;
        double max_hh = 500.0;
        double max_edge = std::max(options.outline_margin_um, options.copper_to_edge_um);
        for (int ci : side_fids) {
            const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
            const PlacerPart& p = board.parts[orig_i];
            PlacerPart tmp = p;
            tmp.pos_um = {0.0, 0.0};
            tmp.angle_deg = static_cast<double>(effective_allowed_rotations(p).front());
            const Box cw = placer_part_courtyard_world(tmp);
            max_hw = std::max(max_hw, std::max(-cw.x0, cw.x1));
            max_hh = std::max(max_hh, std::max(-cw.y0, cw.y1));
            max_edge = std::max(max_edge, placer_edge_rule_um(board, p));
            for (const auto& pin : p.pins) {
                max_hw = std::max(max_hw, std::abs(pin.local_pos_um.x) + pin.pad_radius_um);
                max_hh = std::max(max_hh, std::abs(pin.local_pos_um.y) + pin.pad_radius_um);
            }
        }
        const double req_inset = std::max(0.0, options.fiducial_rail_inset_um);
        const double min_ix = max_hw + max_edge;
        const double min_iy = max_hh + max_edge;
        const double ix = std::clamp(std::max(req_inset, min_ix), min_ix, std::max(min_ix, 0.35 * W));
        const double iy = std::clamp(std::max(req_inset, min_iy), min_iy, std::max(min_iy, 0.35 * H));
        return {{
            {"bottom_left",  {ob.x0 + ix, ob.y0 + iy}},
            {"top_right",    {ob.x1 - ix, ob.y1 - iy}},
            {"top_left",     {ob.x0 + ix, ob.y1 - iy}},
            {"bottom_right", {ob.x1 - ix, ob.y0 + iy}},
        }};
    };

    auto place_side = [&](const std::vector<int>& side_fids) {
        if (side_fids.empty()) return;
        const auto corners = make_corners_for(side_fids);
        const std::size_t k = side_fids.size();

        struct PlanTrial {
            bool valid = false;
            std::vector<CornerSite> sites;
            std::vector<std::string> corner_names;
            double total_shift = std::numeric_limits<double>::infinity();
            double metric = -1.0;  // diagonal length (k==2) or triangle area (k==3)
        };

        auto evaluate_sequence = [&](const std::vector<std::pair<std::string, Vec2>>& seq) -> PlanTrial {
            PlanTrial tr;
            tr.sites.resize(k);
            tr.corner_names.resize(k);
            std::vector<std::uint8_t> act = base_active;
            PlacementGrid g = base_grid;
            std::vector<std::pair<std::size_t, PlacerPart>> saved;
            saved.reserve(k);
            double shift_sum = 0.0;
            bool all_ok = true;
            for (std::size_t i = 0; i < k; ++i) {
                const int ci = side_fids[i];
                const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
                saved.emplace_back(orig_i, board.parts[orig_i]);
                CornerSite site = find_corner_site(ci, seq[i].second, act, g);
                if (!site.found) {
                    all_ok = false;
                    break;
                }
                board.parts[orig_i].pos_um = site.pos;
                board.parts[orig_i].angle_deg = site.angle;
                act[static_cast<std::size_t>(ci)] = std::uint8_t{1};
                g.update(ci, collision_bounds(board.parts[orig_i]));
                tr.sites[i] = site;
                tr.corner_names[i] = seq[i].first;
                shift_sum += site.shift_um;
            }
            for (const auto& [oi, orig_part] : saved) {
                board.parts[oi] = orig_part;
            }
            if (!all_ok) return tr;
            tr.valid = true;
            tr.total_shift = shift_sum;
            if (k == 2) {
                tr.metric = norm(tr.sites[1].pos - tr.sites[0].pos);
            } else if (k == 3) {
                tr.metric = 0.5 * std::abs(cross(tr.sites[1].pos - tr.sites[0].pos,
                                                 tr.sites[2].pos - tr.sites[0].pos));
                if (tr.metric <= 1e5) tr.valid = false;  // reject collinear triples (< 0.1 mm^2)
            } else {
                tr.metric = 0.0;
            }
            return tr;
        };

        PlanTrial best_trial;
        auto consider_trial = [&](PlanTrial&& cand) {
            if (!cand.valid) return;
            if (!best_trial.valid) {
                best_trial = std::move(cand);
                return;
            }
            // Prefer minimal shift from ideal corners (within 500 um), then larger diagonal/area.
            if (cand.total_shift + 500.0 < best_trial.total_shift) {
                best_trial = std::move(cand);
            } else if (std::abs(cand.total_shift - best_trial.total_shift) <= 500.0 &&
                       cand.metric > best_trial.metric + 1e-3) {
                best_trial = std::move(cand);
            }
        };

        if (k == 1) {
            for (int c = 0; c < 4; ++c) {
                consider_trial(evaluate_sequence({{corners[static_cast<std::size_t>(c)].name,
                                                   corners[static_cast<std::size_t>(c)].pos}}));
            }
        } else if (k == 2) {
            // Opposite board diagonals: (BL, TR) and (TL, BR).
            const std::array<std::array<int, 2>, 2> diags = {{{0, 1}, {2, 3}}};
            for (const auto& d : diags) {
                consider_trial(evaluate_sequence({
                    {corners[static_cast<std::size_t>(d[0])].name, corners[static_cast<std::size_t>(d[0])].pos},
                    {corners[static_cast<std::size_t>(d[1])].name, corners[static_cast<std::size_t>(d[1])].pos},
                }));
            }
        } else if (k == 3) {
            // 3 non-collinear corners (asymmetric L-triples, breaking 180-deg symmetry).
            const std::array<std::array<int, 3>, 4> triples = {{
                {0, 1, 2}, {0, 1, 3}, {0, 2, 3}, {1, 2, 3},
            }};
            for (const auto& t : triples) {
                consider_trial(evaluate_sequence({
                    {corners[static_cast<std::size_t>(t[0])].name, corners[static_cast<std::size_t>(t[0])].pos},
                    {corners[static_cast<std::size_t>(t[1])].name, corners[static_cast<std::size_t>(t[1])].pos},
                    {corners[static_cast<std::size_t>(t[2])].name, corners[static_cast<std::size_t>(t[2])].pos},
                }));
            }
        } else {
            const double cx = 0.5 * (ob.x0 + ob.x1);
            const double cy = 0.5 * (ob.y0 + ob.y1);
            const std::array<CornerTarget, 4> mids = {{
                {"bottom_mid", {cx, corners[0].pos.y}},
                {"top_mid",    {cx, corners[1].pos.y}},
                {"left_mid",   {corners[0].pos.x, cy}},
                {"right_mid",  {corners[1].pos.x, cy}},
            }};
            std::vector<std::pair<std::string, Vec2>> seq;
            seq.reserve(k);
            for (std::size_t i = 0; i < k; ++i) {
                if (i < 4) seq.emplace_back(corners[i].name, corners[i].pos);
                else seq.emplace_back(mids[(i - 4) % 4].name, mids[(i - 4) % 4].pos);
            }
            consider_trial(evaluate_sequence(seq));
        }

        if (best_trial.valid) {
            for (std::size_t i = 0; i < k; ++i) {
                const int ci = side_fids[i];
                const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
                PlacerPart& part = board.parts[orig_i];
                part.pos_um = best_trial.sites[i].pos;
                part.angle_deg = best_trial.sites[i].angle;
                base_active[static_cast<std::size_t>(ci)] = std::uint8_t{1};
                base_grid.update(ci, collision_bounds(part));
                pinned_orig_indices.push_back(orig_i);
                decisions.push_back({cp.ids.parts[orig_i].display, part.side, "global", "placed_corner",
                                     best_trial.corner_names[i], part.pos_um,
                                     best_trial.sites[i].edge_dist_um});
            }
        } else {
            for (int ci : side_fids) {
                const auto orig_i = static_cast<std::size_t>(cp.canon_to_orig[static_cast<std::size_t>(ci)]);
                const PlacerPart& part = board.parts[orig_i];
                decisions.push_back({cp.ids.parts[orig_i].display, part.side, "global", "fallback_general",
                                     "", part.pos_um, 0.0});
            }
        }
    };

    place_side(front_mov);
    place_side(back_mov);
}

}  // namespace

PlacerResult place_board(const PlacerBoard& board, const FloorplanSpec& floorplan,
                         const PlacerOptions& options) {
    return place_board_with_refinement(board, floorplan, options, {});
}

PlacerResult place_board_with_refinement(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                         const PlacerOptions& options,
                                         const std::function<void(PlacerBoard&)>& refine) {
    PlacerResult res;
    res.board = board;
    res.report.mode = options.mode;
    res.report.seed = options.seed;
    auto& spacing = res.report.spacing;
    spacing.gap_um = options.courtyard_margin_um;
    spacing.gap_source = options.courtyard_margin_source;
    spacing.grid_um = options.placement_grid_um;
    spacing.grid_source = options.placement_grid_source;
    if (board.rules) spacing.board_rules = board.rules->rules();

    std::string err;
    const auto stop = [&](const std::string& reason) {
        res.ok = false;
        res.report.ok = false;
        res.report.error = reason;
        if (floorplan.layout.enabled) res.report.layout = LayoutPlacementReport{false, reason, floorplan.layout.matches, {}};
        return res;
    };
    if (!validate_placer_board(board, options, &err)) {
        return stop(err);
    }

    if (!floorplan.empty()) {
        res.report.feasibility = check_floorplan_feasibility(board, floorplan, options);
        for (const auto& d : res.report.feasibility.diagnostics) {
            if (d.code == "ambiguous_ref") {
                res.report.ambiguous_rules.push_back(d.detail);
            }
        }
        if (!res.report.feasibility.ok) {
            std::string fatal_detail;
            for (const auto& d : res.report.feasibility.diagnostics) {
                if (d.fatal) {
                    fatal_detail = d.detail;
                    break;
                }
            }
            return stop(!fatal_detail.empty()
                            ? fatal_detail
                            : (res.report.feasibility.diagnostics.empty()
                                   ? "floorplan feasibility check failed"
                                   : res.report.feasibility.diagnostics.front().detail));
        }
    }

    const CanonicalProblem cp = build_canonical_problem(board, floorplan, options);
    res.report.identity_notes = cp.ids.identity_notes;
    for (const auto& entry : cp.connectors) res.report.connectors.push_back(entry.second.report);
    res.report.initial_weighted_hpwl_um = compute_weighted_hpwl_canon(board, cp);
    res.report.initial_objective = evaluate_full_objective(board, floorplan, cp);

    int movable_cnt = 0;
    for (std::uint8_t m : cp.movable) {
        if (m) ++movable_cnt;
    }
    res.report.movable_parts = movable_cnt;

    // Plan item 1107: deterministically place unlocked board-level global fiducials at
    // board corners/diagonals BEFORE general placement, strictly excluding locked and IC-local marks.
    std::vector<std::size_t> pinned_fiducials;
    seed_global_fiducials(res.board, floorplan, options, cp, pinned_fiducials, res.report.fiducials);

    if (options.mode == PlacerMode::Off || movable_cnt == 0) {
        if (refine && options.mode != PlacerMode::Off) refine(res.board);
        res.report.bus_airline_crossings = crossing_report(placement_buses(res.board, cp));
        res.report.final_weighted_hpwl_um = res.report.initial_weighted_hpwl_um;
        res.report.final_objective = res.report.initial_objective;
        res.report.legality = verify_placement_legality(res.board, floorplan, options, &board);
        if (!floorplan.part_rules.empty()) res.report.floorplan_rules = check_placer_part_rules(res.board, floorplan);
        populate_block_and_keepaway_reports(res.board, floorplan, cp, res.report);
        if (floorplan.decoupling.enabled) {
            res.report.decoupling = evaluate_decoupling(res.board, floorplan, options, {}, &board);
        }
        if (floorplan.layout.enabled) res.report.layout = evaluate_layout(res.board, floorplan, options, {}, &board);
        res.report.placed_parts = movable_cnt;
        res.report.ok = (options.mode == PlacerMode::Off) ? true : res.report.legality.ok;
        res.ok = res.report.ok;
        return res;
    }

    // Temporarily pin corner-seeded global fiducials during Stages 1-3 so general placement
    // works cleanly around their courtyards without displacing them, then restore locked=false.
    struct FiducialPinGuard {
        PlacerBoard& b;
        const std::vector<std::size_t>& indices;
        bool active = true;
        void release() {
            if (!active) return;
            for (std::size_t oi : indices) b.parts[oi].locked = false;
            active = false;
        }
        ~FiducialPinGuard() { release(); }
    };
    for (std::size_t oi : pinned_fiducials) res.board.parts[oi].locked = true;
    FiducialPinGuard fid_pin_guard{res.board, pinned_fiducials};

    // Stage 1: Global placement.
    int iters = 0;
    if (!run_global_placement(res.board, floorplan, options, &iters, &err)) {
        fid_pin_guard.release();
        return stop(err);
    }
    res.report.global_iters = iters;

    // Stage 2: Hard-constraint legalization (with staged input reference for unplaceable fallback).
    std::vector<std::string> unplaced;
    int reloc_cnt = 0;
    LegalizeDetails details;
    const bool all_legalized = legalize_placement_impl(
        res.board, floorplan, options, board, &unplaced, &reloc_cnt, &err, nullptr, &details);
    const std::vector<ResolvedChannelArray>& resolved_arrays = details.arrays;
    res.report.legalizer_pass = legalize_stage_name(details.stage);
    res.report.no_legal_position = details.no_position;
    res.report.connectors.clear();
    for (const auto& entry : details.connectors) res.report.connectors.push_back(entry.second.report);
    res.report.unplaced_parts = unplaced;
    res.report.blockers_relocated = reloc_cnt;
    res.report.placed_parts = movable_cnt - static_cast<int>(unplaced.size());

    // Stage 3: Post-legalization refinement (only when all parts legalized cleanly).
    if (all_legalized) {
        // The parts of a layout stay at their positions, but not if the legalizer released them.
        FloorplanSpec released;
        if (details.layout_released) {
            released = floorplan;
            released.layout = {};
        }
        PlacerRefineStats rstats = refine_placement_impl(
            res.board, details.layout_released ? released : floorplan, options, &board,
            resolved_arrays.empty() ? nullptr : &resolved_arrays, &details.connectors);
        res.report.refine_passes = rstats.passes;
        res.report.rotations_improved = rstats.rotations_improved;
        res.report.nudges_improved = rstats.nudges_improved;
        res.report.swaps_improved = rstats.swaps_improved;
        res.report.bus_airline_crossings = std::move(rstats.bus_airline_crossings);
        res.report.bus_swap_eco = std::move(rstats.bus_swap_eco);
    }
    fid_pin_guard.release();
    if (all_legalized && refine) refine(res.board);
    if (all_legalized && !options.bus_swap_pairs && res.report.bus_airline_crossings.empty())
        res.report.bus_airline_crossings = crossing_report(placement_buses(res.board, cp));

    // Compute final metrics, displacement, legality, and block diagnostics.
    res.report.final_weighted_hpwl_um = compute_weighted_hpwl_canon(res.board, cp);
    res.report.final_objective = evaluate_full_objective(
        res.board, floorplan, cp, resolved_arrays.empty() ? nullptr : &resolved_arrays);
    if (!resolved_arrays.empty()) {
        res.report.channel_arrays = evaluate_channel_array_reports(res.board, resolved_arrays);
    }
    if (res.report.initial_weighted_hpwl_um > kCoordEps) {
        res.report.hpwl_reduction_pct =
            100.0 * (res.report.initial_weighted_hpwl_um - res.report.final_weighted_hpwl_um) /
            res.report.initial_weighted_hpwl_um;
    }

    double tot_disp = 0.0;
    double max_disp = 0.0;
    for (int ci = 0; ci < static_cast<int>(board.parts.size()); ++ci) {
        if (!cp.movable[static_cast<std::size_t>(ci)]) continue;
        const int orig_i = cp.canon_to_orig[static_cast<std::size_t>(ci)];
        const double d = norm(res.board.parts[static_cast<std::size_t>(orig_i)].pos_um -
                              board.parts[static_cast<std::size_t>(orig_i)].pos_um);
        tot_disp += d;
        max_disp = std::max(max_disp, d);
    }
    res.report.total_displacement_um = tot_disp;
    res.report.max_displacement_um = max_disp;

    res.report.legality = verify_placement_legality(res.board, floorplan, options, &board);
    // A soft rule must not cost a part its position or cause a hard violation.
    // Start again from the input because the rules also change global placement.
    if ((!all_legalized || !res.report.legality.ok) &&
        std::any_of(floorplan.decoupling.rules.begin(), floorplan.decoupling.rules.end(),
                    [](const auto& rule) { return !rule.pin_class.empty(); })) {
        FloorplanSpec plain = floorplan;
        std::erase_if(plain.decoupling.rules, [](const auto& rule) { return !rule.pin_class.empty(); });
        auto retry = place_board_with_refinement(board, plain, options, refine);
        if (retry.report.placed_parts >= res.report.placed_parts) {
            retry.report.decoupling = evaluate_decoupling(retry.board, floorplan, options,
                                                          retry.report.unplaced_parts, &board);
            retry.report.decoupling->released = true;
            for (auto& row : retry.report.decoupling->critical_parts) {
                if (!row.met) row.reason = "The placement with pin rules failed a hard constraint.";
            }
            return retry;
        }
    }
    if (!floorplan.part_rules.empty()) res.report.floorplan_rules = check_placer_part_rules(res.board, floorplan);
    populate_block_and_keepaway_reports(res.board, floorplan, cp, res.report);
    if (floorplan.decoupling.enabled) {
        res.report.decoupling = evaluate_decoupling(res.board, floorplan, options, unplaced, &board);
        res.report.decoupling->released = details.decoupling_released;
    }
    if (floorplan.layout.enabled) {
        res.report.layout = evaluate_layout(res.board, floorplan, options, unplaced, &board);
        res.report.layout->released = details.layout_released;
    }

    res.report.ok = all_legalized && res.report.legality.ok;
    if (!all_legalized && res.report.error.empty()) {
        res.report.error = "unable to legally place " + std::to_string(unplaced.size()) +
                           " part(s): ";
        for (std::size_t i = 0; i < unplaced.size(); ++i) {
            res.report.error += (i ? ", " : "") + unplaced[i];
        }
    }
    res.ok = res.report.ok;
    return res;
}

PlacerResult place_board_with_scorer(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                     const PlacerOptions& options,
                                     const PlacerRouteScorer& scorer) {
    const int k_seeds = std::max(1, options.num_seeds);
    if (k_seeds == 1 && !scorer) {
        return place_board(board, floorplan, options);
    }

    std::vector<PlacerCandidateSummary> summaries;
    summaries.reserve(static_cast<std::size_t>(k_seeds));

    PlacerResult best_result;
    PlacerRouteScore best_score;
    bool have_best = false;

    int best_routed_idx = -1;
    int best_proxy_idx = -1;
    double best_proxy_obj = std::numeric_limits<double>::infinity();

    for (int k = 0; k < k_seeds; ++k) {
        PlacerOptions opt_k = options;
        opt_k.num_seeds = 1;
        opt_k.seed = options.seed + static_cast<std::uint64_t>(k);

        PlacerResult cand = place_board(board, floorplan, opt_k);
        // If input or floorplan itself failed validation/feasibility, stop immediately.
        if (!cand.ok && cand.report.movable_parts == 0 && !cand.report.error.empty()) {
            return cand;
        }

        PlacerRouteScore sc;
        if (scorer) {
            sc = scorer(cand.board, opt_k.seed);
            // Enforce hard legality gate: an illegal placement cannot masquerade as legal.
            sc.legal = sc.legal && cand.report.legality.ok && cand.report.unplaced_parts.empty();
            sc.smooth_objective = cand.report.final_objective;
        } else {
            sc.legal = cand.report.legality.ok && cand.report.unplaced_parts.empty();
            sc.new_drc_violations = 0;
            sc.routed_connections = 0;
            sc.total_connections = 0;
            sc.vias = 0;
            sc.wirelength_um = cand.report.final_weighted_hpwl_um;
            sc.smooth_objective = cand.report.final_objective;
        }

        PlacerCandidateSummary sum;
        sum.seed = opt_k.seed;
        sum.legal = sc.legal;
        sum.weighted_hpwl_um = cand.report.final_weighted_hpwl_um;
        sum.smooth_objective = cand.report.final_objective;
        sum.route_score = sc;
        summaries.push_back(sum);

        if (sc.legal && cand.report.final_objective + 1e-6 < best_proxy_obj) {
            best_proxy_obj = cand.report.final_objective;
            best_proxy_idx = k;
        }
        if (!have_best || placer_route_score_better(sc, best_score)) {
            have_best = true;
            best_score = sc;
            best_routed_idx = k;
            best_result = std::move(cand);
        }
    }

    best_result.report.candidates = std::move(summaries);
    best_result.report.proxy_disagreed_with_routed =
        (best_proxy_idx >= 0 && best_routed_idx >= 0 && best_proxy_idx != best_routed_idx);
    return best_result;
}

// --- Deterministic locale-independent JSON report ---

std::string connector_placements_json(const std::vector<ConnectorPlacement>& decisions) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "[";
    for (std::size_t i = 0; i < decisions.size(); ++i) {
        const auto& c = decisions[i];
        if (i) os << ",";
        os << "{\"ref\":" << json_escape(c.ref) << ",\"edge\":" << json_escape(c.edge)
           << ",\"reason\":" << json_escape(c.reason)
           << ",\"rotation_reason\":" << json_escape(c.rotation_reason) << ",\"angle_deg\":";
        write_json_double(os, c.angle_deg);
        os << ",\"gap_um\":";
        write_json_double(os, c.gap_um);
        os << "}";
    }
    os << "]";
    return os.str();
}

std::string PlacerSpacingReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\"gap_um\": ";
    write_json_double(os, gap_um);
    os << ", \"gap_source\": " << json_escape(gap_source) << ", \"grid_um\": ";
    write_json_double(os, grid_um);
    os << ", \"grid_source\": " << json_escape(grid_source) << ", \"board_rules\": [";
    for (std::size_t i = 0; i < board_rules.size(); ++i) {
        const auto& rule = board_rules[i];
        os << (i ? ", " : "") << "{\"name\": " << json_escape(rule.name)
           << ", \"condition\": " << json_escape(rule.condition);
        if (rule.courtyard_um) {
            os << ", \"courtyard_clearance_um\": ";
            write_json_double(os, *rule.courtyard_um);
        }
        if (rule.physical_um) {
            os << ", \"physical_clearance_um\": ";
            write_json_double(os, *rule.physical_um);
        }
        os << "}";
    }
    os << "], \"board_rule_findings\": [";
    for (std::size_t i = 0; i < board_rule_findings.size(); ++i) {
        os << (i ? ", " : "") << json_escape(board_rule_findings[i]);
    }
    os << "]";
    if (!region_settings.empty()) {
        // Do not round a small positive option to zero (off).
        os << std::defaultfloat << std::setprecision(std::numeric_limits<double>::max_digits10);
        os << ", \"region_settings\":{";
        for (std::size_t i = 0; i < region_settings.size(); ++i) {
            const auto& s = region_settings[i];
            os << (i ? "," : "") << json_escape(s.name) << ":{\"mm\":" << s.mm
               << ",\"source\":" << json_escape(s.source) << "}";
        }
        os << "}, \"region_pairs\":[";
        for (std::size_t i = 0; i < region_pairs.size(); ++i) {
            const auto& p = region_pairs[i];
            os << (i ? "," : "") << "{\"region_a\":" << json_escape(p.region_a)
               << ",\"region_b\":" << json_escape(p.region_b)
               << ",\"setting\":" << (p.setting.empty() ? "null" : json_escape(p.setting))
               << ",\"source\":" << json_escape(p.source) << ",\"minimum_mm\":" << p.minimum_mm
               << ",\"actual_mm\":";
            if (p.actual_mm) os << *p.actual_mm;
            else os << "null";
            os << ",\"applied\":" << (p.applied ? "true" : "false") << "}";
        }
        os << "]";
    }
    os << "}";
    return os.str();
}

const char* floorplan_rule_state_name(FloorplanRuleState state) {
    switch (state) {
        case FloorplanRuleState::Met: return "met";
        case FloorplanRuleState::NotMet: return "not_met";
        case FloorplanRuleState::NotChecked: break;
    }
    return "not_checked";
}

int FloorplanRuleReport::count(FloorplanRuleState state) const {
    return static_cast<int>(std::count_if(rules.begin(), rules.end(),
                                          [&](const auto& r) { return r.state == state; }));
}

int FloorplanRuleReport::count_hard(FloorplanRuleState state) const {
    return static_cast<int>(std::count_if(rules.begin(), rules.end(),
                                          [&](const auto& r) { return r.hard && r.state == state; }));
}

std::string FloorplanRuleReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    // Six decimals: a 1 nm position step stays visible in a value in mm.
    os << std::fixed << std::setprecision(6);
    const auto number = [&](const std::optional<double>& v) {
        if (v && std::isfinite(*v)) os << *v;
        else os << "null";
    };
    os << "{\"ok\": " << (ok() ? "true" : "false") << ", \"met\": " << count(FloorplanRuleState::Met)
       << ", \"not_met\": " << count(FloorplanRuleState::NotMet)
       << ", \"not_checked\": " << count(FloorplanRuleState::NotChecked)
       << ", \"hard_not_met\": " << count_hard(FloorplanRuleState::NotMet)
       << ", \"hard_not_checked\": " << count_hard(FloorplanRuleState::NotChecked) << ", \"rules\": [";
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const auto& r = rules[i];
        os << (i ? ",\n    " : "\n    ") << "{\"rule\": " << json_escape(r.rule)
           << ", \"check\": " << json_escape(r.check) << ", \"subject\": " << json_escape(r.subject)
           << ", \"hard\": " << (r.hard ? "true" : "false")
           << ", \"state\": " << json_escape(floorplan_rule_state_name(r.state)) << ", \"measured\": ";
        number(r.measured);
        os << ", \"limit\": ";
        number(r.limit);
        os << ", \"comparison\": " << json_escape(r.comparison) << ", \"unit\": " << json_escape(r.unit)
           << ", \"parts\": [";
        for (std::size_t k = 0; k < r.parts.size(); ++k) os << (k ? ", " : "") << json_escape(r.parts[k]);
        os << "], \"reason\": " << json_escape(r.reason) << "}";
    }
    os << "]}";
    return os.str();
}

std::string DecouplingReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    const auto pin_json = [&](const std::string& ic, const std::string& pin, const std::string& net) {
        os << "\"ic\":" << json_escape(ic) << ",\"pin\":" << json_escape(pin) << ",\"net\":" << json_escape(net);
    };
    os << "{\"released\":" << (released ? "true" : "false") << ",\"capacitors\":[";
    for (std::size_t i = 0; i < capacitors.size(); ++i) {
        const DecouplingPlacement& c = capacitors[i];
        os << (i ? "," : "") << "{\"ref\":" << json_escape(c.rule.cap_ref) << ",";
        pin_json(c.rule.ic_ref, c.rule.pin, c.rule.supply_net);
        os << ",\"group\":\"" << (c.rule.bulk ? "bulk" : "small") << "\",\"source\":" << json_escape(c.rule.source)
           << ",\"rank\":" << c.rule.rank << ",\"distance_mm\":";
        write_json_double(os, c.distance_um / 1000.0);
        os << ",\"ground_distance_mm\":";
        if (c.ground_distance_um) write_json_double(os, *c.ground_distance_um / 1000.0);
        else os << "null";
        os << ",\"limit_mm\":";
        write_json_double(os, c.rule.limit_um / 1000.0);
        os << ",\"met\":" << (c.met ? "true" : "false") << ",\"reason\":" << json_escape(c.reason) << "}";
    }
    if (!critical_parts.empty()) {
        os << "],\"critical_parts\":[";
        for (std::size_t i = 0; i < critical_parts.size(); ++i) {
            const auto& row = critical_parts[i];
            const auto& rule = row.rule;
            os << (i ? "," : "") << "{\"ref\":" << json_escape(rule.cap_ref)
               << ",\"part_pin\":" << json_escape(rule.part_pin) << ",\"class\":" << json_escape(rule.pin_class)
               << ",\"target\":" << json_escape(rule.ic_ref) << ",\"pin\":" << json_escape(rule.pin)
               << ",\"net\":" << json_escape(rule.supply_net) << ",\"source\":" << json_escape(rule.source)
               << ",\"limit_source\":" << json_escape(rule.limit_source) << ",\"limit_mm\":";
            write_json_double(os, rule.limit_um / 1000.0);
            os << ",\"distance_mm\":";
            write_json_double(os, row.distance_um / 1000.0);
            os << ",\"ground_distance_mm\":";
            if (row.ground_distance_um) write_json_double(os, *row.ground_distance_um / 1000.0);
            else os << "null";
            os << ",\"met\":" << (row.met ? "true" : "false") << ",\"reason\":" << json_escape(row.reason) << "}";
        }
    }
    os << "],\"skipped\":[";
    for (std::size_t i = 0; i < skipped.size(); ++i) {
        os << (i ? "," : "") << "{\"ref\":" << json_escape(skipped[i].cap_ref)
           << ",\"reason\":" << json_escape(skipped[i].reason) << "}";
    }
    os << "],\"pins_without_capacitor\":[";
    for (std::size_t i = 0; i < pins_without_capacitor.size(); ++i) {
        const DecouplingPin& p = pins_without_capacitor[i];
        os << (i ? "," : "") << "{";
        pin_json(p.ic_ref, p.pin, p.net);
        os << "}";
    }
    os << "]}";
    return os.str();
}

std::string PlacementRuleAreaReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    auto write_str_arr = [&](const std::vector<std::string>& vals) {
        os << "[";
        for (std::size_t i = 0; i < vals.size(); ++i) {
            if (i > 0) os << ", ";
            os << json_escape(vals[i]);
        }
        os << "]";
    };
    os << "{\"mode\": " << json_escape(rule_areas_mode_name(mode)) << ", \"areas\": [";
    for (std::size_t i = 0; i < areas.size(); ++i) {
        const auto& a = areas[i];
        if (i > 0) os << ", ";
        os << "{\"name\": " << json_escape(a.name)
           << ", \"uuid\": " << json_escape(a.uuid)
           << ", \"source_type\": " << json_escape(a.source_type)
           << ", \"source\": " << json_escape(a.source)
           << ", \"side\": " << json_escape(a.side)
           << ", \"mode\": " << json_escape(a.mode)
           << ", \"block_name\": " << json_escape(a.block_name)
           << ", \"overridden_by_floorplan\": " << (a.overridden_by_floorplan ? "true" : "false")
           << ", \"overridden_parts\": ";
        write_str_arr(a.overridden_parts);
        os << ", \"area_mm2\": ";
        write_json_double(os, a.area_mm2);
        os << ", \"required_area_mm2\": ";
        write_json_double(os, a.required_area_mm2);
        os << ", \"matched_parts\": ";
        write_str_arr(a.matched_parts);
        os << ", \"outside_parts\": ";
        write_str_arr(a.outside_parts);
        os << "}";
    }
    os << "], \"notes\": [";
    for (std::size_t i = 0; i < notes.size(); ++i) {
        const auto& n = notes[i];
        if (i > 0) os << ", ";
        os << "{\"type\": " << json_escape(n.type)
           << ", \"area\": " << json_escape(n.area)
           << ", \"source_type\": " << json_escape(n.source_type)
           << ", \"source\": " << json_escape(n.source)
           << ", \"detail\": " << json_escape(n.detail) << "}";
    }
    os << "]}";
    return os.str();
}

std::string PlacerReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());

    os << "{\n";
    os << "  \"schema_version\": " << schema_version << ",\n";
    os << "  \"ok\": " << (ok ? "true" : "false") << ",\n";
    os << "  \"mode\": " << json_escape(placer_mode_name(mode)) << ",\n";
    os << "  \"seed\": " << seed << ",\n";
    os << "  \"error\": " << json_escape(error) << ",\n";
    os << "  \"movable_parts\": " << movable_parts << ",\n";
    os << "  \"placed_parts\": " << placed_parts << ",\n";
    os << "  \"connectors\": " << connector_placements_json(connectors) << ",\n";
    if (!fiducials.empty()) {
        os << "  \"fiducials\": [";
        for (std::size_t i = 0; i < fiducials.size(); ++i) {
            const auto& f = fiducials[i];
            if (i > 0) os << ", ";
            os << "{\"ref\": " << json_escape(f.ref)
               << ", \"side\": " << json_escape(placer_side_name(f.side))
               << ", \"role\": " << json_escape(f.role)
               << ", \"action\": " << json_escape(f.action)
               << ", \"corner\": " << json_escape(f.corner)
               << ", \"x_um\": ";
            write_json_double(os, f.pos_um.x);
            os << ", \"y_um\": ";
            write_json_double(os, f.pos_um.y);
            os << ", \"inset_um\": ";
            write_json_double(os, f.inset_um);
            os << "}";
        }
        os << "],\n";
    }
    if (decoupling) os << "  \"decoupling\": " << decoupling->to_json() << ",\n";
    if (layout) os << "  \"datasheet_layout\": " << layout->to_json() << ",\n";
    if (designators) os << "  \"designators\": " << designators->to_json() << ",\n";
    os << "  \"unplaced_parts\": [";
    for (std::size_t i = 0; i < unplaced_parts.size(); ++i) {
        if (i > 0) os << ", ";
        os << json_escape(unplaced_parts[i]);
    }
    os << "],\n";
    os << "  \"no_legal_position\": [";
    for (std::size_t i = 0; i < no_legal_position.size(); ++i) {
        if (i > 0) os << ", ";
        os << "{\"ref\": " << json_escape(no_legal_position[i].ref)
           << ", \"reason\": " << json_escape(no_legal_position[i].reason) << "}";
    }
    os << "],\n";
    os << "  \"legalizer_pass\": " << json_escape(legalizer_pass) << ",\n";
    os << "  \"spacing\": " << spacing.to_json() << ",\n";

    os << "  \"initial_weighted_hpwl_um\": ";
    write_json_double(os, initial_weighted_hpwl_um);
    os << ",\n";
    os << "  \"final_weighted_hpwl_um\": ";
    write_json_double(os, final_weighted_hpwl_um);
    os << ",\n";
    os << "  \"hpwl_reduction_pct\": ";
    write_json_double(os, hpwl_reduction_pct);
    os << ",\n";
    os << "  \"initial_objective\": ";
    write_json_double(os, initial_objective);
    os << ",\n";
    os << "  \"final_objective\": ";
    write_json_double(os, final_objective);
    os << ",\n";
    os << "  \"total_displacement_um\": ";
    write_json_double(os, total_displacement_um);
    os << ",\n";
    os << "  \"max_displacement_um\": ";
    write_json_double(os, max_displacement_um);
    os << ",\n";

    os << "  \"global_iters\": " << global_iters << ",\n";
    os << "  \"refine_passes\": " << refine_passes << ",\n";
    os << "  \"rotations_improved\": " << rotations_improved << ",\n";
    os << "  \"nudges_improved\": " << nudges_improved << ",\n";
    os << "  \"swaps_improved\": " << swaps_improved << ",\n";
    os << "  \"blockers_relocated\": " << blockers_relocated << ",\n";
    os << "  \"proxy_disagreed_with_routed\": "
       << (proxy_disagreed_with_routed ? "true" : "false") << ",\n";

    os << "  \"bus_airline_crossings\": [";
    for (std::size_t i = 0; i < bus_airline_crossings.size(); ++i) {
        const auto& row = bus_airline_crossings[i];
        if (i) os << ", ";
        os << "{\"name\": " << json_escape(row.name) << ", \"nets\": [";
        for (std::size_t j = 0; j < row.nets.size(); ++j) {
            if (j) os << ", ";
            os << json_escape(row.nets[j]);
        }
        os << "], \"before\": " << row.before << ", \"after\": " << row.after << "}";
    }
    os << "],\n";

    os << "  \"bus_swap_eco\": [";
    // ECO positions must round-trip exactly, including after repeated swaps.
    auto write_point = [&](Vec2 p) {
        os << std::defaultfloat << std::setprecision(std::numeric_limits<double>::max_digits10)
           << "[" << (std::isfinite(p.x) ? p.x : 0.0) << ", "
           << (std::isfinite(p.y) ? p.y : 0.0) << "]";
    };
    for (std::size_t i = 0; i < bus_swap_eco.size(); ++i) {
        const auto& swap = bus_swap_eco[i];
        if (i) os << ", ";
        os << "{\"ref_a\": " << json_escape(swap.ref_a)
           << ", \"ref_b\": " << json_escape(swap.ref_b) << ", \"from_a_um\": ";
        write_point(swap.from_a_um);
        os << ", \"to_a_um\": ";
        write_point(swap.from_b_um);
        os << ", \"from_b_um\": ";
        write_point(swap.from_b_um);
        os << ", \"to_b_um\": ";
        write_point(swap.from_a_um);
        os << ", \"crossings_before\": " << swap.crossings_before
           << ", \"crossings_after\": " << swap.crossings_after << "}";
    }
    os << "],\n";

    os << "  \"feasibility\": {\n";
    os << "    \"ok\": " << (feasibility.ok ? "true" : "false") << ",\n";
    os << "    \"diagnostics\": [";
    for (std::size_t i = 0; i < feasibility.diagnostics.size(); ++i) {
        const auto& d = feasibility.diagnostics[i];
        if (i > 0) os << ", ";
        os << "{\"code\": " << json_escape(d.code) << ", \"block\": " << json_escape(d.block_name)
           << ", \"fatal\": " << (d.fatal ? "true" : "false")
           << ", \"detail\": " << json_escape(d.detail) << "}";
    }
    os << "]\n  },\n";

    os << "  \"legality\": {\n";
    os << "    \"ok\": " << (legality.ok ? "true" : "false") << ",\n";
    os << "    \"out_of_bounds\": " << legality.out_of_bounds_count << ",\n";
    os << "    \"cutout_collision\": " << legality.cutout_collision_count << ",\n";
    os << "    \"keepout_collision\": " << legality.keepout_collision_count << ",\n";
    os << "    \"hard_fence_violation\": " << legality.hard_fence_violation_count << ",\n";
    os << "    \"courtyard_overlap\": " << legality.courtyard_overlap_count << ",\n";
    os << "    \"courtyard_gap\": " << legality.courtyard_gap_count << ",\n";
    os << "    \"courtyard_overlap_area_um2\": ";
    write_json_double(os, legality.courtyard_overlap_area_um2);
    os << ",\n";
    os << "    \"locked_part_moved\": " << legality.locked_part_moved_count << ",\n";
    os << "    \"clearance_violation\": " << legality.clearance_violation_count << ",\n";
    os << "    \"violations\": [";
    for (std::size_t i = 0; i < legality.violations.size(); ++i) {
        const auto& v = legality.violations[i];
        if (i > 0) os << ", ";
        os << "{\"kind\": " << json_escape(placer_violation_kind_name(v.kind))
           << ", \"part_a\": " << json_escape(v.part_a)
           << ", \"part_b\": " << json_escape(v.part_b)
           << ", \"detail\": " << json_escape(v.detail) << "}";
    }
    os << "]\n  },\n";

    os << "  \"blocks\": [";
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks[i];
        if (i > 0) os << ", ";
        os << "{\"name\": " << json_escape(b.name) << ", \"domain\": " << json_escape(b.domain)
           << ", \"member_count\": " << b.member_count << ", \"avg_radius_um\": ";
        write_json_double(os, b.avg_radius_um);
        os << ", \"max_radius_um\": ";
        write_json_double(os, b.max_radius_um);
        os << ", \"inside_target_ratio\": ";
        write_json_double(os, b.inside_target_ratio);
        os << ", \"hard_fence_satisfied\": " << (b.hard_fence_satisfied ? "true" : "false") << "}";
    }
    os << "],\n";

    os << "  \"keep_away\": [";
    for (std::size_t i = 0; i < keep_away.size(); ++i) {
        const auto& k = keep_away[i];
        if (i > 0) os << ", ";
        os << "{\"block_a\": " << json_escape(k.block_a)
           << ", \"block_b\": " << json_escape(k.block_b) << ", \"min_distance_um\": ";
        write_json_double(os, k.min_distance_um);
        os << ", \"actual_min_distance_um\": ";
        write_json_double(os, k.actual_min_distance_um);
        os << ", \"satisfied\": " << (k.satisfied ? "true" : "false") << "}";
    }
    os << "],\n";

    os << "  \"candidates\": [";
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& c = candidates[i];
        if (i > 0) os << ", ";
        os << "{\"seed\": " << c.seed << ", \"legal\": " << (c.legal ? "true" : "false")
           << ", \"weighted_hpwl_um\": ";
        write_json_double(os, c.weighted_hpwl_um);
        os << ", \"smooth_objective\": ";
        write_json_double(os, c.smooth_objective);
        os << ", \"new_drc_violations\": " << c.route_score.new_drc_violations
           << ", \"routed_connections\": " << c.route_score.routed_connections
           << ", \"total_connections\": " << c.route_score.total_connections
           << ", \"vias\": " << c.route_score.vias << ", \"wirelength_um\": ";
        write_json_double(os, c.route_score.wirelength_um);
        os << "}";
    }
    os << "],\n";

    os << "  \"channel_arrays\": [";
    for (std::size_t i = 0; i < channel_arrays.size(); ++i) {
        const auto& ca = channel_arrays[i];
        if (i > 0) os << ", ";
        os << "{\"name\": " << json_escape(ca.name)
           << ", \"mode\": " << json_escape(channel_array_mode_name(ca.mode))
           << ", \"layout\": " << json_escape(channel_array_layout_name(ca.layout))
           << ", \"discovered\": " << (ca.discovered ? "true" : "false")
           << ", \"channel_count\": " << ca.channel_count
           << ", \"roles_per_channel\": " << ca.roles_per_channel
           << ", \"columns\": " << ca.columns << ", \"rows\": " << ca.rows
           << ", \"pitch_x_um\": ";
        write_json_double(os, ca.pitch_x_um);
        os << ", \"pitch_y_um\": ";
        write_json_double(os, ca.pitch_y_um);
        os << ", \"origin_um\": [";
        write_json_double(os, ca.origin_um.x);
        os << ", ";
        write_json_double(os, ca.origin_um.y);
        os << "], \"collinear_y_ok\": " << (ca.collinear_y_ok ? "true" : "false")
           << ", \"uniform_rotation_ok\": " << (ca.uniform_rotation_ok ? "true" : "false")
           << ", \"fixed_offset_ok\": " << (ca.fixed_offset_ok ? "true" : "false")
           << ", \"pitch_exact_ok\": " << (ca.pitch_exact_ok ? "true" : "false")
           << ", \"max_slot_error_um\": ";
        write_json_double(os, ca.max_slot_error_um);
        os << ", \"ordered_refs\": [";
        for (std::size_t k = 0; k < ca.ordered_refs.size(); ++k) {
            if (k > 0) os << ", ";
            os << json_escape(ca.ordered_refs[k]);
        }
        os << "]}";
    }
    os << "]";
    if (channel_array_comparison) {
        os << ",\n  \"channel_array_comparison\": " << channel_array_comparison->to_json();
    }
    if (kicad_rules) os << ",\n  \"kicad_rules\": " << kicad_rules->to_json();
    if (input_signals) os << ",\n  \"input_pin_groups\": " << input_signals->to_json();
    if (rule_areas) os << ",\n  \"rule_areas\": " << rule_areas->to_json();
    if (!floorplan_rules.rules.empty()) os << ",\n  \"floorplan_rules\": " << floorplan_rules.to_json();
    if (!identity_notes.empty()) {
        os << ",\n  \"identity_notes\": [";
        for (std::size_t i = 0; i < identity_notes.size(); ++i) {
            if (i > 0) os << ", ";
            os << json_escape(identity_notes[i]);
        }
        os << "]";
    }
    if (!ambiguous_rules.empty()) {
        os << ",\n  \"ambiguous_rules\": [";
        for (std::size_t i = 0; i < ambiguous_rules.size(); ++i) {
            if (i > 0) os << ", ";
            os << json_escape(ambiguous_rules[i]);
        }
        os << "]";
    }
    os << "\n}\n";
    return os.str();
}

}  // namespace kr
