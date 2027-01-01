// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/adaptive_rdl_lithography.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <map>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>

namespace kr::rdl {
namespace {

using std::to_string;
// Bound the products in the fit and the squared gaps in the spacing check.
constexpr Nm limit = 500'000'000;

bool valid(Point p) {
    return -limit <= p.x && p.x <= limit && -limit <= p.y && p.y <= limit;
}

bool length(Nm n) {
    return n > 0 && n <= limit;
}

Point delta(Point a, Point b) {
    return {a.x - b.x, a.y - b.y};
}

Nm norm(Point p) {
    return std::max(std::abs(p.x), std::abs(p.y));
}

Nm squared(Nm n) {
    return n * n;
}

Nm down(Nm n, Nm d) {
    return n / d - (n % d < 0);
}

Nm up(Nm n, Nm d) {
    return -down(-n, d);
}

// Keep the denominator until we round to the grid or bound a margin.
struct Position {
    Point num;
    Nm den;
};

struct Fit {
    Frame frame;
    Point origin, axis;

    bool covers(Point p) const {
        const Point d = delta(p, frame.origin);
        return d.x >= 0 && d.y >= 0 && d.x + d.y <= frame.span;
    }

    Position project(Point p) const {
        const Point d = delta(p, frame.origin);
        const Nm s = frame.span;
        return {{origin.x * s + axis.x * d.x - axis.y * d.y,
                 origin.y * s + axis.y * d.x + axis.x * d.y}, s};
    }

    // A rotated square has a larger outer box and a smaller inner box.
    // Round the axis length down so that both bounds stay conservative.
    std::pair<Nm, Nm> pad_extents(Nm half) const {
        const Nm sum = axis.x + std::abs(axis.y);
        const Nm r2 = squared(axis.x) + squared(axis.y);
        Nm lo = axis.x, hi = sum;
        while (lo < hi) {
            const Nm mid = (lo + hi + 1) / 2;
            if (squared(mid) <= r2)
                lo = mid;
            else
                hi = mid - 1;
        }
        return {down(half * lo, sum), up(half * sum, lo)};
    }
};

using Key = std::pair<Id, unsigned>;
using Marks = std::map<Key, Point>;

std::string fit_frame(const Panel& panel, Id id, const Marks& marks, const Fit* global, Fit& fit) {
    const auto site = to_string(id);
    const Frame& f = fit.frame;
    if (!valid(f.origin) || !length(f.span) || !valid({f.origin.x + f.span, f.origin.y + f.span}))
        return "invalid frame " + site;
    const std::array<Point, 3> design{{f.origin, {f.origin.x + f.span, f.origin.y},
                                      {f.origin.x, f.origin.y + f.span}}};
    std::array<Point, 3> m{};
    for (unsigned i = 0; i < m.size(); ++i) {
        const auto it = marks.find({id, i});
        if (it == marks.end())
            return "measure mark " + site + "/" + to_string(i);
        m[i] = it->second;
        if (global && !global->covers(design[i]))
            return "extend panel measurements for die " + site;
    }
    if (!f.residual || *f.residual < 0 || *f.residual > panel.max_residual)
        return "measure residual for frame " + site;

    fit.origin = m[0];
    fit.axis = delta(m[1], m[0]);
    const Point x = fit.axis, y = delta(m[2], m[0]);
    if (x.x * y.y <= x.y * y.x)
        return "invalid handedness for frame " + site;
    if (x.x <= 0 || std::abs(x.y) * 1'000'000 > panel.max_tan_ppm * x.x)
        return "rotation exceeds limit for frame " + site;

    // Check scale and the independent Y mark against the rotated X baseline.
    const Nm w = std::min(panel.max_warp, *f.residual);
    const Nm r2 = squared(x.x) + squared(x.y);
    if (w >= f.span || r2 < squared(f.span - w) || r2 > squared(f.span + w) ||
        norm(delta(y, {-x.y, x.x})) > w)
        return "warp exceeds bound for frame " + site;
    const Position expected = global ? global->project(f.origin) : Position{f.origin, 1};
    if (norm(delta({m[0].x * expected.den, m[0].y * expected.den}, expected.num)) >
        panel.max_translation * expected.den)
        return "translation exceeds limit for frame " + site;
    return {};
}

bool on_grid(Point p, Nm pitch) {
    return p.x % pitch == 0 && p.y % pitch == 0;
}

bool valid_escape(const Escape& e, Nm pitch) {
    return valid(e.pad) && valid(e.anchor) && valid(e.land) && valid(e.window.lo) && valid(e.window.hi) &&
           length(e.pad_half) && length(e.via_half) && length(e.trace_half) && length(e.land_half) &&
           on_grid(e.anchor, pitch) && on_grid(e.land, pitch) && e.trace_half % pitch == 0 &&
           e.land_half % pitch == 0 && (e.anchor.x == e.land.x || e.anchor.y == e.land.y);
}

Box stroke(Point a, Point b, Nm half) {
    return {{std::min(a.x, b.x) - half, std::min(a.y, b.y) - half},
            {std::max(a.x, b.x) + half, std::max(a.y, b.y) + half}};
}

bool contains(Box outer, Box inner) {
    return outer.lo.x <= inner.lo.x && outer.lo.y <= inner.lo.y &&
           outer.hi.x >= inner.hi.x && outer.hi.y >= inner.hi.y;
}

bool joins(Box a, Box b) {
    return a.lo.x < b.hi.x && b.lo.x < a.hi.x && a.lo.y < b.hi.y && b.lo.y < a.hi.y;
}

bool too_close(Box a, Box b, Nm gap) {
    const Nm dx = std::max({Nm{0}, a.lo.x - b.hi.x, b.lo.x - a.hi.x});
    const Nm dy = std::max({Nm{0}, a.lo.y - b.hi.y, b.lo.y - a.hi.y});
    if (dx >= gap || dy >= gap)
        return false;
    return squared(dx) + squared(dy) < squared(gap);
}

// A rectangle encodes all grid cells between its edges. Round the via
// outwards and break centre ties towards the positive axis.
using Raster = std::array<Box, 3>;

Raster raster(const Escape& e, Position p, Nm pitch) {
    const Nm step = p.den * pitch;
    const Point via{down(p.num.x + step / 2, step), down(p.num.y + step / 2, step)};
    const Point anchor{e.anchor.x / pitch, e.anchor.y / pitch};
    const Point bend{anchor.x, via.y};
    const Nm half = e.trace_half / pitch;
    return {stroke(via, via, up(e.via_half, pitch)), stroke(via, bend, half), stroke(bend, anchor, half)};
}

std::string encode(Id net, const Raster& shapes) {
    std::string row = "[" + to_string(net);
    for (const Box& b : shapes)
        for (Nm n : {b.lo.x, b.lo.y, b.hi.x, b.hi.y})
            row += "," + to_string(n);
    return row + "]";
}

// Decode the actual output bytes. Check copper in nm, independently of
// the centre and width calculation in the raster writer.
bool import_row(std::string_view row, Id net, Nm pitch, Raster& shapes) {
    const auto prefix = "[" + to_string(net);
    if (!row.starts_with(prefix))
        return false;
    row.remove_prefix(prefix.size());
    for (Box& b : shapes) {
        for (Nm* n : {&b.lo.x, &b.lo.y, &b.hi.x, &b.hi.y}) {
            if (!row.starts_with(','))
                return false;
            row.remove_prefix(1);
            const auto [end, ec] = std::from_chars(row.data(), row.data() + row.size(), *n);
            if (ec != std::errc{} || *n < -limit / pitch || *n > limit / pitch)
                return false;
            row.remove_prefix(static_cast<std::size_t>(end - row.data()));
            *n *= pitch;
        }
    }
    return row == "]";
}

struct Work {
    Position global, local;
    Nm inner, outer;
    Raster original{}, panel{}, adapted{};
};

void draw(const Panel& p, std::vector<Work>& work, unsigned threads) {
    const auto render = [&](unsigned start) {
        for (std::size_t i = start; i < work.size(); i += threads) {
            const Escape& e = p.nets[i];
            auto& w = work[i];
            w.original = raster(e, {e.pad, 1}, p.pitch);
            w.panel = raster(e, w.global, p.pitch);
            w.adapted = raster(e, w.local, p.pitch);
        }
    };
    std::vector<std::jthread> workers;
    for (unsigned i = 1; i < threads; ++i)
        workers.emplace_back(render, i);
    render(0);
}

// The inner box must contain the via at every permitted position.
// The outer box protects other nets at all these positions.
Box pad_bound(const Work& w, bool intersection) {
    const auto [n, d] = w.local;
    const Nm h = intersection ? w.inner : w.outer;
    if (intersection)
        return {{up(n.x, d) - h, up(n.y, d) - h}, {down(n.x, d) + h, down(n.y, d) + h}};
    return {{down(n.x, d) - h, down(n.y, d) - h}, {up(n.x, d) + h, up(n.y, d) + h}};
}

Nm margin(Box pad, Box via) {
    return std::min({via.lo.x - pad.lo.x, via.lo.y - pad.lo.y, pad.hi.x - via.hi.x, pad.hi.y - via.hi.y});
}

using Copper = std::array<Box, 6>;

std::string verify(const Panel& p, const std::vector<Work>& work, Report& report) {
    std::vector<Copper> copper;
    bool gain = false;
    std::string diff = "[";
    for (std::size_t i = 0; i < work.size(); ++i) {
        const auto& e = p.nets[i];
        const auto& w = work[i];
        const auto net = to_string(e.net);
        const auto before = encode(e.net, w.original);
        const auto after = encode(e.net, w.adapted);
        Raster original{}, global{}, local{};
        if (!import_row(before, e.net, p.pitch, original) ||
            !import_row(encode(e.net, w.panel), e.net, p.pitch, global) ||
            !import_row(after, e.net, p.pitch, local))
            return "invalid raster for net " + net;
        const Box land = stroke(e.land, e.land, e.land_half);
        const Box tail = stroke(e.anchor, e.land, e.trace_half);
        for (const auto& row : {original, local})
            for (Box b : row)
                if (!contains(e.window, b) || joins(b, land))
                    return "escape outside window or on land for net " + net;

        const Box core = pad_bound(w, true);
        const Box envelope = pad_bound(w, false);
        const Site site{e.net, margin(core, original[0]), margin(core, global[0]),
                        margin(core, local[0]), margin(envelope, global[0]) < 0};
        if (site.adaptive < 0)
            return "capture failed for net " + net;
        if (!joins(local[0], local[1]) || !joins(local[1], local[2]) ||
            !joins(local[2], tail) || !joins(tail, land))
            return "open circuit on net " + net;
        const Copper current{envelope, local[0], local[1], local[2], tail, land};
        for (const auto& prior : copper)
            for (Box a : prior)
                for (Box b : current)
                    if (too_close(a, b, p.clearance))
                        return "clearance failed for net " + net;
        copper.push_back(current);
        report.sites.push_back(site);
        gain |= site.recovered;
        if (before != after) {
            if (diff.size() > 1)
                diff += ',';
            diff += after;
        }
    }
    if (!gain || diff.size() == 1)
        return "no confirmed gain over panel fit";
    report.artwork_diff = diff + "]";
    return {};
}

std::string prepare(Panel& p, unsigned threads, Report& report) {
    if (p.units != "nm")
        return "supply coordinates in nm";
    if (!length(p.pitch) || !length(p.clearance) || p.max_translation < 0 || p.max_translation > limit ||
        p.max_tan_ppm < 0 || p.max_tan_ppm > 1'000'000 || p.max_warp < 0 || p.max_warp > limit ||
        p.max_residual < 0 || p.max_residual > limit || threads == 0 || threads > 64)
        return "invalid process limits";
    if (p.dies.empty() || p.nets.empty())
        return "supply dies and nets";
    std::map<Id, Fit> frames{{0, Fit{p.panel, {}, {}}}};
    for (const auto& d : p.dies)
        if (!frames.emplace(d.id, Fit{d.frame, {}, {}}).second)
            return "invalid die ID";
    Marks marks;
    std::sort(p.marks.begin(), p.marks.end(), [](const Mark& a, const Mark& b) {
        return std::tie(a.site, a.slot, a.observed_id) < std::tie(b.site, b.slot, b.observed_id);
    });
    for (const auto& m : p.marks) {
        if (!frames.contains(m.site) || m.site != m.observed_id)
            return "die ID mismatch at site " + to_string(m.site);
        if (!valid(m.measured) || m.slot > 2 || !marks.emplace(Key{m.site, m.slot}, m.measured).second)
            return "invalid mark at site " + to_string(m.site);
    }
    const Fit& global = frames.at(0);
    for (auto& [id, fit] : frames)
        if (auto reason = fit_frame(p, id, marks, id ? &global : nullptr, fit); !reason.empty())
            return reason;

    std::sort(p.nets.begin(), p.nets.end(), [](const Escape& a, const Escape& b) { return a.net < b.net; });
    std::vector<Work> work;
    for (std::size_t i = 0; i < p.nets.size(); ++i) {
        const auto& e = p.nets[i];
        if (!e.net || (i + 1 < p.nets.size() && p.nets[i + 1].net == e.net) ||
            !e.die || !frames.contains(e.die) || !valid_escape(e, p.pitch))
            return "invalid escape for net " + to_string(e.net);
        const Fit& local = frames.at(e.die);
        if (!local.covers(e.pad))
            return "extend die measurements for net " + to_string(e.net);
        const auto [inner, outer] = local.pad_extents(e.pad_half);
        const Nm error = *local.frame.residual;
        work.push_back({global.project(e.pad), local.project(e.pad), inner - error, outer + error});
    }
    draw(p, work, threads);
    return verify(p, work, report);
}

}  // namespace

Report compile(Panel input, unsigned threads) {
    Report result;
    result.refusal = prepare(input, threads, result);
    if (!result.refusal.empty())
        result.sites.clear();
    return result;
}

std::string Report::json() const {
    std::string out = "{\"exposure_enabled\":false,\"refusal\":\"" + refusal +
                      "\",\"artwork_diff\":" + (artwork_diff.empty() ? "null" : artwork_diff) + ",\"sites\":[";
    for (const auto& s : sites) {
        if (out.back() != '[')
            out += ',';
        out += "{\"net\":" + to_string(s.net) + ",\"nominal_nm\":" + to_string(s.nominal) +
               ",\"global_nm\":" + to_string(s.global) + ",\"adaptive_nm\":" + to_string(s.adaptive) +
               ",\"recovered\":" + (s.recovered ? "true" : "false") + "}";
    }
    return out + "]}";
}

}  // namespace kr::rdl
