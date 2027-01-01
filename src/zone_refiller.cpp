// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_refiller.hpp"
#include "zone_sweep.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <future>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/placement_io.hpp"
#include "kr/router.hpp"

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace kr::zone {
namespace {

#ifdef _MSC_VER
struct Wide {
    std::uint64_t lo = 0;
    std::int64_t hi = 0;

    constexpr Wide() = default;
    constexpr Wide(int v) : lo(static_cast<std::uint64_t>(static_cast<std::int64_t>(v))), hi(v < 0 ? -1 : 0) {}
    constexpr Wide(std::int64_t v) : lo(static_cast<std::uint64_t>(v)), hi(v < 0 ? -1 : 0) {}
    constexpr Wide(std::uint64_t v) : lo(v), hi(0) {}
    constexpr Wide(std::uint64_t l, std::int64_t h) : lo(l), hi(h) {}

    constexpr explicit operator bool() const { return lo != 0 || hi != 0; }
    constexpr explicit operator Nm() const { return static_cast<Nm>(lo); }
    constexpr explicit operator std::uint64_t() const { return lo; }

    constexpr Wide operator-() const {
        const std::uint64_t nl = ~lo + 1u;
        const std::int64_t nh = ~hi + (nl == 0 ? 1 : 0);
        return {nl, nh};
    }
    friend constexpr Wide operator+(Wide a, Wide b) {
        const std::uint64_t l = a.lo + b.lo;
        const std::int64_t carry = (l < a.lo) ? 1 : 0;
        return {l, static_cast<std::int64_t>(static_cast<std::uint64_t>(a.hi) +
                                             static_cast<std::uint64_t>(b.hi) +
                                             static_cast<std::uint64_t>(carry))};
    }
    friend constexpr Wide operator-(Wide a, Wide b) { return a + (-b); }
    constexpr Wide& operator+=(Wide b) { *this = *this + b; return *this; }
    friend Wide operator*(Wide a, Wide b) {
        const bool neg = (a.hi < 0) != (b.hi < 0);
        const Wide ua = a.hi < 0 ? -a : a;
        const Wide ub = b.hi < 0 ? -b : b;
        std::uint64_t hi_mul = 0;
        const std::uint64_t lo_mul = _umul128(ua.lo, ub.lo, &hi_mul);
        const std::uint64_t cross_hi = hi_mul + ua.lo * static_cast<std::uint64_t>(ub.hi) +
                                       static_cast<std::uint64_t>(ua.hi) * ub.lo;
        const Wide res{lo_mul, static_cast<std::int64_t>(cross_hi)};
        return neg ? -res : res;
    }
    friend Wide operator/(Wide a, Wide b) {
        const bool neg = (a.hi < 0) != (b.hi < 0);
        const Wide ua = a.hi < 0 ? -a : a;
        const Wide ub = b.hi < 0 ? -b : b;
        std::uint64_t qlo = 0, qhi = 0, rlo = 0, rhi = 0;
        const std::uint64_t dlo = ub.lo, dhi = static_cast<std::uint64_t>(ub.hi);
        for (int bit = 127; bit >= 0; --bit) {
            rhi = (rhi << 1) | (rlo >> 63);
            rlo <<= 1;
            const std::uint64_t in_bit = bit >= 64
                ? ((static_cast<std::uint64_t>(ua.hi) >> (bit - 64)) & 1u)
                : ((ua.lo >> bit) & 1u);
            rlo |= in_bit;
            if (rhi > dhi || (rhi == dhi && rlo >= dlo)) {
                const std::uint64_t borrow = (rlo < dlo) ? 1u : 0u;
                rlo -= dlo;
                rhi = rhi - dhi - borrow;
                if (bit >= 64) qhi |= (std::uint64_t{1} << (bit - 64));
                else qlo |= (std::uint64_t{1} << bit);
            }
        }
        const Wide res{qlo, static_cast<std::int64_t>(qhi)};
        return neg ? -res : res;
    }
    friend constexpr bool operator==(Wide a, Wide b) { return a.lo == b.lo && a.hi == b.hi; }
    friend constexpr std::strong_ordering operator<=>(Wide a, Wide b) {
        if (a.hi != b.hi) return a.hi <=> b.hi;
        return a.lo <=> b.lo;
    }
};
#else
using Wide = __int128_t;
#endif
using Tiles = std::vector<Ring>;

Point operator+(Point a, Point b) {
    return {a.x + b.x, a.y + b.y};
}

Point operator-(Point a, Point b) {
    return {a.x - b.x, a.y - b.y};
}

Wide cross(Point a, Point b) {
    return Wide(a.x) * b.y - Wide(b.x) * a.y;
}

Nm nearest(Wide n, Wide d) {
    return static_cast<Nm>((n + (n < 0 ? -d : d) / 2) / d);
}

Wide area2(const Ring& p) {
    Wide result = 0;
    Point a = p.back();
    for (Point b : p) {
        result += cross(a, b);
        a = b;
    }
    return result;
}

Ring hull(Ring points) {
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    Ring result;
    for (int side = 0; side < 2; ++side) {
        const auto start = result.size();
        for (Point p : points) {
            while (result.size() >= start + 2 &&
                   cross(result.back() - result[result.size() - 2], p - result.back()) <= 0)
                result.pop_back();
            result.push_back(p);
        }
        result.pop_back();
        std::reverse(points.begin(), points.end());
    }
    return result;
}

// Minkowski sum of a convex core and a circumscribed disk polygon. Generate
// adjacent tangents with the rational unit vector ((1-t²), 2t)/(1+t²).
// For t=i/steps and u=(i+1)/steps their intersection is (1-tu,t+u)/(1+tu).
// Round outwards. Cardinal extents remain exact, including on slotted holes.
Ring expand(const Ring& core, Nm radius) {
    if (!radius) return hull(core);
    Ring points;
    const Nm steps = radius <= 1000000 ? 4 : 8;
    for (Nm i = 0; i < steps; ++i) {
        const Nm product = i * (i + 1), denominator = steps * steps + product;
        Point delta{(radius * (steps * steps - product) + denominator - 1) / denominator,
                    (radius * steps * (2 * i + 1) + denominator - 1) / denominator};
        for (int quadrant = 0; quadrant < 4; ++quadrant) {
            for (Point p : core) points.push_back(p + delta);
            delta = {-delta.y, delta.x};
        }
    }
    return hull(std::move(points));
}

Ring land(const Pad& p, Nm clearance) {
    if (!p.core.empty()) return expand(p.core, p.radius_nm + clearance);
    const Nm half = std::min(p.width_nm, p.height_nm) / 2;
    const Nm radius = p.shape == Shape::Rect ? 0 : p.shape == Shape::RoundRect ? p.radius_nm : half;
    Point lo = p.at - Point{p.width_nm / 2 - radius, p.height_nm / 2 - radius};
    Point hi = lo + Point{p.width_nm - 2 * radius, p.height_nm - 2 * radius};
    return expand({lo, {hi.x, lo.y}, hi, {lo.x, hi.y}}, radius + clearance);
}

}  // namespace
namespace sweep {
Bounds bounds(const Ring& ring) {
    if (ring.empty()) throw std::invalid_argument("Empty copper ring.");
    Bounds box{ring.front(), ring.front()};
    for (Point p : ring) {
        box.lo.x = std::min(box.lo.x, p.x);
        box.lo.y = std::min(box.lo.y, p.y);
        box.hi.x = std::max(box.hi.x, p.x);
        box.hi.y = std::max(box.hi.y, p.y);
    }
    return box;
}

}  // namespace sweep
namespace {
using namespace sweep;

struct Line {
    Point a, b;
    std::size_t mask;
    Group group;
    int winding;
    std::size_t vertex;
    std::size_t last = 0;

    Wide height(Nm twice_x) const {
        return Wide(2 * a.y) * (b.x - a.x) + Wide(twice_x - 2 * a.x) * (b.y - a.y);
    }

    Nm y(Nm x) const { return nearest(height(2 * x), 2 * (b.x - a.x)); }
};

// Use rational midpoint heights for the order inside each slab.
// Round only the x coordinates of intersections and the output vertices.
template <class Predicate, class Emit>
void sweep_masks(const Masks& masks, Predicate inside, Emit emit) {
    std::vector<Line> lines;
    std::vector<Nm> cuts;
    for (std::size_t i = 0; i < masks.size(); ++i) {
        const auto& ring = masks[i].ring;
        Point a = masks[i].group == Offset ? ring.front() : ring.back();
        std::size_t vertex = 0;
        for (Point b : ring) {
            if (a.x != b.x)
                lines.push_back({std::min(a, b), std::max(a, b), i, masks[i].group, a.x < b.x ? 1 : -1, vertex});
            ++vertex;
            cuts.push_back(b.x);
            a = b;
        }
    }
    std::sort(lines.begin(), lines.end(),
              [](auto& a, auto& b) { return std::tie(a.a, a.b, a.mask) < std::tie(b.a, b.b, b.mask); });
    for (auto it = lines.begin(); it != lines.end(); ++it) {
        for (auto j = it + 1; j != lines.end() && j->a.x < it->b.x; ++j) {
            if (std::max(it->a.y, it->b.y) < std::min(j->a.y, j->b.y) ||
                std::max(j->a.y, j->b.y) < std::min(it->a.y, it->b.y)) continue;
            Point u = it->b - it->a, v = j->b - j->a;
            Wide d = cross(u, v), n = cross(j->a - it->a, v);
            if (d < 0) {
                d = -d;
                n = -n;
            }
            if (n <= 0 || n >= d) continue;
            const Nm x = it->a.x + nearest(n * u.x, d);
            if (x > j->a.x && x < j->b.x) cuts.push_back(x);
        }
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    // Do the divisions only once per output vertex.
    struct Slab {
        Nm x, end;
        const Line* top;
        const Line* bottom;
    };
    std::vector<Slab> slabs;
    std::vector<Line*> active;
    std::vector<unsigned char> parity(masks.size());
    std::array<int, Count> depth{};
    auto next = lines.begin();
    for (std::size_t k = 1; k < cuts.size(); ++k) {
        const Nm x = cuts[k - 1], end = cuts[k];
        // A local set of offset edges can be open outside the tile.
        depth.fill(0);
        std::erase_if(active, [x](auto l) { return l->b.x <= x; });
        while (next != lines.end() && next->a.x == x) active.push_back(&*next++);
        auto less = [mid = x + end](auto a, auto b) {
            if (std::max(a->a.y, a->b.y) < std::min(b->a.y, b->b.y)) return true;
            if (std::max(b->a.y, b->b.y) < std::min(a->a.y, a->b.y)) return false;
            return a->height(mid) * (b->b.x - b->a.x) < b->height(mid) * (a->b.x - a->a.x);
        };
        // The order changes only at an endpoint or a crossing.
        for (std::size_t i = 1; i < active.size(); ++i) {
            auto* line = active[i];
            auto j = i;
            while (j && less(line, active[j - 1])) {
                active[j] = active[j - 1];
                --j;
            }
            active[j] = line;
        }
        Line* top = nullptr;
        for (std::size_t i = 0; i < active.size(); ++i) {
            const Line* l = active[i];
            const auto id = l->mask;
            if (l->group == Offset) {
                depth[Offset] += l->winding;
            } else {
                parity[id] = !parity[id];
                depth[l->group] += parity[id] ? 1 : -1;
            }
            // Only a change of state can start or end a tile.
            if (inside(depth) == (top != nullptr)) continue;
            if (i + 1 < active.size() && !less(l, active[i + 1])) continue;
            if (!top) {
                top = active[i];
            } else {
                if (top->last && slabs[top->last - 1].bottom == l && slabs[top->last - 1].end == x) {
                    slabs[top->last - 1].end = end;
                } else {
                    slabs.push_back({x, end, top, l});
                    top->last = slabs.size();
                }
                top = nullptr;
            }
        }
    }
    for (const auto& s : slabs) emit(s.x, s.end, *s.top, *s.bottom);
}

void emit_tile(Tiles& result, Nm x, Nm end, const Line& top, const Line& bottom) {
    const Nm a = top.y(x), b = top.y(end);
    const Nm c = std::max(b, bottom.y(end)), d = std::max(a, bottom.y(x));
    if (c > b || d > a) result.push_back({{x, a}, {end, b}, {end, c}, {x, d}});
}

template <class Predicate> Tiles slice(const Masks& masks, Predicate inside) {
    Tiles result;
    sweep_masks(masks, inside, [&](Nm x, Nm end, const Line& top, const Line& bottom) {
        emit_tile(result, x, end, top, bottom);
    });
    return result;
}
}  // namespace

namespace sweep {
std::vector<Span> spans(const Masks& masks, Inside inside, Nm left, Nm right) {
    std::vector<Span> result;
    sweep_masks(masks, inside, [&](Nm x, Nm end, const Line& top, const Line& bottom) {
        if (x < right && end > left)
            result.push_back({std::max(x, left), std::min(end, right),
                              {top.mask, top.vertex}, {bottom.mask, bottom.vertex}});
    });
    return result;
}

Tiles finish(const Masks& masks, const std::vector<Span>& spans) {
    auto line = [&](Side side) {
        const auto& ring = masks[side.mask].ring;
        const Point a = ring[side.vertex ? side.vertex - 1 : ring.size() - 1], b = ring[side.vertex];
        return Line{std::min(a, b), std::max(a, b), side.mask, Edge, 0, side.vertex};
    };
    Tiles result;
    result.reserve(spans.size());
    for (const auto& s : spans) emit_tile(result, s.x, s.end, line(s.top), line(s.bottom));
    return result;
}
}  // namespace sweep

namespace {
void border(Masks& masks, const Ring& ring, Nm radius) {
    if (!radius) return;
    Point a = ring.back();
    for (Point b : ring) {
        if (a != b) masks.push_back({Block, expand({a, b}, radius)});
        a = b;
    }
}

bool available(const std::array<int, Count>& d) {
    return d[Edge] && d[Outline] && !d[Block];
}

bool same_layer(const std::string& layer, const Zone& z) {
    return layer == "*" || layer == z.layer;
}

bool same_net(const std::string& net, const Zone& z) {
    return !net.empty() && net == z.net;
}

Nm gap(const Pad& p, const Zone& z) {
    return p.thermal_gap_nm ? p.thermal_gap_nm : z.thermal_gap_nm;
}

Connection connection(const Pad& p, const Zone& z) {
    auto mode = p.connection == Connection::Inherit ? z.connection : p.connection;
    if (mode == Connection::ThroughHoleOnly) return p.plated ? Connection::Thermal : Connection::Solid;
    return mode;
}

Masks boundaries(const Board& b, const Zone& z, Nm shrink) {
    Masks m{{Edge, b.edge}, {Outline, z.outline}};
    const auto region = bounds(z.outline);
    for (const auto& edge : b.other_edges) {
        m.push_back({Edge, edge});
        border(m, edge, b.edge_clearance_nm + shrink);
    }
    border(m, b.edge, b.edge_clearance_nm + shrink);
    border(m, z.outline, shrink);
    auto subtract = [&](const Ring& ring, Nm radius) {
        m.push_back({Block, ring});
        border(m, ring, radius);
    };
    for (const Ring& hole : z.cutouts) subtract(hole, shrink);
    for (const Cutout& cut : b.keepouts)
        if (same_layer(cut.layer, z)) subtract(cut.outline, cut.clearance_nm + shrink);
    for (const Zone& other : b.zones) {
        if (other.layer != z.layer || other.priority < z.priority ||
            (other.priority == z.priority && other.id >= z.id))
            continue;
        const Nm clearance = same_net(other.net, z) ? 0 : std::max(other.clearance_nm, z.clearance_nm);
        if (!region.meets(bounds(other.outline), clearance + shrink)) continue;
        Masks higher{{Outline, other.outline}};
        for (const auto& hole : other.cutouts) higher.push_back({Block, hole});
        for (auto& tile : slice(higher, [](auto& d) { return d[Outline] && !d[Block]; }))
            m.push_back({Block, expand(tile, clearance + shrink)});
    }
    for (const Stroke& s : b.strokes) {
        if (!same_layer(s.layer, z) || (same_net(s.net, z) && !s.drill)) continue;
        Nm clearance = same_net(s.net, z) ? 0 : std::max(z.clearance_nm, s.clearance_nm);
        const Bounds box{{std::min(s.a.x, s.b.x), std::min(s.a.y, s.b.y)},
                         {std::max(s.a.x, s.b.x), std::max(s.a.y, s.b.y)}};
        if (!region.meets(box, (s.diameter_nm + 1) / 2 + clearance + shrink)) continue;
        m.push_back({Block, expand({s.a, s.b}, (s.diameter_nm + 1) / 2 + clearance + shrink)});
    }
    for (const Pad& p : b.pads) {
        if (!same_layer(p.layer, z)) continue;
        const auto box = p.core.empty() ? Bounds{p.at, p.at} : bounds(p.core);
        const auto extent = p.core.empty() ? p.width_nm + p.height_nm : p.radius_nm;
        if (!region.meets(box, extent + shrink + std::max({z.clearance_nm, p.clearance_nm, gap(p, z)})))
            continue;
        if (!same_net(p.net, z) || connection(p, z) == Connection::Isolated)
            m.push_back({Block, land(p, std::max(z.clearance_nm, p.clearance_nm) + shrink)});
        else if (connection(p, z) == Connection::Thermal)
            m.push_back({Gap, land(p, gap(p, z) + shrink)});
    }
    return m;
}

// Positive-area intersection of convex rings by separating axes. Touching
// a land at one point does not make a thermal bridge.
bool overlaps(const Ring& a, const Ring& b) {
    auto separated = [](const Ring& p, const Ring& q) {
        Point prev = p.back();
        for (Point v : p) {
            if (prev != v &&
                std::none_of(q.begin(), q.end(), [&](Point w) { return cross(v - prev, w - prev) > 0; }))
                return true;
            prev = v;
        }
        return false;
    };
    return !separated(a, b) && !separated(b, a);
}

bool touches(const Tiles& copper, const Ring& land) {
    const auto box = bounds(land);
    return std::any_of(copper.begin(), copper.end(), [&](const auto& t) {
        return t[0].x < box.hi.x && box.lo.x < t[1].x && bounds(t).meets(box) && overlaps(t, land);
    });
}

// Opening must keep a neck exactly at the minimum and remove one a
// nanometre narrower. Use half-nm integer units during erosion and dilation
// so the exact-width case leaves a positive core, even for even minima.
void twice(Ring& ring) {
    for (auto& p : ring) p = p + p;
}

Masks eroded(Board b, const Zone& target) {
    twice(b.edge);
    b.edge_clearance_nm *= 2;
    for (auto& edge : b.other_edges) twice(edge);
    for (auto& cut : b.keepouts) {
        twice(cut.outline);
        cut.clearance_nm *= 2;
    }
    for (auto& s : b.strokes) {
        s.a = s.a + s.a;
        s.b = s.b + s.b;
        s.diameter_nm *= 2;
        s.clearance_nm *= 2;
    }
    for (auto& p : b.pads) {
        twice(p.core);
        p.at = p.at + p.at;
        p.width_nm *= 2;
        p.height_nm *= 2;
        p.radius_nm *= 2;
        p.clearance_nm *= 2;
        p.thermal_gap_nm *= 2;
    }
    for (auto& z : b.zones) {
        twice(z.outline);
        for (auto& hole : z.cutouts) twice(hole);
        z.clearance_nm *= 2;
        z.thermal_gap_nm *= 2;
    }
    const auto it =
        std::find_if(b.zones.begin(), b.zones.end(), [&](const auto& z) { return z.id == target.id; });
    return boundaries(b, *it, target.min_thickness_nm - 1);
}

// Dilate the exposed edges only. Each tile contributes its top and bottom.
// At each x cut, pair the remaining ends in y order to get the vertical edges.
// Use positive winding so that overlapping offsets at inside corners add copper.
void grow(Masks& masks, const Tiles& core, Nm radius) {
    const Ring disk = expand({{0, 0}}, radius);
    struct End {
        Point at, direction;
        std::size_t offset;
        bool incoming;
    };
    std::vector<End> ends;
    auto half = [](Point p) { return Point{nearest(p.x, 2), nearest(p.y, 2)}; };
    auto support = [&](Point d) {
        return static_cast<std::size_t>(std::min_element(disk.begin(), disk.end(), [&](Point a, Point b) {
            return cross(d, a) < cross(d, b);
        }) - disk.begin());
    };
    auto edge = [&](Point a, Point b) {
        const auto k = support(b - a);
        ends.push_back({a, b - a, k, false});
        ends.push_back({b, b - a, k, true});
        masks.push_back({Offset, {half(a + disk[k]), half(b + disk[k])}});
    };
    for (const auto& t : core) {
        edge(t[0], t[1]);
        edge(t[2], t[3]);
    }
    std::sort(ends.begin(), ends.end(), [](const End& a, const End& b) {
        return std::tie(a.at, a.incoming, a.direction) < std::tie(b.at, b.incoming, b.direction);
    });
    auto join = [&](const End& in, const End& out) {
        if (in.offset == out.offset) return;
        Ring arc{half(in.at + disk[in.offset])};
        if (cross(in.direction, out.direction) > 0) {
            for (auto k = (in.offset + 1) % disk.size(); k != out.offset; k = (k + 1) % disk.size())
                arc.push_back(half(in.at + disk[k]));
        } else {
            arc.push_back(half(in.at));
        }
        arc.push_back(half(out.at + disk[out.offset]));
        masks.push_back({Offset, std::move(arc)});
    };
    int vertical = 0;
    for (std::size_t i = 0; i < ends.size(); ++i) {
        const auto& e = ends[i];
        if (!e.incoming && i + 1 < ends.size() && ends[i + 1].at == e.at && ends[i + 1].incoming) {
            join(ends[++i], e);
            continue;
        }
        if (!vertical) vertical = e.incoming ? 1 : -1;
        const Point dir{0, vertical};
        const End side{e.at, dir, support(dir), !e.incoming};
        if (e.incoming) join(e, side);
        else join(side, e);
        if (e.incoming != (vertical > 0)) vertical = 0;
    }
}

Tiles opened(const Board& b, const Zone& z, const Masks& raw, ZoneCache* cache) {
    const Nm r = z.min_thickness_nm - 1;
    auto bulk = [](const auto& d) { return available(d) && !d[Gap]; };
    if (r <= 0) return cache ? cache->slice(cache->bulk, raw, bulk) : slice(raw, bulk);
    Masks m = raw;
    const auto reduced = eroded(b, z);
    grow(m, cache ? cache->slice(cache->erosion, reduced, bulk, 2) : slice(reduced, bulk), r);
    auto opened_bulk = [](const auto& d) { return available(d) && !d[Gap] && d[Offset] > 0; };
    return cache ? cache->slice(cache->bulk, m, opened_bulk) : slice(m, opened_bulk);
}

// Ray exit parameter of a convex pad, in coordinate steps (one step on
// both axes for a diagonal). The ring is counterclockwise in numeric x,y.
Nm exit_distance(const Ring& p, Point center, Point direction) {
    Nm t = std::numeric_limits<Nm>::max();
    Point prev = p.back();
    for (Point v : p) {
        const Point side = v - prev;
        const Wide d = cross(direction, side);
        if (d > 0) t = std::min(t, nearest(cross(side, center - prev), d));
        prev = v;
    }
    return t;
}

struct Spoke {
    Ring lane;
    bool reaches_fill;
};

std::vector<Spoke> lanes(const Masks& raw, const Tiles& copper, const Pad& p, const Zone& z) {
    const Nm width = p.spoke_width_nm ? p.spoke_width_nm : z.spoke_width_nm;
    if (width < z.min_thickness_nm) return {};
    const auto inner = land(p, 0), outer = land(p, gap(p, z));
    auto half_width = [&](Nm w) {
        return p.diagonal ? nearest(Wide(w) * 353553391, 1000000000) : (w + 1) / 2;
    };
    const Nm half = half_width(width), minimum = std::max<Nm>(1, half_width(z.min_thickness_nm));
    Point d{1, p.diagonal ? 1 : 0};
    if (p.quarter_turn) d = {-d.y, d.x};
    const std::array<Point, 4> axes{d, Point{-d.x, -d.y}, Point{-d.y, d.x}, Point{d.y, -d.x}};
    std::vector<Spoke> result;
    for (int i = 0; i < p.spokes; ++i) {
        const Point dir = axes[i];
        const Nm start = exit_distance(inner, p.at, dir), end = exit_distance(outer, p.at, dir);
        auto at = [&](Nm t, Nm offset) {
            return p.at + Point{t * dir.x - dir.y * offset, t * dir.y + dir.x * offset};
        };
        auto strip = [&](Nm from, Nm to, Nm low, Nm high) {
            return Ring{at(from, low), at(to, low), at(to, high), at(from, high)};
        };
        // At an edge, keep the part of the spoke that meets the width rule.
        const Nm tip = end + std::max<Nm>(half, minimum);
        const auto box = bounds(strip(start, tip, -half, half));
        Masks check;
        for (const auto& mask : raw)
            if (mask.group != Gap && mask.box.meets(box)) check.push_back(mask);
        for (auto [low, high] : {std::pair{-half, half}, {-minimum, minimum},
                                 {-half, 2 * minimum - half}, {half - 2 * minimum, half}}) {
            check.push_back({Probe, strip(start, end, low, high)});
            const bool clear = slice(check, [](const auto& d) { return d[Probe] && !available(d); }).empty();
            check.pop_back();
            if (!clear) continue;
            auto lane = strip(std::max<Nm>(0, start - half), tip, low, high);
            const bool reaches = touches(copper, lane);
            result.push_back({std::move(lane), reaches});
            break;
        }
    }
    return result;
}

std::vector<Island> components(Tiles tiles) {
    // A vertical sweep joins adjacent slabs only across a positive length.
    // All intervals within a slab are already maximal and disjoint.
    std::vector<std::size_t> parent(tiles.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto root = [&](std::size_t i) {
        while (i != parent[i]) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };
    std::map<Nm, std::vector<std::size_t>> ends;
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        const Ring& t = tiles[i];
        for (auto j : ends[t[0].x]) {
            const Ring& u = tiles[j];
            if (std::max(t[0].y, u[1].y) < std::min(t[3].y, u[2].y)) parent[root(j)] = root(i);
        }
        ends[t[1].x].push_back(i);
    }
    std::map<std::size_t, std::size_t> indices;
    std::vector<Island> islands;
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        const auto [it, added] = indices.emplace(root(i), islands.size());
        if (added) islands.emplace_back();
        auto& island = islands[it->second];
        island.twice_area_nm2 += static_cast<std::uint64_t>(area2(tiles[i]));
        island.tiles.push_back(std::move(tiles[i]));
    }
    return islands;
}

Fill fill_zone(const Board& b, const Zone& z, ZoneCache* cache = nullptr) {
    const Masks raw = boundaries(b, z, 0);
    Tiles copper = opened(b, z, raw, cache);
    Fill result{z.id, {}, {}};
    Masks combined;
    Tiles anchors;
    std::vector<std::vector<Spoke>> candidates;
    for (const auto& p : b.pads) {
        if (!same_layer(p.layer, z) || !same_net(p.net, z)) continue;
        result.contacts.push_back({p.id, false, false, 0, {}});
        anchors.push_back(land(p, 0));
        candidates.emplace_back();
        if (connection(p, z) == Connection::Thermal) {
            if (z.spokes || z.angle_deg >= 0) {
                auto pattern = p;
                if (z.spokes && !p.own_count) pattern.spokes = z.spokes;
                if (z.angle_deg >= 0 && !p.own_angle) {
                    pattern.diagonal = z.angle_deg % 90 != 0;
                    pattern.quarter_turn = z.angle_deg >= 90;
                }
                candidates.back() = lanes(raw, copper, pattern, z);
            } else {
                candidates.back() = lanes(raw, copper, p, z);
            }
            const auto width = p.spoke_width_nm ? p.spoke_width_nm : z.spoke_width_nm;
            if (width < z.min_thickness_nm) {
                Masks local{{Outline, z.outline}, {Probe, anchors.back()}};
                for (const auto& cut : z.cutouts) local.push_back({Block, cut});
                result.contacts.back().starved_thermal = !slice(local, [](const auto& d) {
                    return d[Outline] && d[Probe] && !d[Block];
                }).empty();
            }
        }
    }
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        auto& c = result.contacts[i];
        for (auto& s : candidates[i]) {
            // Spokes can meet across the gaps of two adjacent lands.
            bool paired = false;
            if (!s.reaches_fill) {
                for (std::size_t j = 0; j < candidates.size() && !paired; ++j) {
                    if (i == j) continue;
                    for (const auto& other : candidates[j])
                        if (bounds(s.lane).meets(bounds(other.lane)) && overlaps(s.lane, other.lane)) {
                            paired = true;
                            break;
                        }
                }
            }
            if (!s.reaches_fill && !paired) continue;
            combined.push_back({Bridge, s.lane});
            c.lanes.push_back(s.lane);
        }
        c.resolved_spokes = static_cast<int>(c.lanes.size());
        if (c.resolved_spokes > 0) c.starved_thermal = c.resolved_spokes < z.min_spokes;
    }
    if (!combined.empty()) {
        // Clip only the new bridges. The existing tiles already obey every obstacle.
        const auto bridges = combined.size();
        for (const auto& mask : raw) {
            if (mask.group == Gap) continue;
            if (std::any_of(combined.begin(), combined.begin() + bridges,
                            [&](const auto& lane) { return mask.box.meets(lane.box); }))
                combined.push_back(mask);
        }
        auto bridge = [](const auto& d) { return d[Bridge] && available(d); };
        auto added = cache ? cache->slice(cache->bridges, combined, bridge) : slice(combined, bridge);
        // Most bulk tiles lie outside every spoke. Keep their exact coordinates.
        Masks local;
        for (auto& t : added) local.push_back({Bridge, std::move(t)});
        const auto n = local.size();
        auto split = std::partition(copper.begin(), copper.end(), [&](const Ring& t) {
            const auto box = bounds(t);
            return std::none_of(local.begin(), local.begin() + n,
                                [&](const auto& lane) { return box.meets(lane.box); });
        });
        for (auto it = split; it != copper.end(); ++it) local.push_back({Core, std::move(*it)});
        copper.erase(split, copper.end());
        auto both = [](const auto& d) { return d[Core] || d[Bridge]; };
        for (auto& t : cache ? cache->slice(cache->union_fill, local, both) : slice(local, both))
            copper.push_back(std::move(t));
        std::sort(copper.begin(), copper.end());
    }
    for (const auto& s : b.strokes)
        if (!s.drill && same_layer(s.layer, z) && same_net(s.net, z))
            anchors.push_back(expand({s.a, s.b}, (s.diameter_nm + 1) / 2));
    for (auto& island : components(std::move(copper))) {
        for (std::size_t i = 0; i < anchors.size(); ++i) {
            if (island.anchored && i >= result.contacts.size()) break;
            if (!touches(island.tiles, anchors[i])) continue;
            island.anchored = true;
            if (i < result.contacts.size()) result.contacts[i].connected = true;
        }
        if (island.anchored || z.islands == IslandPolicy::KeepAll ||
            (z.islands == IslandPolicy::RemoveBelowArea && Wide(island.twice_area_nm2) >= Wide(2) * z.min_area_nm2))
            result.islands.push_back(std::move(island));
    }
    return result;
}

// Bound products of three coordinates in Wide, and twice the board area
// in uint64_t. Reject invalid input before starting any workers.
void validate(const Board& b) {
    auto require = [](bool valid) {
        if (!valid) throw std::invalid_argument("invalid zone refiller geometry or rule");
    };
    auto point = [&](Point p) {
        constexpr Nm limit = 1500000000;
        require(p.x >= -limit && p.x <= limit && p.y >= -limit && p.y <= limit);
    };
    auto ring = [&](const Ring& r) {
        require(r.size() >= 3);
        for (auto p : r) point(p);
        require(area2(r) != 0);
    };
    auto size = [&](Nm n) { require(n >= 0 && n <= 1500000000); };
    ring(b.edge);
    size(b.edge_clearance_nm);
    size(b.hole_clearance_nm);
    for (const auto& edge : b.other_edges) ring(edge);
    for (const auto& cut : b.keepouts) {
        ring(cut.outline);
        size(cut.clearance_nm);
    }
    std::set<std::string> ids;
    for (const auto& z : b.zones) {
        require(!z.id.empty() && ids.insert(z.id).second && !z.layer.empty());
        ring(z.outline);
        for (const auto& hole : z.cutouts) ring(hole);
        size(z.clearance_nm);
        size(z.min_thickness_nm);
        size(z.thermal_gap_nm);
        size(z.spoke_width_nm);
        require(z.spokes == 0 || z.spokes == 2 || z.spokes == 4);
        require(z.angle_deg == -1 || (z.angle_deg >= 0 && z.angle_deg < 180 && z.angle_deg % 45 == 0));
        require(z.spoke_width_nm > 0 && z.min_spokes >= 0 && z.min_spokes <= 4);
    }
    ids.clear();
    for (const auto& p : b.pads) {
        require(!p.id.empty() && ids.insert(p.id).second && !p.layer.empty());
        point(p.at);
        for (auto v : p.core) point(v);
        size(p.width_nm);
        size(p.height_nm);
        size(p.radius_nm);
        size(p.clearance_nm);
        size(p.spoke_width_nm);
        size(p.thermal_gap_nm);
        require(p.width_nm > 0 && p.height_nm > 0 && (p.spokes == 2 || p.spokes == 4));
        require(p.shape != Shape::Circle || p.width_nm == p.height_nm);
        require(2 * p.radius_nm <= std::min(p.width_nm, p.height_nm));
    }
    for (const auto& s : b.strokes) {
        point(s.a);
        point(s.b);
        size(s.diameter_nm);
        size(s.clearance_nm);
        require(s.diameter_nm > 0);
    }
}
} // namespace

void sweep::validate_board(const Board& board) { validate(board); }

Fill sweep::heal(const Board& board, const Zone& zone, ZoneCache& cache) {
    return fill_zone(board, zone, &cache);
}

std::vector<Fill> refill_zones(const Board& board, unsigned threads) {
    validate(board);
    std::vector<Fill> fills(board.zones.size());
    const std::size_t count = std::min<std::size_t>(std::max(1u, threads), fills.size());
    auto run = [&](std::size_t worker) {
        for (std::size_t i = worker; i < fills.size(); i += count) fills[i] = fill_zone(board, board.zones[i]);
    };
    std::vector<std::future<void>> workers;
    for (std::size_t i = 1; i < count; ++i) workers.push_back(std::async(std::launch::async, run, i));
    if (count) run(0);
    for (auto& worker : workers) worker.get();
    return fills;
}

std::vector<Reservation> compute_thermal_spoke_corridors(const Board& board, int min_resolved_spokes) {
    if (min_resolved_spokes < 1 || min_resolved_spokes > 4)
        throw std::invalid_argument("invalid minimum spoke count");
    std::vector<Reservation> reservations;
    const auto fills = refill_zones(board);
    for (std::size_t i = 0; i < fills.size(); ++i) {
        const int need = std::max(min_resolved_spokes, board.zones[i].min_spokes);
        for (const auto& c : fills[i].contacts) {
            if (!c.starved_thermal && !c.resolved_spokes) continue;
            Reservation r{fills[i].zone, c.pad, c.resolved_spokes < need, {}};
            if (!r.needs_solid) r.lanes.assign(c.lanes.begin(), c.lanes.begin() + need);
            reservations.push_back(std::move(r));
        }
    }
    return reservations;
}

namespace {
Nm nm(double um) {
    if (!std::isfinite(um) || std::abs(um) > 1500000)
        throw std::invalid_argument("The zone coordinate is out of range.");
    return std::llround(1000 * um);
}

Point native(Vec2 p) { return {nm(p.x), nm(p.y)}; }

Ring ring(const std::vector<Vec2>& points) {
    Ring r;
    for (auto p : points) r.push_back(native(p));
    return r;
}

void add_via(Board& b, const KiCadVia& v, Nm clearance, Nm hole) {
    const auto at = native(v.position_um);
    for (const auto& layer : v.span_layers) {
        b.strokes.push_back({v.net_name, layer, at, at, nm(v.size_um), clearance});
        if (v.drill_um > 0)
            b.strokes.push_back({v.net_name, layer, at, at, nm(v.drill_um), hole, true});
    }
}

Connection mode(int value) {
    switch (value) {
    case 0: return Connection::Isolated;
    case 1: return Connection::Thermal;
    case 2: return Connection::Solid;
    case 3: return Connection::ThroughHoleOnly;
    default: return Connection::Inherit;
    }
}

Pad read_pad(const KiCadPad& pad, const KiCadFootprint& fp, const KiCadSExpr* node,
             Connection inherited, Nm clearance) {
    Pad p;
    p.net = pad.net_name;
    p.plated = pad.pad_type == "thru_hole";
    p.connection = pad.zone_connect ? mode(*pad.zone_connect) : inherited;
    p.clearance_nm = std::max(clearance, nm(pad.effective_clearance_um(fp).value_or(0)));
    p.thermal_gap_nm = nm(pad.thermal_gap_um.value_or(0));
    p.spoke_width_nm = nm(pad.thermal_bridge_width_um.value_or(0));
    p.width_nm = nm(pad.size_um.x);
    p.height_nm = nm(pad.size_um.y);
    const auto center = pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg);
    p.at = native(center);
    if (pad.pad_shape == "circle") p.shape = Shape::Circle;
    if (pad.pad_shape == "oval") p.shape = Shape::Oval;
    if (pad.pad_shape == "roundrect") p.shape = Shape::RoundRect;
    const auto small = std::min(p.width_nm, p.height_nm);
    if (p.shape == Shape::RoundRect)
        p.radius_nm = std::min<Nm>(small / 2, std::llround(pad.roundrect_rratio.value_or(0) * small));
    if (p.shape == Shape::Oval || p.shape == Shape::Circle) p.radius_nm = small / 2;
    const double dx = pad.size_um.x / 2 - p.radius_nm / 1000.0;
    const double dy = pad.size_um.y / 2 - p.radius_nm / 1000.0;
    for (auto v : {Vec2{-dx, -dy}, Vec2{dx, -dy}, Vec2{dx, dy}, Vec2{-dx, dy}})
        p.core.push_back(native(center + rotate(v, -pad.rotation_deg)));
    // Use the convex envelope of custom copper for the trial clearance.
    if (pad.pad_shape == "custom") {
        bool complete = false;
        const auto parts = extract_pad_copper_shapes(pad, node, complete);
        if (!complete) throw std::invalid_argument("Incomplete custom pad " + fp.reference);
        for (const auto& part : parts) {
            if (part.kind == kr::Shape::Kind::Polygon) {
                for (auto v : part.pts) p.core.push_back(native(v));
            } else {
                for (auto v : expand({native(part.a), native(part.kind == kr::Shape::Kind::Circle ? part.a : part.b)},
                                     nm(part.r)))
                    p.core.push_back(v);
            }
        }
        p.core = hull(std::move(p.core));
    }
    const auto* angle = node ? node->find("thermal_bridge_angle") : nullptr;
    p.own_angle = angle != nullptr;
    const double offset = angle ? angle->number_at(1) : p.shape == Shape::Circle ? 45 : 0;
    p.diagonal = std::llround((pad.rotation_deg + offset) / 45) % 2 != 0;
    return p;
}
} // namespace

Board trial_board(const KiCadPcb& pcb, const KiCadDesignRules& rules, int min_spokes) {
    Board b;
    const auto layout = extract_placement_board(pcb);
    if (!layout.has_outline()) throw std::invalid_argument("The board has no closed Edge.Cuts outline.");
    b.edge = ring(layout.outlines.front());
    for (std::size_t i = 1; i < layout.outlines.size(); ++i) b.other_edges.push_back(ring(layout.outlines[i]));
    b.edge_clearance_nm = nm(rules.board_rules.min_copper_edge_clearance_um.value_or(500));
    const auto hole = nm(rules.board_rules.min_hole_clearance_um.value_or(250));
    b.hole_clearance_nm = hole;
    b.layers = pcb.copper_layer_names();
    const auto floor = nm(rules.board_rules.min_clearance_um.value_or(0));
    auto clearance = [&](const std::string& net) {
        for (const auto& name : rules.net_classes_for_net(net))
            if (const auto* c = rules.find_net_class(name); c && c->clearance_um)
                return std::max(floor, nm(*c->clearance_um));
        return floor;
    };
    for (const auto& cut : layout.cutouts) {
        Ring outline = cut.kind == kr::Shape::Kind::Circle ? expand({native(cut.a)}, nm(cut.r)) : ring(cut.pts);
        b.keepouts.push_back({"*", std::move(outline), b.edge_clearance_nm});
    }
    for (const auto& area : layout.keepouts) {
        if (!area.forbid_copperpour) continue;
        Masks masks{{Outline, ring(area.outline_um)}};
        for (const auto& cut : area.cutouts_um) masks.push_back({Block, ring(cut)});
        for (const auto& tile : slice(masks, [](auto& d) { return d[Outline] && !d[Block]; }))
            for (const auto& layer : area.layers) b.keepouts.push_back({layer, tile});
    }
    std::set<std::string> layers;
    for (std::size_t i = 0; i < pcb.zones.size(); ++i) {
        const auto& src = pcb.zones[i];
        if (src.is_keepout) continue;
        for (const auto& layer : src.layers) {
            if (!layer.ends_with(".Cu")) continue;
            layers.insert(layer);
            Zone z;
            z.source = i;
            z.min_spokes = min_spokes;
            z.id = (src.uuid.empty() ? std::to_string(i) : src.uuid) + "/" + layer;
            z.net = src.net_name;
            z.layer = layer;
            z.outline = ring(src.outline_um);
            for (const auto& cut : src.cutouts_um) z.cutouts.push_back(ring(cut));
            z.priority = src.priority;
            z.clearance_nm = std::max(floor, nm(src.clearance_um));
            z.min_thickness_nm = nm(src.min_thickness_um);
            z.thermal_gap_nm = nm(src.thermal_gap_um);
            z.spoke_width_nm = nm(src.thermal_bridge_width_um);
            if (src.connect_pads_mode == "yes") z.connection = Connection::Solid;
            if (src.connect_pads_mode == "no") z.connection = Connection::Isolated;
            if (src.connect_pads_mode == "thru_hole_only") z.connection = Connection::ThroughHoleOnly;
            if (src.island_removal_mode == 1) z.islands = IslandPolicy::KeepAll;
            if (src.island_removal_mode == 2) {
                z.islands = IslandPolicy::RemoveBelowArea;
                const auto* fill = pcb.root.items.at(src.top_level_index).find("fill");
                const auto* area = fill ? fill->find("island_area_min") : nullptr;
                const double mm2 = area ? area->number_at(1) : 10;
                if (!(mm2 >= 0 && mm2 <= 9000000)) throw std::invalid_argument("Invalid island area.");
                z.min_area_nm2 = std::llround(mm2 * 1e12);
            }
            b.zones.push_back(std::move(z));
        }
    }
    for (const auto& fp : pcb.footprints) {
        const auto& parent = pcb.root.items.at(fp.top_level_index);
        const auto* setting = parent.find("zone_connect");
        const auto inherited = setting ? mode(static_cast<int>(setting->number_at(1))) : Connection::Inherit;
        const auto nodes = parent.find_all("pad");
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& src = fp.pads[i];
            if (const auto drill = src.hole_shape_world()) {
                const auto net = src.pad_type == "np_thru_hole" ? "" : src.net_name;
                b.strokes.push_back({net, "*", native(drill->a), native(drill->b), nm(2 * drill->r), hole, true});
            }
            if (src.pad_type == "np_thru_hole") continue;
            auto p = read_pad(src, fp, i < nodes.size() ? nodes[i] : nullptr, inherited, clearance(src.net_name));
            for (const auto& layer : src.copper_layers) {
                if (!layers.contains(layer)) continue;
                p.id = (src.uuid.empty() ? std::to_string(fp.top_level_index) + "." + std::to_string(i) : src.uuid)
                       + "/" + layer;
                p.layer = layer;
                b.pads.push_back(p);
            }
        }
    }
    auto segment = [&](const KiCadSegment& s) {
        if (layers.contains(s.layer))
            add_trial_track(b, s, clearance(s.net_name));
    };
    for (const auto& s : pcb.segments) segment(s);
    for (const auto& a : pcb.arcs)
        for (const auto& s : a.chords(true)) segment(s);
    for (const auto& v : pcb.vias) add_via(b, v, clearance(v.net_name), hole);
    return b;
}

void add_trial_track(Board& trial, const KiCadSegment& s, Nm clearance) {
    trial.strokes.push_back({s.net_name, s.layer, native(s.start_um), native(s.end_um), nm(s.width_um), clearance});
}

void apply_fills(KiCadPcb& pcb, const Board& trial, const std::vector<Fill>& fills) {
    if (fills.size() != trial.zones.size()) throw std::invalid_argument("Incomplete zone refill.");
    for (std::size_t i = 0; i < fills.size(); ++i) {
        const auto& z = trial.zones[i];
        const auto& target = pcb.zones.at(z.source);
        if (z.id != fills[i].zone || z.net != target.net_name || !target.on_layer(z.layer))
            throw std::invalid_argument("The trial zone changed.");
    }
    for (auto& z : pcb.zones) z.filled_polygons.clear();
    for (std::size_t i = 0; i < fills.size(); ++i) {
        const auto& z = trial.zones[i];
        auto& target = pcb.zones.at(z.source);
        for (const auto& island : fills[i].islands) {
            for (const auto& tile : island.tiles) {
                KiCadFilledPolygon poly;
                poly.layer = z.layer;
                poly.net_name = z.net;
                poly.zone_uuid = target.uuid;
                poly.is_island = !island.anchored;
                for (auto v : tile) {
                    poly.pts_um.push_back({v.x / 1000.0, v.y / 1000.0});
                    poly.bbox_um.add(poly.pts_um.back());
                }
                target.filled_polygons.push_back(std::move(poly));
            }
        }
    }
}

void add_route(Board& trial, const kr::Board& board, const RouteResult& route) {
    if (std::any_of(route.fixed_wire_removed.begin(), route.fixed_wire_removed.end(), [](auto v) { return v; }) ||
        std::any_of(route.fixed_via_removed.begin(), route.fixed_via_removed.end(), [](auto v) { return v; }))
        throw std::invalid_argument("Rebuild the trial board after removal of fixed copper.");
    auto flip = [](Vec2 p) { return Vec2{p.x, -p.y}; };
    for (std::size_t n = 0; n < route.nets.size(); ++n) {
        const auto& rail = board.nets.at(n);
        const auto& r = route.nets[n];
        auto track = [&](int layer, Vec2 a, Vec2 b, double width) {
            trial.strokes.push_back({rail.name, trial.layers.at(layer), native(a), native(b), nm(width),
                                     nm(rail.clearance)});
        };
        for (const auto& w : r.wires)
            for (std::size_t i = 1; i < w.pts.size(); ++i)
                track(w.layer, flip(w.pts[i - 1]), flip(w.pts[i]), w.width);
        for (const auto& a : r.arcs) {
            KiCadArc arc;
            arc.start_um = flip(a.start);
            arc.mid_um = flip(a.mid);
            arc.end_um = flip(a.end);
            arc.width_um = a.width;
            for (const auto& s : arc.chords(true)) track(a.layer, s.start_um, s.end_um, s.width_um);
        }
        for (const auto& v : r.vias) {
            auto via = make_kicad_via(board, static_cast<int>(n), v.padstack, v.pos);
            for (auto& layer : via.span_layers) layer = trial.layers.at(board.layer_index(layer));
            add_via(trial, via, nm(rail.clearance), trial.hole_clearance_nm);
        }
    }
}

refill::Report repair_tracks(const Board& base, refill::Tracks& tracks,
                             const std::vector<refill::Finding>& findings, refill::Limits limits,
                             const CheckTrial& check) {
    auto evaluate = [&](const refill::Tracks& candidate) {
        Board b = base;
        for (const auto& t : candidate) {
            auto first = std::find(b.layers.begin(), b.layers.end(), t.layer);
            auto last = std::find(b.layers.begin(), b.layers.end(), t.drill ? t.end_layer : t.layer);
            if (first == b.layers.end() || last == b.layers.end())
                throw std::invalid_argument("Unknown repair layer.");
            if (first > last) std::swap(first, last);
            for (auto it = first; it <= last; ++it) {
                b.strokes.push_back({t.net, *it, {t.a.x, t.a.y}, {t.b.x, t.b.y}, t.width});
                if (t.drill)
                    b.strokes.push_back({t.net, *it, {t.a.x, t.a.y}, {t.a.x, t.a.y}, t.drill,
                                         b.hole_clearance_nm, true});
            }
        }
        return refill_zones(b);
    };
    const auto before = evaluate(tracks);
    return refill::repair(tracks, findings, limits, [&](const auto& candidate, int window) -> refill::Check {
        const auto after = evaluate(candidate);
        for (std::size_t i = 0; i < after.size(); ++i) {
            for (std::size_t j = 0; j < after[i].contacts.size(); ++j) {
                const auto& old = before[i].contacts[j];
                const auto& next = after[i].contacts[j];
                if ((old.connected && !next.connected) || (!old.starved_thermal && next.starved_thermal))
                    return {"The repair damaged a zone contact on " + next.pad, {}};
            }
        }
        return check(candidate, window);
    });
}
} // namespace kr::zone
