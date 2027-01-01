// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/si_canvas_heatmaps.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <thread>
#include <utility>

namespace kr::si_canvas {
namespace {
constexpr double pi = std::numbers::pi, turn = 2 * pi;
constexpr std::size_t max_segments = 2'000'000;
void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid heatmap geometry, scale or electrical data");
}

bool coordinate(Nm n) {
    return n >= -1'000'000'000'000 && n <= 1'000'000'000'000;
}
void check(Point p) {
    require(coordinate(p.x_nm) && coordinate(p.y_nm) && coordinate(p.z_nm));
}
bool positive(double n) {
    return n >= 1e-9 && n <= 1e12;
}

double delta(double a, double b, bool clockwise) {
    double d = clockwise ? a - b : b - a;
    return d < 0 ? d + turn : d;
}

struct XYZ {
    double x, y, z;
};
XYZ xyz(Point p) {
    return {double(p.x_nm), double(p.y_nm), double(p.z_nm)};
}

struct Path {
    const Span& span;
    XYZ a, b;
    double dx, dy, dz, length, radius = 0, angle = 0, sweep = 0;

    explicit Path(const Span& s)
        : span(s), a(xyz(s.from)), b(xyz(s.to)), dx(b.x - a.x), dy(b.y - a.y), dz(b.z - a.z),
          length(std::hypot(dx, dy, dz)) {
        check(s.from);
        check(s.to);
        require(positive(s.width_um) && positive(s.copper_um) && positive(s.gap_um) && positive(s.height_um) &&
                s.er >= 1 && s.er <= 100 && std::abs(s.current_a) <= 1e9 &&
                (!s.solved_drop_mv || std::abs(*s.solved_drop_mv) <= 1e15));
        if (dz != 0)
            require(!s.arc && dx == 0 && dy == 0 && s.from.layer != s.to.layer);
        else
            require(s.from.layer == s.to.layer);
        if (s.arc) {
            auto c = *s.arc;
            require(coordinate(c.x_nm) && coordinate(c.y_nm));
            radius = std::hypot(a.x - c.x_nm, a.y - c.y_nm);
            require(radius > 0 && std::abs(radius - std::hypot(b.x - c.x_nm, b.y - c.y_nm)) <= 1);
            angle = std::atan2(a.y - c.y_nm, a.x - c.x_nm);
            sweep = delta(angle, std::atan2(b.y - c.y_nm, b.x - c.x_nm), c.clockwise);
            if (s.from == s.to) sweep = turn;
            length = radius * sweep;
        }
        require(length > 0);
    }

    XYZ at(double t) const {
        if (t == 0) return a;
        if (t == 1) return b;
        if (!span.arc) return {a.x + t * dx, a.y + t * dy, a.z + t * dz};
        const auto c = *span.arc;
        const double theta = angle + (c.clockwise ? -t : t) * sweep;
        return {c.x_nm + radius * std::cos(theta), c.y_nm + radius * std::sin(theta), a.z};
    }

    Point point(double t) const {
        const auto p = at(t);
        const Nm z = std::llround(p.z);
        const auto layer =
            std::abs(z - span.from.z_nm) < std::abs(z - span.to.z_nm) ? span.from.layer : span.to.layer;
        return {std::llround(p.x), std::llround(p.y), layer, z};
    }

    double parameter(double theta) const { return delta(angle, theta, span.arc->clockwise) / sweep; }

    double nearest(XYZ p) const {
        if (!span.arc)
            return std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy + (p.z - a.z) * dz) / (length * length), 0.,
                              1.);
        auto c = *span.arc;
        double t = parameter(std::atan2(p.y - c.y_nm, p.x - c.x_nm));
        if (t <= 1) return t;
        return std::hypot(p.x - a.x, p.y - a.y) <= std::hypot(p.x - b.x, p.y - b.y) ? 0 : 1;
    }
};

bool inside(const Void& v, XYZ p) {
    bool odd = false;
    auto a = v.outline.back();
    for (auto b : v.outline) {
        const double side = (b.x_nm - a.x_nm) * (p.y - a.y_nm) - (b.y_nm - a.y_nm) * (p.x - a.x_nm);
        if (side == 0 && p.x >= std::min(a.x_nm, b.x_nm) && p.x <= std::max(a.x_nm, b.x_nm) &&
            p.y >= std::min(a.y_nm, b.y_nm) && p.y <= std::max(a.y_nm, b.y_nm))
            return true;
        if ((a.y_nm > p.y) != (b.y_nm > p.y) && (side > 0) == (b.y_nm > a.y_nm)) odd = !odd;
        a = b;
    }
    return odd;
}

// Intersect the original primitive with finite polygon edges. Even a slot
// narrower than one rendering step gets its own boundary vertices.
void split(const Path& p, const Void& v, std::vector<double>& cuts) {
    auto a = v.outline.back();
    for (auto b : v.outline) {
        const double dx = static_cast<double>(b.x_nm - a.x_nm), dy = static_cast<double>(b.y_nm - a.y_nm);
        if (p.span.arc) {
            const auto c = *p.span.arc;
            const double length = std::hypot(dx, dy);
            const double x = static_cast<double>(c.x_nm - a.x_nm), y = static_cast<double>(c.y_nm - a.y_nm);
            // Project the center onto the edge, then advance by half a chord.
            const double along = (x * dx + y * dy) / length;
            const double normal = (x * dy - y * dx) / length;
            const double square = p.radius * p.radius - normal * normal;
            if (square >= 0) {
                const double half = std::sqrt(square);
                for (double d : {along - half, along + half}) {
                    if (d < 0 || d > length) continue;
                    const double t = p.parameter(std::atan2(d * dy / length - y, d * dx / length - x));
                    if (t > 0 && t < 1) cuts.push_back(t);
                }
            }
        } else {
            const double det = p.dx * dy - p.dy * dx;
            if (det != 0) {
                const double x = a.x_nm - p.a.x, y = a.y_nm - p.a.y;
                const double t = (x * dy - y * dx) / det, u = (x * p.dy - y * p.dx) / det;
                if (t > 0 && t < 1 && u >= 0 && u <= 1) cuts.push_back(t);
            }
        }
        a = b;
    }
}

struct Window {
    double lo, hi, gap_um, edge_ps, swing_mv;
};

// Same-layer parallel straight runs, coaxial arc sweeps or adjacent
// parallel barrels. Clip the overlap before computing its electrical length.
void couple(const Path& p, const Aggressor& source, const Path& q, std::vector<Window>& windows,
            std::vector<double>& cuts) {
    auto add = [&](double lo, double hi, double distance) {
        if (lo >= hi) return;
        const double gap = distance / 1000 - (p.span.width_um + q.span.width_um) / 2;
        windows.push_back({lo, hi, std::max(0., gap), source.edge_ps, source.swing_mv});
        cuts.push_back(lo);
        cuts.push_back(hi);
    };
    if (p.dz != 0 && q.dz != 0) {
        auto u = p.nearest(q.a), v = p.nearest(q.b);
        add(std::min(u, v), std::max(u, v), std::hypot(p.a.x - q.a.x, p.a.y - q.a.y));
        return;
    }
    if (p.dz != 0 || q.dz != 0 || p.span.from.layer != q.span.from.layer || bool(p.span.arc) != bool(q.span.arc))
        return;
    if (!p.span.arc) {
        if (std::abs(p.dx * q.dy - p.dy * q.dx) > 1e-12 * p.length * q.length) return;
        auto u = p.nearest(q.a), v = p.nearest(q.b);
        double d = std::abs((q.a.x - p.a.x) * p.dy - (q.a.y - p.a.y) * p.dx) / p.length;
        add(std::min(u, v), std::max(u, v), d);
    } else if (p.span.arc->x_nm == q.span.arc->x_nm && p.span.arc->y_nm == q.span.arc->y_nm) {
        const bool reverse = p.span.arc->clockwise != q.span.arc->clockwise;
        double start = delta(p.angle, q.angle, p.span.arc->clockwise) - (reverse ? q.sweep : 0);
        for (double s : {start - turn, start, start + turn})
            add(std::max(0., s / p.sweep), std::min(1., (s + q.sweep) / p.sweep), std::abs(p.radius - q.radius));
    }
}

struct Piece {
    std::size_t span;
    double lo, hi, height;
    std::size_t steps;
    std::vector<Window> runs;
};

struct Estimate {
    Values fields{};
    double ps_per_mm, drop_per_mm;
};

// Quasi-TEM width correction and effective-permittivity approximation.
// A void increases the distance to the next usable reference. Model the
// plated barrel as an annulus for DC and a coaxial transition for Z0.
Estimate evaluate(const Path& p, const Piece& piece, const Options& opts) {
    const Span& s = p.span;
    const double h = piece.height, w = s.width_um, t = s.copper_um;
    const double u = (w + t) / h;
    double er = s.er, z;
    if (p.dz != 0)
        z = 60 / std::sqrt(er) * std::log1p(2 * h / (w + 2 * t));
    else if (s.stripline)
        z = 30 * pi / std::sqrt(er) / (u / 2 + 0.441);
    else {
        er = (s.er + 1) / 2 + (s.er - 1) / (2 * std::sqrt(1 + 12 / u));
        z = u <= 1 ? 60 / std::sqrt(er) * std::log(8 / u + u / 4)
                   : 120 * pi / std::sqrt(er) / (u + 1.393 + 0.667 * std::log(u + 1.444));
    }
    const double pair_factor =
        s.stripline ? 0.347 * std::exp(-1.45 * s.gap_um / h) : 0.48 * std::exp(-0.96 * s.gap_um / h);
    Estimate e{};
    e.ps_per_mm = std::sqrt(er) / 0.299792458;
    const double area_um2 = p.dz != 0 ? pi * t * (w + t) : w * t;
    e.drop_per_mm = s.solved_drop_mv ? *s.solved_drop_mv / (p.length / 1e6)
                                     : s.current_a * opts.resistivity_ohm_m * 1e12 / area_um2;
    Values& v = e.fields;
    v.z0_deviation = z - opts.target_ohm;
    v.zdiff_deviation = 2 * z * (1 - pair_factor) - opts.target_diff_ohm;
    v.severity = 1 - s.height_um / h;
    v.next_db = v.fext_db = -240;
    for (const Window& run : piece.runs) {
        // Weak coupling with finite rise time. In homogeneous dielectric
        // the electric and magnetic forward terms cancel.
        double ratio = (run.hi - run.lo) * p.length / 1e6 * e.ps_per_mm / run.edge_ps;
        double k = std::exp(-run.gap_um / h);
        double next = 0.25 * k * std::min(1., 2 * ratio);
        double fext = 0.5 * k * (1 - er / s.er) * std::min(1., ratio);
        v.next_mv = std::max(v.next_mv, next * run.swing_mv);
        v.fext_mv = std::max(v.fext_mv, fext * run.swing_mv);
        v.next_db = std::max(v.next_db, 20 * std::log10(std::max(1e-12, next)));
        v.fext_db = std::max(v.fext_db, 20 * std::log10(std::max(1e-12, fext)));
    }
    return e;
}

} // namespace

Rgb ramp_color(Palette palette, double f) {
    require(std::isfinite(f));
    constexpr std::array<Rgb, 5> viridis{
        {{68, 1, 84}, {59, 82, 139}, {33, 145, 140}, {94, 201, 98}, {253, 231, 37}}};
    constexpr std::array<Rgb, 5> cividis{
        {{0, 34, 78}, {67, 78, 108}, {125, 124, 120}, {188, 174, 108}, {254, 232, 56}}};
    constexpr std::array<Rgb, 5> diverging{
        {{0, 114, 178}, {86, 180, 233}, {248, 248, 248}, {230, 159, 0}, {213, 94, 0}}};
    const auto& ramp = palette == Palette::Viridis ? viridis : palette == Palette::Cividis ? cividis : diverging;
    const double t = std::clamp(f, 0., 1.) * 4;
    const auto i = std::min(3, int(t));
    Rgb out{};
    for (int j = 0; j < 3; ++j)
        out[j] = static_cast<std::uint8_t>(std::lround(std::lerp(double(ramp[i][j]), double(ramp[i + 1][j]), t - i)));
    return out;
}

Void::Void(int layer, Nm left, Nm bottom, Nm right, Nm top, double height_um)
    : Void(layer, {{left, bottom}, {right, bottom}, {right, top}, {left, top}}, height_um) {
    require(left < right && bottom < top);
}

Void::Void(int layer, std::vector<XY> polygon, double height_um)
    : layer(layer), outline(std::move(polygon)), alternate_height_um(height_um) {}

double Values::get(Field field) const {
    switch (field) {
    case Field::Z0Deviation:
        return z0_deviation;
    case Field::ZdiffDeviation:
        return zdiff_deviation;
    case Field::NextMv:
        return next_mv;
    case Field::FextMv:
        return fext_mv;
    case Field::NextDb:
        return next_db;
    case Field::FextDb:
        return fext_db;
    case Field::DropMv:
        return drop_mv;
    case Field::ReturnPath:
        return severity;
    }
    throw std::invalid_argument("unknown field");
}

Heatmap::Heatmap(std::vector<Span> route, const std::vector<Void>& voids, const std::vector<Aggressor>& aggressors,
                 Options options, unsigned threads)
    : route_(std::move(route)) {
    require(!route_.empty() && threads > 0 && positive(options.step_mm) && positive(options.target_ohm) &&
            positive(options.target_diff_ohm) && positive(options.resistivity_ohm_m));
    for (const auto& v : voids) {
        require(v.outline.size() >= 3 && positive(v.alternate_height_um));
        auto prev = v.outline.back();
        for (auto vertex : v.outline) {
            require(coordinate(vertex.x_nm) && coordinate(vertex.y_nm) &&
                    (vertex.x_nm != prev.x_nm || vertex.y_nm != prev.y_nm));
            prev = vertex;
        }
    }
    std::vector<Path> sources, paths;
    for (const auto& a : aggressors) {
        require(positive(a.edge_ps) && positive(a.swing_mv));
        sources.emplace_back(a.run);
    }

    std::vector<Piece> pieces;
    std::size_t segment_count = 0;
    double mm = 0;
    for (std::size_t i = 0; i < route_.size(); ++i) {
        const auto& s = route_[i];
        require(!i || route_[i - 1].to == s.from);
        const Path& p = paths.emplace_back(s);
        starts_.push_back(mm);
        mm += p.length / 1e6;
        std::vector<double> cuts{0, 1};
        for (const auto& v : voids)
            if (v.layer == s.from.layer || v.layer == s.to.layer) split(p, v, cuts);
        for (auto gap : s.gaps) {
            require(gap.lo >= 0 && gap.lo < gap.hi && gap.hi <= 1 &&
                    positive(gap.alternate_height_um) && gap.alternate_height_um > s.height_um);
            cuts.push_back(gap.lo);
            cuts.push_back(gap.hi);
        }
        std::vector<Window> windows;
        for (std::size_t j = 0; j < sources.size(); ++j)
            couple(p, aggressors[j], sources[j], windows, cuts);
        std::sort(cuts.begin(), cuts.end());
        double lo = 0;
        for (double hi : cuts) {
            if (hi <= lo || (hi < 1 && std::min(hi - lo, 1 - hi) * p.length < 1e-4)) continue;
            const double mid = (lo + hi) / 2;
            const auto q = p.at(mid);
            double h = s.height_um;
            for (const auto& v : voids) {
                if ((v.layer == s.from.layer || v.layer == s.to.layer) && inside(v, q)) {
                    require(v.alternate_height_um > s.height_um);
                    h = std::max(h, v.alternate_height_um);
                }
            }
            for (auto gap : s.gaps)
                if (mid >= gap.lo && mid <= gap.hi) h = std::max(h, gap.alternate_height_um);
            // Bound the chord angle as well as the physical display step.
            const double steps =
                std::ceil((hi - lo) * std::max(p.length / 1e6 / options.step_mm, p.sweep / (pi / 36)));
            require(steps >= 1 && steps <= max_segments - segment_count);
            auto& piece = pieces.emplace_back(Piece{i, lo, hi, h, static_cast<std::size_t>(steps), {}});
            segment_count += piece.steps;
            for (const auto& w : windows)
                if (mid >= w.lo && mid <= w.hi) piece.runs.push_back(w);
            lo = hi;
        }
    }

    // Workers have disjoint result slots. Always integrate in route order.
    std::vector<Estimate> estimates(pieces.size());
    const auto workers = std::min<std::size_t>({threads, pieces.size(), 64});
    auto solve = [&](std::size_t first) {
        for (std::size_t k = first; k < pieces.size(); k += workers)
            estimates[k] = evaluate(paths[pieces[k].span], pieces[k], options);
    };
    {
        std::vector<std::jthread> pool;
        for (std::size_t k = 1; k < workers; ++k)
            pool.emplace_back(solve, k);
        solve(0);
    }

    segments_.reserve(segment_count);
    double ps = 0, drop = 0;
    for (std::size_t k = 0; k < pieces.size(); ++k) {
        const auto& piece = pieces[k];
        const auto& p = paths[piece.span];
        const auto& e = estimates[k];
        const double length = (piece.hi - piece.lo) * (p.length / 1e6);
        const double end_ps = ps + length * e.ps_per_mm;
        const double end_drop = drop + length * e.drop_per_mm;
        auto vertex = [&](double f) {
            const double t = std::lerp(piece.lo, piece.hi, f);
            const double distance = starts_[piece.span] + t * (p.length / 1e6);
            Vertex v{{p.point(t), distance, std::lerp(ps, end_ps, f), piece.span}, e.fields, {}};
            v.values.drop_mv = std::lerp(drop, end_drop, f);
            return v;
        };
        auto a = vertex(0);
        for (std::size_t j = 1; j <= piece.steps; ++j) {
            auto b = vertex(double(j) / piece.steps);
            require(b.cursor.mm > a.cursor.mm && b.cursor.ps > a.cursor.ps);
            segments_.push_back({a, b});
            a = b;
        }
        ps = end_ps;
        drop = end_drop;
    }
    recolor(options.field, options.palette, options.range);
}

void Heatmap::recolor(Field field, Palette palette, std::optional<std::array<double, 2>> range) {
    double lo = segments_.front().begin.values.get(field), hi = lo;
    require(palette == Palette::Viridis || palette == Palette::Cividis || palette == Palette::OkabeItoDiverging);
    if (range) {
        lo = (*range)[0];
        hi = (*range)[1];
        require(lo < hi && std::isfinite(hi - lo));
    } else {
        for (const auto& s : segments_) {
            lo = std::min({lo, s.begin.values.get(field), s.end.values.get(field)});
            hi = std::max({hi, s.begin.values.get(field), s.end.values.get(field)});
        }
    }
    for (std::size_t i = 0; i < legend_.size(); ++i) {
        double t = i / 4.;
        legend_[i] = {std::lerp(lo, hi, t), ramp_color(palette, lo == hi ? 0.5 : t)};
    }
    for (auto& s : segments_)
        for (Vertex* v : {&s.begin, &s.end})
            v->color = ramp_color(palette, lo == hi ? 0.5 : (v->values.get(field) - lo) / (hi - lo));
}

std::optional<Cursor> Heatmap::locate(double value, bool time) const {
    if (!std::isfinite(value) || value < 0) return {};
    auto axis = [=](const Cursor& c) { return time ? c.ps : c.mm; };
    auto it = std::lower_bound(segments_.begin(), segments_.end(), value,
                               [&](const Segment& s, double d) { return axis(s.end.cursor) < d; });
    if (it == segments_.end()) return {};
    const auto& a = it->begin.cursor;
    const auto& b = it->end.cursor;
    if (axis(b) == value) return b;
    const double f = (value - axis(a)) / (axis(b) - axis(a));
    const double mm = time ? std::lerp(a.mm, b.mm, f) : value;
    const double ps = time ? value : std::lerp(a.ps, b.ps, f);
    const Path p(route_[a.span]);
    return Cursor{p.point((mm - starts_[a.span]) / (p.length / 1e6)), mm, ps, a.span};
}

std::optional<Cursor> Heatmap::at_mm(double mm) const {
    return locate(mm, false);
}
std::optional<Cursor> Heatmap::at_ps(double ps) const {
    return locate(ps, true);
}

std::optional<Cursor> Heatmap::project(Point point, bool spatial) const {
    const auto q = xyz(point);
    double best = 0;
    std::optional<double> mm;
    for (std::size_t i = 0; i < route_.size(); ++i) {
        const auto& s = route_[i];
        if (!spatial && point.layer != s.from.layer && point.layer != s.to.layer) continue;
        const Path p(s);
        const double t = (!spatial && p.dz != 0) ? (point.layer == s.from.layer ? 0. : 1.) : p.nearest(q);
        const auto hit = p.at(t);
        double d = std::hypot(hit.x - q.x, hit.y - q.y, spatial ? hit.z - q.z : 0.);
        if (!mm || d < best) {
            best = d;
            mm = starts_[i] + t * (p.length / 1e6);
        }
    }
    return mm ? at_mm(*mm) : std::nullopt;
}

std::optional<Cursor> Heatmap::pick(Nm x_nm, Nm y_nm, int layer) const {
    return project({x_nm, y_nm, layer}, false);
}
std::optional<Cursor> Heatmap::pick_3d(Point point) const {
    return project(point, true);
}

} // namespace kr::si_canvas
