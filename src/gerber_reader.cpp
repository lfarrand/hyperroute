// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gerber_reader.hpp"
#include "aperture_check.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

#include "strict_json.hpp"

namespace kr {

void detail::GerberBoxIndex::build(std::size_t begin, std::size_t end) {
    Box bounds;
    for (auto i = begin; i < end; ++i) bounds.add(entries_[i].box);
    const auto node = nodes_.size();
    nodes_.push_back({bounds, begin, end, 0});
    if (end - begin <= 8) return;
    const bool x = bounds.x1 - bounds.x0 >= bounds.y1 - bounds.y0;
    const auto middle = begin + (end - begin) / 2;
    const auto center = [x](const Box& b) { return x ? b.x0 + b.x1 : b.y0 + b.y1; };
    std::nth_element(entries_.begin() + static_cast<std::ptrdiff_t>(begin),
                     entries_.begin() + static_cast<std::ptrdiff_t>(middle),
                     entries_.begin() + static_cast<std::ptrdiff_t>(end), [&](const Entry& a, const Entry& b) {
        const auto ca = center(a.box), cb = center(b.box);
        return ca == cb ? a.id < b.id : ca < cb;
    });
    build(begin, middle);
    nodes_[node].right = nodes_.size();
    build(middle, end);
}

std::vector<std::size_t> detail::GerberBoxIndex::query(const Box& box, double margin, std::size_t first,
                                                       std::size_t* tested) const {
    std::vector<std::size_t> hits;
    const auto overlaps = [&](const Box& b) {
        return b.x0 <= box.x1 + margin && box.x0 <= b.x1 + margin &&
               b.y0 <= box.y1 + margin && box.y0 <= b.y1 + margin;
    };
    auto visit = [&](auto& self, std::size_t i) -> void {
        const auto& node = nodes_[i];
        if (!overlaps(node.box)) return;
        if (node.right) {
            self(self, i + 1);
            self(self, node.right);
            return;
        }
        if (tested) *tested += node.end - node.begin;
        for (auto j = node.begin; j < node.end; ++j)
            if (entries_[j].id >= first && overlaps(entries_[j].box)) hits.push_back(entries_[j].id);
    };
    if (!nodes_.empty() && !box.empty()) visit(visit, 0);
    std::sort(hits.begin(), hits.end());
    return hits;
}

Shape GerberHole::shape() const {
    const double r = diameter_um * 0.5;
    if (is_slot && norm(end_um - start_um) > kZeroGap) return Shape::capsule(start_um, end_um, r);
    return Shape::circle(start_um, r);
}

Shape GerberCopperIsland::to_shape() const {
    Shape s = Shape::polygon(outer_um);
    for (const auto& h : holes_um) s.holes.push_back(Shape::polygon(h));
    return s;
}

std::vector<InputPad> GerberReadResult::reference_pads() const {
    std::vector<InputPad> pads;
    InputBudget budget;
    for (const auto& pad : board.pads) {
        budget.expand(1, 1 + board.layers.size());
        InputPad rec{pad.ref, pad.pin, {}, {}, pad.pos.x, pad.pos.y, {}};
        if (pad.net >= 0 && static_cast<std::size_t>(pad.net) < board.nets.size())
            rec.net = board.nets[static_cast<std::size_t>(pad.net)].name;
        for (std::size_t l = 0; l < board.layers.size(); ++l)
            if (pad.on_layer(static_cast<int>(l))) rec.layers.push_back(board.layers[l].name);
        pads.push_back(std::move(rec));
    }
    std::sort(pads.begin(), pads.end());
    return pads;
}

InputEligibility GerberReadResult::check(InputOperation operation) const {
    if (!board.input) return {};
    return eligibility(*board.input, operation);
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kArcSagittaUm = 0.2;
constexpr double kWeldEpsUm = 1e-4;
constexpr double kAreaEpsUm2 = 1e-5;

inline double snap_um(double v) {
    const double s = std::round(v * 1e6) * 1e-6;
    return s == 0.0 ? 0.0 : s;
}

inline Vec2 snap_vec(Vec2 p) { return {snap_um(p.x), snap_um(p.y)}; }

void check_coord_um(double v) {
    if (!std::isfinite(v) || std::fabs(v) > kMaxLengthUm)
        throw std::out_of_range("input.geometry: coordinate out of range");
}

void check_point_um(Vec2 p) {
    check_coord_um(p.x);
    check_coord_um(p.y);
}

std::string trim(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(b, e - b));
}

std::string to_upper(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::vector<std::string> split_char(std::string_view sv, char sep) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos <= sv.size()) {
        const std::size_t next = sv.find(sep, pos);
        if (next == std::string_view::npos) {
            out.push_back(trim(sv.substr(pos)));
            break;
        }
        out.push_back(trim(sv.substr(pos, next - pos)));
        pos = next + 1;
    }
    return out;
}

bool parse_double_strict(std::string_view sv, double& out) {
    const std::string t = trim(sv);
    if (t.empty()) return false;
    const char* beg = t.data();
    if (*beg == '+') ++beg;
    const char* end = t.data() + t.size();
    double v = 0.0;
    const auto res = std::from_chars(beg, end, v);
    if (res.ec != std::errc{} || res.ptr != end || !std::isfinite(v)) return false;
    out = v == 0.0 ? 0.0 : v;
    return true;
}

bool parse_int_strict(std::string_view sv, int& out) {
    const std::string t = trim(sv);
    if (t.empty()) return false;
    const char* beg = t.data();
    if (*beg == '+') ++beg;
    const char* end = t.data() + t.size();
    int v = 0;
    const auto res = std::from_chars(beg, end, v);
    if (res.ec != std::errc{} || res.ptr != end) return false;
    out = v;
    return true;
}

double pow10_int(int n) {
    double p = 1.0;
    for (int i = 0; i < n; ++i) p *= 10.0;
    return p;
}

bool parse_decimal_um(std::string_view sv, double unit_um, double& out) {
    const std::string t = trim(sv);
    if (t.empty()) return false;
    std::size_t i = 0;
    bool neg = false;
    if (t[i] == '+' || t[i] == '-') {
        neg = (t[i] == '-');
        ++i;
    }
    std::uint64_t mantissa = 0;
    int frac_digits = 0;
    bool seen_dot = false;
    bool seen_digit = false;
    bool overflow = false;
    for (; i < t.size(); ++i) {
        const char c = t[i];
        if (c == '.') {
            if (seen_dot) return false;
            seen_dot = true;
            continue;
        }
        if (c < '0' || c > '9') return false;
        seen_digit = true;
        if (mantissa <= (std::numeric_limits<std::uint64_t>::max() - 9u) / 10u) {
            mantissa = mantissa * 10u + static_cast<std::uint64_t>(c - '0');
            if (seen_dot) ++frac_digits;
        } else {
            overflow = true;
            break;
        }
    }
    if (!seen_digit) return false;
    if (overflow) {
        double raw = 0.0;
        if (!parse_double_strict(t, raw)) return false;
        out = snap_um(raw * unit_um);
        check_coord_um(out);
        return true;
    }
    double val = (static_cast<double>(mantissa) * unit_um) / pow10_int(frac_digits);
    if (neg) val = -val;
    out = snap_um(val);
    check_coord_um(out);
    return true;
}

bool parse_fixed_coord_um(std::string_view token, int int_digits, int dec_digits, bool omit_trailing,
                          double unit_um, double& out) {
    std::string t = trim(token);
    if (t.empty()) return false;
    if (t.find('.') != std::string::npos) return parse_decimal_um(t, unit_um, out);
    bool neg = false;
    std::size_t pos = 0;
    if (t[pos] == '+' || t[pos] == '-') {
        neg = (t[pos] == '-');
        ++pos;
    }
    std::string digits = t.substr(pos);
    if (digits.empty()) return false;
    for (char c : digits)
        if (c < '0' || c > '9') return false;
    const std::size_t total_digits = static_cast<std::size_t>(int_digits + dec_digits);
    if (omit_trailing) {
        if (digits.size() < total_digits) digits.append(total_digits - digits.size(), '0');
    }
    if (digits.size() > 18) throw std::out_of_range("input.geometry: coordinate out of range");
    std::int64_t raw = 0;
    for (char c : digits) raw = raw * 10 + (c - '0');
    double val = (static_cast<double>(raw) * unit_um) / pow10_int(dec_digits);
    if (neg) val = -val;
    out = snap_um(val);
    check_coord_um(out);
    return true;
}

// ---------------------------------------------------------------------------
// Geometry & exact 2D planar arrangement engine
// ---------------------------------------------------------------------------

double signed_area(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    const Vec2 o = poly[0];
    double s = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2 a = poly[i] - o;
        const Vec2 b = poly[(i + 1) % poly.size()] - o;
        s += cross(a, b);
    }
    return 0.5 * s;
}

std::vector<Vec2> simplify_ring(std::vector<Vec2> pts) {
    if (pts.size() < 3) return {};
    // Remove consecutive duplicate vertices.
    std::vector<Vec2> dedup;
    dedup.reserve(pts.size());
    for (const Vec2& p : pts) {
        if (dedup.empty() || norm(p - dedup.back()) > kWeldEpsUm) dedup.push_back(snap_vec(p));
    }
    while (dedup.size() > 1 && norm(dedup.front() - dedup.back()) <= kWeldEpsUm) dedup.pop_back();
    if (dedup.size() < 3) return {};
    // Remove collinear vertices.
    bool changed = true;
    while (changed && dedup.size() >= 3) {
        changed = false;
        std::vector<Vec2> next;
        next.reserve(dedup.size());
        const std::size_t n = dedup.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2& prev = dedup[(i + n - 1) % n];
            const Vec2& cur = dedup[i];
            const Vec2& nxt = dedup[(i + 1) % n];
            const Vec2 d1 = cur - prev;
            const Vec2 d2 = nxt - cur;
            const double l1 = norm(d1), l2 = norm(d2);
            if (l1 <= kWeldEpsUm || l2 <= kWeldEpsUm) {
                changed = true;
                continue;
            }
            if (std::fabs(cross(d1, d2)) <= 1e-8 * l1 * l2 && dot(d1, d2) > 0.0) {
                changed = true;
                continue;
            }
            next.push_back(cur);
        }
        dedup = std::move(next);
    }
    return dedup.size() >= 3 ? dedup : std::vector<Vec2>{};
}

void ensure_ccw(std::vector<Vec2>& poly) {
    if (signed_area(poly) < 0.0) std::reverse(poly.begin(), poly.end());
}

void ensure_cw(std::vector<Vec2>& poly) {
    if (signed_area(poly) > 0.0) std::reverse(poly.begin(), poly.end());
}

int circle_segments(double radius_um) {
    if (radius_um <= kArcSagittaUm) return 24;
    const double c = std::clamp(1.0 - kArcSagittaUm / radius_um, -1.0, 1.0);
    const double dtheta = 2.0 * std::acos(c);
    int n = static_cast<int>(std::ceil(kTwoPi / std::max(dtheta, 1e-4)));
    n = std::clamp(n, 24, kMaxArcChords);
    // Round up to a multiple of 8 so cardinal and 45-degree points are exact.
    return ((n + 7) / 8) * 8;
}

int arc_segments(double radius_um, double abs_sweep) {
    if (abs_sweep <= 1e-12) return 1;
    double dtheta = kPi / 16.0;
    if (radius_um > kArcSagittaUm) {
        const double c = std::clamp(1.0 - kArcSagittaUm / radius_um, -1.0, 1.0);
        dtheta = std::min(dtheta, 2.0 * std::acos(c));
    }
    int n = static_cast<int>(std::ceil(abs_sweep / std::max(dtheta, 1e-4)));
    return std::clamp(n, 4, kMaxArcChords);
}

std::vector<Vec2> make_circle_poly(Vec2 center, double radius_um) {
    const int n = circle_segments(radius_um);
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double ang = (kTwoPi * static_cast<double>(i)) / static_cast<double>(n);
        pts.push_back(snap_vec({center.x + radius_um * std::cos(ang), center.y + radius_um * std::sin(ang)}));
    }
    return pts;
}

std::vector<Vec2> make_capsule_poly(Vec2 a, Vec2 b, double radius_um) {
    const Vec2 ab = b - a;
    const double len = norm(ab);
    if (len <= kWeldEpsUm) return make_circle_poly(a, radius_um);
    const int half_n = std::max(12, circle_segments(radius_um) / 2);
    const double base = std::atan2(ab.y, ab.x);
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(2 * (half_n + 1)));
    for (int i = 0; i <= half_n; ++i) {
        const double ang = base - 0.5 * kPi + kPi * (static_cast<double>(i) / static_cast<double>(half_n));
        pts.push_back(snap_vec({b.x + radius_um * std::cos(ang), b.y + radius_um * std::sin(ang)}));
    }
    for (int i = 0; i <= half_n; ++i) {
        const double ang = base + 0.5 * kPi + kPi * (static_cast<double>(i) / static_cast<double>(half_n));
        pts.push_back(snap_vec({a.x + radius_um * std::cos(ang), a.y + radius_um * std::sin(ang)}));
    }
    return simplify_ring(std::move(pts));
}

std::vector<Vec2> convex_hull(std::vector<Vec2> pts) {
    std::sort(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) {
        if (std::fabs(a.x - b.x) > kWeldEpsUm) return a.x < b.x;
        return a.y < b.y;
    });
    std::vector<Vec2> uniq;
    for (Vec2 p : pts)
        if (uniq.empty() || norm(p - uniq.back()) > kWeldEpsUm) uniq.push_back(p);
    if (uniq.size() < 3) return {};
    std::vector<Vec2> h;
    for (const Vec2& p : uniq) {
        while (h.size() >= 2 && cross(h[h.size() - 1] - h[h.size() - 2], p - h[h.size() - 2]) <= 0.0) h.pop_back();
        h.push_back(p);
    }
    const std::size_t lower = h.size() + 1;
    for (std::size_t i = uniq.size() - 1; i > 0; --i) {
        const Vec2& p = uniq[i - 1];
        while (h.size() >= lower && cross(h[h.size() - 1] - h[h.size() - 2], p - h[h.size() - 2]) <= 0.0) h.pop_back();
        h.push_back(p);
    }
    h.pop_back();
    return simplify_ring(std::move(h));
}

bool shape_to_poly_rings(const Shape& s, std::vector<Vec2>& outer, std::vector<std::vector<Vec2>>& holes) {
    outer.clear();
    holes.clear();
    switch (s.kind) {
        case Shape::Kind::Circle:
            if (s.r <= 0.0) return false;
            outer = make_circle_poly(s.a, s.r);
            break;
        case Shape::Kind::Capsule:
            if (s.r <= 0.0) return false;
            outer = make_capsule_poly(s.a, s.b, s.r);
            break;
        case Shape::Kind::Polygon:
            outer = simplify_ring(s.pts);
            break;
    }
    if (outer.size() < 3) return false;
    ensure_ccw(outer);
    if (signed_area(outer) <= kAreaEpsUm2) return false;
    for (const auto& h : s.holes) {
        std::vector<Vec2> h_outer;
        std::vector<std::vector<Vec2>> unused;
        if (shape_to_poly_rings(h, h_outer, unused)) {
            ensure_cw(h_outer);
            if (-signed_area(h_outer) > kAreaEpsUm2) holes.push_back(std::move(h_outer));
        }
    }
    return true;
}

Box ring_bbox(const std::vector<Vec2>& pts) {
    Box b;
    for (Vec2 p : pts) b.add(p);
    return b;
}

bool boxes_touch(const Box& a, const Box& b, double tol = kWeldEpsUm) {
    if (a.empty() || b.empty()) return false;
    return a.x0 <= b.x1 + tol && b.x0 <= a.x1 + tol && a.y0 <= b.y1 + tol && b.y0 <= a.y1 + tol;
}

struct PolyOp {
    GerberPolarity polarity = GerberPolarity::Dark;
    std::vector<Vec2> outer;
    std::vector<std::vector<Vec2>> holes;
    Box bbox;
    int source_op_index = -1;
};

struct IslandResult {
    std::vector<Vec2> outer;
    std::vector<std::vector<Vec2>> holes;
    double area = 0.0;
    Box bbox;
    std::vector<int> surviving_op_indices;
};

bool point_in_poly_op(Vec2 p, const PolyOp& op) {
    if (!op.bbox.inflated(kWeldEpsUm).contains(p)) return false;
    if (!point_in_polygon(p, op.outer)) return false;
    for (const auto& h : op.holes)
        if (point_in_polygon(p, h)) return false;
    return true;
}

bool find_strictly_interior_point(const std::vector<Vec2>& outer, const std::vector<std::vector<Vec2>>& holes,
                                  Vec2& out) {
    std::vector<double> ys;
    ys.reserve(outer.size() + holes.size() * 8);
    for (Vec2 p : outer) ys.push_back(p.y);
    for (const auto& h : holes)
        for (Vec2 p : h) ys.push_back(p.y);
    std::sort(ys.begin(), ys.end());
    std::vector<double> uniq_y;
    for (double y : ys)
        if (uniq_y.empty() || y - uniq_y.back() > 1e-6) uniq_y.push_back(y);
    if (uniq_y.size() < 2) return false;

    // Try slabs from widest to narrowest for maximum numerical safety.
    std::vector<std::size_t> slab_order(uniq_y.size() - 1);
    std::iota(slab_order.begin(), slab_order.end(), 0);
    std::sort(slab_order.begin(), slab_order.end(), [&](std::size_t a, std::size_t b) {
        return (uniq_y[a + 1] - uniq_y[a]) > (uniq_y[b + 1] - uniq_y[b]);
    });

    auto add_ring_crossings = [](const std::vector<Vec2>& ring, double y_mid, std::vector<double>& xs) {
        const std::size_t n = ring.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 a = ring[i];
            const Vec2 b = ring[(i + 1) % n];
            if ((a.y > y_mid) != (b.y > y_mid)) {
                const double t = (y_mid - a.y) / (b.y - a.y);
                xs.push_back(a.x + t * (b.x - a.x));
            }
        }
    };

    for (std::size_t idx : slab_order) {
        const double y_mid = 0.5 * (uniq_y[idx] + uniq_y[idx + 1]);
        std::vector<double> xs;
        add_ring_crossings(outer, y_mid, xs);
        for (const auto& h : holes) add_ring_crossings(h, y_mid, xs);
        std::sort(xs.begin(), xs.end());
        for (std::size_t k = 0; k + 1 < xs.size(); k += 2) {
            if (xs[k + 1] - xs[k] <= 1e-6) continue;
            const Vec2 cand{0.5 * (xs[k] + xs[k + 1]), y_mid};
            if (!point_in_polygon(cand, outer)) continue;
            bool in_hole = false;
            for (const auto& h : holes) {
                if (point_in_polygon(cand, h)) {
                    in_hole = true;
                    break;
                }
            }
            if (!in_hole) {
                out = cand;
                return true;
            }
        }
    }
    return false;
}

bool ring_strictly_inside_ring(const std::vector<Vec2>& inner, const std::vector<Vec2>& outer) {
    if (inner.size() < 3 || outer.size() < 3) return false;
    for (std::size_t i = 0; i < inner.size(); ++i) {
        if (dist_point_polyline_closed(inner[i], outer) > kWeldEpsUm)
            return point_in_polygon(inner[i], outer);
    }
    for (std::size_t i = 0; i < inner.size(); ++i) {
        const Vec2 mid = (inner[i] + inner[(i + 1) % inner.size()]) * 0.5;
        if (dist_point_polyline_closed(mid, outer) > kWeldEpsUm)
            return point_in_polygon(mid, outer);
    }
    Vec2 probe{};
    if (find_strictly_interior_point(inner, {}, probe)) return point_in_polygon(probe, outer);
    return false;
}

std::vector<IslandResult> compute_surviving_islands_cluster(const std::vector<PolyOp>& ops, InputBudget& budget) {
    if (ops.empty()) return {};
    if (ops.size() == 1) {
        if (ops[0].polarity != GerberPolarity::Dark) return {};
        IslandResult isl;
        isl.outer = ops[0].outer;
        isl.holes = ops[0].holes;
        isl.area = signed_area(isl.outer);
        for (const auto& h : isl.holes) isl.area += signed_area(h);  // holes are CW (negative)
        isl.bbox = ops[0].bbox;
        if (ops[0].source_op_index >= 0) isl.surviving_op_indices.push_back(ops[0].source_op_index);
        return isl.area > kAreaEpsUm2 ? std::vector<IslandResult>{std::move(isl)} : std::vector<IslandResult>{};
    }

    struct RawSeg {
        Vec2 a, b;
        Box bbox;
    };
    std::vector<RawSeg> raw_segs;
    auto push_ring = [&](const std::vector<Vec2>& ring) {
        const std::size_t n = ring.size();
        budget.expand(n, 1);
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 a = ring[i];
            const Vec2 b = ring[(i + 1) % n];
            if (norm(b - a) <= kWeldEpsUm) continue;
            Box bb;
            bb.add(a);
            bb.add(b);
            raw_segs.push_back({a, b, bb});
        }
    };
    for (const auto& op : ops) {
        push_ring(op.outer);
        for (const auto& h : op.holes) push_ring(h);
    }
    if (raw_segs.empty()) return {};

    const std::size_t ns = raw_segs.size();
    std::vector<std::vector<double>> splits(ns);
    for (std::size_t i = 0; i < ns; ++i) {
        splits[i].push_back(0.0);
        splits[i].push_back(1.0);
    }

    // Keep the X-sweep order for intersections, T-junctions and overlaps.
    // Query only the segments whose boxes overlap on both axes.
    std::vector<std::size_t> seg_order(ns);
    std::iota(seg_order.begin(), seg_order.end(), 0);
    std::sort(seg_order.begin(), seg_order.end(), [&](std::size_t a, std::size_t b) {
        if (raw_segs[a].bbox.x0 != raw_segs[b].bbox.x0) return raw_segs[a].bbox.x0 < raw_segs[b].bbox.x0;
        return a < b;
    });
    std::size_t extra_splits = 0;
    std::size_t pair_checks = 0;
    const detail::GerberBoxIndex segments(ns, [&](auto i) { return raw_segs[seg_order[i]].bbox; });
    for (std::size_t oi = 0; oi < ns; ++oi) {
        const std::size_t i = seg_order[oi];
        const Vec2 a = raw_segs[i].a;
        const Vec2 b = raw_segs[i].b;
        const Vec2 ab = b - a;
        const double len_ab = norm(ab);
        const double len_ab2 = dot(ab, ab);
        for (const auto oj : segments.query(raw_segs[i].bbox, kWeldEpsUm, oi + 1)) {
            const std::size_t j = seg_order[oj];
            if (++pair_checks >= 4096) {
                budget.expand(1, 1);
                pair_checks = 0;
            }
            const Vec2 c = raw_segs[j].a;
            const Vec2 d = raw_segs[j].b;
            const Vec2 cd = d - c;
            const double len_cd = norm(cd);
            const double len_cd2 = dot(cd, cd);
            const double denom = cross(ab, cd);
            if (std::fabs(denom) > 1e-11 * len_ab * len_cd) {
                const Vec2 ac = c - a;
                const double t = cross(ac, cd) / denom;
                const double u = cross(ac, ab) / denom;
                const double eps_t = kWeldEpsUm / std::max(len_ab, 1e-6);
                const double eps_u = kWeldEpsUm / std::max(len_cd, 1e-6);
                if (t >= -eps_t && t <= 1.0 + eps_t && u >= -eps_u && u <= 1.0 + eps_u) {
                    const double tc = std::clamp(t, 0.0, 1.0);
                    const double uc = std::clamp(u, 0.0, 1.0);
                    if (tc > 1e-9 && tc < 1.0 - 1e-9) {
                        splits[i].push_back(tc);
                        ++extra_splits;
                    }
                    if (uc > 1e-9 && uc < 1.0 - 1e-9) {
                        splits[j].push_back(uc);
                        ++extra_splits;
                    }
                }
            } else {
                // Parallel / collinear: project endpoints of each onto the other.
                auto project = [&](Vec2 p, Vec2 s0, Vec2 dir, double l2, std::vector<double>& dst) {
                    if (l2 <= 0.0) return;
                    const double t = dot(p - s0, dir) / l2;
                    if (t > 1e-9 && t < 1.0 - 1e-9) {
                        const Vec2 q = s0 + dir * t;
                        if (norm(p - q) <= kWeldEpsUm) {
                            dst.push_back(t);
                            ++extra_splits;
                        }
                    }
                };
                project(c, a, ab, len_ab2, splits[i]);
                project(d, a, ab, len_ab2, splits[i]);
                project(a, c, cd, len_cd2, splits[j]);
                project(b, c, cd, len_cd2, splits[j]);
            }
            if (extra_splits > 4096) {
                budget.expand(extra_splits, 1);
                extra_splits = 0;
            }
        }
    }
    if (extra_splits > 0) budget.expand(extra_splits, 1);

    // Spatial-grid vertex welding at kWeldEpsUm.
    std::vector<Vec2> verts;
    struct GridKey {
        std::int64_t gx, gy;
        bool operator==(const GridKey&) const = default;
    };
    struct GridHash {
        std::size_t operator()(const GridKey& k) const noexcept {
            const std::uint64_t h1 = static_cast<std::uint64_t>(k.gx) * 0x9e3779b97f4a7c15ULL;
            const std::uint64_t h2 = static_cast<std::uint64_t>(k.gy) * 0xbf58476d1ce4e5b9ULL;
            return static_cast<std::size_t>(h1 ^ (h2 >> 1) ^ (h2 << 13));
        }
    };
    std::unordered_map<GridKey, std::vector<int>, GridHash> cell_map;
    const double cell_size = kWeldEpsUm * 2.0;
    auto weld_vertex = [&](Vec2 p) -> int {
        const std::int64_t gx = static_cast<std::int64_t>(std::llround(p.x / cell_size));
        const std::int64_t gy = static_cast<std::int64_t>(std::llround(p.y / cell_size));
        int best = -1;
        double best_d = kWeldEpsUm;
        for (std::int64_t dx = -1; dx <= 1; ++dx) {
            for (std::int64_t dy = -1; dy <= 1; ++dy) {
                auto it = cell_map.find({gx + dx, gy + dy});
                if (it == cell_map.end()) continue;
                for (int vid : it->second) {
                    const double d = norm(verts[static_cast<std::size_t>(vid)] - p);
                    if (d <= best_d) {
                        best_d = d;
                        best = vid;
                    }
                }
            }
        }
        if (best >= 0) return best;
        const int id = static_cast<int>(verts.size());
        verts.push_back(snap_vec(p));
        cell_map[{gx, gy}].push_back(id);
        return id;
    };

    std::set<std::pair<int, int>> edge_set;
    for (std::size_t i = 0; i < ns; ++i) {
        auto& ts = splits[i];
        std::sort(ts.begin(), ts.end());
        const Vec2 a = raw_segs[i].a;
        const Vec2 ab = raw_segs[i].b - a;
        int prev_v = weld_vertex(a);
        for (std::size_t k = 1; k < ts.size(); ++k) {
            if (ts[k] - ts[k - 1] <= 1e-12) continue;
            const int cur_v = weld_vertex(a + ab * ts[k]);
            if (cur_v != prev_v) {
                edge_set.insert({std::min(prev_v, cur_v), std::max(prev_v, cur_v)});
                prev_v = cur_v;
            }
        }
    }

    // Iteratively prune dangling degree-1 vertices.
    const std::size_t nv = verts.size();
    std::vector<std::set<int>> nbr(nv);
    for (auto [u, v] : edge_set) {
        nbr[static_cast<std::size_t>(u)].insert(v);
        nbr[static_cast<std::size_t>(v)].insert(u);
    }
    std::vector<int> q;
    for (std::size_t i = 0; i < nv; ++i)
        if (nbr[i].size() == 1) q.push_back(static_cast<int>(i));
    for (std::size_t head = 0; head < q.size(); ++head) {
        const int u = q[head];
        if (nbr[static_cast<std::size_t>(u)].size() != 1) continue;
        const int v = *nbr[static_cast<std::size_t>(u)].begin();
        nbr[static_cast<std::size_t>(u)].clear();
        nbr[static_cast<std::size_t>(v)].erase(u);
        edge_set.erase({std::min(u, v), std::max(u, v)});
        if (nbr[static_cast<std::size_t>(v)].size() == 1) q.push_back(v);
    }
    if (edge_set.empty()) return {};

    // Build half-edge graph.
    struct HalfEdge {
        int from = -1;
        int to = -1;
        double angle = 0.0;
    };
    std::vector<HalfEdge> hedges;
    hedges.reserve(edge_set.size() * 2);
    std::vector<std::vector<int>> adj(nv);
    for (auto [u, v] : edge_set) {
        const int h0 = static_cast<int>(hedges.size());
        const Vec2 du = verts[static_cast<std::size_t>(v)] - verts[static_cast<std::size_t>(u)];
        hedges.push_back({u, v, std::atan2(du.y, du.x)});
        hedges.push_back({v, u, std::atan2(-du.y, -du.x)});
        adj[static_cast<std::size_t>(u)].push_back(h0);
        adj[static_cast<std::size_t>(v)].push_back(h0 + 1);
    }
    const std::size_t nh = hedges.size();
    std::vector<int> he_pos_in_adj(nh, -1);
    for (std::size_t v = 0; v < nv; ++v) {
        auto& list = adj[v];
        std::sort(list.begin(), list.end(), [&](int a, int b) {
            if (hedges[static_cast<std::size_t>(a)].angle != hedges[static_cast<std::size_t>(b)].angle)
                return hedges[static_cast<std::size_t>(a)].angle < hedges[static_cast<std::size_t>(b)].angle;
            return a < b;
        });
        for (std::size_t k = 0; k < list.size(); ++k)
            he_pos_in_adj[static_cast<std::size_t>(list[k])] = static_cast<int>(k);
    }

    // Trace all minimal left-hand cycles.
    std::vector<int> he_cycle(nh, -1);
    struct Cycle {
        std::vector<Vec2> pts;
        double area = 0.0;
        Box bbox;
        int face_id = -1;  // >= 0 for bounded face, -1 for unbounded exterior
    };
    std::vector<Cycle> cycles;
    for (std::size_t start = 0; start < nh; ++start) {
        if (he_cycle[start] >= 0) continue;
        const int cid = static_cast<int>(cycles.size());
        Cycle cyc;
        int cur = static_cast<int>(start);
        std::size_t guard = 0;
        while (he_cycle[static_cast<std::size_t>(cur)] < 0 && guard <= nh) {
            he_cycle[static_cast<std::size_t>(cur)] = cid;
            const Vec2 p = verts[static_cast<std::size_t>(hedges[static_cast<std::size_t>(cur)].from)];
            cyc.pts.push_back(p);
            cyc.bbox.add(p);
            const int twin = cur ^ 1;
            const int v = hedges[static_cast<std::size_t>(cur)].to;
            const auto& list = adj[static_cast<std::size_t>(v)];
            const int deg = static_cast<int>(list.size());
            const int idx = he_pos_in_adj[static_cast<std::size_t>(twin)];
            cur = list[static_cast<std::size_t>((idx - 1 + deg) % deg)];
            ++guard;
        }
        cyc.area = signed_area(cyc.pts);
        cycles.push_back(std::move(cyc));
    }

    // Build bounded planar faces: CCW cycles are outer boundaries; CW cycles attach as holes.
    struct Face {
        int outer_cycle = -1;
        std::vector<int> hole_cycles;
        Vec2 probe{};
        bool has_probe = false;
        bool dark = false;
        std::vector<int> surviving_ops;
    };
    std::vector<Face> faces;
    for (std::size_t c = 0; c < cycles.size(); ++c) {
        if (cycles[c].area > kAreaEpsUm2) {
            const int fid = static_cast<int>(faces.size());
            cycles[c].face_id = fid;
            Face f;
            f.outer_cycle = static_cast<int>(c);
            faces.push_back(std::move(f));
        }
    }
    auto box_contains_box = [](const Box& outer, const Box& inner, double eps) {
        return outer.x0 <= inner.x0 + eps && outer.x1 >= inner.x1 - eps && outer.y0 <= inner.y0 + eps &&
               outer.y1 >= inner.y1 - eps;
    };
    const detail::GerberBoxIndex face_boxes(faces.size(), [&](auto i) {
        return cycles[static_cast<std::size_t>(faces[i].outer_cycle)].bbox;
    });
    for (std::size_t c = 0; c < cycles.size(); ++c) {
        if (cycles[c].area >= -kAreaEpsUm2) continue;
        int best_face = -1;
        double best_area = 1e300;
        for (const auto f : face_boxes.query(cycles[c].bbox, kWeldEpsUm)) {
            const Cycle& oc = cycles[static_cast<std::size_t>(faces[f].outer_cycle)];
            if (oc.area <= -cycles[c].area + kAreaEpsUm2) continue;
            if (oc.area >= best_area) continue;
            if (!box_contains_box(oc.bbox, cycles[c].bbox, kWeldEpsUm)) continue;
            if (ring_strictly_inside_ring(cycles[c].pts, oc.pts)) {
                best_area = oc.area;
                best_face = static_cast<int>(f);
            }
        }
        if (best_face >= 0) {
            cycles[c].face_id = best_face;
            faces[static_cast<std::size_t>(best_face)].hole_cycles.push_back(static_cast<int>(c));
        }
    }

    const detail::GerberBoxIndex operations(ops.size(), [&](auto i) { return ops[i].bbox; });
    // Evaluate ordered Gerber polarity at a strictly interior probe point of each bounded face.
    for (auto& f : faces) {
        std::vector<std::vector<Vec2>> hole_rings;
        hole_rings.reserve(f.hole_cycles.size());
        for (int hc : f.hole_cycles) hole_rings.push_back(cycles[static_cast<std::size_t>(hc)].pts);
        if (!find_strictly_interior_point(cycles[static_cast<std::size_t>(f.outer_cycle)].pts, hole_rings, f.probe))
            continue;
        f.has_probe = true;
        bool is_dark = false;
        int last_clear_idx = -1;
        std::vector<std::pair<int, int>> dark_hits;  // (order_idx, source_op_index)
        const Box probe{f.probe.x, f.probe.y, f.probe.x, f.probe.y};
        for (const auto index : operations.query(probe, kWeldEpsUm)) {
            const int k = static_cast<int>(index);
            if (point_in_poly_op(f.probe, ops[static_cast<std::size_t>(k)])) {
                if (ops[static_cast<std::size_t>(k)].polarity == GerberPolarity::Dark) {
                    is_dark = true;
                    if (ops[static_cast<std::size_t>(k)].source_op_index >= 0)
                        dark_hits.push_back({k, ops[static_cast<std::size_t>(k)].source_op_index});
                } else {
                    is_dark = false;
                    last_clear_idx = k;
                }
            }
        }
        f.dark = is_dark;
        if (is_dark) {
            for (auto [ord, src] : dark_hits)
                if (ord > last_clear_idx) f.surviving_ops.push_back(src);
        }
    }

    auto face_is_dark = [&](int he) -> bool {
        const int cid = he_cycle[static_cast<std::size_t>(he)];
        if (cid < 0) return false;
        const int fid = cycles[static_cast<std::size_t>(cid)].face_id;
        return fid >= 0 && faces[static_cast<std::size_t>(fid)].dark;
    };

    // Keep boundary half-edges separating dark (left) from non-dark (right).
    std::vector<uint8_t> kept(nh, 0);
    std::vector<std::vector<int>> kept_out(nv);
    for (std::size_t h = 0; h < nh; ++h) {
        if (face_is_dark(static_cast<int>(h)) && !face_is_dark(static_cast<int>(h ^ 1))) {
            kept[h] = 1;
            kept_out[static_cast<std::size_t>(hedges[h].from)].push_back(static_cast<int>(h));
        }
    }
    for (std::size_t v = 0; v < nv; ++v) {
        auto& list = kept_out[v];
        std::sort(list.begin(), list.end(), [&](int a, int b) {
            return hedges[static_cast<std::size_t>(a)].angle < hedges[static_cast<std::size_t>(b)].angle;
        });
    }

    // Trace boundary loops of the union of dark faces.
    std::vector<uint8_t> visited(nh, 0);
    struct BoundLoop {
        std::vector<Vec2> pts;
        double area = 0.0;
        Box bbox;
    };
    std::vector<BoundLoop> outers;
    std::vector<BoundLoop> holes;
    for (std::size_t start = 0; start < nh; ++start) {
        if (!kept[start] || visited[start]) continue;
        std::vector<Vec2> raw_loop;
        int cur = static_cast<int>(start);
        std::size_t guard = 0;
        while (!visited[static_cast<std::size_t>(cur)] && guard <= nh) {
            visited[static_cast<std::size_t>(cur)] = 1;
            raw_loop.push_back(verts[static_cast<std::size_t>(hedges[static_cast<std::size_t>(cur)].from)]);
            const int v = hedges[static_cast<std::size_t>(cur)].to;
            const auto& out_list = kept_out[static_cast<std::size_t>(v)];
            if (out_list.empty()) break;
            int next_he = -1;
            if (out_list.size() == 1) {
                next_he = out_list[0];
            } else {
                // At a pinch vertex, choose the first kept outgoing edge clockwise from twin.
                const double twin_ang = hedges[static_cast<std::size_t>(cur ^ 1)].angle;
                double best_delta = 1e300;
                for (int cand : out_list) {
                    if (visited[static_cast<std::size_t>(cand)] && cand != static_cast<int>(start)) continue;
                    double delta = twin_ang - hedges[static_cast<std::size_t>(cand)].angle;
                    while (delta <= 0.0) delta += kTwoPi;
                    if (delta < best_delta) {
                        best_delta = delta;
                        next_he = cand;
                    }
                }
                if (next_he < 0) next_he = out_list[0];
            }
            cur = next_he;
            ++guard;
        }
        auto simp = simplify_ring(std::move(raw_loop));
        if (simp.size() < 3) continue;
        const double a = signed_area(simp);
        if (a > kAreaEpsUm2) {
            outers.push_back({std::move(simp), a, {}});
            outers.back().bbox = ring_bbox(outers.back().pts);
        } else if (a < -kAreaEpsUm2) {
            holes.push_back({std::move(simp), a, {}});
            holes.back().bbox = ring_bbox(holes.back().pts);
        }
    }

    // Build islands and pair each CW hole with its smallest strictly enclosing CCW outer loop.
    std::vector<IslandResult> result;
    std::vector<double> outer_areas;
    std::vector<std::vector<Box>> hole_bboxes;
    result.reserve(outers.size());
    outer_areas.reserve(outers.size());
    hole_bboxes.resize(outers.size());
    for (auto& o : outers) {
        IslandResult isl;
        isl.outer = std::move(o.pts);
        isl.area = o.area;
        isl.bbox = o.bbox;
        outer_areas.push_back(o.area);
        result.push_back(std::move(isl));
    }
    const detail::GerberBoxIndex outer_boxes(result.size(), [&](auto i) { return result[i].bbox; });
    for (auto& h : holes) {
        int best_isl = -1;
        double best_area = 1e300;
        for (const auto i : outer_boxes.query(h.bbox, kWeldEpsUm)) {
            const double oa = outer_areas[i];
            if (oa <= -h.area + kAreaEpsUm2) continue;
            if (oa >= best_area) continue;
            if (!box_contains_box(result[i].bbox, h.bbox, kWeldEpsUm)) continue;
            if (ring_strictly_inside_ring(h.pts, result[i].outer)) {
                best_area = oa;
                best_isl = static_cast<int>(i);
            }
        }
        if (best_isl >= 0) {
            result[static_cast<std::size_t>(best_isl)].area += h.area;  // h.area is negative
            hole_bboxes[static_cast<std::size_t>(best_isl)].push_back(h.bbox);
            result[static_cast<std::size_t>(best_isl)].holes.push_back(std::move(h.pts));
        }
    }

    std::vector<detail::GerberBoxIndex> hole_boxes;
    hole_boxes.reserve(hole_bboxes.size());
    for (const auto& boxes : hole_bboxes)
        hole_boxes.emplace_back(boxes.size(), [&](auto i) { return boxes[i]; });

    // Attach surviving source op indices from each dark face to its containing island.
    for (const auto& f : faces) {
        if (!f.dark || !f.has_probe || f.surviving_ops.empty()) continue;
        int best_isl = -1;
        double best_area = 1e300;
        const Box probe{f.probe.x, f.probe.y, f.probe.x, f.probe.y};
        for (const auto i : outer_boxes.query(probe, kWeldEpsUm)) {
            if (result[i].area >= best_area) continue;
            if (!result[i].bbox.inflated(kWeldEpsUm).contains(f.probe)) continue;
            if (!point_in_polygon(f.probe, result[i].outer)) continue;
            bool in_hole = false;
            const auto& hbs = hole_bboxes[i];
            for (const auto hi : hole_boxes[i].query(probe, kWeldEpsUm)) {
                if (!hbs[hi].inflated(kWeldEpsUm).contains(f.probe)) continue;
                if (point_in_polygon(f.probe, result[i].holes[hi])) {
                    in_hole = true;
                    break;
                }
            }
            if (!in_hole) {
                best_area = result[i].area;
                best_isl = static_cast<int>(i);
            }
        }
        if (best_isl >= 0) {
            auto& dst = result[static_cast<std::size_t>(best_isl)].surviving_op_indices;
            dst.insert(dst.end(), f.surviving_ops.begin(), f.surviving_ops.end());
        }
    }
    for (auto& isl : result) {
        std::sort(isl.surviving_op_indices.begin(), isl.surviving_op_indices.end());
        isl.surviving_op_indices.erase(std::unique(isl.surviving_op_indices.begin(), isl.surviving_op_indices.end()),
                                       isl.surviving_op_indices.end());
    }
    return result;
}

bool poly_ops_touch(const PolyOp& a, const PolyOp& b) {
    if (!boxes_touch(a.bbox, b.bbox, kWeldEpsUm)) return false;
    if (!a.outer.empty() && point_in_poly_op(a.outer[0], b)) return true;
    if (!b.outer.empty() && point_in_poly_op(b.outer[0], a)) return true;
    struct Edge {
        Vec2 p, q;
        Box bb;
    };
    auto collect_edges = [](const PolyOp& op, const Box& filter, std::vector<Edge>& out) {
        auto add_ring = [&](const std::vector<Vec2>& r) {
            const std::size_t m = r.size();
            for (std::size_t k = 0; k < m; ++k) {
                const Vec2 p = r[k];
                const Vec2 q = r[(k + 1) % m];
                Box bb;
                bb.add(p);
                bb.add(q);
                if (boxes_touch(bb, filter, kWeldEpsUm)) out.push_back({p, q, bb});
            }
        };
        add_ring(op.outer);
        for (const auto& h : op.holes) add_ring(h);
    };
    std::vector<Edge> ea, eb;
    collect_edges(a, b.bbox, ea);
    if (ea.empty()) return false;
    collect_edges(b, a.bbox, eb);
    if (eb.empty()) return false;
    for (const auto& s1 : ea) {
        for (const auto& s2 : eb) {
            if (!boxes_touch(s1.bb, s2.bb, kWeldEpsUm)) continue;
            if (dist_segment_segment(s1.p, s1.q, s2.p, s2.q) <= kWeldEpsUm) return true;
        }
    }
    return false;
}

bool point_in_gerber_island(Vec2 p, const GerberCopperIsland& isl) {
    if (!isl.bbox_um.inflated(kZeroGap).contains(p)) return false;
    if (!point_in_polygon(p, isl.outer_um)) return false;
    for (const auto& h : isl.holes_um) {
        if (point_in_polygon(p, h)) return false;
    }
    return true;
}

bool islands_touch_exact(const GerberCopperIsland& a, const GerberCopperIsland& b) {
    if (!boxes_touch(a.bbox_um, b.bbox_um, kZeroGap)) return false;
    if (!a.outer_um.empty() && point_in_gerber_island(a.outer_um[0], b)) return true;
    if (!b.outer_um.empty() && point_in_gerber_island(b.outer_um[0], a)) return true;
    struct Edge {
        Vec2 p, q;
        Box bb;
    };
    auto collect_edges = [](const GerberCopperIsland& isl, const Box& filter, std::vector<Edge>& out) {
        auto add_ring = [&](const std::vector<Vec2>& r) {
            const std::size_t m = r.size();
            for (std::size_t k = 0; k < m; ++k) {
                const Vec2 p = r[k];
                const Vec2 q = r[(k + 1) % m];
                Box bb;
                bb.add(p);
                bb.add(q);
                if (boxes_touch(bb, filter, kZeroGap)) out.push_back({p, q, bb});
            }
        };
        add_ring(isl.outer_um);
        for (const auto& h : isl.holes_um) add_ring(h);
    };
    std::vector<Edge> ea, eb;
    collect_edges(a, b.bbox_um, ea);
    if (ea.empty()) return false;
    collect_edges(b, a.bbox_um, eb);
    if (eb.empty()) return false;
    for (const auto& s1 : ea) {
        for (const auto& s2 : eb) {
            if (!boxes_touch(s1.bb, s2.bb, kZeroGap)) continue;
            if (dist_segment_segment(s1.p, s1.q, s2.p, s2.q) <= kZeroGap) return true;
        }
    }
    return false;
}

bool hole_touches_island_exact(const GerberHole& h, const Box& hbox, const GerberCopperIsland& isl) {
    if (!boxes_touch(hbox, isl.bbox_um, kZeroGap)) return false;
    const double r = h.diameter_um * 0.5;
    const bool is_cap = h.is_slot && norm(h.end_um - h.start_um) > kZeroGap;
    if (point_in_gerber_island(h.start_um, isl)) return true;
    if (is_cap && point_in_gerber_island(h.end_um, isl)) return true;
    if (!isl.outer_um.empty()) {
        const double d = is_cap ? dist_point_segment(isl.outer_um[0], h.start_um, h.end_um)
                                : norm(isl.outer_um[0] - h.start_um);
        if (d <= r + kZeroGap) return true;
    }
    auto ring_hit = [&](const std::vector<Vec2>& ring) -> bool {
        const std::size_t m = ring.size();
        for (std::size_t k = 0; k < m; ++k) {
            const Vec2 p = ring[k];
            const Vec2 q = ring[(k + 1) % m];
            Box ebb;
            ebb.add(p);
            ebb.add(q);
            if (!boxes_touch(ebb, hbox, kZeroGap)) continue;
            const double d = is_cap ? dist_segment_segment(h.start_um, h.end_um, p, q)
                                    : dist_point_segment(h.start_um, p, q);
            if (d <= r + kZeroGap) return true;
        }
        return false;
    };
    if (ring_hit(isl.outer_um)) return true;
    for (const auto& hr : isl.holes_um) {
        if (ring_hit(hr)) return true;
    }
    return false;
}

std::vector<IslandResult> compute_surviving_islands(const std::vector<PolyOp>& ops, InputBudget& budget) {
    if (ops.empty()) return {};
    const std::size_t n = ops.size();
    std::vector<int> parent(n);
    std::iota(parent.begin(), parent.end(), 0);
    auto find = [&](auto& self, int x) -> int {
        return parent[static_cast<std::size_t>(x)] == x
                   ? x
                   : parent[static_cast<std::size_t>(x)] = self(self, parent[static_cast<std::size_t>(x)]);
    };
    auto unite = [&](int a, int b) {
        a = find(find, a);
        b = find(find, b);
        if (a != b) parent[static_cast<std::size_t>(a)] = b;
    };
    std::vector<std::size_t> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (ops[a].bbox.x0 != ops[b].bbox.x0) return ops[a].bbox.x0 < ops[b].bbox.x0;
        return a < b;
    });
    const detail::GerberBoxIndex boxes(n, [&](auto i) { return ops[order[i]].bbox; });
    for (std::size_t oi = 0; oi < n; ++oi) {
        const std::size_t i = order[oi];
        for (const auto oj : boxes.query(ops[i].bbox, kWeldEpsUm, oi + 1)) {
            const std::size_t j = order[oj];
            if (find(find, static_cast<int>(i)) == find(find, static_cast<int>(j))) continue;
            if (poly_ops_touch(ops[i], ops[j])) unite(static_cast<int>(i), static_cast<int>(j));
        }
    }
    std::map<int, std::vector<PolyOp>> clusters;
    for (std::size_t i = 0; i < n; ++i)
        clusters[find(find, static_cast<int>(i))].push_back(ops[i]);

    std::vector<IslandResult> all;
    for (auto& [root, cluster] : clusters) {
        auto sub = compute_surviving_islands_cluster(cluster, budget);
        for (auto& isl : sub) all.push_back(std::move(isl));
    }
    return all;
}

// ---------------------------------------------------------------------------
// Aperture macro arithmetic expression parser & evaluator
// ---------------------------------------------------------------------------

class MacroExpr {
public:
    MacroExpr(std::string_view text, const std::map<int, double>& vars) : text_(text), vars_(vars) {}

    bool eval(double& out) {
        skip_ws();
        if (!parse_add(out, 0)) return false;
        skip_ws();
        return pos_ == text_.size() && std::isfinite(out);
    }

private:
    static constexpr int kMaxDepth = 64;
    std::string_view text_;
    const std::map<int, double>& vars_;
    std::size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[pos_]))) ++pos_;
    }

    bool parse_add(double& out, int depth) {
        if (depth > kMaxDepth) return false;
        if (!parse_mul(out, depth + 1)) return false;
        for (;;) {
            skip_ws();
            if (pos_ >= text_.size()) break;
            const char c = text_[pos_];
            if (c != '+' && c != '-') break;
            ++pos_;
            double rhs = 0.0;
            if (!parse_mul(rhs, depth + 1)) return false;
            out = (c == '+') ? (out + rhs) : (out - rhs);
        }
        return true;
    }

    bool parse_mul(double& out, int depth) {
        if (depth > kMaxDepth) return false;
        if (!parse_unary(out, depth + 1)) return false;
        for (;;) {
            skip_ws();
            if (pos_ >= text_.size()) break;
            const char c = text_[pos_];
            if (c != 'x' && c != 'X' && c != '*' && c != '/') break;
            ++pos_;
            double rhs = 0.0;
            if (!parse_unary(rhs, depth + 1)) return false;
            if (c == '/') {
                if (rhs == 0.0) return false;
                out /= rhs;
            } else {
                out *= rhs;
            }
        }
        return true;
    }

    bool parse_unary(double& out, int depth) {
        if (depth > kMaxDepth) return false;
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == '+') {
            ++pos_;
            return parse_unary(out, depth + 1);
        }
        if (pos_ < text_.size() && text_[pos_] == '-') {
            ++pos_;
            if (!parse_unary(out, depth + 1)) return false;
            out = -out;
            return true;
        }
        return parse_primary(out, depth + 1);
    }

    bool parse_primary(double& out, int depth) {
        if (depth > kMaxDepth) return false;
        skip_ws();
        if (pos_ >= text_.size()) return false;
        if (text_[pos_] == '(') {
            ++pos_;
            if (!parse_add(out, depth + 1)) return false;
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != ')') return false;
            ++pos_;
            return true;
        }
        if (text_[pos_] == '$') {
            ++pos_;
            const std::size_t start = pos_;
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) ++pos_;
            int idx = 0;
            if (pos_ == start || !parse_int_strict(text_.substr(start, pos_ - start), idx)) return false;
            auto it = vars_.find(idx);
            out = (it != vars_.end()) ? it->second : 0.0;
            return true;
        }
        const std::size_t start = pos_;
        bool seen_dot = false;
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (std::isdigit(static_cast<unsigned char>(c))) {
                ++pos_;
            } else if (c == '.' && !seen_dot) {
                seen_dot = true;
                ++pos_;
            } else {
                break;
            }
        }
        if (pos_ == start) return false;
        return parse_double_strict(text_.substr(start, pos_ - start), out);
    }
};

struct MacroDef {
    std::string name;
    std::vector<std::string> blocks;  // separated by '*'
};

// Inspection accepts the four primitives in check_commands(). Validate each
// evaluated block before drawing it. Dropping even one clear block can turn
// a partial image into an apparent match.
bool valid_inspection_primitive(int code, const std::vector<double>& p) {
    if (p.empty() || (p[0] != 0 && p[0] != 1)) return false;
    switch (code) {
        case 1: return (p.size() == 4 || p.size() == 5) && p[1] > 0;
        case 20: return p.size() == 7 && p[1] > 0 && norm(Vec2{p[4] - p[2], p[5] - p[3]}) > 1e-12;
        case 21: return p.size() == 6 && p[1] > 0 && p[2] > 0;
        case 4:
            // Count the repeated start point and the final rotation.
            if (p.size() < 11 || p[1] < 3 || p[1] > 4096 || std::floor(p[1]) != p[1]) return false;
            return p.size() == 5 + 2 * static_cast<std::size_t>(p[1]) &&
                   p[2] == p[p.size() - 3] && p[3] == p[p.size() - 2];
        default: return false;
    }
}

std::vector<Shape> instantiate_macro(const MacroDef& macro, const std::vector<double>& args, double unit_um,
                                     InputBudget& budget, bool inspection) {
    std::map<int, double> vars;
    for (std::size_t i = 0; i < args.size(); ++i) vars[static_cast<int>(i + 1)] = args[i];

    std::vector<PolyOp> poly_ops;
    auto push_poly = [&](bool expose, std::vector<Vec2> pts, double rot_deg) {
        for (Vec2& p : pts) {
            p = rotate(p, rot_deg);
            p = snap_vec({p.x * unit_um, p.y * unit_um});
            check_point_um(p);
        }
        pts = simplify_ring(std::move(pts));
        ensure_ccw(pts);
        if (signed_area(pts) <= kAreaEpsUm2) {
            if (inspection) throw std::invalid_argument("Degenerate aperture macro primitive in " + macro.name);
            return;
        }
        PolyOp op;
        op.polarity = expose ? GerberPolarity::Dark : GerberPolarity::Clear;
        op.bbox = ring_bbox(pts);
        op.outer = std::move(pts);
        poly_ops.push_back(std::move(op));
    };

    for (const std::string& raw : macro.blocks) {
        const std::string blk = trim(raw);
        if (blk.empty() || blk.starts_with("0 ")) continue;
        // Local variable definition: $N=expr
        if (blk[0] == '$') {
            if (inspection) throw std::invalid_argument("Unsupported aperture macro assignment in " + macro.name);
            const std::size_t eq = blk.find('=');
            if (eq == std::string::npos) continue;
            int id = 0;
            double val = 0.0;
            if (parse_int_strict(blk.substr(1, eq - 1), id) && MacroExpr(blk.substr(eq + 1), vars).eval(val))
                vars[id] = val;
            continue;
        }
        auto parts = split_char(blk, ',');
        if (parts.empty()) continue;
        int code = -1;
        if (!parse_int_strict(parts[0], code)) {
            if (inspection) throw std::invalid_argument("Invalid aperture macro code in " + macro.name);
            continue;
        }
        if (code == 0) continue;  // Comment
        std::vector<double> p;
        p.reserve(parts.size());
        bool ok = true;
        for (std::size_t i = 1; i < parts.size(); ++i) {
            double v = 0.0;
            if (!MacroExpr(parts[i], vars).eval(v)) {
                ok = false;
                break;
            }
            p.push_back(v);
        }
        if (inspection && (!ok || !valid_inspection_primitive(code, p)))
            throw std::invalid_argument("Invalid aperture macro primitive " + parts[0] + " in " + macro.name);
        if (!ok) continue;

        if (code == 1 && p.size() >= 4) {
            // Circle: exposure, diameter, cx, cy [, rot]
            const bool expose = p[0] != 0.0;
            const double r = p[1] * 0.5;
            if (r <= 0.0) continue;
            const Vec2 c{p[2], p[3]};
            const double rot = p.size() >= 5 ? p[4] : 0.0;
            const int n = circle_segments(r * unit_um);
            std::vector<Vec2> pts;
            pts.reserve(static_cast<std::size_t>(n));
            for (int i = 0; i < n; ++i) {
                const double a = (kTwoPi * static_cast<double>(i)) / static_cast<double>(n);
                pts.push_back({c.x + r * std::cos(a), c.y + r * std::sin(a)});
            }
            push_poly(expose, std::move(pts), rot);
        } else if ((code == 20 || code == 2) && p.size() >= 7) {
            // Vector line: exposure, width, x1, y1, x2, y2, rot
            const bool expose = p[0] != 0.0;
            const double hw = p[1] * 0.5;
            const Vec2 s{p[2], p[3]}, e{p[4], p[5]};
            const double rot = p[6];
            const Vec2 d = e - s;
            const double len = norm(d);
            if (hw <= 0.0 || len <= 1e-12) continue;
            const Vec2 n{-d.y / len * hw, d.x / len * hw};
            push_poly(expose, {s - n, e - n, e + n, s + n}, rot);
        } else if (code == 21 && p.size() >= 6) {
            // Center line: exposure, width, height, cx, cy, rot
            const bool expose = p[0] != 0.0;
            const double hw = p[1] * 0.5, hh = p[2] * 0.5;
            const Vec2 c{p[3], p[4]};
            const double rot = p[5];
            if (hw <= 0.0 || hh <= 0.0) continue;
            push_poly(expose, {{c.x - hw, c.y - hh}, {c.x + hw, c.y - hh}, {c.x + hw, c.y + hh}, {c.x - hw, c.y + hh}},
                      rot);
        } else if (code == 22 && p.size() >= 6) {
            // Lower-left line: exposure, width, height, llx, lly, rot
            const bool expose = p[0] != 0.0;
            const double w = p[1], h = p[2], x0 = p[3], y0 = p[4], rot = p[5];
            if (w <= 0.0 || h <= 0.0) continue;
            push_poly(expose, {{x0, y0}, {x0 + w, y0}, {x0 + w, y0 + h}, {x0, y0 + h}}, rot);
        } else if (code == 4 && p.size() >= 5) {
            // Outline: exposure, n_verts, x0, y0, ..., xn, yn, rot
            const bool expose = p[0] != 0.0;
            if (!std::isfinite(p[1]) || p[1] < 3.0 || p[1] > 4096.0) continue;
            const int nverts = static_cast<int>(std::llround(p[1]));
            if (nverts < 3 || p.size() < static_cast<std::size_t>(2 + 2 * (nverts + 1) + 1)) continue;
            budget.expand(static_cast<std::size_t>(nverts), 1);
            std::vector<Vec2> pts;
            pts.reserve(static_cast<std::size_t>(nverts));
            for (int i = 0; i < nverts; ++i)
                pts.push_back({p[static_cast<std::size_t>(2 + 2 * i)], p[static_cast<std::size_t>(3 + 2 * i)]});
            const double rot = p[static_cast<std::size_t>(2 + 2 * (nverts + 1))];
            push_poly(expose, std::move(pts), rot);
        } else if (code == 5 && p.size() >= 6) {
            // Regular polygon: exposure, n_verts, cx, cy, outer_dia, rot
            const bool expose = p[0] != 0.0;
            if (!std::isfinite(p[1]) || p[1] < 3.0 || p[1] > 4096.0) continue;
            const int nverts = static_cast<int>(std::llround(p[1]));
            const Vec2 c{p[2], p[3]};
            const double r = p[4] * 0.5;
            const double rot = p[5];
            if (nverts < 3 || r <= 0.0) continue;
            budget.expand(static_cast<std::size_t>(nverts), 1);
            std::vector<Vec2> pts;
            pts.reserve(static_cast<std::size_t>(nverts));
            for (int i = 0; i < nverts; ++i) {
                const double a = (kTwoPi * static_cast<double>(i)) / static_cast<double>(nverts);
                pts.push_back({c.x + r * std::cos(a), c.y + r * std::sin(a)});
            }
            push_poly(expose, std::move(pts), rot);
        } else if (code == 7 && p.size() >= 6) {
            // Thermal: cx, cy, outer_d, inner_d, gap, rot
            const Vec2 c{p[0], p[1]};
            const double ro = p[2] * 0.5, ri = p[3] * 0.5, gap = p[4], rot = p[5];
            if (ro <= ri || ri <= 0.0 || gap <= 0.0) continue;
            const int n = circle_segments(ro * unit_um);
            std::vector<Vec2> out_pts, in_pts;
            for (int i = 0; i < n; ++i) {
                const double a = (kTwoPi * static_cast<double>(i)) / static_cast<double>(n);
                out_pts.push_back({c.x + ro * std::cos(a), c.y + ro * std::sin(a)});
                in_pts.push_back({c.x + ri * std::cos(a), c.y + ri * std::sin(a)});
            }
            push_poly(true, std::move(out_pts), rot);
            push_poly(false, std::move(in_pts), rot);
            const double hg = gap * 0.5;
            const double ext = ro + 1.0;
            push_poly(false, {{c.x - ext, c.y - hg}, {c.x + ext, c.y - hg}, {c.x + ext, c.y + hg}, {c.x - ext, c.y + hg}},
                      rot);
            push_poly(false, {{c.x - hg, c.y - ext}, {c.x + hg, c.y - ext}, {c.x + hg, c.y + ext}, {c.x - hg, c.y + ext}},
                      rot);
        }
    }

    auto islands = compute_surviving_islands(poly_ops, budget);
    std::vector<Shape> shapes;
    shapes.reserve(islands.size());
    for (auto& isl : islands) {
        Shape s = Shape::polygon(std::move(isl.outer));
        for (auto& h : isl.holes) s.holes.push_back(Shape::polygon(std::move(h)));
        shapes.push_back(std::move(s));
    }
    return shapes;
}

// ---------------------------------------------------------------------------
// Gerber aperture representation & transform helpers
// ---------------------------------------------------------------------------

struct Aperture {
    enum class Kind { Circle, Rect, Obround, Polygon, Macro };
    Kind kind = Kind::Circle;
    double d1 = 0.0;  // diameter or x_size (um)
    double d2 = 0.0;  // y_size or vertices (um or count)
    double rot_deg = 0.0;
    double hole_dia = 0.0;
    std::vector<Shape> macro_shapes;  // already in um
    std::string aper_function;
};

enum class MirrorMode { None, X, Y, XY };

Vec2 apply_gerber_transform(Vec2 p, double scale, MirrorMode mirror, double rot_deg, Vec2 translate) {
    p = {p.x * scale, p.y * scale};
    if (mirror == MirrorMode::X || mirror == MirrorMode::XY) p.x = -p.x;
    if (mirror == MirrorMode::Y || mirror == MirrorMode::XY) p.y = -p.y;
    p = rotate(p, rot_deg);
    return snap_vec(p + translate);
}

Shape transform_shape(const Shape& s, double scale, MirrorMode mirror, double rot_deg, Vec2 translate) {
    const bool flip_winding = (mirror == MirrorMode::X || mirror == MirrorMode::Y);
    if (s.kind == Shape::Kind::Circle && s.holes.empty()) {
        return Shape::circle(apply_gerber_transform(s.a, scale, mirror, rot_deg, translate), snap_um(s.r * scale));
    }
    if (s.kind == Shape::Kind::Capsule && s.holes.empty()) {
        return Shape::capsule(apply_gerber_transform(s.a, scale, mirror, rot_deg, translate),
                              apply_gerber_transform(s.b, scale, mirror, rot_deg, translate), snap_um(s.r * scale));
    }
    std::vector<Vec2> outer;
    std::vector<std::vector<Vec2>> holes;
    if (!shape_to_poly_rings(s, outer, holes)) return s;
    for (Vec2& p : outer) p = apply_gerber_transform(p, scale, mirror, rot_deg, translate);
    if (flip_winding) std::reverse(outer.begin(), outer.end());
    ensure_ccw(outer);
    Shape out = Shape::polygon(std::move(outer));
    for (auto& h : holes) {
        for (Vec2& p : h) p = apply_gerber_transform(p, scale, mirror, rot_deg, translate);
        if (flip_winding) std::reverse(h.begin(), h.end());
        ensure_cw(h);
        out.holes.push_back(Shape::polygon(std::move(h)));
    }
    return out;
}

std::vector<Shape> aperture_flash_shapes(const Aperture& ap, double scale, MirrorMode mirror, double rot_deg,
                                         Vec2 pos) {
    std::vector<Shape> out;
    auto attach_hole = [&](Shape& s) {
        if (ap.hole_dia > 0.0) {
            auto hole_pts = make_circle_poly({0.0, 0.0}, ap.hole_dia * 0.5);
            ensure_cw(hole_pts);
            s.holes.push_back(Shape::polygon(std::move(hole_pts)));
        }
    };
    switch (ap.kind) {
        case Aperture::Kind::Circle: {
            if (ap.d1 <= 0.0) return {};
            Shape s = Shape::circle({0.0, 0.0}, ap.d1 * 0.5);
            attach_hole(s);
            out.push_back(transform_shape(s, scale, mirror, rot_deg, pos));
            break;
        }
        case Aperture::Kind::Rect: {
            if (ap.d1 <= 0.0 || ap.d2 <= 0.0) return {};
            Shape s = Shape::rect(-ap.d1 * 0.5, -ap.d2 * 0.5, ap.d1 * 0.5, ap.d2 * 0.5);
            attach_hole(s);
            out.push_back(transform_shape(s, scale, mirror, rot_deg, pos));
            break;
        }
        case Aperture::Kind::Obround: {
            if (ap.d1 <= 0.0 || ap.d2 <= 0.0) return {};
            Shape s;
            if (ap.d1 >= ap.d2) {
                const double half = (ap.d1 - ap.d2) * 0.5;
                s = Shape::capsule({-half, 0.0}, {half, 0.0}, ap.d2 * 0.5);
            } else {
                const double half = (ap.d2 - ap.d1) * 0.5;
                s = Shape::capsule({0.0, -half}, {0.0, half}, ap.d1 * 0.5);
            }
            attach_hole(s);
            out.push_back(transform_shape(s, scale, mirror, rot_deg, pos));
            break;
        }
        case Aperture::Kind::Polygon: {
            if (!std::isfinite(ap.d2) || ap.d2 < 3.0 || ap.d2 > 4096.0) return {};
            const int nv = static_cast<int>(std::llround(ap.d2));
            if (ap.d1 <= 0.0 || nv < 3) return {};
            const double r = ap.d1 * 0.5;
            std::vector<Vec2> pts;
            pts.reserve(static_cast<std::size_t>(nv));
            for (int i = 0; i < nv; ++i) {
                const double a = (kTwoPi * static_cast<double>(i)) / static_cast<double>(nv) + ap.rot_deg * kPi / 180.0;
                pts.push_back({r * std::cos(a), r * std::sin(a)});
            }
            Shape s = Shape::polygon(std::move(pts));
            attach_hole(s);
            out.push_back(transform_shape(s, scale, mirror, rot_deg, pos));
            break;
        }
        case Aperture::Kind::Macro: {
            for (const auto& ms : ap.macro_shapes)
                out.push_back(transform_shape(ms, scale, mirror, rot_deg, pos));
            break;
        }
    }
    return out;
}

struct ArcSpec {
    Vec2 center{};
    double radius = 0.0;
    double start_angle = 0.0;
    double sweep = 0.0;  // positive = CCW (G03), negative = CW (G02)
    bool valid = false;
};

ArcSpec resolve_gerber_arc(Vec2 p0, Vec2 p1, double i_off, double j_off, bool ccw, bool multi_quadrant) {
    ArcSpec spec;
    if (multi_quadrant) {
        spec.center = {p0.x + i_off, p0.y + j_off};
        spec.radius = norm(p0 - spec.center);
        if (!std::isfinite(spec.radius) || spec.radius <= kWeldEpsUm) return spec;
        spec.start_angle = std::atan2(p0.y - spec.center.y, p0.x - spec.center.x);
        const double end_angle = std::atan2(p1.y - spec.center.y, p1.x - spec.center.x);
        if (!std::isfinite(spec.start_angle) || !std::isfinite(end_angle)) return spec;
        if (norm(p1 - p0) <= kWeldEpsUm) {
            spec.sweep = ccw ? kTwoPi : -kTwoPi;
        } else if (ccw) {
            double da = end_angle - spec.start_angle;
            while (da <= 1e-12) da += kTwoPi;
            spec.sweep = da;
        } else {
            double da = end_angle - spec.start_angle;
            while (da >= -1e-12) da -= kTwoPi;
            spec.sweep = da;
        }
        spec.valid = std::isfinite(spec.sweep);
        return spec;
    }

    // Single-quadrant (G74): I and J are unsigned magnitudes; pick the matching quadrant center.
    const double ai = std::fabs(i_off), aj = std::fabs(j_off);
    const Vec2 cands[4] = {{p0.x + ai, p0.y + aj},
                           {p0.x + ai, p0.y - aj},
                           {p0.x - ai, p0.y + aj},
                           {p0.x - ai, p0.y - aj}};
    double best_err = 1e300;
    for (Vec2 c : cands) {
        const double r0 = norm(p0 - c);
        const double r1 = norm(p1 - c);
        if (r0 <= kWeldEpsUm) continue;
        const double a0 = std::atan2(p0.y - c.y, p0.x - c.x);
        const double a1 = std::atan2(p1.y - c.y, p1.x - c.x);
        double da = a1 - a0;
        if (ccw) {
            while (da < -1e-9) da += kTwoPi;
            if (da > 0.5 * kPi + 1e-6) continue;
        } else {
            while (da > 1e-9) da -= kTwoPi;
            if (da < -0.5 * kPi - 1e-6) continue;
        }
        const double err = std::fabs(r1 - r0);
        if (err < best_err) {
            best_err = err;
            spec.center = c;
            spec.radius = r0;
            spec.start_angle = a0;
            spec.sweep = da;
            spec.valid = true;
        }
    }
    return spec;
}

std::vector<Vec2> sample_arc_points(const ArcSpec& arc, Vec2 p0, Vec2 p1) {
    const int n = arc_segments(arc.radius, std::fabs(arc.sweep));
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(n + 1));
    pts.push_back(snap_vec(p0));
    for (int i = 1; i < n; ++i) {
        const double ang = arc.start_angle + arc.sweep * (static_cast<double>(i) / static_cast<double>(n));
        pts.push_back(snap_vec({arc.center.x + arc.radius * std::cos(ang),
                                arc.center.y + arc.radius * std::sin(ang)}));
    }
    pts.push_back(snap_vec(p1));
    return pts;
}

Shape stroked_arc_shape(const ArcSpec& arc, Vec2 p0, Vec2 p1, double stroke_radius) {
    const double abs_sweep = std::fabs(arc.sweep);
    const bool full_circle = abs_sweep >= kTwoPi - 1e-6;
    if (full_circle) {
        Shape s = Shape::polygon(make_circle_poly(arc.center, arc.radius + stroke_radius));
        if (arc.radius > stroke_radius + kWeldEpsUm) {
            auto hole = make_circle_poly(arc.center, arc.radius - stroke_radius);
            ensure_cw(hole);
            s.holes.push_back(Shape::polygon(std::move(hole)));
        }
        return s;
    }
    if (arc.radius > stroke_radius + kWeldEpsUm && abs_sweep < kTwoPi - 0.05) {
        // Exact arc ribbon: outer arc + cap at p1 + inner arc reversed + cap at p0.
        const int n_arc = arc_segments(arc.radius + stroke_radius, abs_sweep);
        const int n_cap = std::max(8, circle_segments(stroke_radius) / 2);
        const double r_out = arc.radius + stroke_radius;
        const double r_in = arc.radius - stroke_radius;
        const double a0 = arc.start_angle;
        const double a1 = arc.start_angle + arc.sweep;
        const bool ccw = arc.sweep > 0.0;
        std::vector<Vec2> pts;
        pts.reserve(static_cast<std::size_t>(2 * n_arc + 2 * n_cap + 4));
        for (int i = 0; i <= n_arc; ++i) {
            const double ang = a0 + arc.sweep * (static_cast<double>(i) / static_cast<double>(n_arc));
            pts.push_back(snap_vec({arc.center.x + r_out * std::cos(ang), arc.center.y + r_out * std::sin(ang)}));
        }
        // Endcap at p1 from outer normal (a1) to inner normal (a1 + pi) going forward.
        const double cap1_dir = ccw ? kPi : -kPi;
        for (int i = 1; i < n_cap; ++i) {
            const double ang = a1 + cap1_dir * (static_cast<double>(i) / static_cast<double>(n_cap));
            pts.push_back(snap_vec({p1.x + stroke_radius * std::cos(ang), p1.y + stroke_radius * std::sin(ang)}));
        }
        for (int i = n_arc; i >= 0; --i) {
            const double ang = a0 + arc.sweep * (static_cast<double>(i) / static_cast<double>(n_arc));
            pts.push_back(snap_vec({arc.center.x + r_in * std::cos(ang), arc.center.y + r_in * std::sin(ang)}));
        }
        // Endcap at p0 from inner normal (a0 + pi) to outer normal (a0).
        const double cap0_dir = ccw ? kPi : -kPi;
        for (int i = 1; i < n_cap; ++i) {
            const double ang = a0 + kPi + cap0_dir * (static_cast<double>(i) / static_cast<double>(n_cap));
            pts.push_back(snap_vec({p0.x + stroke_radius * std::cos(ang), p0.y + stroke_radius * std::sin(ang)}));
        }
        pts = simplify_ring(std::move(pts));
        ensure_ccw(pts);
        return Shape::polygon(std::move(pts));
    }
    // Fallback for tight arcs (radius <= stroke_radius): circle covering the swept arc.
    return Shape::circle(arc.center, arc.radius + stroke_radius);
}

// ---------------------------------------------------------------------------
// FileFunction parsing helper (shared by .gbrjob, Gerber X2 %TF, and XNC)
// ---------------------------------------------------------------------------

void apply_file_function(const std::string& func_str, GerberFileRole& role, int& copper_index,
                         GerberDrillPlating& plating, int& span_from, int& span_to) {
    const auto parts = split_char(func_str, ',');
    if (parts.empty()) return;
    const std::string head = to_upper(parts[0]);
    if (head == "COPPER") {
        role = GerberFileRole::Copper;
        if (parts.size() >= 2 && (parts[1].size() >= 2) && (parts[1][0] == 'L' || parts[1][0] == 'l')) {
            int lnum = 0;
            if (parse_int_strict(parts[1].substr(1), lnum) && lnum >= 1) copper_index = lnum - 1;
        }
    } else if (head == "PROFILE") {
        role = GerberFileRole::Profile;
    } else if (head == "PLATED" || head == "NONPLATED" || head == "MIXEDPLATING") {
        role = GerberFileRole::Drill;
        if (head == "PLATED") plating = GerberDrillPlating::Plated;
        else if (head == "NONPLATED") plating = GerberDrillPlating::NonPlated;
        else plating = GerberDrillPlating::Unknown;
        if (parts.size() >= 3) {
            int f = 0, t = 0;
            if (parse_int_strict(parts[1], f) && parse_int_strict(parts[2], t) && f >= 1 && t >= 1) {
                span_from = std::min(f, t) - 1;
                span_to = std::max(f, t) - 1;
            }
        }
    } else if (head == "SOLDERMASK") {
        role = GerberFileRole::SolderMask;
    } else if (head == "LEGEND" || head == "SILKSCREEN") {
        role = GerberFileRole::Silkscreen;
    } else if (head == "PASTE") {
        role = GerberFileRole::Paste;
    }
}

std::string default_copper_layer_name(int index, int total) {
    if (index == 0) return "F.Cu";
    if (total >= 2 && index == total - 1) return "B.Cu";
    return "In" + std::to_string(index) + ".Cu";
}

// ---------------------------------------------------------------------------
// Profile outline extraction & ambiguity check
// ---------------------------------------------------------------------------

struct ProfileResult {
    bool valid = false;
    bool present = false;
    std::vector<std::vector<Vec2>> outlines;
    std::vector<std::vector<Vec2>> cutouts;
    std::string error;
};

ProfileResult extract_profile_contours(const std::vector<GerberProfileSegment>& segs,
                                       const std::vector<std::vector<Vec2>>& regions) {
    ProfileResult res;
    if (segs.empty() && regions.empty()) return res;
    res.present = true;

    std::vector<std::vector<Vec2>> loops;
    for (const auto& reg : regions) {
        auto s = simplify_ring(reg);
        if (s.size() < 3 || std::fabs(signed_area(s)) <= kAreaEpsUm2) {
            res.error = "Degenerate board profile region";
            return res;
        }
        loops.push_back(std::move(s));
    }

    if (!segs.empty()) {
        // Weld endpoints within 1.0 um and verify every vertex has degree 2.
        constexpr double kSnapUm = 1.0;
        std::vector<Vec2> verts;
        auto get_v = [&](Vec2 p) -> int {
            for (std::size_t i = 0; i < verts.size(); ++i)
                if (norm(verts[i] - p) <= kSnapUm) return static_cast<int>(i);
            verts.push_back(snap_vec(p));
            return static_cast<int>(verts.size() - 1);
        };
        std::vector<std::pair<int, int>> edges;
        std::map<std::pair<int, int>, int> edge_counts;
        for (const auto& s : segs) {
            if (norm(s.b - s.a) <= kWeldEpsUm) continue;
            const int u = get_v(s.a);
            const int v = get_v(s.b);
            if (u == v) continue;
            const auto key = std::make_pair(std::min(u, v), std::max(u, v));
            if (++edge_counts[key] > 1) {
                res.error = "Ambiguous board profile: duplicate edge";
                return res;
            }
            edges.push_back({u, v});
        }
        if (edges.empty()) {
            res.error = "Empty board profile";
            return res;
        }
        std::vector<std::vector<int>> adj(verts.size());
        for (std::size_t i = 0; i < edges.size(); ++i) {
            adj[static_cast<std::size_t>(edges[i].first)].push_back(static_cast<int>(i));
            adj[static_cast<std::size_t>(edges[i].second)].push_back(static_cast<int>(i));
        }
        for (std::size_t v = 0; v < verts.size(); ++v) {
            if (adj[v].size() != 2) {
                res.error = adj[v].size() == 1 ? "Ambiguous board profile: unclosed contour"
                                               : "Ambiguous board profile: branching contour";
                return res;
            }
        }
        std::vector<uint8_t> used_edge(edges.size(), 0);
        for (std::size_t e = 0; e < edges.size(); ++e) {
            if (used_edge[e]) continue;
            std::vector<Vec2> loop;
            int cur_e = static_cast<int>(e);
            int cur_v = edges[e].first;
            while (!used_edge[static_cast<std::size_t>(cur_e)]) {
                used_edge[static_cast<std::size_t>(cur_e)] = 1;
                loop.push_back(verts[static_cast<std::size_t>(cur_v)]);
                const int nxt_v =
                    (edges[static_cast<std::size_t>(cur_e)].first == cur_v)
                        ? edges[static_cast<std::size_t>(cur_e)].second
                        : edges[static_cast<std::size_t>(cur_e)].first;
                const auto& inc = adj[static_cast<std::size_t>(nxt_v)];
                cur_e = (inc[0] == cur_e) ? inc[1] : inc[0];
                cur_v = nxt_v;
            }
            auto simp = simplify_ring(std::move(loop));
            if (simp.size() < 3 || std::fabs(signed_area(simp)) <= kAreaEpsUm2) {
                res.error = "Degenerate board profile loop";
                return res;
            }
            loops.push_back(std::move(simp));
        }
    }

    // Check for self-intersections or pairwise intersecting loops.
    auto check_no_cross = [](const std::vector<Vec2>& a, const std::vector<Vec2>& b, bool same) -> bool {
        const std::size_t na = a.size(), nb = b.size();
        for (std::size_t i = 0; i < na; ++i) {
            const Vec2 a0 = a[i], a1 = a[(i + 1) % na];
            const std::size_t j_start = same ? i + 2 : 0;
            for (std::size_t j = j_start; j < nb; ++j) {
                if (same && i == 0 && j + 1 == na) continue;
                if (segments_intersect(a0, a1, b[j], b[(j + 1) % nb])) return false;
            }
        }
        return true;
    };
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (!check_no_cross(loops[i], loops[i], true)) {
            res.error = "Ambiguous board profile: self-intersecting loop";
            return res;
        }
        for (std::size_t j = i + 1; j < loops.size(); ++j) {
            if (!check_no_cross(loops[i], loops[j], false)) {
                res.error = "Ambiguous board profile: intersecting loops";
                return res;
            }
        }
    }

    // Classify loops by nesting depth: require exactly one outer loop (depth 0) and optional cutouts (depth 1).
    for (std::size_t i = 0; i < loops.size(); ++i) {
        int depth = 0;
        for (std::size_t j = 0; j < loops.size(); ++j) {
            if (i == j) continue;
            if (ring_strictly_inside_ring(loops[i], loops[j])) ++depth;
        }
        if (depth == 0) {
            ensure_ccw(loops[i]);
            res.outlines.push_back(loops[i]);
        } else if (depth == 1) {
            ensure_cw(loops[i]);
            res.cutouts.push_back(loops[i]);
        } else {
            res.error = "Ambiguous board profile: nested island inside cutout";
            return res;
        }
    }
    if (res.outlines.size() != 1) {
        res.error = res.outlines.empty() ? "Missing board profile outer loop"
                                         : "Ambiguous board profile: multiple outer outlines";
        return res;
    }
    res.valid = true;
    return res;
}

bool point_in_profile(Vec2 p, const std::vector<std::vector<Vec2>>& outlines,
                      const std::vector<std::vector<Vec2>>& cutouts, double tol_um) {
    if (outlines.empty()) return true;
    bool in_outer = false;
    for (const auto& o : outlines) {
        if (point_in_polygon(p, o) || dist_point_polyline_closed(p, o) <= tol_um) {
            in_outer = true;
            break;
        }
    }
    if (!in_outer) return false;
    for (const auto& c : cutouts) {
        if (point_in_polygon(p, c) && dist_point_polyline_closed(p, c) > tol_um) return false;
    }
    return true;
}

}  // namespace

std::vector<Shape> detail::plot_image(const std::vector<GerberShapeOp>& ops, const std::vector<Shape>& erase,
                                      InputBudget& budget) {
    std::vector<PolyOp> image;
    auto append = [&](const Shape& shape, GerberPolarity polarity) {
        auto& op = image.emplace_back();
        op.polarity = polarity;
        if (!shape_to_poly_rings(shape, op.outer, op.holes))
            throw std::invalid_argument("Degenerate aperture");
        op.bbox = ring_bbox(op.outer);
    };
    for (const auto& op : ops) append(op.shape, op.polarity);
    for (const auto& shape : erase) append(shape, GerberPolarity::Clear);
    std::vector<Shape> result;
    for (auto& island : compute_surviving_islands(image, budget))
        result.push_back(Shape::polygon(std::move(island.outer), island.holes));
    return result;
}

// ---------------------------------------------------------------------------
// 1. Parse .gbrjob or versioned manifest JSON
// ---------------------------------------------------------------------------

GerberJobSpec parse_gerber_job(std::string_view json_text, std::string source_name) {
    using kr::detail::JsonValue;
    using kr::detail::StrictJsonParser;

    GerberJobSpec spec;
    spec.source_name = std::move(source_name);
    spec.source_sha256 = input_sha256(json_text);

    JsonValue root;
    std::string err;
    if (!StrictJsonParser(json_text).parse(root, err) || root.kind != JsonValue::Kind::Object)
        throw std::invalid_argument("input.geometry: invalid Gerber job JSON: " + err);

    const auto& obj = root.obj_val;

    constexpr int kMaxGerberCopperLayers = 256;
    auto parse_bounded_int = [](double v, int lo, int hi, const char* msg) -> int {
        if (!std::isfinite(v) || v < static_cast<double>(lo) || v > static_cast<double>(hi))
            throw std::invalid_argument(msg);
        return static_cast<int>(std::llround(v));
    };

    // Versioned explicit manifest mode.
    if (auto it_ver = obj.find("manifest_version"); it_ver != obj.end()) {
        if (it_ver->second.kind != JsonValue::Kind::Number)
            throw std::invalid_argument("input.geometry: manifest_version must be a number");
        spec.manifest_version = static_cast<unsigned>(
            parse_bounded_int(it_ver->second.num_val, 0, 1000, "input.geometry: unsupported manifest_version"));
        if (spec.manifest_version != 1)
            throw std::invalid_argument("input.geometry: unsupported manifest_version");

        double unit_um = 1000.0;
        if (auto it_u = obj.find("unit"); it_u != obj.end() && it_u->second.kind == JsonValue::Kind::String) {
            const std::string u = to_upper(it_u->second.str_val);
            if (u == "MM") unit_um = 1000.0;
            else if (u == "IN" || u == "INCH") unit_um = 25400.0;
            else if (u == "UM") unit_um = 1.0;
            else throw std::invalid_argument("input.units: unknown manifest unit '" + it_u->second.str_val + "'");
        }
        if (auto it_tol = obj.find("registration_tolerance_um");
            it_tol != obj.end() && it_tol->second.kind == JsonValue::Kind::Number && it_tol->second.num_val >= 0.0) {
            spec.registration_tolerance_um = it_tol->second.num_val;
        }
        if (auto it_dnr = obj.find("drills_not_required");
            it_dnr != obj.end() && it_dnr->second.kind == JsonValue::Kind::Bool) {
            spec.drills_not_required = it_dnr->second.bool_val;
        }
        if (auto it_cl = obj.find("copper_layers");
            it_cl != obj.end() && it_cl->second.kind == JsonValue::Kind::Array) {
            for (const auto& item : it_cl->second.arr_val) {
                if (item.kind != JsonValue::Kind::String || item.str_val.empty())
                    throw std::invalid_argument("preflight.stack: invalid copper layer name");
                spec.copper_layer_names.push_back(item.str_val);
            }
            spec.copper_layer_count = static_cast<int>(spec.copper_layer_names.size());
        }
        if (auto it_files = obj.find("files"); it_files != obj.end() && it_files->second.kind == JsonValue::Kind::Array) {
            for (const auto& fval : it_files->second.arr_val) {
                if (fval.kind != JsonValue::Kind::Object)
                    throw std::invalid_argument("input.geometry: manifest file entry must be an object");
                const auto& fo = fval.obj_val;
                GerberManifestFile mf;
                if (auto p = fo.find("path"); p != fo.end() && p->second.kind == JsonValue::Kind::String)
                    mf.path = p->second.str_val;
                if (mf.path.empty()) throw std::invalid_argument("input.geometry: manifest file entry missing path");
                if (auto r = fo.find("role"); r != fo.end() && r->second.kind == JsonValue::Kind::String) {
                    const std::string rs = to_upper(r->second.str_val);
                    if (rs == "COPPER") mf.role = GerberFileRole::Copper;
                    else if (rs == "PROFILE" || rs == "OUTLINE") mf.role = GerberFileRole::Profile;
                    else if (rs == "DRILL") mf.role = GerberFileRole::Drill;
                    else if (rs == "SOLDERMASK" || rs == "SOLDER_MASK") mf.role = GerberFileRole::SolderMask;
                    else if (rs == "SILKSCREEN" || rs == "LEGEND") mf.role = GerberFileRole::Silkscreen;
                    else if (rs == "PASTE") mf.role = GerberFileRole::Paste;
                    else mf.role = GerberFileRole::Other;
                }
                if (auto l = fo.find("layer"); l != fo.end() && l->second.kind == JsonValue::Kind::String)
                    mf.name = l->second.str_val;
                if (auto ci = fo.find("copper_index"); ci != fo.end() && ci->second.kind == JsonValue::Kind::Number)
                    mf.copper_index = parse_bounded_int(ci->second.num_val, -1, kMaxGerberCopperLayers - 1,
                                                        "preflight.stack: copper_index out of range");
                if (mf.role == GerberFileRole::Copper && mf.copper_index < 0 && !mf.name.empty()) {
                    for (std::size_t idx = 0; idx < spec.copper_layer_names.size(); ++idx)
                        if (spec.copper_layer_names[idx] == mf.name) mf.copper_index = static_cast<int>(idx);
                }
                if (auto pl = fo.find("plating"); pl != fo.end() && pl->second.kind == JsonValue::Kind::String) {
                    const std::string ps = to_upper(pl->second.str_val);
                    if (ps == "PLATED" || ps == "PTH") mf.plating = GerberDrillPlating::Plated;
                    else if (ps == "NON_PLATED" || ps == "NONPLATED" || ps == "NPTH")
                        mf.plating = GerberDrillPlating::NonPlated;
                }
                if (auto sp = fo.find("span");
                    sp != fo.end() && sp->second.kind == JsonValue::Kind::Array && sp->second.arr_val.size() == 2 &&
                    sp->second.arr_val[0].kind == JsonValue::Kind::Number &&
                    sp->second.arr_val[1].kind == JsonValue::Kind::Number) {
                    const int a = parse_bounded_int(sp->second.arr_val[0].num_val, -1, kMaxGerberCopperLayers - 1,
                                                    "input.spans: manifest drill span out of range");
                    const int b = parse_bounded_int(sp->second.arr_val[1].num_val, -1, kMaxGerberCopperLayers - 1,
                                                    "input.spans: manifest drill span out of range");
                    mf.span_from = std::min(a, b);
                    mf.span_to = std::max(a, b);
                }
                if (auto req = fo.find("required"); req != fo.end() && req->second.kind == JsonValue::Kind::Bool)
                    mf.required = req->second.bool_val;
                if (auto orig = fo.find("origin");
                    orig != fo.end() && orig->second.kind == JsonValue::Kind::Array && orig->second.arr_val.size() == 2 &&
                    orig->second.arr_val[0].kind == JsonValue::Kind::Number &&
                    orig->second.arr_val[1].kind == JsonValue::Kind::Number) {
                    mf.has_declared_origin = true;
                    mf.declared_origin_um = snap_vec({orig->second.arr_val[0].num_val * unit_um,
                                                      orig->second.arr_val[1].num_val * unit_um});
                    check_point_um(mf.declared_origin_um);
                }
                spec.files.push_back(std::move(mf));
            }
        }
        if (auto it_st = obj.find("stackup"); it_st != obj.end() && it_st->second.kind == JsonValue::Kind::Array) {
            for (const auto& sv : it_st->second.arr_val) {
                if (sv.kind != JsonValue::Kind::Object) continue;
                const auto& so = sv.obj_val;
                GerberStackPly ply;
                if (auto t = so.find("type"); t != so.end() && t->second.kind == JsonValue::Kind::String)
                    ply.type = t->second.str_val;
                if (auto n = so.find("name"); n != so.end() && n->second.kind == JsonValue::Kind::String)
                    ply.name = n->second.str_val;
                if (auto th = so.find("thickness_um"); th != so.end() && th->second.kind == JsonValue::Kind::Number)
                    ply.thickness_um = th->second.num_val;
                if (auto m = so.find("material"); m != so.end() && m->second.kind == JsonValue::Kind::String)
                    ply.material = m->second.str_val;
                if (auto er = so.find("epsilon_r"); er != so.end() && er->second.kind == JsonValue::Kind::Number)
                    ply.epsilon_r = er->second.num_val;
                spec.stackup.push_back(std::move(ply));
            }
        }
        return spec;
    }

    // Standard Ucamco .gbrjob JSON mode.
    if (auto it_gs = obj.find("GeneralSpecs"); it_gs != obj.end() && it_gs->second.kind == JsonValue::Kind::Object) {
        const auto& gs = it_gs->second.obj_val;
        if (auto ln = gs.find("LayerNumber"); ln != gs.end() && ln->second.kind == JsonValue::Kind::Number)
            spec.copper_layer_count = parse_bounded_int(ln->second.num_val, 0, kMaxGerberCopperLayers,
                                                        "preflight.stack: LayerNumber out of range");
        if (auto sz = gs.find("Size"); sz != gs.end() && sz->second.kind == JsonValue::Kind::Object) {
            const auto& so = sz->second.obj_val;
            auto ix = so.find("X"), iy = so.find("Y");
            if (ix != so.end() && iy != so.end() && ix->second.kind == JsonValue::Kind::Number &&
                iy->second.kind == JsonValue::Kind::Number) {
                spec.has_size = true;
                spec.size_x_um = snap_um(ix->second.num_val * 1000.0);
                spec.size_y_um = snap_um(iy->second.num_val * 1000.0);
                check_coord_um(spec.size_x_um);
                check_coord_um(spec.size_y_um);
            }
        }
    }
    if (auto it_ms = obj.find("MaterialStackup"); it_ms != obj.end() && it_ms->second.kind == JsonValue::Kind::Array) {
        for (const auto& pv : it_ms->second.arr_val) {
            if (pv.kind != JsonValue::Kind::Object) continue;
            const auto& po = pv.obj_val;
            GerberStackPly ply;
            if (auto t = po.find("Type"); t != po.end() && t->second.kind == JsonValue::Kind::String)
                ply.type = t->second.str_val;
            if (auto n = po.find("Name"); n != po.end() && n->second.kind == JsonValue::Kind::String)
                ply.name = n->second.str_val;
            if (auto th = po.find("Thickness"); th != po.end() && th->second.kind == JsonValue::Kind::Number)
                ply.thickness_um = snap_um(th->second.num_val * 1000.0);
            if (auto m = po.find("Material"); m != po.end() && m->second.kind == JsonValue::Kind::String)
                ply.material = m->second.str_val;
            if (auto er = po.find("EpsilonR"); er != po.end() && er->second.kind == JsonValue::Kind::Number)
                ply.epsilon_r = er->second.num_val;
            if (to_upper(ply.type) == "COPPER" && !ply.name.empty()) spec.copper_layer_names.push_back(ply.name);
            spec.stackup.push_back(std::move(ply));
        }
    }
    if (auto it_fa = obj.find("FilesAttributes"); it_fa != obj.end() && it_fa->second.kind == JsonValue::Kind::Array) {
        for (const auto& fv : it_fa->second.arr_val) {
            if (fv.kind != JsonValue::Kind::Object) continue;
            const auto& fo = fv.obj_val;
            GerberManifestFile mf;
            if (auto p = fo.find("Path"); p != fo.end() && p->second.kind == JsonValue::Kind::String)
                mf.path = p->second.str_val;
            if (mf.path.empty()) throw std::invalid_argument("input.geometry: FilesAttributes entry missing Path");
            if (auto ff = fo.find("FileFunction"); ff != fo.end() && ff->second.kind == JsonValue::Kind::String)
                apply_file_function(ff->second.str_val, mf.role, mf.copper_index, mf.plating, mf.span_from, mf.span_to);
            if (auto req = fo.find("Required"); req != fo.end() && req->second.kind == JsonValue::Kind::Bool)
                mf.required = req->second.bool_val;
            if (auto orig = fo.find("OriginMm");
                orig != fo.end() && orig->second.kind == JsonValue::Kind::Array && orig->second.arr_val.size() == 2 &&
                orig->second.arr_val[0].kind == JsonValue::Kind::Number &&
                orig->second.arr_val[1].kind == JsonValue::Kind::Number) {
                mf.has_declared_origin = true;
                mf.declared_origin_um = snap_vec({orig->second.arr_val[0].num_val * 1000.0,
                                                  orig->second.arr_val[1].num_val * 1000.0});
                check_point_um(mf.declared_origin_um);
            }
            spec.files.push_back(std::move(mf));
        }
    } else {
        throw std::invalid_argument("input.geometry: Gerber job file missing FilesAttributes or manifest_version");
    }

    if (spec.copper_layer_count <= 0) {
        int max_idx = -1;
        for (const auto& mf : spec.files)
            if (mf.role == GerberFileRole::Copper && mf.copper_index > max_idx) max_idx = mf.copper_index;
        spec.copper_layer_count = max_idx + 1;
    }
    return spec;
}

// ---------------------------------------------------------------------------
// 2. Parse RS-274X + X2/X3 Gerber layer
// ---------------------------------------------------------------------------

GerberLayerData parse_gerber_layer(std::string_view text, std::string source_name, InputBudget& budget,
                                   bool keep_profile, bool inspection) {
    budget.member(text.size(), text.size());
    GerberLayerData out;
    out.path = std::move(source_name);
    out.sha256 = input_sha256(text);

    // Tokenize into extended commands (%...%) and normal data blocks (...*).
    struct Token {
        bool extended = false;
        std::string text;
    };
    std::vector<Token> tokens;
    std::size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
        if (pos >= text.size()) break;
        if (text[pos] == '%') {
            ++pos;
            const std::size_t start = pos;
            while (pos < text.size() && text[pos] != '%') ++pos;
            if (pos >= text.size()) throw std::invalid_argument("input.geometry: unterminated Gerber extended command");
            tokens.push_back({true, std::string(text.substr(start, pos - start))});
            ++pos;
        } else {
            const std::size_t start = pos;
            while (pos < text.size() && text[pos] != '*' && text[pos] != '%') ++pos;
            if (pos >= text.size() || text[pos] != '*')
                throw std::invalid_argument("input.geometry: unterminated Gerber data block");
            std::string blk;
            blk.reserve(pos - start);
            for (std::size_t k = start; k < pos; ++k) {
                if (text[k] != '\r' && text[k] != '\n') blk.push_back(text[k]);
            }
            if (!blk.empty()) tokens.push_back({false, std::move(blk)});
            ++pos;
        }
    }

    // Parser modal state.
    bool has_unit = false;
    double unit_um = 0.0;
    bool has_fs = false;
    bool omit_trailing = false;
    bool incremental = false;
    int x_int = 0, x_dec = 0, y_int = 0, y_dec = 0;

    GerberPolarity polarity = GerberPolarity::Dark;
    MirrorMode mirror = MirrorMode::None;
    double rot_deg = 0.0;
    double scale = 1.0;

    enum class Interp { Linear, ArcCW, ArcCCW };
    Interp interp = Interp::Linear;
    bool multi_quadrant = true;
    bool in_region = false;
    std::vector<Vec2> region_pts;

    Vec2 cur_pos{0.0, 0.0};
    int cur_aper = -1;
    std::map<std::string, MacroDef> macros;
    std::map<int, Aperture> apertures;
    std::map<std::string, std::string> aper_attrs;
    std::map<std::string, std::string> obj_attrs;

    // Step-and-repeat state.
    bool sr_active = false;
    std::size_t sr_x = 1, sr_y = 1;
    double sr_dx_um = 0.0, sr_dy_um = 0.0;
    std::vector<GerberShapeOp> sr_ops;
    std::vector<GerberProfileSegment> sr_prof_segs;
    std::vector<GerberProfileDraw> sr_draws;
    std::vector<std::vector<Vec2>> sr_prof_regs;

    auto emit_op = [&](GerberShapeOp op) {
        budget.expand(1, 1);
        if (inspection) {
            budget.expand(op.shape.pts.size(), 1);
            for (const auto& hole : op.shape.holes) budget.expand(hole.pts.size() + 1, 1);
        }
        const Box bb = op.shape.bbox();
        if (!bb.empty()) {
            check_coord_um(bb.x0);
            check_coord_um(bb.y0);
            check_coord_um(bb.x1);
            check_coord_um(bb.y1);
        }
        if (sr_active) {
            sr_ops.push_back(std::move(op));
        } else {
            out.bbox_um.add(bb);
            out.ops.push_back(std::move(op));
        }
    };

    auto emit_profile_seg = [&](Vec2 a, Vec2 b) {
        if (sr_active) sr_prof_segs.push_back({a, b});
        else out.profile_segments.push_back({a, b});
    };

    auto emit_profile_reg = [&](std::vector<Vec2> pts) {
        if (sr_active) sr_prof_regs.push_back(std::move(pts));
        else out.profile_regions.push_back(std::move(pts));
    };

    auto flush_sr = [&]() {
        if (!sr_active) return;
        sr_active = false;
        const std::size_t max_sz = std::numeric_limits<std::size_t>::max();
        if (sr_x == 0 || sr_y == 0 || sr_x > max_sz / sr_y)
            throw std::length_error("input.limit: step-and-repeat count overflow");
        const std::size_t repeats = sr_x * sr_y;
        const std::size_t per_repeat = std::max<std::size_t>(
            1, sr_ops.size() + sr_prof_segs.size() + sr_prof_regs.size() + sr_draws.size());
        budget.expand(repeats, per_repeat);
        for (std::size_t ix = 0; ix < sr_x; ++ix) {
            for (std::size_t iy = 0; iy < sr_y; ++iy) {
                const Vec2 off = snap_vec({static_cast<double>(ix) * sr_dx_um, static_cast<double>(iy) * sr_dy_um});
                check_point_um(off);
                const Transform tr{off, 0.0, false};
                for (const auto& op : sr_ops) {
                    GerberShapeOp copy = op;
                    copy.shape = tr.apply(op.shape);
                    copy.anchor_um = snap_vec(op.anchor_um + off);
                    check_point_um(copy.anchor_um);
                    const Box bb = copy.shape.bbox();
                    if (!bb.empty()) {
                        check_coord_um(bb.x0);
                        check_coord_um(bb.y0);
                        check_coord_um(bb.x1);
                        check_coord_um(bb.y1);
                    }
                    out.bbox_um.add(bb);
                    out.ops.push_back(std::move(copy));
                }
                for (const auto& draw : sr_draws)
                    out.profile_draws.push_back({snap_vec(draw.a + off), snap_vec(draw.b + off),
                                                 snap_vec(draw.center + off), draw.direction});
                for (const auto& seg : sr_prof_segs)
                    out.profile_segments.push_back({snap_vec(seg.a + off), snap_vec(seg.b + off)});
                for (const auto& reg : sr_prof_regs) {
                    std::vector<Vec2> shifted;
                    shifted.reserve(reg.size());
                    for (Vec2 p : reg) shifted.push_back(snap_vec(p + off));
                    out.profile_regions.push_back(std::move(shifted));
                }
            }
        }
        sr_ops.clear();
        sr_prof_segs.clear();
        sr_draws.clear();
        sr_prof_regs.clear();
    };

    auto attach_obj_attrs = [&](GerberShapeOp& op, const Aperture* ap) {
        if (auto it = obj_attrs.find(".N"); it != obj_attrs.end()) op.net_attr = it->second;
        if (auto it = obj_attrs.find(".C"); it != obj_attrs.end()) op.component_attr = it->second;
        if (auto it = obj_attrs.find(".P"); it != obj_attrs.end()) op.pin_attr = it->second;
        if (ap) op.aper_function = ap->aper_function;
    };

    auto close_region_contour = [&]() {
        if (region_pts.size() >= 3) {
            auto simp = simplify_ring(std::move(region_pts));
            if (simp.size() >= 3 && std::fabs(signed_area(simp)) > kAreaEpsUm2) {
                ensure_ccw(simp);
                emit_profile_reg(simp);
                GerberShapeOp op;
                op.polarity = polarity;
                op.shape = Shape::polygon(std::move(simp));
                op.is_region = true;
                op.anchor_um = op.shape.pts.front();
                attach_obj_attrs(op, nullptr);
                emit_op(std::move(op));
            }
        }
        region_pts.clear();
    };

    for (const auto& tok : tokens) {
        if (tok.extended) {
            // Split extended command on '*' for AM or single-block commands.
            const std::string raw = trim(tok.text);
            if (raw.size() < 2) continue;
            const std::string cmd2 = raw.substr(0, 2);

            if (cmd2 == "AM") {
                // Aperture macro: %AM<name>*<blk1>*<blk2>*%
                std::vector<std::string> blocks;
                std::size_t bpos = 2;
                while (bpos < raw.size()) {
                    const std::size_t star = raw.find('*', bpos);
                    if (star == std::string::npos) break;
                    blocks.push_back(trim(raw.substr(bpos, star - bpos)));
                    bpos = star + 1;
                }
                if (!blocks.empty() && !blocks[0].empty()) {
                    MacroDef md;
                    md.name = blocks[0];
                    md.blocks.assign(blocks.begin() + 1, blocks.end());
                    macros[md.name] = std::move(md);
                }
                continue;
            }

            // Strip trailing '*' for all other extended commands.
            std::string body = raw;
            while (!body.empty() && (body.back() == '*' || std::isspace(static_cast<unsigned char>(body.back()))))
                body.pop_back();

            if (cmd2 == "FS") {
                if (body.size() < 10)
                    throw std::invalid_argument("input.units: malformed Gerber %FS command");
                // %FSLA...% or %FSTA...%
                const char zs = body[2];
                const char mode = body[3];
                if (zs != 'L' && zs != 'T')
                    throw std::invalid_argument("input.units: unsupported Gerber zero suppression");
                if (mode != 'A' && mode != 'I')
                    throw std::invalid_argument("input.units: unsupported Gerber coordinate mode");
                omit_trailing = (zs == 'T');
                incremental = (mode == 'I');
                const std::size_t xpos = body.find('X', 4);
                const std::size_t ypos = body.find('Y', 4);
                if (xpos == std::string::npos || ypos == std::string::npos || xpos + 2 >= body.size() ||
                    ypos + 2 >= body.size())
                    throw std::invalid_argument("input.units: malformed Gerber %FS command");
                x_int = body[xpos + 1] - '0';
                x_dec = body[xpos + 2] - '0';
                y_int = body[ypos + 1] - '0';
                y_dec = body[ypos + 2] - '0';
                if (x_int < 1 || x_int > 7 || x_dec < 1 || x_dec > 7 || y_int < 1 || y_int > 7 || y_dec < 1 || y_dec > 7)
                    throw std::invalid_argument("input.units: out-of-range Gerber %FS format");
                has_fs = true;
                out.has_format = true;
            } else if (cmd2 == "MO") {
                const std::string u = to_upper(body.substr(2));
                if (u == "MM") {
                    unit_um = 1000.0;
                    out.unit = "mm";
                    has_unit = true;
                } else if (u == "IN") {
                    unit_um = 25400.0;
                    out.unit = "in";
                    has_unit = true;
                } else {
                    throw std::invalid_argument("input.units: unknown Gerber unit '" + u + "'");
                }
            } else if (cmd2 == "LP" && body.size() >= 3) {
                if (body[2] == 'D') polarity = GerberPolarity::Dark;
                else if (body[2] == 'C') polarity = GerberPolarity::Clear;
            } else if (cmd2 == "LM" && body.size() >= 3) {
                const std::string m = to_upper(body.substr(2));
                if (m == "N") mirror = MirrorMode::None;
                else if (m == "X") mirror = MirrorMode::X;
                else if (m == "Y") mirror = MirrorMode::Y;
                else if (m == "XY") mirror = MirrorMode::XY;
            } else if (cmd2 == "LR" && body.size() >= 3) {
                double deg = 0.0;
                if (!parse_double_strict(body.substr(2), deg))
                    throw std::invalid_argument("input.geometry: invalid %LR rotation");
                rot_deg = deg;
            } else if (cmd2 == "LS" && body.size() >= 3) {
                double sc = 0.0;
                if (!parse_double_strict(body.substr(2), sc) || sc <= 0.0 || sc > 1e6)
                    throw std::invalid_argument("input.geometry: invalid %LS scale");
                scale = sc;
            } else if (cmd2 == "TF" && body.size() >= 3) {
                const std::string rest = body.substr(2);
                const std::size_t comma = rest.find(',');
                const std::string key = comma == std::string::npos ? rest : rest.substr(0, comma);
                const std::string val = comma == std::string::npos ? "" : rest.substr(comma + 1);
                out.file_attributes[key] = val;
                if (key == ".FileFunction") {
                    GerberDrillPlating pl = GerberDrillPlating::Unknown;
                    int sf = -1, st = -1;
                    apply_file_function(val, out.role, out.copper_index, pl, sf, st);
                } else if (key == ".FilePolarity" && to_upper(val) == "NEGATIVE") {
                    out.file_polarity_negative = true;
                }
            } else if (cmd2 == "TA" && body.size() >= 3) {
                const std::string rest = body.substr(2);
                const std::size_t comma = rest.find(',');
                const std::string key = comma == std::string::npos ? rest : rest.substr(0, comma);
                const std::string val = comma == std::string::npos ? "" : rest.substr(comma + 1);
                aper_attrs[key] = val;
            } else if (cmd2 == "TO" && body.size() >= 3) {
                const std::string rest = body.substr(2);
                const std::size_t comma = rest.find(',');
                const std::string key = comma == std::string::npos ? rest : rest.substr(0, comma);
                const std::string val = comma == std::string::npos ? "" : rest.substr(comma + 1);
                obj_attrs[key] = val;
            } else if (cmd2 == "TD") {
                const std::string key = trim(body.substr(2));
                if (key.empty()) {
                    aper_attrs.clear();
                    obj_attrs.clear();
                } else {
                    aper_attrs.erase(key);
                    obj_attrs.erase(key);
                }
            } else if (cmd2 == "SR") {
                flush_sr();
                const std::string rest = body.substr(2);
                if (!rest.empty()) {
                    std::size_t nx = 1, ny = 1;
                    double dx = 0.0, dy = 0.0;
                    std::size_t p = 0;
                    while (p < rest.size()) {
                        const char tag = rest[p++];
                        const std::size_t num_start = p;
                        while (p < rest.size() && rest[p] != 'X' && rest[p] != 'Y' && rest[p] != 'I' && rest[p] != 'J')
                            ++p;
                        const std::string_view val_sv = std::string_view(rest).substr(num_start, p - num_start);
                        if (tag == 'X' || tag == 'Y') {
                            std::uint64_t cnt = 0;
                            const auto r = std::from_chars(val_sv.data(), val_sv.data() + val_sv.size(), cnt);
                            if (r.ec != std::errc{} || r.ptr != val_sv.data() + val_sv.size() || cnt == 0)
                                throw std::invalid_argument("input.geometry: invalid %SR repeat count");
                            if (cnt > budget.primitives)
                                throw std::length_error("input.limit: step-and-repeat count exceeds budget");
                            if (tag == 'X') nx = static_cast<std::size_t>(cnt);
                            else ny = static_cast<std::size_t>(cnt);
                        } else if (tag == 'I' || tag == 'J') {
                            double v = 0.0;
                            if (!has_unit || !parse_decimal_um(val_sv, unit_um, v))
                                throw std::invalid_argument("input.geometry: invalid %SR step distance");
                            if (tag == 'I') dx = v;
                            else dy = v;
                        }
                    }
                    // Pre-check repeat product before buffering.
                    if (nx > budget.primitives / ny)
                        throw std::length_error("input.limit: step-and-repeat count exceeds budget");
                    if (nx > 1 || ny > 1) {
                        sr_active = true;
                        sr_x = nx;
                        sr_y = ny;
                        sr_dx_um = dx;
                        sr_dy_um = dy;
                    }
                }
            } else if (body.size() >= 4 && body.substr(0, 3) == "ADD") {
                if (!has_unit) throw std::invalid_argument("input.units: aperture defined before %MO unit");
                std::size_t p = 3;
                while (p < body.size() && std::isdigit(static_cast<unsigned char>(body[p]))) ++p;
                int dcode = 0;
                if (!parse_int_strict(body.substr(3, p - 3), dcode) || dcode < 10)
                    throw std::invalid_argument("input.geometry: invalid aperture D-code");
                const std::size_t comma = body.find(',', p);
                const std::string tname = comma == std::string::npos ? body.substr(p) : body.substr(p, comma - p);
                const std::string pstr = comma == std::string::npos ? "" : body.substr(comma + 1);
                std::vector<double> params;
                if (!pstr.empty()) {
                    for (const auto& s : split_char(pstr, 'X')) {
                        double v = 0.0;
                        if (!parse_double_strict(s, v))
                            throw std::invalid_argument("input.geometry: invalid aperture parameter");
                        params.push_back(v);
                    }
                }
                Aperture ap;
                if (auto it_af = aper_attrs.find(".AperFunction"); it_af != aper_attrs.end())
                    ap.aper_function = it_af->second;
                if (tname == "C" && !params.empty()) {
                    ap.kind = Aperture::Kind::Circle;
                    ap.d1 = snap_um(params[0] * unit_um);
                    check_coord_um(ap.d1);
                    if (params.size() >= 2) {
                        ap.hole_dia = snap_um(params[1] * unit_um);
                        check_coord_um(ap.hole_dia);
                    }
                } else if (tname == "R" && params.size() >= 2) {
                    ap.kind = Aperture::Kind::Rect;
                    ap.d1 = snap_um(params[0] * unit_um);
                    ap.d2 = snap_um(params[1] * unit_um);
                    check_coord_um(ap.d1);
                    check_coord_um(ap.d2);
                    if (params.size() >= 3) {
                        ap.hole_dia = snap_um(params[2] * unit_um);
                        check_coord_um(ap.hole_dia);
                    }
                } else if (tname == "O" && params.size() >= 2) {
                    ap.kind = Aperture::Kind::Obround;
                    ap.d1 = snap_um(params[0] * unit_um);
                    ap.d2 = snap_um(params[1] * unit_um);
                    check_coord_um(ap.d1);
                    check_coord_um(ap.d2);
                    if (params.size() >= 3) {
                        ap.hole_dia = snap_um(params[2] * unit_um);
                        check_coord_um(ap.hole_dia);
                    }
                } else if (tname == "P" && params.size() >= 2) {
                    ap.kind = Aperture::Kind::Polygon;
                    ap.d1 = snap_um(params[0] * unit_um);
                    check_coord_um(ap.d1);
                    if (!std::isfinite(params[1]) || params[1] < 3.0 || params[1] > 4096.0)
                        throw std::invalid_argument("input.geometry: polygon aperture vertex count out of range");
                    ap.d2 = params[1];
                    if (params.size() >= 3) ap.rot_deg = params[2];
                    if (params.size() >= 4) {
                        ap.hole_dia = snap_um(params[3] * unit_um);
                        check_coord_um(ap.hole_dia);
                    }
                } else if (auto it_m = macros.find(tname); it_m != macros.end()) {
                    ap.kind = Aperture::Kind::Macro;
                    if (inspection) budget.expand(it_m->second.blocks.size(), 64);
                    ap.macro_shapes = instantiate_macro(it_m->second, params, unit_um, budget, inspection);
                    if (inspection && ap.macro_shapes.empty())
                        throw std::invalid_argument("Unsupported aperture macro " + tname);
                } else {
                    throw std::invalid_argument("input.geometry: unknown aperture type '" + tname + "'");
                }
                apertures[dcode] = std::move(ap);
            }
            continue;
        }

        // Normal data block.
        const std::string blk = trim(tok.text);
        if (blk.empty()) continue;
        if (blk.size() >= 3 && (blk.substr(0, 3) == "G04" || blk.substr(0, 3) == "g04")) continue;
        if (blk == "M02" || blk == "M00") {
            if (in_region) close_region_contour();
            flush_sr();
            break;
        }

        // Parse commands and coordinate words within the block.
        bool has_x = false, has_y = false, has_i = false, has_j = false;
        double nx = cur_pos.x, ny = cur_pos.y, iv = 0.0, jv = 0.0;
        int d_op = -1;
        std::size_t p = 0;
        while (p < blk.size()) {
            while (p < blk.size() && std::isspace(static_cast<unsigned char>(blk[p]))) ++p;
            if (p >= blk.size()) break;
            const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(blk[p++])));
            const std::size_t start = p;
            while (p < blk.size() && (std::isdigit(static_cast<unsigned char>(blk[p])) || blk[p] == '+' ||
                                      blk[p] == '-' || blk[p] == '.'))
                ++p;
            const std::string_view val = std::string_view(blk).substr(start, p - start);
            if (c == 'G') {
                int g = -1;
                if (!parse_int_strict(val, g)) continue;
                switch (g) {
                    case 1: interp = Interp::Linear; break;
                    case 2: interp = Interp::ArcCW; break;
                    case 3: interp = Interp::ArcCCW; break;
                    case 36:
                        in_region = true;
                        region_pts.clear();
                        break;
                    case 37:
                        close_region_contour();
                        in_region = false;
                        break;
                    case 70:
                        if (!has_unit) {
                            unit_um = 25400.0;
                            out.unit = "in";
                            has_unit = true;
                        }
                        break;
                    case 71:
                        if (!has_unit) {
                            unit_um = 1000.0;
                            out.unit = "mm";
                            has_unit = true;
                        }
                        break;
                    case 74: multi_quadrant = false; break;
                    case 75: multi_quadrant = true; break;
                    default: break;
                }
            } else if (c == 'D') {
                int d = -1;
                if (!parse_int_strict(val, d)) continue;
                if (d >= 10) cur_aper = d;
                else d_op = d;
            } else if (c == 'X' || c == 'Y' || c == 'I' || c == 'J') {
                if (!has_unit || !has_fs)
                    throw std::invalid_argument("input.units: coordinate before %MO/%FS specification");
                double v = 0.0;
                const int idig = (c == 'X' || c == 'I') ? x_int : y_int;
                const int ddig = (c == 'X' || c == 'I') ? x_dec : y_dec;
                if (!parse_fixed_coord_um(val, idig, ddig, omit_trailing, unit_um, v))
                    throw std::invalid_argument("input.geometry: invalid Gerber coordinate");
                if (c == 'X') {
                    nx = incremental ? snap_um(cur_pos.x + v) : v;
                    has_x = true;
                } else if (c == 'Y') {
                    ny = incremental ? snap_um(cur_pos.y + v) : v;
                    has_y = true;
                } else if (c == 'I') {
                    iv = v;
                    has_i = true;
                } else {
                    jv = v;
                    has_j = true;
                }
            }
        }

        const Vec2 target{nx, ny};
        check_point_um(target);
        if (d_op == 2) {
            if (in_region && region_pts.size() >= 3) close_region_contour();
            cur_pos = target;
            if (in_region) region_pts = {cur_pos};
        } else if (d_op == 1 || (d_op < 0 && (has_x || has_y || has_i || has_j))) {
            ArcSpec arc;
            const bool ccw = interp == Interp::ArcCCW;
            if (interp != Interp::Linear)
                arc = resolve_gerber_arc(cur_pos, target, iv, jv, ccw, multi_quadrant);
            if (keep_profile) {
                GerberProfileDraw draw{cur_pos, target, {}};
                if (interp != Interp::Linear) {
                    if (!arc.valid) throw std::invalid_argument("input.geometry: invalid Gerber profile arc");
                    draw.center = arc.center;
                    draw.direction = ccw ? 1 : -1;
                }
                (sr_active ? sr_draws : out.profile_draws).push_back(draw);
            }
            if (in_region) {
                if (region_pts.empty()) region_pts.push_back(cur_pos);
                if (interp == Interp::Linear) {
                    budget.expand(1, 1);
                    region_pts.push_back(target);
                } else {
                    if (arc.valid) {
                        auto pts = sample_arc_points(arc, cur_pos, target);
                        budget.expand(pts.size(), 1);
                        for (std::size_t k = 1; k < pts.size(); ++k) region_pts.push_back(pts[k]);
                    } else {
                        budget.expand(1, 1);
                        region_pts.push_back(target);
                    }
                }
                cur_pos = target;
            } else {
                auto it_ap = apertures.find(cur_aper);
                if (it_ap == apertures.end())
                    throw std::invalid_argument("input.geometry: draw without selected aperture");
                const Aperture& ap = it_ap->second;
                if (interp == Interp::Linear) {
                    emit_profile_seg(cur_pos, target);
                    GerberShapeOp op;
                    op.polarity = polarity;
                    op.anchor_um = cur_pos;
                    attach_obj_attrs(op, &ap);
                    if (ap.kind == Aperture::Kind::Circle) {
                        const double r = snap_um(ap.d1 * 0.5 * scale);
                        if (r > 0.0) {
                            op.shape = Shape::capsule(cur_pos, target, r);
                            emit_op(std::move(op));
                        }
                    } else {
                        auto s0 = aperture_flash_shapes(ap, scale, mirror, rot_deg, cur_pos);
                        auto s1 = aperture_flash_shapes(ap, scale, mirror, rot_deg, target);
                        std::vector<Vec2> hull_pts;
                        for (const auto& s : s0) {
                            std::vector<Vec2> o;
                            std::vector<std::vector<Vec2>> h;
                            if (shape_to_poly_rings(s, o, h)) hull_pts.insert(hull_pts.end(), o.begin(), o.end());
                        }
                        for (const auto& s : s1) {
                            std::vector<Vec2> o;
                            std::vector<std::vector<Vec2>> h;
                            if (shape_to_poly_rings(s, o, h)) hull_pts.insert(hull_pts.end(), o.begin(), o.end());
                        }
                        auto hull = convex_hull(std::move(hull_pts));
                        if (hull.size() >= 3) {
                            op.shape = Shape::polygon(std::move(hull));
                            emit_op(std::move(op));
                        }
                    }
                } else {
                    if (!arc.valid) throw std::invalid_argument("input.geometry: invalid Gerber circular arc");
                    auto pts = sample_arc_points(arc, cur_pos, target);
                    for (std::size_t k = 0; k + 1 < pts.size(); ++k) emit_profile_seg(pts[k], pts[k + 1]);
                    const double r = snap_um(ap.d1 * 0.5 * scale);
                    if (r > 0.0) {
                        GerberShapeOp op;
                        op.polarity = polarity;
                        op.shape = stroked_arc_shape(arc, cur_pos, target, r);
                        op.is_arc = true;
                        op.anchor_um = cur_pos;
                        attach_obj_attrs(op, &ap);
                        emit_op(std::move(op));
                    }
                }
                cur_pos = target;
            }
        } else if (d_op == 3) {
            cur_pos = target;
            auto it_ap = apertures.find(cur_aper);
            if (it_ap == apertures.end())
                throw std::invalid_argument("input.geometry: flash without selected aperture");
            const Aperture& ap = it_ap->second;
            auto shapes = aperture_flash_shapes(ap, scale, mirror, rot_deg, cur_pos);
            for (auto& s : shapes) {
                GerberShapeOp op;
                op.polarity = polarity;
                op.shape = std::move(s);
                op.is_flash = true;
                op.anchor_um = cur_pos;
                attach_obj_attrs(op, &ap);
                emit_op(std::move(op));
            }
        }
    }

    if (in_region) close_region_contour();
    flush_sr();
    if (has_unit && has_fs) out.precision_um = unit_um / pow10_int(std::min(x_dec, y_dec));
    return out;
}

// ---------------------------------------------------------------------------
// 3. Parse XNC / Excellon drill file
// ---------------------------------------------------------------------------

GerberDrillData parse_excellon_drill(std::string_view text, std::string source_name, InputBudget& budget,
                                     int num_copper_layers) {
    budget.member(text.size(), text.size());
    GerberDrillData out;
    out.path = std::move(source_name);
    out.sha256 = input_sha256(text);

    bool has_unit = false;
    double unit_um = 0.0;
    bool retain_leading = false;  // Excellon TZ = retain trailing (omit leading); LZ = retain leading (omit trailing)
    int int_digits = 3;
    int dec_digits = 3;
    bool has_explicit_format = false;
    bool incremental = false;
    bool in_header = false;
    bool in_routing_mode = false;
    bool routing_down = false;
    enum class RouteInterp { Linear, ArcCw, ArcCcw };
    RouteInterp route_interp = RouteInterp::Linear;

    struct ActiveRouteCut {
        int tool_id = 0;
        double diameter_um = 0.0;
        Vec2 start_um{};
        Vec2 end_um{};
        std::vector<std::pair<Vec2, Vec2>> linear_moves;
        int move_count = 0;
        bool has_arc = false;
        std::string net_attr;
        std::string component_attr;
        std::string pin_attr;
    };
    ActiveRouteCut active_cut;
    int next_cut_id = 0;

    std::map<int, double> tool_dia_um;
    int cur_tool = 0;
    Vec2 cur_pos{0.0, 0.0};
    std::map<std::string, std::string> obj_attrs;

    auto g_code_prefix = [](std::string_view sv, std::string_view code) {
        return sv.rfind(code, 0) == 0 &&
               (sv.size() == code.size() || !std::isdigit(static_cast<unsigned char>(sv[code.size()])));
    };

    auto parse_format_mask = [&](std::string_view mask) {
        const std::size_t dot = mask.find('.');
        if (dot == std::string_view::npos) return;
        const int id = static_cast<int>(dot);
        const int dd = static_cast<int>(mask.size() - dot - 1);
        if (id >= 1 && id <= 6 && dd >= 1 && dd <= 6) {
            int_digits = id;
            dec_digits = dd;
            has_explicit_format = true;
        }
    };

    auto parse_xy = [&](std::string_view s, Vec2& pos_out) -> bool {
        bool any = false;
        double x = cur_pos.x, y = cur_pos.y;
        std::size_t p = 0;
        while (p < s.size()) {
            const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(s[p++])));
            if (c != 'X' && c != 'Y') continue;
            const std::size_t start = p;
            while (p < s.size() && (std::isdigit(static_cast<unsigned char>(s[p])) || s[p] == '+' || s[p] == '-' ||
                                    s[p] == '.'))
                ++p;
            const std::string_view tok = s.substr(start, p - start);
            if (!has_unit) throw std::invalid_argument("input.units: Excellon coordinate before METRIC/INCH unit");
            double v = 0.0;
            if (!parse_fixed_coord_um(tok, int_digits, dec_digits, retain_leading, unit_um, v))
                throw std::invalid_argument("input.geometry: invalid Excellon coordinate");
            if (c == 'X') x = incremental ? snap_um(cur_pos.x + v) : v;
            else y = incremental ? snap_um(cur_pos.y + v) : v;
            any = true;
        }
        if (any) {
            pos_out = {x, y};
            check_point_um(pos_out);
        }
        return any;
    };

    auto require_cur_tool_dia = [&]() -> double {
        auto it = tool_dia_um.find(cur_tool);
        if (it == tool_dia_um.end() || it->second <= 0.0)
            throw std::invalid_argument("input.spans: drill hit without defined tool");
        return it->second;
    };

    auto push_hole_record = [&](Vec2 a, Vec2 b, bool is_slot, int cut_id, int tid, double dia,
                                const std::string& net_a, const std::string& comp_a, const std::string& pin_a) {
        budget.expand(1, 1);
        GerberHole h;
        h.source_file = out.path;
        h.tool_id = tid;
        h.start_um = a;
        h.end_um = is_slot ? b : a;
        h.diameter_um = dia;
        h.is_slot = is_slot && norm(b - a) > kZeroGap;
        h.cut_id = cut_id;
        h.plating = out.plating;
        h.span_from = out.span_from;
        h.span_to = out.span_to;
        h.net_attr = net_a;
        h.component_attr = comp_a;
        h.pin_attr = pin_a;
        out.bbox_um.add(h.shape().bbox());
        out.holes.push_back(std::move(h));
    };

    auto add_hole = [&](Vec2 a, Vec2 b, bool is_slot, int cut_id = -1) {
        const double dia = require_cur_tool_dia();
        const std::string net_a = obj_attrs.count(".N") ? obj_attrs.at(".N") : std::string{};
        const std::string comp_a = obj_attrs.count(".C") ? obj_attrs.at(".C") : std::string{};
        const std::string pin_a = obj_attrs.count(".P") ? obj_attrs.at(".P") : std::string{};
        push_hole_record(a, b, is_slot, cut_id, cur_tool, dia, net_a, comp_a, pin_a);
    };

    auto finalize_active_cut = [&]() {
        if (!routing_down) return;
        routing_down = false;
        const int cut_id = next_cut_id++;
        GerberDrillCut cut;
        cut.source_file = out.path;
        cut.cut_index = cut_id;
        cut.tool_id = active_cut.tool_id;
        cut.diameter_um = active_cut.diameter_um;
        cut.plating = out.plating;
        cut.span_from = out.span_from;
        cut.span_to = out.span_to;
        cut.start_um = active_cut.start_um;
        cut.end_um = active_cut.end_um;
        cut.move_count = active_cut.move_count;
        cut.has_arc = active_cut.has_arc;
        cut.net_attr = active_cut.net_attr;
        cut.component_attr = active_cut.component_attr;
        cut.pin_attr = active_cut.pin_attr;
        const bool straight = !active_cut.has_arc && active_cut.move_count == 1;
        cut.kind = straight ? GerberDrillCutKind::StraightRouted : GerberDrillCutKind::Compound;
        if (!active_cut.has_arc) {
            for (const auto& seg : active_cut.linear_moves) {
                push_hole_record(seg.first, seg.second, true, cut_id, active_cut.tool_id, active_cut.diameter_um,
                                 active_cut.net_attr, active_cut.component_attr, active_cut.pin_attr);
            }
        }
        out.cuts.push_back(std::move(cut));
    };

    std::size_t lstart = 0;
    while (lstart < text.size()) {
        std::size_t lend = text.find('\n', lstart);
        if (lend == std::string_view::npos) lend = text.size();
        const std::string line = trim(text.substr(lstart, lend - lstart));
        lstart = lend + 1;
        if (line.empty()) continue;

        if (line[0] == ';') {
            const std::string content = trim(line.substr(1));
            // XNC attributes: ;#@! TF... / TA... / TO... / TD...
            if (content.size() >= 4 && content.substr(0, 3) == "#@!") {
                const std::string attr = trim(content.substr(3));
                if (attr.size() >= 3 && attr.substr(0, 2) == "TF") {
                    const std::string rest = trim(attr.substr(2));
                    const std::size_t comma = rest.find(',');
                    const std::string key = comma == std::string::npos ? rest : rest.substr(0, comma);
                    const std::string val = comma == std::string::npos ? "" : rest.substr(comma + 1);
                    out.file_attributes[key] = val;
                    if (key == ".FileFunction") {
                        GerberFileRole role = GerberFileRole::Drill;
                        int ci = -1;
                        apply_file_function(val, role, ci, out.plating, out.span_from, out.span_to);
                    }
                } else if (attr.size() >= 3 && attr.substr(0, 2) == "TO") {
                    const std::string rest = trim(attr.substr(2));
                    const std::size_t comma = rest.find(',');
                    const std::string key = comma == std::string::npos ? rest : rest.substr(0, comma);
                    const std::string val = comma == std::string::npos ? "" : rest.substr(comma + 1);
                    obj_attrs[key] = val;
                } else if (attr.size() >= 2 && attr.substr(0, 2) == "TD") {
                    const std::string key = trim(attr.substr(2));
                    if (key.empty()) obj_attrs.clear();
                    else obj_attrs.erase(key);
                }
                continue;
            }
            const std::string up = to_upper(content);
            if (up.rfind("FILE_FORMAT=", 0) == 0) {
                const std::string fmt = up.substr(12);
                const std::size_t colon = fmt.find(':');
                if (colon != std::string::npos) {
                    int id = 0, dd = 0;
                    if (parse_int_strict(fmt.substr(0, colon), id) && parse_int_strict(fmt.substr(colon + 1), dd)) {
                        if (id < 1 || id > 6 || dd < 1 || dd > 6)
                            throw std::invalid_argument("input.units: out-of-range Excellon FILE_FORMAT");
                        int_digits = id;
                        dec_digits = dd;
                        has_explicit_format = true;
                    }
                }
            } else if (up == "TYPE=PLATED") {
                out.plating = GerberDrillPlating::Plated;
            } else if (up == "TYPE=NON_PLATED" || up == "TYPE=NPTH") {
                out.plating = GerberDrillPlating::NonPlated;
            } else if (up.rfind("DRILL_SPAN=", 0) == 0) {
                const std::string sp = up.substr(11);
                const std::size_t dash = sp.find('-');
                if (dash != std::string::npos) {
                    int f = 0, t = 0;
                    if (parse_int_strict(sp.substr(0, dash), f) && parse_int_strict(sp.substr(dash + 1), t) && f >= 1 &&
                        t >= 1) {
                        out.span_from = std::min(f, t) - 1;
                        out.span_to = std::max(f, t) - 1;
                    }
                }
            }
            continue;
        }

        const std::string up = to_upper(line);
        if (up == "M48") {
            in_header = true;
            continue;
        }
        if (up == "%" || up == "M95") {
            in_header = false;
            continue;
        }
        if (up == "M30" || up == "M00") {
            finalize_active_cut();
            break;
        }
        if (up == "G90") {
            incremental = false;
            continue;
        }
        if (up == "G91") {
            incremental = true;
            continue;
        }
        if (up == "G05") {
            finalize_active_cut();
            in_routing_mode = false;
            route_interp = RouteInterp::Linear;
            continue;
        }

        if (up.rfind("METRIC", 0) == 0 || up == "M71") {
            has_unit = true;
            unit_um = 1000.0;
            out.unit = "mm";
            if (!has_explicit_format) {
                int_digits = 3;
                dec_digits = 3;
            }
            for (const auto& part : split_char(up, ',')) {
                if (part == "LZ") retain_leading = true;
                else if (part == "TZ") retain_leading = false;
                else if (part.find('.') != std::string::npos) parse_format_mask(part);
            }
            continue;
        }
        if (up.rfind("INCH", 0) == 0 || up == "M72") {
            has_unit = true;
            unit_um = 25400.0;
            out.unit = "in";
            if (!has_explicit_format) {
                int_digits = 2;
                dec_digits = 4;
            }
            for (const auto& part : split_char(up, ',')) {
                if (part == "LZ") retain_leading = true;
                else if (part == "TZ") retain_leading = false;
                else if (part.find('.') != std::string::npos) parse_format_mask(part);
            }
            continue;
        }

        if (up.rfind("FMAT", 0) == 0 || up == "ICI,OFF" || up == "VER,1") continue;

        // Tool definition (TnnC<dia>) or tool selection (Tnn).
        if (up[0] == 'T') {
            std::size_t p = 1;
            while (p < up.size() && std::isdigit(static_cast<unsigned char>(up[p]))) ++p;
            int tid = 0;
            if (!parse_int_strict(up.substr(1, p - 1), tid)) continue;
            const std::size_t cpos = up.find('C', p);
            if (cpos != std::string::npos) {
                if (!has_unit) throw std::invalid_argument("input.units: Excellon tool defined before unit");
                std::size_t end = cpos + 1;
                while (end < up.size() &&
                       (std::isdigit(static_cast<unsigned char>(up[end])) || up[end] == '.' || up[end] == '+'))
                    ++end;
                double dia = 0.0;
                if (!parse_decimal_um(up.substr(cpos + 1, end - cpos - 1), unit_um, dia) || dia <= 0.0)
                    throw std::invalid_argument("input.spans: invalid Excellon tool diameter in " + out.path +
                                                " (" + up.substr(0, end) + "). Supply a positive drill diameter"
                                                " at the exported precision.");
                tool_dia_um[tid] = dia;
                if (!in_header) {
                    finalize_active_cut();
                    in_routing_mode = false;
                    route_interp = RouteInterp::Linear;
                    cur_tool = tid;
                }
            } else {
                if (!in_header) {
                    finalize_active_cut();
                    in_routing_mode = false;
                    route_interp = RouteInterp::Linear;
                }
                cur_tool = tid;
            }
            continue;
        }

        if (in_header) continue;

        // Routing-mode slot commands: G00X..Y.. / M15 / G01|G02|G03.. / M16|M17.
        // Preserve cut boundaries across moves between M15 and M16/M17.
        if (g_code_prefix(up, "G00")) {
            finalize_active_cut();
            in_routing_mode = true;
            route_interp = RouteInterp::Linear;
            Vec2 pt = cur_pos;
            if (parse_xy(up.substr(3), pt)) cur_pos = pt;
            continue;
        }
        if (up == "M15") {
            finalize_active_cut();
            const double dia = require_cur_tool_dia();
            active_cut = ActiveRouteCut{};
            active_cut.tool_id = cur_tool;
            active_cut.diameter_um = dia;
            active_cut.start_um = cur_pos;
            active_cut.end_um = cur_pos;
            if (auto itn = obj_attrs.find(".N"); itn != obj_attrs.end()) active_cut.net_attr = itn->second;
            if (auto itc = obj_attrs.find(".C"); itc != obj_attrs.end()) active_cut.component_attr = itc->second;
            if (auto itp = obj_attrs.find(".P"); itp != obj_attrs.end()) active_cut.pin_attr = itp->second;
            routing_down = true;
            in_routing_mode = true;
            continue;
        }
        if (up == "M16" || up == "M17") {
            finalize_active_cut();
            continue;
        }
        if (g_code_prefix(up, "G01")) {
            route_interp = RouteInterp::Linear;
            Vec2 pt = cur_pos;
            if (parse_xy(up.substr(3), pt)) {
                if (routing_down) {
                    active_cut.linear_moves.emplace_back(cur_pos, pt);
                    ++active_cut.move_count;
                    active_cut.end_um = pt;
                }
                cur_pos = pt;
            }
            continue;
        }
        if (g_code_prefix(up, "G02") || g_code_prefix(up, "G03")) {
            route_interp = g_code_prefix(up, "G02") ? RouteInterp::ArcCw : RouteInterp::ArcCcw;
            const std::string_view rest = std::string_view(up).substr(3);
            Vec2 pt = cur_pos;
            const bool has_xy = parse_xy(rest, pt);
            const bool has_arc_param = rest.find('A') != std::string_view::npos ||
                                       rest.find('I') != std::string_view::npos ||
                                       rest.find('J') != std::string_view::npos;
            if (routing_down && (has_xy || has_arc_param)) {
                active_cut.has_arc = true;
                ++active_cut.move_count;
                active_cut.end_um = pt;
            }
            if (has_xy) cur_pos = pt;
            continue;
        }

        // Routed slot: X...Y...G85X...Y...
        const std::size_t g85 = up.find("G85");
        if (g85 != std::string::npos) {
            finalize_active_cut();
            Vec2 p0 = cur_pos;
            if (g85 > 0) parse_xy(up.substr(0, g85), p0);
            cur_pos = p0;
            Vec2 p1 = cur_pos;
            if (parse_xy(up.substr(g85 + 3), p1)) {
                cur_pos = p1;
                const double dia = require_cur_tool_dia();
                const int cut_id = next_cut_id++;
                add_hole(p0, p1, true, cut_id);
                GerberDrillCut cut;
                cut.source_file = out.path;
                cut.cut_index = cut_id;
                cut.tool_id = cur_tool;
                cut.diameter_um = dia;
                cut.kind = GerberDrillCutKind::StraightG85;
                cut.plating = out.plating;
                cut.span_from = out.span_from;
                cut.span_to = out.span_to;
                cut.start_um = p0;
                cut.end_um = p1;
                cut.move_count = 1;
                cut.has_arc = false;
                if (auto itn = obj_attrs.find(".N"); itn != obj_attrs.end()) cut.net_attr = itn->second;
                if (auto itc = obj_attrs.find(".C"); itc != obj_attrs.end()) cut.component_attr = itc->second;
                if (auto itp = obj_attrs.find(".P"); itp != obj_attrs.end()) cut.pin_attr = itp->second;
                out.cuts.push_back(std::move(cut));
            }
            continue;
        }

        // Standard drill hit or modal routing coordinate: X...Y...
        if (up.find('X') != std::string::npos || up.find('Y') != std::string::npos) {
            Vec2 pt = cur_pos;
            if (parse_xy(up, pt)) {
                if (routing_down) {
                    if (route_interp == RouteInterp::Linear) {
                        active_cut.linear_moves.emplace_back(cur_pos, pt);
                    } else {
                        active_cut.has_arc = true;
                    }
                    ++active_cut.move_count;
                    active_cut.end_um = pt;
                    cur_pos = pt;
                } else if (in_routing_mode) {
                    cur_pos = pt;
                } else {
                    cur_pos = pt;
                    add_hole(pt, pt, false, -1);
                }
            }
        }
    }

    finalize_active_cut();

    if (has_unit) out.precision_um = unit_um / pow10_int(dec_digits);
    // Default through-board span when copper count is known and file gave no explicit span.
    if (out.span_from < 0 && out.span_to < 0 && num_copper_layers >= 1) {
        out.span_from = 0;
        out.span_to = num_copper_layers - 1;
        for (auto& h : out.holes) {
            h.span_from = out.span_from;
            h.span_to = out.span_to;
        }
        for (auto& c : out.cuts) {
            c.span_from = out.span_from;
            c.span_to = out.span_to;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// 4. Parse independent design supplement JSON
// ---------------------------------------------------------------------------

GerberDesignSupplement parse_gerber_supplement(std::string_view json_text, std::string source_name) {
    using kr::detail::JsonValue;
    using kr::detail::StrictJsonParser;

    GerberDesignSupplement sup;
    sup.source_name = std::move(source_name);
    sup.source_sha256 = input_sha256(json_text);

    JsonValue root;
    std::string err;
    if (!StrictJsonParser(json_text).parse(root, err) || root.kind != JsonValue::Kind::Object)
        throw std::invalid_argument("input.geometry: invalid supplement JSON: " + err);
    const auto& obj = root.obj_val;

    auto req_num = [](const std::map<std::string, JsonValue>& m, const char* key) -> double {
        auto it = m.find(key);
        if (it == m.end() || it->second.kind != JsonValue::Kind::Number || !std::isfinite(it->second.num_val))
            throw std::invalid_argument(std::string("input.geometry: supplement missing numeric field '") + key + "'");
        return it->second.num_val;
    };
    auto req_str = [](const std::map<std::string, JsonValue>& m, const char* key) -> const std::string& {
        auto it = m.find(key);
        if (it == m.end() || it->second.kind != JsonValue::Kind::String)
            throw std::invalid_argument(std::string("input.geometry: supplement missing string field '") + key + "'");
        return it->second.str_val;
    };
    auto req_arr = [](const std::map<std::string, JsonValue>& m, const char* key) -> const std::vector<JsonValue>& {
        auto it = m.find(key);
        if (it == m.end() || it->second.kind != JsonValue::Kind::Array)
            throw std::invalid_argument(std::string("input.geometry: supplement missing array field '") + key + "'");
        return it->second.arr_val;
    };
    auto req_val = [](const std::map<std::string, JsonValue>& m, const char* key) -> const JsonValue& {
        auto it = m.find(key);
        if (it == m.end())
            throw std::invalid_argument(std::string("input.geometry: supplement missing field '") + key + "'");
        return it->second;
    };
    auto bounded_int = [](double v, int lo, int hi, const char* msg) -> int {
        if (!std::isfinite(v) || v < static_cast<double>(lo) || v > static_cast<double>(hi))
            throw std::invalid_argument(msg);
        return static_cast<int>(std::llround(v));
    };

    if (auto it = obj.find("version"); it != obj.end() && it->second.kind == JsonValue::Kind::Number)
        sup.version = static_cast<unsigned>(
            bounded_int(it->second.num_val, 0, 1000, "input.geometry: unsupported supplement version"));
    if (sup.version != 1) throw std::invalid_argument("input.geometry: unsupported supplement version");

    auto parse_shape = [&](const JsonValue& sv) -> Shape {
        if (sv.kind != JsonValue::Kind::Object)
            throw std::invalid_argument("input.geometry: shape must be an object");
        const auto& so = sv.obj_val;
        auto it_k = so.find("kind");
        if (it_k == so.end() || it_k->second.kind != JsonValue::Kind::String)
            throw std::invalid_argument("input.geometry: shape missing kind");
        const std::string k = to_upper(it_k->second.str_val);
        if (k == "CIRCLE") {
            const double x = req_num(so, "x_um");
            const double y = req_num(so, "y_um");
            const double r = req_num(so, "r_um");
            check_point_um({x, y});
            check_coord_um(r);
            return Shape::circle(snap_vec({x, y}), snap_um(r));
        }
        if (k == "RECT") {
            const double x0 = req_num(so, "x0_um");
            const double y0 = req_num(so, "y0_um");
            const double x1 = req_num(so, "x1_um");
            const double y1 = req_num(so, "y1_um");
            check_point_um({x0, y0});
            check_point_um({x1, y1});
            return Shape::rect(snap_um(x0), snap_um(y0), snap_um(x1), snap_um(y1));
        }
        if (k == "POLYGON") {
            std::vector<Vec2> pts;
            for (const auto& pv : req_arr(so, "pts_um")) {
                if (pv.kind != JsonValue::Kind::Array || pv.arr_val.size() < 2 ||
                    pv.arr_val[0].kind != JsonValue::Kind::Number ||
                    pv.arr_val[1].kind != JsonValue::Kind::Number)
                    throw std::invalid_argument("input.geometry: invalid polygon vertex in supplement");
                const Vec2 p = snap_vec({pv.arr_val[0].num_val, pv.arr_val[1].num_val});
                check_point_um(p);
                pts.push_back(p);
            }
            return Shape::polygon(std::move(pts));
        }
        throw std::invalid_argument("input.geometry: unsupported supplement shape kind");
    };

    if (auto it = obj.find("terminals"); it != obj.end() && it->second.kind == JsonValue::Kind::Array) {
        for (const auto& tv : it->second.arr_val) {
            if (tv.kind != JsonValue::Kind::Object)
                throw std::invalid_argument("input.geometry: terminal entry must be an object");
            const auto& to = tv.obj_val;
            GerberDesignSupplement::Terminal term;
            term.component = req_str(to, "component");
            term.pin = req_str(to, "pin");
            if (auto itn = to.find("net"); itn != to.end() && itn->second.kind == JsonValue::Kind::String)
                term.net = itn->second.str_val;
            if (auto id = to.find("source_id"); id != to.end() && id->second.kind == JsonValue::Kind::String)
                term.source_id = id->second.str_val;
            term.pos_um = snap_vec({req_num(to, "x_um"), req_num(to, "y_um")});
            check_point_um(term.pos_um);
            if (auto itl = to.find("layers"); itl != to.end() && itl->second.kind == JsonValue::Kind::Array) {
                for (const auto& lv : itl->second.arr_val) {
                    if (lv.kind != JsonValue::Kind::String)
                        throw std::invalid_argument("input.geometry: terminal layer must be a string");
                    term.layers.push_back(lv.str_val);
                }
            }
            if (auto itc = to.find("copper"); itc != to.end() && itc->second.kind == JsonValue::Kind::Array) {
                for (const auto& cv : itc->second.arr_val) {
                    if (cv.kind != JsonValue::Kind::Object)
                        throw std::invalid_argument("input.geometry: terminal copper entry must be an object");
                    const auto& co = cv.obj_val;
                    int lidx = -1;
                    if (auto il = co.find("layer_index"); il != co.end() && il->second.kind == JsonValue::Kind::Number)
                        lidx = bounded_int(il->second.num_val, -1, 255, "input.geometry: copper layer_index out of range");
                    term.copper.push_back({lidx, parse_shape(req_val(co, "shape"))});
                }
            } else if (auto it_sz = to.find("size_um");
                       it_sz != to.end() && it_sz->second.kind == JsonValue::Kind::Array &&
                       it_sz->second.arr_val.size() == 2 &&
                       it_sz->second.arr_val[0].kind == JsonValue::Kind::Number &&
                       it_sz->second.arr_val[1].kind == JsonValue::Kind::Number) {
                const double w = snap_um(it_sz->second.arr_val[0].num_val);
                const double h = snap_um(it_sz->second.arr_val[1].num_val);
                check_coord_um(w);
                check_coord_um(h);
                term.copper.push_back(
                    {-1, Shape::rect(term.pos_um.x - w * 0.5, term.pos_um.y - h * 0.5, term.pos_um.x + w * 0.5,
                                     term.pos_um.y + h * 0.5)});
            }
            if (auto itd = to.find("drill_um"); itd != to.end() && itd->second.kind == JsonValue::Kind::Number) {
                term.drill_um = snap_um(itd->second.num_val);
                check_coord_um(term.drill_um);
            }
            if (auto itp = to.find("plated"); itp != to.end() && itp->second.kind == JsonValue::Kind::Bool)
                term.plated = itp->second.bool_val;
            sup.terminals.push_back(std::move(term));
        }
    }

    if (auto it = obj.find("nets"); it != obj.end() && it->second.kind == JsonValue::Kind::Array) {
        for (const auto& nv : it->second.arr_val) {
            if (nv.kind != JsonValue::Kind::Object)
                throw std::invalid_argument("input.geometry: net entry must be an object");
            const auto& no = nv.obj_val;
            GerberDesignSupplement::NetRule nr;
            nr.name = req_str(no, "name");
            if (auto itt = no.find("terminals"); itt != no.end() && itt->second.kind == JsonValue::Kind::Array) {
                for (const auto& t : itt->second.arr_val) {
                    if (t.kind != JsonValue::Kind::String)
                        throw std::invalid_argument("input.geometry: net terminal must be a string");
                    nr.terminals.push_back(t.str_val);
                }
            }
            if (auto itw = no.find("width_um"); itw != no.end() && itw->second.kind == JsonValue::Kind::Number) {
                nr.width_um = snap_um(itw->second.num_val);
                check_coord_um(nr.width_um);
            }
            if (auto itc = no.find("clearance_um"); itc != no.end() && itc->second.kind == JsonValue::Kind::Number) {
                nr.clearance_um = snap_um(itc->second.num_val);
                check_coord_um(nr.clearance_um);
            }
            if (auto itcl = no.find("class"); itcl != no.end() && itcl->second.kind == JsonValue::Kind::String)
                nr.class_name = itcl->second.str_val;
            if (auto itv = no.find("via"); itv != no.end() && itv->second.kind == JsonValue::Kind::String)
                nr.via_name = itv->second.str_val;
            sup.nets.push_back(std::move(nr));
        }
    }

    if (auto it = obj.find("keepouts"); it != obj.end() && it->second.kind == JsonValue::Kind::Array) {
        sup.keepouts_supplied = true;
        for (const auto& kv : it->second.arr_val) {
            if (kv.kind != JsonValue::Kind::Object)
                throw std::invalid_argument("input.geometry: keepout entry must be an object");
            const auto& ko = kv.obj_val;
            GerberDesignSupplement::KeepoutSpec ks;
            if (auto itk = ko.find("kind"); itk != ko.end() && itk->second.kind == JsonValue::Kind::String) {
                const std::string k = to_upper(itk->second.str_val);
                if (k == "VIA") ks.kind = Keepout::Kind::Via;
                else if (k == "WIRE") ks.kind = Keepout::Kind::Wire;
                else ks.kind = Keepout::Kind::All;
            }
            if (auto itl = ko.find("layer"); itl != ko.end() && itl->second.kind == JsonValue::Kind::String)
                ks.layer = itl->second.str_val;
            if (auto itn = ko.find("name"); itn != ko.end() && itn->second.kind == JsonValue::Kind::String)
                ks.name = itn->second.str_val;
            if (auto itc = ko.find("clearance_um"); itc != ko.end() && itc->second.kind == JsonValue::Kind::Number) {
                ks.clearance_um = snap_um(itc->second.num_val);
                check_coord_um(ks.clearance_um);
            }
            ks.shape = parse_shape(req_val(ko, "shape"));
            sup.keepouts.push_back(std::move(ks));
        }
    }
    if (auto it = obj.find("keepouts_supplied"); it != obj.end() && it->second.kind == JsonValue::Kind::Bool)
        sup.keepouts_supplied = it->second.bool_val;

    if (auto it = obj.find("rules"); it != obj.end() && it->second.kind == JsonValue::Kind::Object) {
        const auto& ro = it->second.obj_val;
        sup.rules.supplied = true;
        if (auto w = ro.find("default_width_um"); w != ro.end() && w->second.kind == JsonValue::Kind::Number) {
            sup.rules.default_width_um = snap_um(w->second.num_val);
            check_coord_um(sup.rules.default_width_um);
        }
        if (auto c = ro.find("default_clearance_um"); c != ro.end() && c->second.kind == JsonValue::Kind::Number) {
            sup.rules.default_clearance_um = snap_um(c->second.num_val);
            check_coord_um(sup.rules.default_clearance_um);
        }
        if (auto e = ro.find("edge_clearance_um"); e != ro.end() && e->second.kind == JsonValue::Kind::Number) {
            sup.rules.edge_clearance_um = snap_um(e->second.num_val);
            check_coord_um(sup.rules.edge_clearance_um);
        }
        if (auto h = ro.find("hole_clearance_um"); h != ro.end() && h->second.kind == JsonValue::Kind::Number) {
            sup.rules.hole_clearance_um = snap_um(h->second.num_val);
            check_coord_um(sup.rules.hole_clearance_um);
        }
        if (auto itv = ro.find("vias"); itv != ro.end() && itv->second.kind == JsonValue::Kind::Array) {
            for (const auto& vv : itv->second.arr_val) {
                if (vv.kind != JsonValue::Kind::Object)
                    throw std::invalid_argument("input.geometry: via entry must be an object");
                const auto& vo = vv.obj_val;
                GerberDesignSupplement::ViaSpec vs;
                vs.name = req_str(vo, "name");
                vs.diameter_um = snap_um(req_num(vo, "diameter_um"));
                vs.drill_um = snap_um(req_num(vo, "drill_um"));
                check_coord_um(vs.diameter_um);
                check_coord_um(vs.drill_um);
                if (auto sf = vo.find("layer_from"); sf != vo.end() && sf->second.kind == JsonValue::Kind::Number)
                    vs.layer_from = bounded_int(sf->second.num_val, -1, 255, "input.spans: via layer_from out of range");
                if (auto st = vo.find("layer_to"); st != vo.end() && st->second.kind == JsonValue::Kind::Number)
                    vs.layer_to = bounded_int(st->second.num_val, -1, 255, "input.spans: via layer_to out of range");
                sup.rules.vias.push_back(std::move(vs));
            }
        }
    }

    return sup;
}

// ---------------------------------------------------------------------------
// 5. Full Gerber package reader, registration check, connectivity, and Board
// ---------------------------------------------------------------------------

GerberReadResult read_gerber_package(const GerberPackage& pkg) {
    using F = InputFact;
    using S = InputState;

    GerberReadResult res;
    InputBudget budget = pkg.budget;
    budget.member(pkg.job_text.size(), pkg.job_text.size());

    res.job = parse_gerber_job(pkg.job_text, pkg.job_path.empty() ? "job.gbrjob" : pkg.job_path);
    const double reg_tol_um =
        pkg.registration_tolerance_um > 0.0 ? pkg.registration_tolerance_um : res.job.registration_tolerance_um;

    auto& facts = res.board.input.emplace();
    facts.version = 1;
    facts.source = {res.job.source_name, res.job.source_sha256, "gerber_job"};
    facts.y_down = false;
    facts.states[F::Units] = S::Supplied;
    facts.states[F::Layers] = S::Supplied;
    facts.states[F::Geometry] = S::Supplied;
    facts.states[F::Outline] = S::Absent;
    facts.states[F::Nets] = S::Absent;  // Artwork alone never establishes a design netlist.
    facts.states[F::Spans] = S::Supplied;
    facts.states[F::Locks] = S::Supplied;  // Plotted copper is always fixed/locked copper.
    facts.states[F::Rules] = S::Absent;
    facts.states[F::Fills] = S::Supplied;
    facts.states[F::Materials] = res.job.stackup.empty() ? S::Absent : S::Unknown;

    auto add_issue = [&](F fact, S state, const std::string& obj, const std::string& msg) {
        facts.issues.push_back({fact, state, obj, msg});
    };

    // Validate manifest roles and detect duplicate layer/profile roles and missing files.
    std::map<int, std::string> copper_role_owner;
    std::string profile_owner;
    int drill_entries = 0;
    bool missing_required_drill = false;
    bool any_origin_declared = false;
    Vec2 reference_origin_um{};
    std::string same_coords_id;
    bool registration_ok = true;

    for (const auto& mf : res.job.files) {
        if (mf.has_declared_origin) {
            if (!any_origin_declared) {
                any_origin_declared = true;
                reference_origin_um = mf.declared_origin_um;
            } else if (norm(mf.declared_origin_um - reference_origin_um) > reg_tol_um) {
                registration_ok = false;
                add_issue(F::Geometry, S::Unknown, mf.path, "Declared origin mismatch across files");
                if (mf.role == GerberFileRole::Drill)
                    add_issue(F::Spans, S::Unknown, mf.path, "Shifted drill origin");
            }
        }
        if (mf.role == GerberFileRole::Copper) {
            if (mf.copper_index < 0) {
                facts.states[F::Layers] = S::Unknown;
                add_issue(F::Layers, S::Unknown, mf.path, "Missing copper layer index");
            } else if (!copper_role_owner.emplace(mf.copper_index, mf.path).second) {
                facts.states[F::Layers] = S::Unknown;
                add_issue(F::Layers, S::Unknown, mf.path,
                          "Duplicate copper layer role for index " + std::to_string(mf.copper_index));
            }
        } else if (mf.role == GerberFileRole::Profile) {
            if (!profile_owner.empty()) {
                facts.states[F::Outline] = S::Unknown;
                add_issue(F::Outline, S::Unknown, mf.path, "Duplicate profile layer role");
            } else {
                profile_owner = mf.path;
            }
        } else if (mf.role == GerberFileRole::Drill) {
            ++drill_entries;
        }
    }

    int copper_count = res.job.copper_layer_count;
    if (!copper_role_owner.empty())
        copper_count = std::max(copper_count, copper_role_owner.rbegin()->first + 1);
    if (copper_count <= 0) {
        facts.states[F::Layers] = S::Absent;
        add_issue(F::Layers, S::Absent, facts.source.name, "No copper layers declared");
    }
    for (int i = 0; i < copper_count; ++i) {
        if (copper_role_owner.find(i) == copper_role_owner.end()) {
            facts.states[F::Layers] = S::Unknown;
            add_issue(F::Layers, S::Absent, facts.source.name,
                      "Missing copper layer index " + std::to_string(i));
        }
    }

    // Build ordered Board::layers.
    res.board.layers.clear();
    res.board.layers.reserve(static_cast<std::size_t>(std::max(0, copper_count)));
    for (int i = 0; i < copper_count; ++i) {
        std::string lname;
        for (const auto& mf : res.job.files) {
            if (mf.role == GerberFileRole::Copper && mf.copper_index == i && !mf.name.empty()) {
                lname = mf.name;
                break;
            }
        }
        if (lname.empty() && static_cast<std::size_t>(i) < res.job.copper_layer_names.size())
            lname = res.job.copper_layer_names[static_cast<std::size_t>(i)];
        if (lname.empty()) lname = default_copper_layer_name(i, copper_count);
        res.board.layers.push_back({lname, false});
    }

    // Parse all referenced Gerber and drill files.
    std::set<std::string> seen_units;
    double coarsest_precision_um = 0.0;
    std::vector<GerberProfileSegment> all_profile_segs;
    std::vector<std::vector<Vec2>> all_profile_regs;
    std::map<int, std::size_t> copper_by_index;

    for (const auto& mf : res.job.files) {
        auto it_file = pkg.files.find(mf.path);
        if (it_file == pkg.files.end()) {
            if (mf.required) {
                if (mf.role == GerberFileRole::Drill) {
                    missing_required_drill = true;
                    facts.states[F::Spans] = S::Absent;
                    add_issue(F::Spans, S::Absent, mf.path, "Missing required drill file");
                } else if (mf.role == GerberFileRole::Profile) {
                    facts.states[F::Outline] = S::Absent;
                    add_issue(F::Outline, S::Absent, mf.path, "Missing required profile file");
                } else if (mf.role == GerberFileRole::Copper) {
                    facts.states[F::Layers] = S::Absent;
                    add_issue(F::Layers, S::Absent, mf.path, "Missing required copper file");
                } else {
                    add_issue(F::Geometry, S::Absent, mf.path, "Missing required file");
                }
            }
            continue;
        }

        if (mf.role == GerberFileRole::Drill) {
            auto dd = parse_excellon_drill(it_file->second, mf.path, budget, copper_count);
            if (dd.unit.empty()) {
                facts.states[F::Units] = S::Unknown;
                add_issue(F::Units, S::Unknown, mf.path, "Drill file missing unit");
            } else {
                seen_units.insert(dd.unit);
                coarsest_precision_um = std::max(coarsest_precision_um, dd.precision_um);
            }
            // Check SameCoordinates consistency.
            if (auto it_sc = dd.file_attributes.find(".SameCoordinates");
                it_sc != dd.file_attributes.end() && !it_sc->second.empty()) {
                if (same_coords_id.empty()) same_coords_id = it_sc->second;
                else if (same_coords_id != it_sc->second) {
                    registration_ok = false;
                    add_issue(F::Spans, S::Unknown, mf.path, "Drill SameCoordinates mismatch");
                }
            }
            // Reconcile manifest vs XNC plating and span.
            if (mf.plating != GerberDrillPlating::Unknown) {
                if (dd.plating != GerberDrillPlating::Unknown && dd.plating != mf.plating) {
                    facts.states[F::Spans] = S::Unknown;
                    add_issue(F::Spans, S::Unknown, mf.path, "Conflicting drill plating between manifest and file");
                    dd.plating = GerberDrillPlating::Unknown;
                } else {
                    dd.plating = mf.plating;
                }
            }
            if (mf.span_from >= 0 && mf.span_to >= 0) {
                const bool file_had_explicit_span = dd.file_attributes.find(".FileFunction") != dd.file_attributes.end();
                if (file_had_explicit_span && (dd.span_from != mf.span_from || dd.span_to != mf.span_to)) {
                    facts.states[F::Spans] = S::Unknown;
                    add_issue(F::Spans, S::Unknown, mf.path, "Conflicting drill span between manifest and file");
                } else {
                    dd.span_from = mf.span_from;
                    dd.span_to = mf.span_to;
                }
            }
            if (dd.plating == GerberDrillPlating::Unknown) {
                facts.states[F::Spans] = S::Unknown;
                add_issue(F::Spans, S::Unknown, mf.path, "Unknown drill plating (PTH vs NPTH)");
            }
            if (copper_count > 0 && (dd.span_from < 0 || dd.span_to >= copper_count || dd.span_from > dd.span_to)) {
                facts.states[F::Spans] = S::Unknown;
                add_issue(F::Spans, S::Unknown, mf.path, "Invalid drill layer span");
            }
            for (auto& h : dd.holes) {
                h.plating = dd.plating;
                h.span_from = dd.span_from;
                h.span_to = dd.span_to;
            }
            for (auto& c : dd.cuts) {
                c.plating = dd.plating;
                c.span_from = dd.span_from;
                c.span_to = dd.span_to;
            }
            res.drills.push_back(std::move(dd));
        } else {
            auto ld = parse_gerber_layer(it_file->second, mf.path, budget, mf.role == GerberFileRole::Profile);
            ld.role = mf.role;
            if (mf.role == GerberFileRole::Copper) {
                if (ld.copper_index >= 0 && mf.copper_index >= 0 && ld.copper_index != mf.copper_index) {
                    facts.states[F::Layers] = S::Unknown;
                    add_issue(F::Layers, S::Unknown, mf.path, "Conflicting copper layer index between manifest and %TF");
                }
                if (mf.copper_index >= 0) ld.copper_index = mf.copper_index;
                if (ld.copper_index >= 0 && static_cast<std::size_t>(ld.copper_index) < res.board.layers.size())
                    ld.name = res.board.layers[static_cast<std::size_t>(ld.copper_index)].name;
            } else if (!mf.name.empty() && ld.name.empty()) {
                ld.name = mf.name;
            }
            if (ld.unit.empty() || !ld.has_format) {
                facts.states[F::Units] = S::Unknown;
                add_issue(F::Units, S::Unknown, mf.path, "Gerber file missing %MO unit or %FS format");
            } else {
                seen_units.insert(ld.unit);
                coarsest_precision_um = std::max(coarsest_precision_um, ld.precision_um);
            }
            if (auto it_sc = ld.file_attributes.find(".SameCoordinates");
                it_sc != ld.file_attributes.end() && !it_sc->second.empty()) {
                if (same_coords_id.empty()) same_coords_id = it_sc->second;
                else if (same_coords_id != it_sc->second) {
                    registration_ok = false;
                    add_issue(F::Geometry, S::Unknown, mf.path, "Gerber SameCoordinates mismatch");
                }
            }
            if (mf.role == GerberFileRole::Profile) {
                all_profile_segs.insert(all_profile_segs.end(), ld.profile_segments.begin(), ld.profile_segments.end());
                all_profile_regs.insert(all_profile_regs.end(), ld.profile_regions.begin(), ld.profile_regions.end());
            }
            if (mf.role == GerberFileRole::Copper && ld.copper_index >= 0) {
                copper_by_index[ld.copper_index] = res.layers.size();
            }
            res.layers.push_back(std::move(ld));
        }
    }

    if (seen_units.empty()) {
        facts.states[F::Units] = S::Absent;
    } else if (seen_units.size() == 1) {
        facts.unit = *seen_units.begin();
    } else {
        facts.unit = "mixed";
    }
    facts.precision_um = coarsest_precision_um;

    // Never silently accept missing drill files on a multilayer board.
    if (copper_count >= 2 && drill_entries == 0 && !res.job.drills_not_required) {
        missing_required_drill = true;
        facts.states[F::Spans] = S::Absent;
        add_issue(F::Spans, S::Absent, facts.source.name, "Missing required drill files for multilayer board");
    }

    // Extract and validate board profile; never infer from copper bounding box.
    const ProfileResult prof = extract_profile_contours(all_profile_segs, all_profile_regs);
    if (prof.present) {
        if (prof.valid) {
            res.profile_outlines_um = prof.outlines;
            res.profile_cutouts_um = prof.cutouts;
            res.board.boundaries = prof.outlines;
            for (const auto& cut : prof.cutouts) {
                res.board.cutouts.push_back(Shape::polygon(cut));
                Keepout ko;
                ko.kind = Keepout::Kind::All;
                ko.layer = -1;
                ko.shape = Shape::polygon(cut);
                ko.name = "profile_cutout";
                res.board.keepouts.push_back(std::move(ko));
            }
            if (facts.states[F::Outline] != S::Unknown) facts.states[F::Outline] = S::Supplied;

            // Check profile extent against .gbrjob GeneralSpecs.Size when present.
            if (res.job.has_size && !res.profile_outlines_um.empty()) {
                const Box pb = ring_bbox(res.profile_outlines_um[0]);
                const double w = pb.x1 - pb.x0;
                const double h = pb.y1 - pb.y0;
                if (std::fabs(w - res.job.size_x_um) > std::max(200.0, reg_tol_um * 4.0) ||
                    std::fabs(h - res.job.size_y_um) > std::max(200.0, reg_tol_um * 4.0)) {
                    add_issue(F::Outline, S::Unknown, facts.source.name,
                              "Profile dimensions disagree with job file GeneralSpecs.Size");
                }
            }
        } else {
            facts.states[F::Outline] = S::Unknown;
            add_issue(F::Outline, S::Unknown, profile_owner.empty() ? facts.source.name : profile_owner, prof.error);
        }
    } else if (pkg.supplement && pkg.supplement->has_outline_override && !pkg.supplement->outline_override_um.empty()) {
        res.profile_outlines_um = pkg.supplement->outline_override_um;
        res.board.boundaries = pkg.supplement->outline_override_um;
        for (const auto& cut : pkg.supplement->cutout_override_um) {
            res.board.cutouts.push_back(cut);
            Keepout ko;
            ko.kind = Keepout::Kind::All;
            ko.layer = -1;
            ko.shape = cut;
            ko.name = "supplement_cutout";
            res.board.keepouts.push_back(std::move(ko));
        }
        facts.states[F::Outline] = S::Supplied;
    } else {
        facts.states[F::Outline] = S::Absent;
        add_issue(F::Outline, S::Absent, facts.source.name,
                  "Missing board profile; outline is never inferred from copper bounding box");
    }

    // Collect all holes and preserved drill cuts deterministically.
    for (const auto& dd : res.drills) {
        for (const auto& h : dd.holes) res.holes.push_back(h);
        for (const auto& c : dd.cuts) res.drill_cuts.push_back(c);
    }

    // Temporary edges and splits die with the layer. Bound this workspace by
    // the remaining package allowance and charge retained vertices (including
    // unconnected flashes) to the package.
    const auto prepare_layer = [&](std::size_t index, InputBudget& remaining) {
        const auto& ld = res.layers[index];
        std::vector<PolyOp> poly_ops;
        InputBudget polygons = remaining;
        if (ld.file_polarity_negative && !res.profile_outlines_um.empty()) {
            PolyOp base;
            base.polarity = GerberPolarity::Dark;
            base.outer = res.profile_outlines_um[0];
            ensure_ccw(base.outer);
            base.holes = res.profile_cutouts_um;
            base.bbox = ring_bbox(base.outer);
            poly_ops.push_back(std::move(base));
        }
        for (int oi = 0; oi < static_cast<int>(ld.ops.size()); ++oi) {
            const auto& op = ld.ops[static_cast<std::size_t>(oi)];
            PolyOp po;
            po.polarity = ld.file_polarity_negative
                              ? (op.polarity == GerberPolarity::Dark ? GerberPolarity::Clear : GerberPolarity::Dark)
                              : op.polarity;
            if (!shape_to_poly_rings(op.shape, po.outer, po.holes)) continue;
            polygons.expand(po.outer.size(), 1);
            for (const auto& ring : po.holes) polygons.expand(ring.size(), 1);
            po.bbox = ring_bbox(po.outer);
            po.source_op_index = oi;
            poly_ops.push_back(std::move(po));
        }

        InputBudget workspace = remaining;
        auto layer_islands = compute_surviving_islands(poly_ops, workspace);
        for (const auto& island : layer_islands) {
            remaining.expand(island.outer.size(), 1);
            for (const auto& ring : island.holes) remaining.expand(ring.size(), 1);
        }
        return layer_islands;
    };

    // Process dense layers first while their temporary edges fit. Operation
    // count is an estimate. If it overestimates the wrong layer, release the
    // trial and try the original stack order once with the same input cap.
    std::vector<std::size_t> stack;
    for (const auto& [li, index] : copper_by_index)
        if (li < copper_count && (!res.layers[index].file_polarity_negative || !res.profile_outlines_um.empty()))
            stack.push_back(index);
    auto order = stack;
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        return res.layers[a].ops.size() > res.layers[b].ops.size();
    });
    std::vector<std::vector<IslandResult>> by_layer(res.layers.size());
    try {
        auto remaining = budget;
        for (const auto index : order) by_layer[index] = prepare_layer(index, remaining);
    } catch (const std::length_error&) {
        if (order == stack) throw;
        by_layer.clear();
        by_layer.resize(res.layers.size());
        for (const auto index : stack) by_layer[index] = prepare_layer(index, budget);
    }

    // Assign island IDs and report issues in stack order.
    int next_island_id = 0;
    for (const auto& [li, index] : copper_by_index) {
        if (li >= copper_count) continue;
        const auto& ld = res.layers[index];
        if (ld.file_polarity_negative && res.profile_outlines_um.empty()) {
            facts.states[F::Geometry] = S::Unsupported;
            add_issue(F::Geometry, S::Unsupported, ld.path, "Negative polarity layer requires a valid board profile");
            continue;
        }
        auto& layer_islands = by_layer[index];
        // Canonical sort of islands within a layer.
        std::sort(layer_islands.begin(), layer_islands.end(), [](const IslandResult& a, const IslandResult& b) {
            if (std::fabs(a.bbox.x0 - b.bbox.x0) > kWeldEpsUm) return a.bbox.x0 < b.bbox.x0;
            if (std::fabs(a.bbox.y0 - b.bbox.y0) > kWeldEpsUm) return a.bbox.y0 < b.bbox.y0;
            return a.area > b.area;
        });

        for (auto& isl : layer_islands) {
            GerberCopperIsland gci;
            gci.id = next_island_id++;
            gci.layer_index = li;
            gci.layer_name = ld.name;
            gci.outer_um = std::move(isl.outer);
            gci.holes_um = std::move(isl.holes);
            gci.area_um2 = isl.area;
            gci.bbox_um = isl.bbox;

            std::set<std::string> nets, comps, pins;
            for (int oi : isl.surviving_op_indices) {
                const auto& sop = ld.ops[static_cast<std::size_t>(oi)];
                if (!sop.net_attr.empty() && sop.net_attr != "N/C") nets.insert(sop.net_attr);
                if (!sop.component_attr.empty()) comps.insert(sop.component_attr);
                if (!sop.pin_attr.empty()) pins.insert(sop.pin_attr);
            }
            gci.observed_nets.assign(nets.begin(), nets.end());
            gci.observed_components.assign(comps.begin(), comps.end());
            gci.observed_pins.assign(pins.begin(), pins.end());
            if (gci.observed_nets.size() > 1) {
                gci.has_net_conflict = true;
                res.attribute_conflicts.push_back(
                    {"net", -1, gci.id, li, gci.observed_nets,
                     "Contradictory X2/X3 net labels on copper island " + std::to_string(gci.id)});
                add_issue(F::Nets, S::Unknown, ld.path,
                          "Contradictory X2/X3 net labels on copper island " + std::to_string(gci.id));
            }
            res.islands.push_back(std::move(gci));
        }

        // Check that copper layer geometry sits within the profile when a profile exists.
        if (!res.profile_outlines_um.empty() && !ld.bbox_um.empty()) {
            const Box pb = ring_bbox(res.profile_outlines_um[0]);
            if (!boxes_touch(pb, ld.bbox_um, reg_tol_um)) {
                registration_ok = false;
                add_issue(F::Geometry, S::Unknown, ld.path,
                          "Copper layer falls outside board profile (registration mismatch)");
            }
        }
    }

    // Verify drill registration before joining copper across layers.
    std::vector<Shape> island_shapes;
    island_shapes.reserve(res.islands.size());
    for (const auto& isl : res.islands) island_shapes.push_back(isl.to_shape());

    const detail::GerberBoxIndex island_boxes(res.islands.size(), [&](auto i) { return res.islands[i].bbox_um; });
    std::vector<std::vector<int>> hole_touched_islands(res.holes.size());
    for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
        const auto& h = res.holes[hi];
        if (!res.profile_outlines_um.empty()) {
            if (!point_in_profile(h.start_um, res.profile_outlines_um, res.profile_cutouts_um, reg_tol_um) ||
                (h.is_slot &&
                 !point_in_profile(h.end_um, res.profile_outlines_um, res.profile_cutouts_um, reg_tol_um))) {
                registration_ok = false;
                facts.states[F::Spans] = S::Unknown;
                add_issue(F::Spans, S::Unknown, h.source_file,
                          "Drill hole outside board profile (shifted drill origin)");
                continue;
            }
        }
        if (h.plating == GerberDrillPlating::Plated && h.span_from >= 0 && h.span_to >= h.span_from) {
            const Box hbox = h.shape().bbox();
            std::set<int> touched_layers;
            for (const auto ii : island_boxes.query(hbox, kZeroGap)) {
                const auto& isl = res.islands[ii];
                if (isl.layer_index < h.span_from || isl.layer_index > h.span_to) continue;
                if (hole_touches_island_exact(h, hbox, isl)) {
                    touched_layers.insert(isl.layer_index);
                    hole_touched_islands[hi].push_back(static_cast<int>(ii));
                }
            }
            const std::size_t min_layers = (h.span_to > h.span_from) ? 2u : 1u;
            if (touched_layers.size() < min_layers) {
                registration_ok = false;
                facts.states[F::Spans] = S::Unknown;
                add_issue(F::Spans, S::Unknown, h.source_file,
                          "Plated drill does not register with copper on its spanned layers (shifted drill origin)");
            }
        }
    }

    // Compute physical connected copper groups across layers using verified plated drills/slots.
    const std::size_t ni = res.islands.size();
    std::vector<int> dsu(ni);
    std::iota(dsu.begin(), dsu.end(), 0);
    auto dsu_find = [&](auto& self, int x) -> int {
        return dsu[static_cast<std::size_t>(x)] == x
                   ? x
                   : dsu[static_cast<std::size_t>(x)] = self(self, dsu[static_cast<std::size_t>(x)]);
    };
    auto dsu_unite = [&](int a, int b) {
        a = dsu_find(dsu_find, a);
        b = dsu_find(dsu_find, b);
        if (a != b) dsu[static_cast<std::size_t>(a)] = b;
    };

    // Same-layer touching islands (e.g. pinch-vertex contact).
    for (std::size_t i = 0; i < ni; ++i) {
        for (const auto j : island_boxes.query(res.islands[i].bbox_um, kZeroGap, i + 1)) {
            if (res.islands[i].layer_index != res.islands[j].layer_index) continue;
            if (dsu_find(dsu_find, static_cast<int>(i)) == dsu_find(dsu_find, static_cast<int>(j))) continue;
            if (islands_touch_exact(res.islands[i], res.islands[j]))
                dsu_unite(static_cast<int>(i), static_cast<int>(j));
        }
    }

    // Reuse registration contacts only after every drill has registered.
    std::map<int, std::vector<int>> group_holes;
    if (registration_ok) {
        for (const auto& hits : hole_touched_islands)
            for (std::size_t k = 1; k < hits.size(); ++k) dsu_unite(hits[0], hits[k]);
        for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
            const auto& hits = hole_touched_islands[hi];
            if (!hits.empty()) group_holes[dsu_find(dsu_find, hits.front())].push_back(static_cast<int>(hi));
        }
    }

    std::map<int, std::vector<int>> group_members;
    for (std::size_t i = 0; i < ni; ++i)
        group_members[dsu_find(dsu_find, static_cast<int>(i))].push_back(static_cast<int>(i));

    std::vector<GerberConnectedGroup> groups;
    for (auto& [root, members] : group_members) {
        GerberConnectedGroup grp;
        grp.island_ids = members;
        std::set<int> layers_set;
        std::set<std::string> nets, comps, pins;
        for (int iid : members) {
            const auto& isl = res.islands[static_cast<std::size_t>(iid)];
            layers_set.insert(isl.layer_index);
            grp.total_area_um2 += isl.area_um2;
            grp.bbox_um.add(isl.bbox_um);
            nets.insert(isl.observed_nets.begin(), isl.observed_nets.end());
            comps.insert(isl.observed_components.begin(), isl.observed_components.end());
            pins.insert(isl.observed_pins.begin(), isl.observed_pins.end());
        }
        if (auto it = group_holes.find(root); it != group_holes.end()) grp.hole_indices = std::move(it->second);
        for (const int hi : grp.hole_indices) {
            const auto& h = res.holes[static_cast<std::size_t>(hi)];
            if (!h.net_attr.empty() && h.net_attr != "N/C") nets.insert(h.net_attr);
            if (!h.component_attr.empty()) comps.insert(h.component_attr);
            if (!h.pin_attr.empty()) pins.insert(h.pin_attr);
        }
        grp.layer_indices.assign(layers_set.begin(), layers_set.end());
        grp.observed_nets.assign(nets.begin(), nets.end());
        grp.observed_components.assign(comps.begin(), comps.end());
        grp.observed_pins.assign(pins.begin(), pins.end());
        if (grp.observed_nets.size() > 1) grp.has_net_conflict = true;
        groups.push_back(std::move(grp));
    }

    std::sort(groups.begin(), groups.end(), [](const GerberConnectedGroup& a, const GerberConnectedGroup& b) {
        const int la = a.layer_indices.empty() ? -1 : a.layer_indices.front();
        const int lb = b.layer_indices.empty() ? -1 : b.layer_indices.front();
        if (la != lb) return la < lb;
        if (std::fabs(a.bbox_um.x0 - b.bbox_um.x0) > kWeldEpsUm) return a.bbox_um.x0 < b.bbox_um.x0;
        if (std::fabs(a.bbox_um.y0 - b.bbox_um.y0) > kWeldEpsUm) return a.bbox_um.y0 < b.bbox_um.y0;
        return a.total_area_um2 > b.total_area_um2;
    });
    for (std::size_t gi = 0; gi < groups.size(); ++gi) {
        groups[gi].id = static_cast<int>(gi);
        if (groups[gi].has_net_conflict) {
            // Avoid duplicating a conflict already reported with the exact same labels on one island.
            bool already_reported = false;
            for (int iid : groups[gi].island_ids) {
                const auto& isl = res.islands[static_cast<std::size_t>(iid)];
                if (isl.has_net_conflict && isl.observed_nets == groups[gi].observed_nets) {
                    already_reported = true;
                    break;
                }
            }
            if (!already_reported) {
                res.attribute_conflicts.push_back(
                    {"net", groups[gi].id, -1, -1, groups[gi].observed_nets,
                     "Contradictory X2/X3 net labels joined in copper group " + std::to_string(gi)});
                add_issue(F::Nets, S::Unknown, facts.source.name,
                          "Contradictory X2/X3 net labels joined in copper group " + std::to_string(gi));
            }
        }
    }
    res.groups = std::move(groups);

    // Reconcile optional independent design supplement under Item 164.
    std::vector<int> island_allowed_net(res.islands.size(), -1);
    if (pkg.supplement) {
        const auto& sup = *pkg.supplement;
        bool sup_valid = true;

        if (sup.version != 1) {
            sup_valid = false;
            add_issue(F::Geometry, S::Unsupported, sup.source_name, "Unsupported supplement version");
        }
        if (sup.terminals.empty() || sup.nets.empty()) {
            sup_valid = false;
            add_issue(F::Nets, S::Absent, sup.source_name, "Supplement missing design nets or terminals");
        }
        if (!sup.rules.supplied || sup.rules.default_width_um <= 0.0 || sup.rules.default_clearance_um <= 0.0) {
            sup_valid = false;
            facts.states[F::Rules] = S::Absent;
            add_issue(F::Rules, S::Absent, sup.source_name, "Supplement missing routing rules");
        }
        if (!sup.keepouts_supplied) {
            sup_valid = false;
            facts.states[F::Rules] = S::Unknown;
            add_issue(F::Rules, S::Unknown, sup.source_name, "Supplement did not account for keepouts");
        }

        // Build board.vias from supplement rules.
        std::map<std::string, int> via_by_name;
        for (const auto& vs : sup.rules.vias) {
            if (vs.name.empty() || vs.diameter_um <= 0.0 || vs.drill_um <= 0.0 || vs.drill_um > vs.diameter_um) {
                sup_valid = false;
                facts.states[F::Spans] = S::Unknown;
                add_issue(F::Spans, S::Unknown, vs.name, "Invalid supplement via diameter or drill");
                continue;
            }
            ViaPadstack vp;
            vp.name = vs.name;
            vp.diameter = vs.diameter_um;
            vp.drill = vs.drill_um;
            vp.kind = vs.kind;
            vp.top = vs.layer_from >= 0 ? vs.layer_from : 0;
            vp.bot = vs.layer_to >= 0 ? vs.layer_to : std::max(0, copper_count - 1);
            vp.layer_from = vs.layer_from;
            vp.layer_to = vs.layer_to;
            if (copper_count > 0 && (vp.top < 0 || vp.bot >= copper_count || vp.top > vp.bot)) {
                sup_valid = false;
                facts.states[F::Spans] = S::Unknown;
                add_issue(F::Spans, S::Unknown, vs.name, "Invalid supplement via layer span");
                continue;
            }
            via_by_name[vp.name] = static_cast<int>(res.board.vias.size());
            res.board.vias.push_back(std::move(vp));
        }

        // Build board.nets from supplement.
        std::map<std::string, int> net_by_name;
        for (const auto& nr : sup.nets) {
            if (nr.name.empty() || !net_by_name.emplace(nr.name, static_cast<int>(res.board.nets.size())).second) {
                sup_valid = false;
                add_issue(F::Nets, S::Unknown, nr.name, "Empty or duplicate supplement net name");
                continue;
            }
            Net net;
            net.name = nr.name;
            net.width = nr.width_um > 0.0 ? nr.width_um : sup.rules.default_width_um;
            net.clearance = nr.clearance_um > 0.0 ? nr.clearance_um : sup.rules.default_clearance_um;
            net.class_name = nr.class_name;
            if (!nr.via_name.empty()) {
                auto itv = via_by_name.find(nr.via_name);
                if (itv == via_by_name.end()) {
                    sup_valid = false;
                    add_issue(F::Rules, S::Unknown, nr.via_name, "Unknown net via in supplement");
                } else {
                    net.via = itv->second;
                }
            } else if (!res.board.vias.empty()) {
                net.via = 0;
            }
            res.board.nets.push_back(std::move(net));
        }

        // Build board.pads from supplement terminals.
        std::map<std::string, int> term_by_key;
        for (const auto& t : sup.terminals) {
            check_point_um(t.pos_um);
            Pad pad;
            pad.ref = t.component;
            pad.pin = t.pin;
            pad.pos = t.pos_um;
            if (!t.net.empty()) {
                auto itn = net_by_name.find(t.net);
                if (itn == net_by_name.end()) {
                    sup_valid = false;
                    add_issue(F::Nets, S::Unknown, t.component + "-" + t.pin, "Unknown terminal net in supplement");
                } else {
                    pad.net = itn->second;
                }
            }
            std::vector<int> resolved_layers;
            for (const auto& lname : t.layers) {
                const int li = res.board.layer_index(lname);
                if (li < 0) {
                    sup_valid = false;
                    add_issue(F::Layers, S::Unknown, lname, "Unknown terminal layer in supplement");
                } else {
                    resolved_layers.push_back(li);
                }
            }
            for (const auto& cs : t.copper) {
                if (cs.layer >= 0) {
                    if (cs.layer >= copper_count) {
                        sup_valid = false;
                        add_issue(F::Layers, S::Unknown, t.component + "-" + t.pin, "Terminal copper layer out of range");
                    } else {
                        pad.copper.push_back(cs);
                    }
                } else if (!resolved_layers.empty()) {
                    for (int li : resolved_layers) pad.copper.push_back({li, cs.shape});
                } else {
                    pad.copper.push_back({-1, cs.shape});
                }
            }
            if (pad.copper.empty()) {
                sup_valid = false;
                add_issue(F::Geometry, S::Unknown, t.component + "-" + t.pin, "Terminal missing pad copper geometry");
            }
            const int pad_idx = static_cast<int>(res.board.pads.size());
            const std::string ref_key = t.component + "-" + t.pin;
            term_by_key[ref_key] = pad_idx;
            if (!t.source_id.empty()) term_by_key[t.source_id] = pad_idx;
            if (pad.net >= 0) res.board.nets[static_cast<std::size_t>(pad.net)].pads.push_back(pad_idx);
            res.board.pads.push_back(std::move(pad));
        }

        // Verify explicit net terminal lists match pad net assignments without conflicts.
        for (std::size_t ni_idx = 0; ni_idx < sup.nets.size(); ++ni_idx) {
            const auto& nr = sup.nets[ni_idx];
            auto itn = net_by_name.find(nr.name);
            if (itn == net_by_name.end()) continue;
            const int net_id = itn->second;
            for (const auto& tk : nr.terminals) {
                auto itt = term_by_key.find(tk);
                if (itt == term_by_key.end()) {
                    sup_valid = false;
                    add_issue(F::Nets, S::Unknown, tk, "Net references missing terminal");
                    continue;
                }
                auto& pad = res.board.pads[static_cast<std::size_t>(itt->second)];
                if (pad.net >= 0 && pad.net != net_id) {
                    sup_valid = false;
                    add_issue(F::Nets, S::Unknown, tk, "Conflicting net assignment for terminal");
                } else if (pad.net < 0) {
                    pad.net = net_id;
                    res.board.nets[static_cast<std::size_t>(net_id)].pads.push_back(itt->second);
                }
            }
        }

        // Reconcile plotted copper groups with design terminals: a group touching two different
        // design nets is a physical short; a group touching one design net stays fixed copper of that net.
        for (const auto& grp : res.groups) {
            std::set<int> touched_nets;
            for (int iid : grp.island_ids) {
                const auto& isl = res.islands[static_cast<std::size_t>(iid)];
                const Shape& ishp = island_shapes[static_cast<std::size_t>(iid)];
                for (const auto& pad : res.board.pads) {
                    if (pad.net < 0) continue;
                    for (const auto& pcs : pad.copper) {
                        if (pcs.layer != -1 && pcs.layer != isl.layer_index) continue;
                        if (!boxes_touch(isl.bbox_um, pcs.shape.bbox(), kZeroGap)) continue;
                        if (dist_shape_shape(ishp, pcs.shape) <= kZeroGap) touched_nets.insert(pad.net);
                    }
                }
            }
            if (touched_nets.size() > 1) {
                sup_valid = false;
                add_issue(F::Nets, S::Unknown, facts.source.name,
                          "Plotted copper group " + std::to_string(grp.id) + " shorts multiple design nets");
            } else if (touched_nets.size() == 1) {
                const int net_id = *touched_nets.begin();
                for (int iid : grp.island_ids) island_allowed_net[static_cast<std::size_t>(iid)] = net_id;
            }
        }

        // Apply supplement keepouts.
        for (const auto& ks : sup.keepouts) {
            Keepout ko;
            ko.kind = ks.kind;
            ko.layer = (ks.layer.empty() || ks.layer == "*") ? -1 : res.board.layer_index(ks.layer);
            if (!ks.layer.empty() && ks.layer != "*" && ko.layer < 0) {
                sup_valid = false;
                add_issue(F::Layers, S::Unknown, ks.layer, "Unknown keepout layer in supplement");
                continue;
            }
            ko.shape = ks.shape;
            ko.clearance = ks.clearance_um;
            ko.name = ks.name.empty() ? "supplement_keepout" : ks.name;
            res.board.keepouts.push_back(std::move(ko));
        }

        if (sup.rules.supplied && sup.rules.default_width_um > 0.0 && sup.rules.default_clearance_um > 0.0) {
            res.board.default_width = sup.rules.default_width_um;
            res.board.default_clearance = sup.rules.default_clearance_um;
            if (sup_valid) facts.states[F::Rules] = S::Supplied;
        }
        if (sup_valid && !missing_required_drill) {
            facts.states[F::Nets] = S::Supplied;
        } else if (!sup.nets.empty()) {
            facts.states[F::Nets] = S::Unknown;
        }
        facts.supplements.push_back({sup.source_name.empty() ? "supplement.json" : sup.source_name,
                                     sup.source_sha256, "design_netlist_terminals_keepouts_rules"});
    }

    // Add every plotted copper island as fixed copper (or fixed obstacle) on Board::keepouts,
    // and protect every unplated hole/slot on all layers.
    for (std::size_t i = 0; i < res.islands.size(); ++i) {
        const auto& isl = res.islands[i];
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = isl.layer_index;
        ko.shape = island_shapes[i];
        ko.allowed_net = island_allowed_net[i];
        ko.name = "gerber_fixed_copper_" + std::to_string(isl.id);
        res.board.keepouts.push_back(std::move(ko));
    }
    for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
        const auto& h = res.holes[hi];
        if (h.plating == GerberDrillPlating::NonPlated) {
            Keepout ko;
            ko.kind = Keepout::Kind::All;
            ko.layer = -1;
            ko.shape = h.shape();
            ko.allowed_net = -1;
            ko.name = "gerber_npth_" + std::to_string(hi);
            res.board.keepouts.push_back(std::move(ko));
        }
    }

    res.board.name = res.job.source_name;
    return res;
}

// ---------------------------------------------------------------------------
// 6. Directory loader helper (headless, no KiCad required)
// ---------------------------------------------------------------------------

GerberReadResult read_gerber_directory(const std::string& dir_path, const std::string& job_filename,
                                       const std::string& supplement_filename, InputBudget budget) {
    namespace fs = std::filesystem;
    const fs::path base = fs::weakly_canonical(fs::path(dir_path));
    if (!fs::exists(base) || !fs::is_directory(base))
        throw std::invalid_argument("input.geometry: Gerber directory not found: " + dir_path);

    auto safe_read = [&](const fs::path& rel) -> std::string {
        const fs::path full = fs::weakly_canonical(base / rel);
        auto rel_check = fs::relative(full, base);
        for (const auto& part : rel_check) {
            if (part == "..")
                throw std::invalid_argument("input.geometry: path escapes Gerber directory: " + rel.string());
        }
        std::ifstream in(full, std::ios::binary);
        if (!in) throw std::invalid_argument("input.geometry: cannot open file: " + rel.string());
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    };

    fs::path chosen_job = job_filename;
    if (chosen_job.empty()) {
        std::vector<fs::path> found;
        for (const auto& entry : fs::directory_iterator(base)) {
            if (!entry.is_regular_file()) continue;
            const auto name = entry.path().filename().string();
            if (entry.path().extension() == ".gbrjob" || name == "manifest.json") found.push_back(entry.path().filename());
        }
        std::sort(found.begin(), found.end());
        if (found.size() != 1)
            throw std::invalid_argument("input.geometry: expected one .gbrjob or manifest.json in directory");
        chosen_job = found.front();
    }

    GerberPackage pkg;
    pkg.budget = budget;
    pkg.job_path = chosen_job.string();
    pkg.job_text = safe_read(chosen_job);

    const GerberJobSpec spec = parse_gerber_job(pkg.job_text, pkg.job_path);
    for (const auto& mf : spec.files) {
        const fs::path target = fs::weakly_canonical(base / fs::path(mf.path));
        if (fs::exists(target) && fs::is_regular_file(target)) {
            pkg.files[mf.path] = safe_read(mf.path);
        }
    }
    if (!supplement_filename.empty()) {
        const std::string sup_text = safe_read(supplement_filename);
        pkg.supplement = parse_gerber_supplement(sup_text, supplement_filename);
    }
    return read_gerber_package(pkg);
}

// ---------------------------------------------------------------------------
// 7. Physical copper-and-plated-drill connectivity and JSON export (item 147)
// ---------------------------------------------------------------------------

namespace {

const char* gerber_role_name(GerberFileRole role) {
    switch (role) {
        case GerberFileRole::Copper: return "copper";
        case GerberFileRole::Profile: return "profile";
        case GerberFileRole::Drill: return "drill";
        case GerberFileRole::SolderMask: return "solder_mask";
        case GerberFileRole::Silkscreen: return "silkscreen";
        case GerberFileRole::Paste: return "paste";
        case GerberFileRole::Other: return "other";
    }
    return "other";
}

const char* gerber_plating_name(GerberDrillPlating plating) {
    switch (plating) {
        case GerberDrillPlating::Plated: return "plated";
        case GerberDrillPlating::NonPlated: return "non_plated";
        case GerberDrillPlating::Unknown: return "unknown";
    }
    return "unknown";
}

const char* input_fact_name(InputFact fact) {
    switch (fact) {
        case InputFact::Units: return "units";
        case InputFact::Layers: return "layers";
        case InputFact::Geometry: return "geometry";
        case InputFact::Outline: return "outline";
        case InputFact::Nets: return "nets";
        case InputFact::Spans: return "spans";
        case InputFact::Locks: return "locks";
        case InputFact::Rules: return "rules";
        case InputFact::Fills: return "fills";
        case InputFact::Materials: return "materials";
    }
    return "geometry";
}

const char* input_state_name(InputState state) {
    switch (state) {
        case InputState::Absent: return "absent";
        case InputState::Unknown: return "unknown";
        case InputState::Unsupported: return "unsupported";
        case InputState::Supplied: return "supplied";
        case InputState::Defaulted: return "defaulted";
    }
    return "unknown";
}

void write_json_string(std::ostringstream& os, std::string_view s) {
    os << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': os << "\\\""; break;
            case '\\': os << "\\\\"; break;
            case '\b': os << "\\b"; break;
            case '\f': os << "\\f"; break;
            case '\n': os << "\\n"; break;
            case '\r': os << "\\r"; break;
            case '\t': os << "\\t"; break;
            default:
                if (c < 0x20u) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    os << "\\u00" << kHex[(c >> 4) & 0xfu] << kHex[c & 0xfu];
                } else {
                    os << static_cast<char>(c);
                }
                break;
        }
    }
    os << '"';
}

void write_json_num(std::ostringstream& os, double v) {
    if (!std::isfinite(v) || std::fabs(v) < 0.00005) v = 0.0;
    os << v;
}

void write_json_box(std::ostringstream& os, const Box& b) {
    if (b.empty()) {
        os << "null";
        return;
    }
    os << '[';
    write_json_num(os, b.x0);
    os << ',';
    write_json_num(os, b.y0);
    os << ',';
    write_json_num(os, b.x1);
    os << ',';
    write_json_num(os, b.y1);
    os << ']';
}

void write_json_str_list(std::ostringstream& os, const std::vector<std::string>& vals) {
    os << '[';
    for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i) os << ',';
        write_json_string(os, vals[i]);
    }
    os << ']';
}

void write_json_int_list(std::ostringstream& os, const std::vector<int>& vals) {
    os << '[';
    for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i) os << ',';
        os << vals[i];
    }
    os << ']';
}

void write_json_ring(std::ostringstream& os, const std::vector<Vec2>& ring) {
    os << '[';
    for (std::size_t i = 0; i < ring.size(); ++i) {
        if (i) os << ',';
        os << '[';
        write_json_num(os, ring[i].x);
        os << ',';
        write_json_num(os, ring[i].y);
        os << ']';
    }
    os << ']';
}

void write_json_groups(std::ostringstream& os, const std::vector<GerberConnectedGroup>& groups) {
    os << '[';
    for (std::size_t i = 0; i < groups.size(); ++i) {
        const auto& g = groups[i];
        if (i) os << ',';
        os << "{\"id\":" << g.id << ",\"island_ids\":";
        write_json_int_list(os, g.island_ids);
        os << ",\"hole_indices\":";
        write_json_int_list(os, g.hole_indices);
        os << ",\"layer_indices\":";
        write_json_int_list(os, g.layer_indices);
        os << ",\"total_area_um2\":";
        write_json_num(os, g.total_area_um2);
        os << ",\"bbox_um\":";
        write_json_box(os, g.bbox_um);
        os << ",\"observed_nets\":";
        write_json_str_list(os, g.observed_nets);
        os << ",\"observed_components\":";
        write_json_str_list(os, g.observed_components);
        os << ",\"observed_pins\":";
        write_json_str_list(os, g.observed_pins);
        os << ",\"has_net_conflict\":" << (g.has_net_conflict ? "true" : "false") << '}';
    }
    os << ']';
}

void write_json_eligibility(std::ostringstream& os, const InputEligibility& el) {
    os << "{\"allowed\":" << (el.allowed() ? "true" : "false") << ",\"reasons\":[";
    for (std::size_t i = 0; i < el.reasons.size(); ++i) {
        const auto& r = el.reasons[i];
        if (i) os << ',';
        os << "{\"code\":";
        write_json_string(os, refusal_code(r.fact));
        os << ",\"fact\":";
        write_json_string(os, input_fact_name(r.fact));
        os << ",\"state\":";
        write_json_string(os, input_state_name(r.state));
        os << ",\"object\":";
        write_json_string(os, r.object);
        os << ",\"message\":";
        write_json_string(os, r.message);
        os << '}';
    }
    os << "]}";
}

}  // namespace

GerberPhysicalConnectivity build_gerber_physical_connectivity(const GerberReadResult& res) {
    GerberPhysicalConnectivity out;
    if (res.board.input) {
        for (const auto& iss : res.board.input->issues) {
            const std::string_view m = iss.message;
            if (m.find("SameCoordinates mismatch") != std::string_view::npos ||
                m.find("Copper layer falls outside board profile") != std::string_view::npos ||
                m.find("Missing required drill file") != std::string_view::npos ||
                m.find("Conflicting drill plating") != std::string_view::npos ||
                m.find("Conflicting drill span") != std::string_view::npos ||
                m.find("Unknown drill plating") != std::string_view::npos ||
                m.find("Invalid drill layer span") != std::string_view::npos ||
                m.find("Duplicate copper layer index") != std::string_view::npos) {
                out.file_registration_ok = false;
            }
            if (m.find("Drill hole outside board profile") != std::string_view::npos ||
                m.find("Plated drill does not register with copper") != std::string_view::npos) {
                out.drill_registration_ok = false;
            }
        }
    }

    const std::size_t ni = res.islands.size();

    const detail::GerberBoxIndex island_boxes(ni, [&](auto i) { return res.islands[i].bbox_um; });
    out.hole_touched_islands.assign(res.holes.size(), {});
    for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
        const auto& h = res.holes[hi];
        if (h.plating != GerberDrillPlating::Plated) continue;
        if (h.span_from < 0 || h.span_to < h.span_from) continue;
        const Box hbox = h.shape().bbox();
        for (const auto ii : island_boxes.query(hbox, kZeroGap)) {
            const auto& isl = res.islands[ii];
            if (isl.layer_index < h.span_from || isl.layer_index > h.span_to) continue;
            if (hole_touches_island_exact(h, hbox, isl))
                out.hole_touched_islands[hi].push_back(static_cast<int>(ii));
        }
    }

    std::vector<int> dsu(ni);
    std::iota(dsu.begin(), dsu.end(), 0);
    auto dsu_find = [&](auto& self, int x) -> int {
        return dsu[static_cast<std::size_t>(x)] == x
                   ? x
                   : dsu[static_cast<std::size_t>(x)] = self(self, dsu[static_cast<std::size_t>(x)]);
    };
    auto dsu_unite = [&](int a, int b) {
        a = dsu_find(dsu_find, a);
        b = dsu_find(dsu_find, b);
        if (a != b) dsu[static_cast<std::size_t>(a)] = b;
    };

    // Same-layer touching islands.
    for (std::size_t i = 0; i < ni; ++i) {
        for (const auto j : island_boxes.query(res.islands[i].bbox_um, kZeroGap, i + 1)) {
            if (res.islands[i].layer_index != res.islands[j].layer_index) continue;
            if (dsu_find(dsu_find, static_cast<int>(i)) == dsu_find(dsu_find, static_cast<int>(j))) continue;
            if (islands_touch_exact(res.islands[i], res.islands[j]))
                dsu_unite(static_cast<int>(i), static_cast<int>(j));
        }
    }

    // Cross-layer joins via plated drills/slots touching surviving copper islands.
    // Never consult expected net names or X2/X3 labels.
    std::map<int, std::vector<int>> group_holes;
    if (out.file_registration_ok) {
        for (const auto& hits : out.hole_touched_islands)
            for (std::size_t k = 1; k < hits.size(); ++k) dsu_unite(hits[0], hits[k]);
        for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
            const auto& hits = out.hole_touched_islands[hi];
            if (!hits.empty()) group_holes[dsu_find(dsu_find, hits.front())].push_back(static_cast<int>(hi));
        }
    }

    std::map<int, std::vector<int>> group_members;
    for (std::size_t i = 0; i < ni; ++i)
        group_members[dsu_find(dsu_find, static_cast<int>(i))].push_back(static_cast<int>(i));

    std::vector<GerberConnectedGroup> groups;
    groups.reserve(group_members.size());
    for (auto& [root, members] : group_members) {
        GerberConnectedGroup grp;
        grp.island_ids = members;
        std::set<int> layers_set;
        std::set<std::string> nets, comps, pins;
        for (int iid : members) {
            const auto& isl = res.islands[static_cast<std::size_t>(iid)];
            layers_set.insert(isl.layer_index);
            grp.total_area_um2 += isl.area_um2;
            grp.bbox_um.add(isl.bbox_um);
            nets.insert(isl.observed_nets.begin(), isl.observed_nets.end());
            comps.insert(isl.observed_components.begin(), isl.observed_components.end());
            pins.insert(isl.observed_pins.begin(), isl.observed_pins.end());
        }
        if (auto it = group_holes.find(root); it != group_holes.end()) grp.hole_indices = std::move(it->second);
        for (const int hi : grp.hole_indices) {
            const auto& h = res.holes[static_cast<std::size_t>(hi)];
            if (!h.net_attr.empty() && h.net_attr != "N/C") nets.insert(h.net_attr);
            if (!h.component_attr.empty()) comps.insert(h.component_attr);
            if (!h.pin_attr.empty()) pins.insert(h.pin_attr);
        }
        grp.layer_indices.assign(layers_set.begin(), layers_set.end());
        grp.observed_nets.assign(nets.begin(), nets.end());
        grp.observed_components.assign(comps.begin(), comps.end());
        grp.observed_pins.assign(pins.begin(), pins.end());
        if (grp.observed_nets.size() > 1) grp.has_net_conflict = true;
        groups.push_back(std::move(grp));
    }

    std::sort(groups.begin(), groups.end(), [](const GerberConnectedGroup& a, const GerberConnectedGroup& b) {
        const int la = a.layer_indices.empty() ? -1 : a.layer_indices.front();
        const int lb = b.layer_indices.empty() ? -1 : b.layer_indices.front();
        if (la != lb) return la < lb;
        if (std::fabs(a.bbox_um.x0 - b.bbox_um.x0) > kWeldEpsUm) return a.bbox_um.x0 < b.bbox_um.x0;
        if (std::fabs(a.bbox_um.y0 - b.bbox_um.y0) > kWeldEpsUm) return a.bbox_um.y0 < b.bbox_um.y0;
        return a.total_area_um2 > b.total_area_um2;
    });
    for (std::size_t gi = 0; gi < groups.size(); ++gi) groups[gi].id = static_cast<int>(gi);
    out.physical_groups = std::move(groups);
    return out;
}

std::string detail::plot_json_string(std::string_view text) {
    std::ostringstream out;
    write_json_string(out, text);
    return out.str();
}

static std::string format_gerber_inspection(const GerberReadResult& res, const FabCapabilityProfile* selected) {
    const GerberPhysicalConnectivity phys = build_gerber_physical_connectivity(res);
    const auto fab_profile = detail::audit_gerber_with_connectivity(res, phys, selected);

    std::vector<int> island_to_group(res.islands.size(), -1);
    for (const auto& g : phys.physical_groups) {
        for (int iid : g.island_ids) {
            if (iid >= 0 && static_cast<std::size_t>(iid) < island_to_group.size())
                island_to_group[static_cast<std::size_t>(iid)] = g.id;
        }
    }
    std::vector<int> island_to_strict_group(res.islands.size(), -1);
    for (const auto& g : res.groups) {
        for (int iid : g.island_ids) {
            if (iid >= 0 && static_cast<std::size_t>(iid) < island_to_strict_group.size())
                island_to_strict_group[static_cast<std::size_t>(iid)] = g.id;
        }
    }

    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(4);

    os << "{\"schema_version\":1,\"coord_frame\":\"gerber_um_y_up\"";

    os << ",\"job\":{\"source_name\":";
    write_json_string(os, res.job.source_name);
    os << ",\"source_sha256\":";
    write_json_string(os, res.job.source_sha256);
    os << ",\"copper_layer_count\":" << res.job.copper_layer_count;
    os << ",\"copper_layer_names\":";
    write_json_str_list(os, res.job.copper_layer_names);
    os << ",\"registration_tolerance_um\":";
    write_json_num(os, res.job.registration_tolerance_um);
    os << '}';

    os << ",\"registration\":{\"file_registration_ok\":" << (phys.file_registration_ok ? "true" : "false")
       << ",\"drill_registration_ok\":" << (phys.drill_registration_ok ? "true" : "false") << ",\"issues\":[";
    if (res.board.input) {
        for (std::size_t i = 0; i < res.board.input->issues.size(); ++i) {
            const auto& iss = res.board.input->issues[i];
            if (i) os << ',';
            os << "{\"fact\":";
            write_json_string(os, input_fact_name(iss.fact));
            os << ",\"state\":";
            write_json_string(os, input_state_name(iss.state));
            os << ",\"object\":";
            write_json_string(os, iss.object);
            os << ",\"message\":";
            write_json_string(os, iss.message);
            os << '}';
        }
    }
    os << "]}";

    os << ",\"eligibility\":{\"inspect\":";
    write_json_eligibility(os, res.check(InputOperation::Inspect));
    os << ",\"connectivity\":";
    write_json_eligibility(os, res.check(InputOperation::Connectivity));
    os << ",\"route\":";
    write_json_eligibility(os, res.check(InputOperation::Route));
    os << '}';

    os << ",\"layers\":[";
    for (std::size_t i = 0; i < res.layers.size(); ++i) {
        const auto& l = res.layers[i];
        if (i) os << ',';
        os << "{\"name\":";
        write_json_string(os, l.name);
        os << ",\"path\":";
        write_json_string(os, l.path);
        os << ",\"role\":";
        write_json_string(os, gerber_role_name(l.role));
        os << ",\"copper_index\":" << l.copper_index << ",\"unit\":";
        write_json_string(os, l.unit);
        os << ",\"precision_um\":";
        write_json_num(os, l.precision_um);
        os << ",\"op_count\":" << l.ops.size() << ",\"bbox_um\":";
        write_json_box(os, l.bbox_um);
        if (auto it = l.file_attributes.find(".FileFunction"); it != l.file_attributes.end()) {
            os << ",\"file_function\":";
            write_json_string(os, it->second);
        }
        if (!l.profile_segments.empty()) {
            const Vec2 p = l.profile_segments.front().a;
            os << ",\"first_draw_um\":[" << p.x << ',' << p.y << ']';
        }
        if (l.role == GerberFileRole::Profile) {
            const bool invalid = l.file_polarity_negative ||
                std::any_of(l.ops.begin(), l.ops.end(), [](const auto& op) {
                    return op.is_flash || op.polarity == GerberPolarity::Clear;
                });
            os << ",\"invalid_profile_ink\":" << (invalid ? "true" : "false");
            const auto precision = os.precision(6);  // Keep the reader's snap_um resolution.
            os << ",\"profile_draws_um\":[";
            for (std::size_t k = 0; k < l.profile_draws.size(); ++k) {
                const auto& d = l.profile_draws[k];
                if (k) os << ',';
                os << '[' << d.a.x << ',' << d.a.y << ',' << d.b.x << ',' << d.b.y;
                if (d.direction) os << ',' << d.center.x << ',' << d.center.y << ',' << d.direction;
                os << ']';
            }
            os << ']';
            os.precision(precision);
        }
        os << '}';
    }
    os << ']';

    os << ",\"holes\":[";
    for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
        const auto& h = res.holes[hi];
        if (hi) os << ',';
        os << "{\"index\":" << hi << ",\"source_file\":";
        write_json_string(os, h.source_file);
        os << ",\"tool_id\":" << h.tool_id << ",\"start_um\":[";
        write_json_num(os, h.start_um.x);
        os << ',';
        write_json_num(os, h.start_um.y);
        os << "],\"end_um\":[";
        write_json_num(os, h.end_um.x);
        os << ',';
        write_json_num(os, h.end_um.y);
        os << "],\"diameter_um\":";
        write_json_num(os, h.diameter_um);
        os << ",\"is_slot\":" << (h.is_slot ? "true" : "false") << ",\"cut_id\":" << h.cut_id << ",\"plating\":";
        write_json_string(os, gerber_plating_name(h.plating));
        os << ",\"span_from\":" << h.span_from << ",\"span_to\":" << h.span_to << ",\"net_attr\":";
        write_json_string(os, h.net_attr);
        os << ",\"component_attr\":";
        write_json_string(os, h.component_attr);
        os << ",\"pin_attr\":";
        write_json_string(os, h.pin_attr);
        os << ",\"touched_island_ids\":";
        write_json_int_list(os, phys.hole_touched_islands[hi]);
        os << '}';
    }
    os << ']';

    auto drill_cut_kind_str = [](GerberDrillCutKind kind) -> const char* {
        switch (kind) {
            case GerberDrillCutKind::StraightG85: return "straight_g85";
            case GerberDrillCutKind::StraightRouted: return "straight_routed";
            case GerberDrillCutKind::Compound: return "compound";
        }
        return "compound";
    };
    os << ",\"drill_cuts\":[";
    for (std::size_t ci = 0; ci < res.drill_cuts.size(); ++ci) {
        const auto& c = res.drill_cuts[ci];
        if (ci) os << ',';
        os << "{\"index\":" << ci << ",\"cut_index\":" << c.cut_index << ",\"source_file\":";
        write_json_string(os, c.source_file);
        os << ",\"tool_id\":" << c.tool_id << ",\"kind\":";
        write_json_string(os, drill_cut_kind_str(c.kind));
        os << ",\"start_um\":[";
        write_json_num(os, c.start_um.x);
        os << ',';
        write_json_num(os, c.start_um.y);
        os << "],\"end_um\":[";
        write_json_num(os, c.end_um.x);
        os << ',';
        write_json_num(os, c.end_um.y);
        os << "],\"diameter_um\":";
        write_json_num(os, c.diameter_um);
        os << ",\"move_count\":" << c.move_count << ",\"has_arc\":" << (c.has_arc ? "true" : "false")
           << ",\"plating\":";
        write_json_string(os, gerber_plating_name(c.plating));
        os << ",\"span_from\":" << c.span_from << ",\"span_to\":" << c.span_to << '}';
    }
    os << ']';

    os << ",\"islands\":[";
    for (std::size_t ii = 0; ii < res.islands.size(); ++ii) {
        const auto& isl = res.islands[ii];
        if (ii) os << ',';
        os << "{\"id\":" << isl.id << ",\"layer_index\":" << isl.layer_index << ",\"layer_name\":";
        write_json_string(os, isl.layer_name);
        os << ",\"group_id\":" << island_to_group[ii] << ",\"strict_group_id\":" << island_to_strict_group[ii]
           << ",\"area_um2\":";
        write_json_num(os, isl.area_um2);
        os << ",\"bbox_um\":";
        write_json_box(os, isl.bbox_um);
        os << ",\"outer_um\":";
        write_json_ring(os, isl.outer_um);
        os << ",\"holes_um\":[";
        for (std::size_t hi = 0; hi < isl.holes_um.size(); ++hi) {
            if (hi) os << ',';
            write_json_ring(os, isl.holes_um[hi]);
        }
        os << "],\"observed_nets\":";
        write_json_str_list(os, isl.observed_nets);
        os << ",\"observed_components\":";
        write_json_str_list(os, isl.observed_components);
        os << ",\"observed_pins\":";
        write_json_str_list(os, isl.observed_pins);
        os << ",\"has_net_conflict\":" << (isl.has_net_conflict ? "true" : "false")
           << ",\"has_component_conflict\":" << (isl.has_component_conflict ? "true" : "false") << '}';
    }
    os << ']';

    os << ",\"groups\":";
    write_json_groups(os, phys.physical_groups);
    os << ",\"strict_groups\":";
    write_json_groups(os, res.groups);

    os << ",\"attribute_conflicts\":[";
    for (std::size_t i = 0; i < res.attribute_conflicts.size(); ++i) {
        const auto& c = res.attribute_conflicts[i];
        if (i) os << ',';
        os << "{\"kind\":";
        write_json_string(os, c.kind);
        os << ",\"group_id\":" << c.group_id << ",\"island_id\":" << c.island_id
           << ",\"layer_index\":" << c.layer_index << ",\"values\":";
        write_json_str_list(os, c.values);
        os << ",\"message\":";
        write_json_string(os, c.message);
        os << '}';
    }
    os << ']';
    os << ",\"fab_profile_audit\":" << format_fab_profile_audit_json(fab_profile);
    os << '}';
    return os.str();
}

std::string gerber_inspect_json(const GerberReadResult& res) {
    return format_gerber_inspection(res, nullptr);
}

std::string gerber_inspect_json(const GerberReadResult& res, const FabCapabilityProfile& profile) {
    return format_gerber_inspection(res, &profile);
}

}  // namespace kr
