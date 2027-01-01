// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cut_capacity.hpp"
#include "kr/router.hpp"

#include <sstream>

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

// A disk gives a lower bound for pad size. Use the full pad for
// connectivity and for terminals that straddle a board cut.
struct Terminal {
    const Shape* shape;
    Index pad;
};
using Terminals = std::vector<Terminal>;
Vec2 um(Point p) { return {p.x / 1000., p.y / 1000.}; }
Point point(Vec2 v);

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
    Nm gap = it == overrides.end() ? clearance : std::max(clearance, it->second);
    for (int net : {a, b})
        if (static_cast<Index>(net) < net_clearance.size()) gap = std::max(gap, net_clearance[net]);
    return gap;
}

Nm Layout::packed_width(int left, int right, const std::vector<std::pair<int, Nm>>& runs,
                        Nm left_floor, Nm right_floor) const {
    if (runs.empty()) return 0;
    Nm need = 0;
    for (auto [net, width] : runs) {
        need += width + std::max(left_floor, gap(left, net));
        left_floor = 0;
        left = net;
    }
    return need + std::max(right_floor, gap(left, right));
}

namespace detail {
Status validate(const Layout& l) {
    if (!l.layers || l.clearance < 0 || l.clearance > limit || l.edge_clearance < 0 ||
        l.edge_clearance > limit || l.min_width <= 0 || l.min_width > limit ||
        (!l.outline.empty() && l.outline.size() < 3) ||
        !std::all_of(l.outline.begin(), l.outline.end(), valid))
        return Status::InvalidInput;
    for (Nm gap : l.net_clearance)
        if (gap < 0 || gap > limit) return Status::InvalidInput;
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
static bool contact(Point a, Point b, Point c, Point d, Nm r, bool tangent) {
    if (exact::crossing(a, b, c, d) != exact::Crossing::Apart) return true;
    auto near = [r, tangent](Point x, Point y, Point p) {
        const auto value = exact::contact(twice(x), twice(y), twice(p), r);
        return value == exact::Contact::Inside || (tangent && value == exact::Contact::Tangent);
    };
    return near(a, b, c) || near(a, b, d) || near(c, d, a) || near(c, d, b);
}
bool too_close(Point a, Point b, Point c, Point d, Nm r) {
    return contact(a, b, c, d, r, false);
}
static std::vector<Index> connected_parts(const Layout& l, const Terminals* terminals) {
    std::vector<Index> parent(l.features.size() + l.wires.size());
    std::iota(parent.begin(), parent.end(), Index{0});
    auto find = [&](Index x) {
        while (x != parent[x]) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    auto parts = pieces(l);
    if (terminals && !terminals->empty()) {
        std::map<int, std::vector<Index>> by_net;
        std::vector<Box> bounds;
        for (const auto& part : parts) {
            by_net[part.net].push_back(bounds.size());
            if (part.id < terminals->size()) bounds.push_back((*terminals)[part.id].shape->bbox());
            else {
                Box box;
                box.add(um(part.a));
                box.add(um(part.b));
                bounds.push_back(box.inflated(part.width / 2000.));
            }
        }
        for (Index i = 0; i < terminals->size(); ++i) {
            const auto& pad = l.features[i];
            if (!pad.net) continue;
            const auto& t = (*terminals)[i];
            parent[find(i)] = find(t.pad);
            const auto& a = bounds[i];
            for (Index j : by_net.at(pad.net)) {
                const auto& part = parts[j];
                const auto& b = bounds[j];
                if (!(pad.layers & part.layers) || a.x1 < b.x0 || a.x0 > b.x1 || a.y1 < b.y0 || a.y0 > b.y1 ||
                    find(i) == find(part.id)) continue;
                const bool joined = part.id < terminals->size()
                    ? dist_shape_shape(*t.shape, *(*terminals)[part.id].shape) == 0
                    : dist_segment_shape(um(part.a), um(part.b), *t.shape) <= part.width / 2000.;
                if (joined) parent[find(part.id)] = find(i);
            }
        }
    }
    auto left = [](const Piece& v) { return 2 * std::min(v.a.x, v.b.x) - v.width; };
    std::sort(parts.begin(), parts.end(), [&](const Piece& a, const Piece& b) {
        return std::pair{a.net, left(a)} < std::pair{b.net, left(b)};
    });
    for (Index i = 0; i < parts.size(); ++i) {
        const auto& a = parts[i];
        if (!a.net) continue;
        const Nm right = 2 * std::max(a.a.x, a.b.x) + a.width;
        for (Index j = i + 1; j < parts.size(); ++j) {
            const auto& b = parts[j];
            if (a.net != b.net || left(b) > right) break;
            // Count tangencies for the optimistic board bound only.
            if ((a.layers & b.layers) && find(a.id) != find(b.id) &&
                contact(a.a, a.b, b.a, b.b, a.width + b.width, terminals != nullptr))
                parent[find(b.id)] = find(a.id);
        }
    }
    for (auto& x : parent) x = find(x);
    return parent;
}
std::vector<Index> components(const Layout& l) { return connected_parts(l, nullptr); }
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

// Index bounding boxes in vertical strips. Check each candidate once, in
// input order. Long paths stay intact so that the loop test sees both arms.
struct Strips {
    static constexpr Nm pitch = 2'000'000;
    struct Entry {
        Nm x0, x1, y0, y1;
        Index id;
    };
    std::map<Nm, std::vector<Entry>> bins;
    void add(Entry e) {
        for (Nm x = e.x0 / pitch; x <= e.x1 / pitch; ++x) bins[x].push_back(e);
    }
    explicit Strips(const Layout& l) {
        Index id = 0;
        for (const auto& f : l.features)
            add({f.p.x - f.radius, f.p.x + f.radius, f.p.y - f.radius, f.p.y + f.radius, id++});
        for (const auto& w : l.wires) {
            Entry e{limit, -limit, limit, -limit, id++};
            for (Point p : w.path) {
                e.x0 = std::min(e.x0, p.x);
                e.x1 = std::max(e.x1, p.x);
                e.y0 = std::min(e.y0, p.y);
                e.y1 = std::max(e.y1, p.y);
            }
            add(e);
        }
    }
    bool query(Point a, Point b, std::vector<Index>& ids, Index* remaining) const {
        const auto [x0, x1] = std::minmax(a.x, b.x);
        const auto [y0, y1] = std::minmax(a.y, b.y);
        for (auto it = bins.lower_bound(x0 / pitch); it != bins.end() && it->first <= x1 / pitch; ++it) {
            if (remaining) {
                if (it->second.size() > *remaining) return false;
                *remaining -= it->second.size();
            }
            for (const auto& e : it->second)
                if (e.x1 >= x0 && e.x0 <= x1 && e.y1 >= y0 && e.y0 <= y1 &&
                    it->first == std::max(e.x0, x0) / pitch)
                    ids.push_back(e.id);
        }
        return true;
    }
};

void channel(const Layout& l, Index i, Index j, Mask layer, Nm distance,
             const std::vector<Index>& candidates, Audit& out) {
    const auto& left = l.features[i];
    const auto& right = l.features[j];
    Point a = left.p, b = right.p;
    std::vector<Hit> hits;
    for (Index id : candidates) {
        if (id < l.features.size()) {
            const auto& f = l.features[id];
            if (id != i && id != j && (f.layers & layer) &&
                exact::contact(a, b, f.p, f.radius) != exact::Contact::Apart)
                return;
            continue;
        }
        const Index k = id - l.features.size();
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
    cut.immutable = left.fixed && right.fixed &&
        std::all_of(stack.begin(), stack.end(), [&](Hit h) { return l.wires[h.wire].fixed; });
    const Nm need = left.radius + right.radius + l.packed_width(left.net, right.net, runs);
    for (const auto& run : runs) cut.nets.push_back(run.first);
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
               const Terminals& terminals, Audit& result) {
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
        if (i < terminals.size()) {
            const auto& shape = *terminals[i].shape;
            const auto opposite = [&](Vec2 v) {
                const auto offset = across(point(v)) - across(a);
                return !offset || (offset > 0) != (cross > 0);
            };
            if ((shape.kind == Shape::Kind::Polygon &&
                 std::any_of(shape.pts.begin(), shape.pts.end(), opposite)) ||
                (shape.kind == Shape::Kind::Capsule &&
                 (opposite(shape.a) || opposite(shape.b) ||
                  std::min(std::abs(across(point(shape.a)) - across(a)),
                           std::abs(across(point(shape.b)) - across(a))) <=
                      shape.r * 1000 * (diagonal ? std::sqrt(2.) : 1.)))) {
                exclude.insert(f.net);
                continue;
            }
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
            auto available = [&](Nm lo, Nm hi) {
                info.intervals[bit].emplace_back(lo, hi);
                capacity += interval_capacity(hi - lo);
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
                    if (lo > pos) available(pos, lo);
                    pos = std::max(pos, hi);
                }
                if (end > pos) available(pos, end);
            }
        }
        info.capacity[bit] = capacity;
        info.slack += capacity;
    });
    if (!result.tightest || result.tightest->slack > info.slack) result.tightest = std::move(info);
}

// Charge the solver for candidate pairs, strip entries and segment visits.
// An exhausted check supplies no evidence. The independent CLI audit has no cap.
struct CutBudget {
    Index remaining;
    const std::function<bool()>& stopped;
    bool spend(Index units) {
        if (units > remaining) return false;
        remaining -= units;
        return true;
    }
};

bool planar_cuts(const Layout& l, const Options& opt, Audit& result, CutBudget* budget) {
    if (budget) {
        if (!budget->spend(l.features.size()) || budget->stopped()) return false;
        for (const auto& f : l.features)
            if (!budget->spend(2 + static_cast<Index>(2 * f.radius / Strips::pitch))) return false;
        for (const auto& w : l.wires) {
            if (!budget->spend(w.path.size())) return false;
            const auto ends = std::minmax_element(w.path.begin(), w.path.end(),
                [](Point a, Point b) { return a.x < b.x; });
            if (!budget->spend(2 + static_cast<Index>((ends.second->x - ends.first->x) / Strips::pitch)))
                return false;
        }
    }
    const Strips strips(l);
    for (Index i = 0; i < l.features.size(); ++i) {
        const auto& a = l.features[i];
        if (a.kind == Kind::Hole) continue;
        if (budget && (!budget->spend(l.features.size() - i - 1) || budget->stopped())) return false;
        for (Index j = i + 1; j < l.features.size(); ++j) {
            const auto& b = l.features[j];
            const Mask common = a.layers & b.layers;
            if (b.kind == Kind::Hole || a.p == b.p || !common) continue;
            const Nm square = squared(a.p, b.p), d = root(square);
            if (d + (d * d != square) - a.radius - b.radius > opt.max_gap_nm) continue;
            std::vector<Index> candidates;
            if (!strips.query(a.p, b.p, candidates, budget ? &budget->remaining : nullptr)) return false;
            if (budget) {
                const auto count = static_cast<Index>(std::popcount(common));
                for (Index id : candidates) {
                    if (!budget->spend(count)) return false;
                    if (id < l.features.size()) continue;
                    const auto& wire = l.wires[id - l.features.size()];
                    if (!(common & wire.layer)) continue;
                    // Each loop can visit each obstacle along its path.
                    const Index cost = l.features.size() + 1;
                    if (wire.path.size() > budget->remaining / cost ||
                        !budget->spend(wire.path.size() * cost)) return false;
                }
            }
            layers(common, [&](Mask bit) { channel(l, i, j, bit, d, candidates, result); });
        }
    }
    return true;
}

} // namespace

static Audit check_cuts(const Layout& l, const Options& opt, const Terminals& terminals) {
    Audit result;
    result.status = opt.max_gap_nm < 0 ? Status::InvalidInput : detail::validate(l);
    if (result.status != Status::Ok) return result;
    for (auto& line : opt.partitions) {
        Point a = line.a, b = line.b;
        if (!valid(a) || !valid(b) || a == b ||
            (a.x != b.x && a.y != b.y && std::abs(a.x - b.x) != std::abs(a.y - b.y))) {
            result.status = Status::InvalidInput;
            return result;
        }
    }
    planar_cuts(l, opt, result, nullptr);
    std::set<Index> seen;
    for (auto& cut : result.overfull)
        for (auto id : {cut.a, cut.b})
            if (l.features[id].kind == Kind::Via && seen.insert(id).second)
                result.probes.push_back(via_room(l, id, opt.probe_boxes));
    if (!l.outline.empty() && (opt.sample_board || !opt.partitions.empty())) {
        auto comp = detail::connected_parts(l, &terminals);
        for (auto& line : opt.partitions) partition(l, line, comp, false, terminals, result);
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
                    partition(l, {a, b, "sample"}, comp, true, terminals, result);
                }
            }
        }
    }
    return result;
}

Audit audit_cuts(const Layout& l, const Options& opt) { return check_cuts(l, opt, {}); }

namespace {
// Convert the board coordinates to the KiCad nanometre grid.
Nm nm(double um) {
    if (!std::isfinite(um) || std::abs(um) > 1'000'000) return limit + 1;
    return std::llround(um * 1000);
}
Point point(Vec2 v) { return {nm(v.x), nm(v.y)}; }

struct Model {
    Layout layout;
    Terminals terminals;
    Index reduced = 0, skipped = 0;

    Mask mask(int layer) const {
        if (layer == -1) return layout.layers;
        return layer >= 0 && layer < 64 ? Mask{1} << layer : 0;
    }

    void pad(const Pad& pad) {
        // Use an inscribed disk for a solid non-round pad. This can only
        // increase the space in a channel. Refuse a pad with a window.
        const Index first = layout.features.size();
        for (const auto& copper : pad.copper) {
            const Shape& s = copper.shape;
            Vec2 center = s.a;
            double radius = s.r;
            if (!s.holes.empty()) {
                ++skipped;
                continue;
            }
            if (s.kind == Shape::Kind::Polygon) {
                center = pad.pos;
                if (!point_in_polygon(center, s.pts)) {
                    const auto box = s.bbox();
                    center = {(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
                }
                if (!point_in_polygon(center, s.pts)) {
                    ++skipped;
                    continue;
                }
                radius = dist_point_polyline_closed(center, s.pts);
                ++reduced;
            } else if (s.kind == Shape::Kind::Capsule) {
                center = (s.a + s.b) * 0.5;
                ++reduced;
            }
            const Point pos = point(center);
            const double inner = radius - norm(center - um(pos));
            const Nm r = valid(pos) && inner > 0 && inner <= 1'000'000 ?
                static_cast<Nm>(std::floor(inner * 1000)) : 0;
            if (r <= 0) {
                ++skipped;
                continue;
            }
            if (s.kind == Shape::Kind::Circle && first < terminals.size() &&
                terminals[first].shape->kind == Shape::Kind::Circle &&
                layout.features[first].p == pos && layout.features[first].radius == r) {
                layout.features[first].layers |= mask(copper.layer);
                continue;
            }
            terminals.push_back({&s, first});
            layout.features.push_back({pos, r, pad.net + 1, mask(copper.layer)});
        }
    }

    void wire(int net, int layer, double width, const std::vector<Vec2>& path, bool fixed) {
        if (net < 0 || path.size() < 2) {
            ++skipped;
            return;
        }
        Wire w{{}, nm(width), net + 1, mask(layer), fixed};
        for (Vec2 v : path) w.path.push_back(point(v));
        layout.min_width = std::min(layout.min_width, w.width);
        layout.wires.push_back(std::move(w));
    }

    void via(const ViaPadstack& stack, LayerSpan span, int net, Vec2 pos, bool fixed) {
        Mask layers = 0;
        if (span.from >= 0 && span.to < 64)
            for (int i = span.from; i <= span.to; ++i) layers |= mask(i);
        layout.features.push_back({point(pos), nm(stack.diameter) / 2, net + 1, layers, Kind::Via, fixed});
    }
};

// KiCad stores a path as separate segments. Join a degree-two vertex
// before the crossing test. Stop at a branch or a change of width.
void join_segments(std::vector<Wire>& wires) {
    using Key = std::tuple<int, Mask, Point>;
    std::map<Key, std::vector<Index>> ends;
    for (Index i = 0; i < wires.size(); ++i) {
        const auto& w = wires[i];
        for (Point p : {w.path.front(), w.path.back()}) ends[{w.net, w.layer, p}].push_back(i);
    }
    for (Index i = 0; i < wires.size(); ++i) {
        auto& w = wires[i];
        if (w.path.empty()) continue;
        for (int arm = 0; arm < 2; ++arm) {
            Index last = i;
            for (;;) {
                const auto& ids = ends.at({w.net, w.layer, w.path.back()});
                if (ids.size() != 2) break;
                last = ids[0] == last ? ids[1] : ids[0];
                auto& next = wires[last];
                if (last == i || next.path.empty() || next.width != w.width || next.fixed != w.fixed) break;
                if (next.path.front() != w.path.back()) std::reverse(next.path.begin(), next.path.end());
                w.path.insert(w.path.end(), next.path.begin() + 1, next.path.end());
                next.path.clear();
            }
            std::reverse(w.path.begin(), w.path.end());
        }
    }
    std::erase_if(wires, [](const Wire& w) { return w.path.empty(); });
}

void numbers(std::ostream& out, const std::vector<int>& nets) {
    out << '[';
    for (Index i = 0; i < nets.size(); ++i) out << (i ? "," : "") << nets[i];
    out << ']';
}

void location(std::ostream& out, Point p) { out << '[' << p.x << ',' << p.y << ']'; }

void bottleneck(std::ostream& out, const Bottleneck& b) {
    const auto& line = b.cut;
    out << "{\"bound\":\"" << (b.bound == Bound::Advisory ? "advisory" : "exact_intervals")
        << "\",\"a_nm\":";
    location(out, line.a);
    out << ",\"b_nm\":";
    location(out, line.b);
    out << ",\"obligated_nets\":";
    numbers(out, b.obligated);
    out << ",\"slack\":" << b.slack << ",\"interval_unit\":\""
        << (line.a.x != line.b.x && line.a.y != line.b.y ? "nm/sqrt(2)" : "nm") << "\",\"layers\":[";
    for (auto [layer, capacity] : b.capacity) {
        if (layer != b.capacity.begin()->first) out << ',';
        out << "{\"layer_mask\":" << layer << ",\"capacity\":" << capacity << ",\"intervals\":";
        if (auto it = b.intervals.find(layer); it != b.intervals.end()) {
            out << '[';
            for (Index i = 0; i < it->second.size(); ++i) {
                auto [lo, hi] = it->second[i];
                out << (i ? ",[" : "[") << lo << ',' << hi << ']';
            }
            out << ']';
        } else out << "null";
        out << '}';
    }
    out << "]}";
}

Model board_model(const Board& b, const RouteResult& route, const RouterOptions& rules,
                  const std::vector<bool>& fixed_nets = {}) {
    Model model;
    auto& l = model.layout;
    l.layers = ~Mask{0} >> (64 - b.layers.size());
    l.edge_clearance = nm(rules.edge_clearance_um);
    l.min_width = nm(b.default_width);
    l.net_clearance.push_back(nm(std::max(rules.min_clearance_um, b.default_clearance)));
    for (const auto& net : b.nets) {
        l.net_clearance.push_back(nm(std::max(rules.min_clearance_um, net.clearance)));
        const double width = net.min_width > 0 ? net.min_width : net.width;
        if (width > 0) l.min_width = std::min(l.min_width, nm(width));
    }
    l.clearance = *std::min_element(l.net_clearance.begin(), l.net_clearance.end());
    if (b.boundaries.size() == 1) {
        for (Vec2 v : b.boundaries.front()) l.outline.push_back(point(v));
        if (l.outline.size() > 1 && l.outline.front() == l.outline.back()) l.outline.pop_back();
    } else if (!b.boundaries.empty()) ++model.skipped;
    for (const auto& pad : b.pads) model.pad(pad);
    auto fixed = [&](const FixedWire& w) { model.wire(w.net, w.layer, w.width, w.pts, true); };
    for (Index i = 0; i < b.fixed_wires.size(); ++i)
        if (i >= route.fixed_wire_removed.size() || !route.fixed_wire_removed[i]) fixed(b.fixed_wires[i]);
    for (const auto& part : route.fixed_wire_kept_parts) fixed(part.second);
    for (Index i = 0; i < b.fixed_vias.size(); ++i) {
        if (i < route.fixed_via_removed.size() && route.fixed_via_removed[i]) continue;
        const auto& v = b.fixed_vias[i];
        model.via(b.vias.at(v.padstack), effective_via_span(b, v), v.net, v.pos, true);
    }
    for (Index i = 0; i < route.nets.size(); ++i) {
        const auto& net = route.nets[i];
        const bool locked = !fixed_nets.empty() && fixed_nets[i];
        for (const auto& w : net.wires) model.wire(static_cast<int>(i), w.layer, w.width, w.pts, locked);
        for (const auto& v : net.vias) {
            const auto& stack = b.vias.at(v.padstack);
            model.via(stack, effective_via_span(b, stack), static_cast<int>(i), v.pos, locked);
        }
        model.skipped += net.arcs.size();
    }
    join_segments(l.wires);
    return model;
}
} // namespace

std::optional<detail::BoardCheck> detail::board_precheck(
    const Board& b, const RouteResult& route, const RouterOptions& rules, const Options& opt,
    const std::vector<bool>& fixed, Index budget, const std::function<bool()>& stopped) {
    if (!budget || b.layers.empty() || b.layers.size() > 64 || fixed.size() != route.nets.size() ||
        b.nets.size() != route.nets.size() || opt.max_gap_nm < 0) return std::nullopt;
    // Bound conversion before copying paths or joining degree-two vertices.
    CutBudget work{budget, stopped};
    if (stopped() || !work.spend(b.nets.size()) || !work.spend(b.pads.size()) ||
        !work.spend(b.fixed_vias.size()) || !work.spend(b.fixed_wires.size()) ||
        b.boundaries.size() > 1 || (!b.boundaries.empty() && !work.spend(b.boundaries.front().size())))
        return std::nullopt;
    for (const auto& pad : b.pads) {
        if (!work.spend(pad.copper.size())) return std::nullopt;
        for (const auto& c : pad.copper)
            if (c.shape.kind != Shape::Kind::Circle || !c.shape.holes.empty()) return std::nullopt;
    }
    for (const auto& w : b.fixed_wires)
        if (!work.spend(w.pts.size())) return std::nullopt;
    for (const auto& [source, part] : route.fixed_wire_kept_parts) {
        const auto id = static_cast<Index>(source);
        if (id >= b.fixed_wires.size() || id >= route.fixed_wire_removed.size() ||
            !route.fixed_wire_removed[id] || !work.spend(1) || !work.spend(part.pts.size()))
            return std::nullopt;
    }
    for (const auto& net : route.nets) {
        if (!net.arcs.empty() || !work.spend(net.vias.size()) || !work.spend(net.wires.size()))
            return std::nullopt;
        for (const auto& w : net.wires)
            if (!work.spend(w.pts.size())) return std::nullopt;
    }
    auto model = board_model(b, route, rules, fixed);
    auto& l = model.layout;
    if (model.skipped || model.reduced || validate(l) != Status::Ok) return std::nullopt;
    Audit audit;
    if (!planar_cuts(l, opt, audit, &work)) return std::nullopt;
    BoardCheck check{audit.overfull.size(), {}};
    std::set<Index> vias;
    for (const auto& cut : audit.overfull) {
        if (cut.immutable)
            for (int net : cut.nets) check.fixed_candidates.insert(net - 1);
        for (Index id : {cut.a, cut.b})
            if (l.features[id].kind == Kind::Via && l.features[id].fixed) vias.insert(id);
    }
    // A probe assumes fixed blockers. Remove movable wires. With another
    // movable via the cell is uncertain. Keep the completed planar count.
    if (vias.empty() || !opt.probe_boxes ||
        std::any_of(l.features.begin(), l.features.end(), [](const Feature& f) { return !f.fixed; }))
        return check;
    std::erase_if(l.wires, [](const Wire& w) { return !w.fixed; });
    const Index n = l.features.size();
    Index cost = n + l.outline.size() + l.net_clearance.size();
    for (const auto& w : l.wires) cost += w.path.size();
    for (Index id : vias) {
        // Reserve the convexity test and the blocker visits for each box.
        if (stopped()) return std::nullopt;
        if (n > work.remaining / n || !work.spend(n * n) || !work.spend(cost)) break;
        const Index boxes = std::min(opt.probe_boxes, work.remaining / cost);
        if (!boxes) break;
        work.spend(boxes * cost);
        if (via_room(l, id, boxes).room == Room::NoRoomVia)
            check.fixed_candidates.insert(l.features[id].net - 1);
    }
    return check;
}

std::string audit_json(const Board& b, const RouteResult& route, const RouterOptions& rules, const Options& opt) {
    if (b.layers.empty() || b.layers.size() > 64) return R"({"status":"unsupported_layers"})";
    const auto model = board_model(b, route, rules);
    const auto& l = model.layout;
    const auto audit = check_cuts(l, opt, model.terminals);
    if (audit.status != Status::Ok) return R"({"status":"invalid_input"})";
    std::ostringstream out;
    out << "{\"status\":\"" << (model.skipped ? "partial" : "ok") << "\",\"max_gap_nm\":" << opt.max_gap_nm
        << ",\"features\":" << l.features.size() << ",\"wires\":" << l.wires.size()
        << ",\"inscribed_disks\":" << model.reduced << ",\"unsupported\":" << model.skipped
        << ",\"overfull\":[";
    for (Index i = 0; i < audit.overfull.size(); ++i) {
        const auto& c = audit.overfull[i];
        out << (i ? "," : "") << "{\"a_nm\":";
        location(out, l.features[c.a].p);
        out << ",\"b_nm\":";
        location(out, l.features[c.b].p);
        out << ",\"layer_mask\":" << c.layer << ",\"shortfall_nm\":" << c.shortfall_nm << ",\"nets\":";
        numbers(out, c.nets);
        out << '}';
    }
    out << "],\"via_room\":[";
    for (Index i = 0; i < audit.probes.size(); ++i) {
        const auto& v = audit.probes[i];
        out << (i ? "," : "") << "{\"via_nm\":";
        location(out, l.features[v.via].p);
        out << ",\"room\":\"" << (v.room == Room::NoRoomVia ? "no_room" :
                                  v.room == Room::Feasible ? "feasible" : "unknown") << "\"}";
    }
    out << "],\"tightest\":";
    if (audit.tightest) bottleneck(out, *audit.tightest);
    else out << "null";
    out << '}';
    return out.str();
}
} // namespace kr::cuts
