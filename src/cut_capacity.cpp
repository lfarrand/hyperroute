// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cut_capacity.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iterator>
#include <numeric>
#include <set>
#include <tuple>

namespace kr::cuts {
namespace {
constexpr Nm limit = 1'000'000'000;
bool valid(Point p) { return p.x >= -limit && p.x <= limit && p.y >= -limit && p.y <= limit; }
// Two products of differences of bounded coordinates fit in signed 64 bits.
Nm side(Point a, Point b, Point p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); }
Nm squared(Point a, Point b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); }
Nm root(Nm n) {
    Nm x = static_cast<Nm>(std::sqrt(static_cast<double>(n)));
    while (x * x > n) --x;
    while ((x + 1) * (x + 1) <= n) ++x;
    return x;
}
Point twice(Point p) { return {2 * p.x, 2 * p.y}; }

template <class F> void layers(Mask mask, F f) {
    while (mask) {
        f(mask & (~mask + 1));
        mask &= mask - 1;
    }
}

struct Piece {
    Point a, b;
    Nm width;
    Mask layers;
    int net;
    Index id;
};
std::vector<Piece> pieces(const Layout& l) {
    std::vector<Piece> parts;
    Index id = 0;
    for (const auto& f : l.features) parts.push_back({f.p, f.p, 2 * f.radius, f.layers, f.net, id++});
    for (const auto& w : l.wires) {
        for (Index i = 1; i < w.path.size(); ++i)
            parts.push_back({w.path[i - 1], w.path[i], w.width, w.layer, w.net, id});
        ++id;
    }
    return parts;
}
} // namespace

Nm Layout::gap(int a, int b) const {
    auto it = overrides.find(std::minmax(a, b));
    return it == overrides.end() ? clearance : std::max(clearance, it->second);
}

namespace detail {
Status validate(const Layout& l) {
    if (!l.layers || l.clearance < 0 || l.clearance > limit || l.edge_clearance < 0 ||
        l.edge_clearance > limit || l.min_width <= 0 || l.min_width > limit ||
        (!l.outline.empty() && l.outline.size() < 3) ||
        !std::all_of(l.outline.begin(), l.outline.end(), valid))
        return Status::InvalidInput;
    for (const auto& [key, v] : l.overrides)
        if (key.first > key.second || v < 0 || v > limit) return Status::InvalidInput;
    for (const auto& f : l.features) {
        if (f.kind == Kind::UnsupportedShape) return Status::UnsupportedShape;
        if (!valid(f.p) || f.radius <= 0 || f.radius > limit || !f.layers || (f.layers & ~l.layers) ||
            f.net < 0 || (f.kind == Kind::Hole && f.net))
            return Status::InvalidInput;
    }
    for (const auto& w : l.wires)
        if (w.width < l.min_width || w.width > limit || w.net <= 0 || !std::has_single_bit(w.layer) ||
            !(w.layer & l.layers) || w.path.size() < 2 || !std::all_of(w.path.begin(), w.path.end(), valid))
            return Status::InvalidInput;
    return Status::Ok;
}
bool inside(const std::vector<Point>& ring, Point p) {
    bool odd = false;
    Point a = ring.back();
    for (Point b : ring) {
        if ((a.y > p.y) != (b.y > p.y) && (side(a, b, p) > 0) == (b.y > a.y)) odd = !odd;
        a = b;
    }
    return odd;
}
bool too_close(Point a, Point b, Point c, Point d, Nm r) {
    if (exact::crossing(a, b, c, d) != exact::Crossing::Apart) return true;
    auto near = [r](Point x, Point y, Point p) {
        return exact::contact(twice(x), twice(y), twice(p), r) == exact::Contact::Inside;
    };
    return near(a, b, c) || near(a, b, d) || near(c, d, a) || near(c, d, b);
}
std::vector<Index> components(const Layout& l) {
    std::vector<Index> parent(l.features.size() + l.wires.size());
    std::iota(parent.begin(), parent.end(), Index{0});
    auto find = [&](Index x) {
        while (x != parent[x]) x = parent[x];
        return x;
    };
    const auto parts = pieces(l);
    for (auto& a : parts)
        for (auto& b : parts)
            if (a.id < b.id && a.net && a.net == b.net && (a.layers & b.layers) && find(a.id) != find(b.id) &&
                too_close(a.a, a.b, b.a, b.b, a.width + b.width))
                parent[find(b.id)] = find(a.id);
    for (auto& x : parent) x = find(x);
    return parent;
}
} // namespace detail

namespace {
struct Hit {
    Nm num, den;
    Index wire, start, end;
    bool up;
};
// Euclidean division compares fractions without cross-multiplication.
int compare(Nm a, Nm b, Nm c, Nm d) {
    if (a / b != c / d) return a / b < c / d ? -1 : 1;
    if (!(a % b) || !(c % d)) return (a % b != 0) - (c % d != 0);
    return -compare(b, a % b, d, c % d);
}
bool empty_loop(const Layout& l, Point a, Point b, Hit u, Hit v) {
    if (u.wire != v.wire || u.up == v.up) return false;
    if (u.start > v.start) std::swap(u, v);
    if (u.end != v.start) {
        const auto& w = l.wires[u.wire];
        for (Index i = u.end; i <= v.start; ++i)
            if ((side(a, b, w.path[i]) > 0) != u.up || !side(a, b, w.path[i])) return false;
    }
    // Cast a ray from each obstacle parallel to AB. The closing chord
    // cannot meet it, so no fractional intersection coordinates are needed.
    const auto& w = l.wires[u.wire];
    for (const auto& f : l.features)
        if (f.layers & w.layer) {
            const Nm h = side(a, b, f.p);
            if (!h || (h > 0) != u.up) continue;
            bool odd = false;
            for (Index i = u.start; i < v.end; ++i) {
                Point p = w.path[i], q = w.path[i + 1];
                const Nm x = side(a, b, p), y = side(a, b, q);
                if ((x > h) != (y > h) && (side(p, q, f.p) > 0) == (y > x)) odd = !odd;
            }
            if (odd) return false;
        }
    return true;
}

void channel(const Layout& l, Index i, Index j, Mask layer, Nm distance, Audit& out) {
    const auto& left = l.features[i];
    const auto& right = l.features[j];
    Point a = left.p, b = right.p;
    for (Index k = 0; k < l.features.size(); ++k) {
        const auto& f = l.features[k];
        if (k != i && k != j && (f.layers & layer) &&
            exact::contact(a, b, f.p, f.radius) != exact::Contact::Apart)
            return;
    }
    std::vector<Hit> hits;
    for (Index k = 0; k < l.wires.size(); ++k) {
        const auto& w = l.wires[k];
        if (w.layer != layer) continue;
        Index s = 0;
        for (Index t = 1; t < w.path.size(); ++t) {
            const Point p = w.path[s], q = w.path[t];
            const Nm x = side(a, b, p), y = side(a, b, q);
            if (!y) continue;
            if (x && (x > 0) != (y > 0)) {
                // A vertex on the cut counts once, a tangent never counts.
                const Point r = w.path[std::min(t, s + 1)];
                Nm n = side(p, r, a), m = side(p, r, b);
                if (n && m && (n > 0) != (m > 0))
                    hits.push_back({std::abs(n), std::abs(n) + std::abs(m), k, s, t, y > 0});
            }
            s = t;
        }
    }
    std::sort(hits.begin(), hits.end(), [](Hit x, Hit y) {
        int cmp = compare(x.num, x.den, y.num, y.den);
        return cmp ? cmp < 0 : std::tie(x.wire, x.start) < std::tie(y.wire, y.start);
    });
    std::vector<Hit> stack;
    for (Hit h : hits) {
        if (!stack.empty() && empty_loop(l, a, b, stack.back(), h))
            stack.pop_back();
        else
            stack.push_back(h);
    }
    std::vector<std::pair<int, Nm>> runs;
    for (Hit h : stack) {
        const auto& w = l.wires[h.wire];
        if (!runs.empty() && runs.back().first == w.net)
            runs.back().second = std::max(runs.back().second, w.width);
        else
            runs.emplace_back(w.net, w.width);
    }
    // Attached fanouts can lie inside the endpoint disks.
    if (!runs.empty() && runs.front().first == left.net) runs.erase(runs.begin());
    if (!runs.empty() && runs.back().first == right.net) runs.pop_back();
    if (runs.empty()) return;
    Pinch cut{i, j, layer, {}, 0};
    Nm need = left.radius + right.radius;
    int last = left.net;
    for (auto [net, width] : runs) {
        need += width + l.gap(last, net);
        cut.nets.push_back(net);
        last = net;
    }
    need += l.gap(last, right.net);
    if (need > distance) {
        cut.shortfall_nm = need - distance;
        out.overfull.push_back(std::move(cut));
    }
}
} // namespace

Probe via_room(const Layout& l, Index id, Index budget) {
    const Probe unknown{id, Room::Unknown, {}};
    if (detail::validate(l) != Status::Ok || id >= l.features.size()) return unknown;
    const auto& via = l.features[id];
    if (via.kind != Kind::Via) return unknown;
    auto cell = via.cell;
    if (cell.empty()) {
        // Infer only an unambiguous convex pad ring. Interior pads or a via
        // outside the hull require explicit cell membership from the caller.
        for (Index k = 0; k < l.features.size(); ++k)
            if (l.features[k].kind == Kind::Pad && (l.features[k].layers & via.layers)) cell.push_back(k);
        auto upper = [&](Point p) { return p.y > via.p.y || (p.y == via.p.y && p.x >= via.p.x); };
        std::sort(cell.begin(), cell.end(), [&](Index i, Index j) {
            Point p = l.features[i].p, q = l.features[j].p;
            if (upper(p) != upper(q)) return upper(p);
            if (Nm cross = side(via.p, p, q)) return cross > 0;
            return squared(p, via.p) < squared(q, via.p);
        });
    }
    if (cell.size() < 3) return unknown;
    struct Box {
        Point lo, hi;
    };
    Box box{{limit, limit}, {-limit, -limit}};
    std::vector<Point> ring;
    Mask common = via.layers;
    for (Index k : cell) {
        if (k >= l.features.size() || l.features[k].kind != Kind::Pad) return unknown;
        Point p = l.features[k].p;
        common &= l.features[k].layers;
        ring.push_back(p);
        box.lo.x = std::min(box.lo.x, p.x);
        box.lo.y = std::min(box.lo.y, p.y);
        box.hi.x = std::max(box.hi.x, p.x);
        box.hi.y = std::max(box.hi.y, p.y);
    }
    if (!common || std::set<Index>(cell.begin(), cell.end()).size() != cell.size()) return unknown;
    Point a = ring.back();
    for (Point b : ring) {
        const Nm sign = side(ring.back(), ring.front(), via.p) > 0 ? 1 : -1;
        for (Point p : ring)
            if (p != a && p != b && sign * side(a, b, p) <= 0) return unknown;
        if (sign * side(a, b, via.p) <= 0) return unknown;
        a = b;
    }
    if (side(ring.back(), ring.front(), via.p) < 0) std::reverse(ring.begin(), ring.end());
    auto blockers = pieces(l);
    if (!l.outline.empty()) {
        a = l.outline.back();
        for (Point b : l.outline) {
            blockers.push_back({a, b, 0, l.layers, 0, l.features.size() + l.wires.size()});
            a = b;
        }
    }
    std::vector<Box> pending{box};
    while (!pending.empty()) {
        if (!budget) return unknown;
        --budget;
        auto [lo, hi] = pending.back();
        pending.pop_back();
        const std::array<Point, 4> corners{lo, hi, Point{lo.x, hi.y}, Point{hi.x, lo.y}};
        bool excluded = false;
        Point mid{lo.x + (hi.x - lo.x) / 2, lo.y + (hi.y - lo.y) / 2};
        bool legal = l.outline.empty() || detail::inside(l.outline, mid);
        a = ring.back();
        for (Point b : ring) {
            if (std::all_of(corners.begin(), corners.end(), [&](Point p) { return side(a, b, p) <= 0; }))
                excluded = true;
            legal &= side(a, b, mid) > 0;
            a = b;
        }
        // A disk or capsule is convex. Four strictly forbidden corners
        // prove that the whole box is forbidden, even between grid sites.
        for (auto& f : blockers) {
            if (excluded || f.id == id || !(f.layers & via.layers) || (via.net && via.net == f.net)) continue;
            const Nm gap = f.width ? l.gap(via.net, f.net) : l.edge_clearance;
            auto forbidden = [&](Point p) {
                return detail::too_close(p, p, f.a, f.b, 2 * (via.radius + gap) + f.width);
            };
            legal &= !forbidden(mid);
            excluded = std::all_of(corners.begin(), corners.end(), forbidden);
        }
        if (excluded) continue;
        if (legal) return {id, Room::Feasible, mid};
        if (hi == lo) {
            if (l.outline.empty() || detail::inside(l.outline, lo)) return unknown;
            continue;
        }
        if (hi.x - lo.x >= hi.y - lo.y) {
            pending.push_back({{mid.x + 1, lo.y}, hi});
            pending.push_back({lo, {mid.x, hi.y}});
        } else {
            pending.push_back({{lo.x, mid.y + 1}, hi});
            pending.push_back({lo, {hi.x, mid.y}});
        }
    }
    return {id, Room::NoRoomVia, {}};
}

namespace {
using Interval = std::pair<Nm, Nm>;
void partition(const Layout& l, const Partition& line, const std::vector<Index>& comp, bool sampled,
               Audit& result) {
    Point a = line.a, b = line.b;
    const bool vertical = a.x == b.x;
    const bool diagonal = !vertical && a.y != b.y;
    const Nm slope = ((b.x > a.x) == (b.y > a.y)) ? 1 : -1;
    // Orthogonal coordinates scaled by sqrt(2) on a diagonal. Horizontal
    // and vertical outline edges still meet the line at integer coordinates.
    auto along = [&](Point p) { return diagonal ? p.x + slope * p.y : vertical ? p.y : p.x; };
    auto across = [&](Point p) { return diagonal ? p.y - slope * p.x : vertical ? p.x : p.y; };
    bool exactIntervals = true;
    std::map<int, int> sides;
    std::map<Index, int> connected;
    std::set<int> exclude;
    for (Index i = 0; i < l.features.size(); ++i) {
        auto& f = l.features[i];
        if (!f.net || f.kind != Kind::Pad) continue;
        const Nm cross = across(f.p) - across(a);
        const Nm off = std::abs(cross);
        if (off <= 2 * f.radius && off * off <= (diagonal ? 2 : 1) * f.radius * f.radius) {
            exclude.insert(f.net);
            continue;
        }
        const int sign = cross > 0 ? 1 : 2;
        sides[f.net] |= sign;
        connected[comp[i]] |= sign;
        if (connected[comp[i]] == 3) exclude.insert(f.net);
    }
    Bottleneck info{line, Bound::Advisory, {}, {}, 0};
    for (auto [net, bits] : sides)
        if (bits == 3 && !exclude.contains(net)) info.obligated.push_back(net);
    if (info.obligated.empty()) return;
    std::vector<Nm> ends;
    Point prev = l.outline.back();
    Nm xmin = limit, ymin = limit, xmax = -limit, ymax = -limit;
    for (Point p : l.outline) {
        xmin = std::min(xmin, p.x);
        xmax = std::max(xmax, p.x);
        ymin = std::min(ymin, p.y);
        ymax = std::max(ymax, p.y);
        if ((across(p) > across(a)) != (across(prev) > across(a))) {
            Nm x = along(p);
            if (diagonal && p.x == prev.x)
                x += slope * (across(a) - across(p));
            else if (diagonal && p.y == prev.y)
                x -= slope * (across(a) - across(p));
            else if (along(p) != along(prev))
                exactIntervals = false;
            ends.push_back(x);
        }
        if (across(p) == across(a)) exactIntervals = false;
        prev = p;
    }
    std::sort(ends.begin(), ends.end());
    if (exactIntervals && !sampled && !diagonal) info.bound = Bound::ExactIntervals;
    info.slack = -static_cast<Nm>(info.obligated.size());
    layers(l.layers, [&](Mask bit) {
        Nm capacity = 0;
        auto pack = [&](Nm length) { return (length + l.clearance) / (l.min_width + l.clearance); };
        if (!exactIntervals) {
            // Bounding rectangle is optimistic even for re-entrant outlines.
            capacity = pack(vertical     ? ymax - ymin
                            : a.y == b.y ? xmax - xmin
                                         : 2 * std::min(ymax - ymin, xmax - xmin));
        } else {
            auto interval_capacity = [&](Nm span) {
                if (!diagonal) return pack(span);
                // ceil(span/sqrt(2)), splitting the product to avoid overflow.
                Nm square = span / 2 * span + (span % 2) * (span / 2);
                Nm d = root(square);
                return pack(d + (d * d != square || span % 2));
            };
            std::vector<Interval> blocked;
            for (const auto& f : l.features) {
                if (!(bit & f.layers) ||
                    (f.kind == Kind::Via &&
                     (!f.fixed || std::binary_search(info.obligated.begin(), info.obligated.end(), f.net))))
                    continue;
                Nm d = across(f.p) - across(a);
                if (std::abs(d) >= 2 * f.radius) continue;
                Nm chord = (diagonal ? 2 : 1) * f.radius * f.radius - d * d;
                if (chord <= 0) continue;
                // Round the excluded chord inwards. A partial nanometre
                // of available length can never invalidate an upper bound.
                Nm r = root(chord);
                blocked.emplace_back(along(f.p) - r, along(f.p) + r);
            }
            std::sort(blocked.begin(), blocked.end());
            for (Index i = 1; i < ends.size(); i += 2) {
                Nm pos = ends[i - 1], end = ends[i];
                for (auto [lo, hi] : blocked) {
                    if (lo >= end || pos >= end) break;
                    if (lo > pos) capacity += interval_capacity(lo - pos);
                    pos = std::max(pos, hi);
                }
                if (end > pos) capacity += interval_capacity(end - pos);
            }
        }
        info.capacity[bit] = capacity;
        info.slack += capacity;
    });
    if (!result.tightest || result.tightest->slack > info.slack) result.tightest = std::move(info);
}
} // namespace

Audit audit_cuts(const Layout& l, const Options& opt) {
    Audit result;
    result.status = detail::validate(l);
    if (result.status != Status::Ok) return result;
    for (auto& line : opt.partitions) {
        Point a = line.a, b = line.b;
        if (!valid(a) || !valid(b) || a == b ||
            (a.x != b.x && a.y != b.y && std::abs(a.x - b.x) != std::abs(a.y - b.y))) {
            result.status = Status::InvalidInput;
            return result;
        }
    }
    for (Index i = 0; i < l.features.size(); ++i) {
        auto& a = l.features[i];
        if (a.kind == Kind::Hole) continue;
        for (Index j = i + 1; j < l.features.size(); ++j) {
            auto& b = l.features[j];
            if (b.kind == Kind::Hole || a.p == b.p) continue;
            Nm square = squared(a.p, b.p), d = root(square);
            if (d + (d * d != square) - a.radius - b.radius > opt.max_gap_nm) continue;
            layers(a.layers & b.layers, [&](Mask bit) { channel(l, i, j, bit, d, result); });
        }
    }
    std::set<Index> seen;
    for (auto& cut : result.overfull)
        for (auto id : {cut.a, cut.b})
            if (l.features[id].kind == Kind::Via && seen.insert(id).second)
                result.probes.push_back(via_room(l, id, opt.probe_boxes));
    if (!l.outline.empty() && (opt.sample_board || !opt.partitions.empty())) {
        auto comp = detail::components(l);
        for (auto& line : opt.partitions) partition(l, line, comp, false, result);
        if (opt.sample_board) {
            // Sample every slab of the outline, including off-centre necks.
            for (Nm slope : {0, 1, -1, 2}) {
                auto level = [&](Point p) { return slope == 2 ? p.x : p.y - slope * p.x; };
                std::set<Nm> levels;
                for (auto p : l.outline) levels.insert(level(p));
                for (auto it = levels.begin(); std::next(it) != levels.end(); ++it) {
                    Nm h = *it + (*std::next(it) - *it) / 2;
                    Point a = slope == 2 ? Point{h, 0} : Point{0, h};
                    Point b = slope == 2 ? Point{h, 1} : Point{1, h + slope};
                    partition(l, {a, b, "sample"}, comp, true, result);
                }
            }
        }
    }
    return result;
}
} // namespace kr::cuts
