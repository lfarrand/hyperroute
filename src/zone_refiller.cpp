// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_refiller.hpp"

#include <algorithm>
#include <array>
#include <future>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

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
// For t=i/16 and u=(i+1)/16 their intersection is (1-tu,t+u)/(1+tu).
// Round outwards. Cardinal extents remain exact, including on slotted holes.
Ring expand(const Ring& core, Nm radius) {
    if (!radius) return hull(core);
    Ring points;
    for (Nm i = 0; i < 16; ++i) {
        const Nm product = i * (i + 1), denominator = 256 + product;
        Point delta{(radius * (256 - product) + denominator - 1) / denominator,
                    (radius * 16 * (2 * i + 1) + denominator - 1) / denominator};
        for (int quadrant = 0; quadrant < 4; ++quadrant) {
            for (Point p : core) points.push_back(p + delta);
            delta = {-delta.y, delta.x};
        }
    }
    return hull(std::move(points));
}

Ring land(const Pad& p, Nm clearance) {
    const Nm half = std::min(p.width_nm, p.height_nm) / 2;
    const Nm radius = p.shape == Shape::Rect ? 0 : p.shape == Shape::RoundRect ? p.radius_nm : half;
    Point lo = p.at - Point{p.width_nm / 2 - radius, p.height_nm / 2 - radius};
    Point hi = lo + Point{p.width_nm - 2 * radius, p.height_nm - 2 * radius};
    return expand({lo, {hi.x, lo.y}, hi, {lo.x, hi.y}}, radius + clearance);
}

// Vertical decomposition of a Boolean expression over sets of simple rings.
// Inside a slab the order of the edges is fixed. Use rational midpoint heights
// for ordering and snap only output vertices and intersection x cuts to nm.
enum Group { Edge, Outline, Block, Gap, Bridge, Core, Probe, Count };

struct Mask {
    Group group;
    Ring ring;
};

using Masks = std::vector<Mask>;

struct Line {
    Point a, b;
    std::size_t mask;

    Wide height(Nm twice_x) const {
        return Wide(2 * a.y) * (b.x - a.x) + Wide(twice_x - 2 * a.x) * (b.y - a.y);
    }

    Nm y(Nm x) const { return nearest(height(2 * x), 2 * (b.x - a.x)); }
};

template <class Inside> Tiles slice(const Masks& masks, Inside inside) {
    std::vector<Line> lines;
    std::vector<Nm> cuts;
    for (std::size_t i = 0; i < masks.size(); ++i) {
        const auto& ring = masks[i].ring;
        Point a = ring.back();
        for (Point b : ring) {
            if (a.x != b.x) lines.push_back({std::min(a, b), std::max(a, b), i});
            cuts.push_back(b.x);
            a = b;
        }
    }
    std::sort(lines.begin(), lines.end(),
              [](auto& a, auto& b) { return std::tie(a.a, a.b, a.mask) < std::tie(b.a, b.b, b.mask); });
    for (auto it = lines.begin(); it != lines.end(); ++it) {
        for (auto j = it + 1; j != lines.end() && j->a.x < it->b.x; ++j) {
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
    Tiles result;
    // Do not propagate artificial cuts through the next clipping operation.
    // Adjacent tiles with identical straight upper and lower boundaries are one.
    std::map<std::pair<Nm, Nm>, std::size_t> previous, current;
    using Boundary = std::pair<const Line*, const Line*>;
    std::vector<Boundary> sources;
    auto emit = [&](Ring tile, Boundary source) {
        auto it = previous.find({tile[0].y, tile[3].y});
        const auto right = std::pair{tile[1].y, tile[2].y};
        if (it != previous.end()) {
            auto& last = result[it->second];
            if (sources[it->second] == source || (!cross(last[1] - last[0], tile[1] - tile[0]) &&
                                                  !cross(last[2] - last[3], tile[2] - tile[3]))) {
                if (sources[it->second] != source) sources[it->second] = {};
                last[1] = tile[1];
                last[2] = tile[2];
                current[right] = it->second;
                return;
            }
        }
        sources.push_back(source);
        current[right] = result.size();
        result.push_back(std::move(tile));
    };
    std::vector<const Line*> active;
    std::vector<bool> parity(masks.size());
    std::array<int, Count> depth{};
    auto next = lines.begin();
    for (std::size_t k = 1; k < cuts.size(); ++k) {
        const Nm x = cuts[k - 1], end = cuts[k];
        std::erase_if(active, [x](auto l) { return l->b.x <= x; });
        while (next != lines.end() && next->a.x == x) active.push_back(&*next++);
        auto less = [mid = x + end](auto a, auto b) {
            return a->height(mid) * (b->b.x - b->a.x) < b->height(mid) * (a->b.x - a->a.x);
        };
        std::sort(active.begin(), active.end(),
                  [&](auto a, auto b) { return less(a, b) || (!less(b, a) && a < b); });
        const Line* top = nullptr;
        for (std::size_t i = 0; i < active.size(); ++i) {
            const Line* l = active[i];
            const auto id = l->mask;
            parity[id] = !parity[id];
            depth[masks[id].group] += parity[id] ? 1 : -1;
            if (i + 1 < active.size() && !less(l, active[i + 1])) continue;
            if (inside(depth)) {
                if (!top) top = l;
            } else if (top) {
                Ring tile{{x, top->y(x)},
                          {end, top->y(end)},
                          {end, std::max(top->y(end), l->y(end))},
                          {x, std::max(top->y(x), l->y(x))}};
                if (area2(tile) > 0) emit(std::move(tile), {top, l});
                top = nullptr;
            }
        }
        previous.swap(current);
        current.clear();
    }
    return result;
}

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

Masks boundaries(const Board& b, const Zone& z, Nm shrink) {
    Masks m{{Edge, b.edge}, {Outline, z.outline}};
    border(m, b.edge, b.edge_clearance_nm + shrink);
    border(m, z.outline, shrink);
    auto subtract = [&](const Ring& ring, Nm radius) {
        m.push_back({Block, ring});
        border(m, ring, radius);
    };
    for (const Ring& hole : z.cutouts) subtract(hole, shrink);
    for (const Cutout& cut : b.keepouts)
        if (same_layer(cut.layer, z)) subtract(cut.outline, shrink);
    for (const Zone& other : b.zones) {
        if (other.layer != z.layer || other.priority < z.priority ||
            (other.priority == z.priority && other.id >= z.id))
            continue;
        const Nm clearance = same_net(other.net, z) ? 0 : std::max(other.clearance_nm, z.clearance_nm);
        Masks higher{{Outline, other.outline}};
        for (const auto& hole : other.cutouts) higher.push_back({Block, hole});
        for (auto& tile : slice(higher, [](auto& d) { return d[Outline] && !d[Block]; }))
            m.push_back({Block, expand(tile, clearance + shrink)});
    }
    for (const Stroke& s : b.strokes) {
        if (!same_layer(s.layer, z) || (same_net(s.net, z) && !s.drill)) continue;
        Nm clearance = same_net(s.net, z) ? 0 : std::max(z.clearance_nm, s.clearance_nm);
        m.push_back({Block, expand({s.a, s.b}, (s.diameter_nm + 1) / 2 + clearance + shrink)});
    }
    for (const Pad& p : b.pads) {
        if (!same_layer(p.layer, z)) continue;
        if (!same_net(p.net, z) || p.connection == Connection::Isolated)
            m.push_back({Block, land(p, std::max(z.clearance_nm, p.clearance_nm) + shrink)});
        else if (p.connection == Connection::Thermal)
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
    return std::any_of(copper.begin(), copper.end(), [&](const auto& t) { return overlaps(t, land); });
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
    for (auto& cut : b.keepouts) twice(cut.outline);
    for (auto& s : b.strokes) {
        s.a = s.a + s.a;
        s.b = s.b + s.b;
        s.diameter_nm *= 2;
        s.clearance_nm *= 2;
    }
    for (auto& p : b.pads) {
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

Tiles opened(const Board& b, const Zone& z, const Masks& raw) {
    const Nm r = z.min_thickness_nm - 1;
    auto bulk = [](const auto& d) { return available(d) && !d[Gap]; };
    if (r <= 0) return slice(raw, bulk);
    Masks m = raw;
    for (const auto& tile : slice(eroded(b, z), bulk)) {
        auto grown = expand(tile, r);
        for (auto& p : grown) p = {nearest(p.x, 2), nearest(p.y, 2)};
        m.push_back({Core, std::move(grown)});
    }
    return slice(m, [&](auto& d) { return bulk(d) && d[Core]; });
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

Tiles lanes(const Masks& raw, const Tiles& copper, const Pad& p, const Zone& z) {
    const Nm width = p.spoke_width_nm ? p.spoke_width_nm : z.spoke_width_nm;
    if (width < z.min_thickness_nm) return {};
    const auto inner = land(p, 0), outer = land(p, gap(p, z));
    const Nm half = p.diagonal ? nearest(Wide(width) * 353553391, 1000000000) : (width + 1) / 2;
    const Point d{1, p.diagonal ? 1 : 0};
    const std::array<Point, 4> axes{d, Point{-d.x, -d.y}, Point{-d.y, d.x}, Point{d.y, -d.x}};
    Tiles result;
    for (int i = 0; i < p.spokes; ++i) {
        const Point dir = axes[i], normal{-dir.y * half, dir.x * half};
        const auto at = [&](Nm t) { return p.at + Point{t * dir.x, t * dir.y}; };
        const Nm start = exit_distance(inner, p.at, dir), end = exit_distance(outer, p.at, dir);
        const Point tip = at(end + std::max<Nm>(half, 1));
        auto strip = [&](Nm from) {
            return Ring{at(from) - normal, tip - normal, tip + normal, at(from) + normal};
        };
        Ring lane = strip(std::max<Nm>(0, start - half));
        if (!touches(copper, lane)) continue;
        // The full bridge outside the land must fit. The inner overlap
        // may be clipped by the board edge or by a plated drill.
        Masks check = raw;
        check.push_back({Probe, strip(start)});
        if (!slice(check, [](auto& depth) {
                 return depth[Probe] && (!available(depth) || depth[Gap] > 1);
             }).empty())
            continue;
        result.push_back(std::move(lane));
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

Fill refill(const Board& b, const Zone& z) {
    const Masks raw = boundaries(b, z, 0);
    Tiles copper = opened(b, z, raw);
    Fill result{z.id, {}, {}};
    Masks combined = raw;
    Tiles anchors;
    for (const auto& p : b.pads) {
        if (!same_layer(p.layer, z) || !same_net(p.net, z)) continue;
        Contact c{p.id, false, false, 0, {}};
        anchors.push_back(land(p, 0));
        if (p.connection == Connection::Thermal) {
            c.lanes = lanes(raw, copper, p, z);
            c.resolved_spokes = static_cast<int>(c.lanes.size());
            Masks local{{Outline, z.outline}, {Probe, anchors.back()}};
            for (const auto& hole : z.cutouts) local.push_back({Block, hole});
            c.starved_thermal =
                c.resolved_spokes < z.min_spokes &&
                !slice(local, [](auto& d) { return d[Outline] && d[Probe] && !d[Block]; }).empty();
            if (!c.starved_thermal)
                for (const auto& lane : c.lanes) combined.push_back({Bridge, lane});
        }
        result.contacts.push_back(std::move(c));
    }
    if (combined.size() > raw.size()) {
        for (auto& tile : copper) combined.push_back({Core, std::move(tile)});
        copper = slice(combined, [](auto& d) { return d[Core] || (available(d) && d[Bridge] && d[Gap] <= 1); });
    }
    for (const auto& s : b.strokes)
        if (!s.drill && same_layer(s.layer, z) && same_net(s.net, z))
            anchors.push_back(expand({s.a, s.b}, (s.diameter_nm + 1) / 2));
    for (auto& island : components(std::move(copper))) {
        for (std::size_t i = 0; i < anchors.size(); ++i) {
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
    for (const auto& cut : b.keepouts) ring(cut.outline);
    std::set<std::string> ids;
    for (const auto& z : b.zones) {
        require(!z.id.empty() && ids.insert(z.id).second && !z.layer.empty());
        ring(z.outline);
        for (const auto& hole : z.cutouts) ring(hole);
        size(z.clearance_nm);
        size(z.min_thickness_nm);
        size(z.thermal_gap_nm);
        size(z.spoke_width_nm);
        require(z.spoke_width_nm > 0 && z.min_spokes >= 1 && z.min_spokes <= 4);
    }
    ids.clear();
    for (const auto& p : b.pads) {
        require(!p.id.empty() && ids.insert(p.id).second && !p.layer.empty());
        point(p.at);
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

std::vector<Fill> refill_zones(const Board& board, unsigned threads) {
    validate(board);
    std::vector<Fill> fills(board.zones.size());
    const std::size_t count = std::min<std::size_t>(std::max(1u, threads), fills.size());
    auto run = [&](std::size_t worker) {
        for (std::size_t i = worker; i < fills.size(); i += count) fills[i] = refill(board, board.zones[i]);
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
} // namespace kr::zone
