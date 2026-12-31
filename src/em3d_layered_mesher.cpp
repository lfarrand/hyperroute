// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_layered_mesher.hpp"
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include "kr/input_sha256.hpp"
#include "kr/package_codesign.hpp"
#include <algorithm>
#include <cmath>
#include <future>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr::layered {
namespace {
// Coordinate bounds also bound the cubic determinants below.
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
    static std::pair<Wide, Wide> divmod(Wide a, Wide b) {
        const bool qneg = (a.hi < 0) != (b.hi < 0);
        const bool rneg = a.hi < 0;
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
        Wide q{qlo, static_cast<std::int64_t>(qhi)};
        Wide r{rlo, static_cast<std::int64_t>(rhi)};
        return {qneg ? -q : q, rneg ? -r : r};
    }
    friend Wide operator/(Wide a, Wide b) { return divmod(a, b).first; }
    friend Wide operator%(Wide a, Wide b) { return divmod(a, b).second; }
    friend constexpr bool operator==(Wide a, Wide b) { return a.lo == b.lo && a.hi == b.hi; }
    friend constexpr std::strong_ordering operator<=>(Wide a, Wide b) {
        if (a.hi != b.hi) return a.hi <=> b.hi;
        return a.lo <=> b.lo;
    }
};
#else
using Wide = __int128_t;
#endif
constexpr Nm limit = 100000000000LL;
void check(bool ok, const char *why) {
    if (!ok)
        throw std::invalid_argument(why);
}
void coordinate(Nm v) { check(v >= -limit && v <= limit, "coordinate outside mesh range"); }
void bounds(Box3 b) {
    for (int i = 0; i < 3; ++i) {
        coordinate(b.low[i]);
        coordinate(b.high[i]);
        check(b.low[i] < b.high[i], "empty envelope");
    }
}
Wide cross(XY a, XY b, XY p) { return Wide(b[0] - a[0]) * (p[1] - a[1]) - Wide(b[1] - a[1]) * (p[0] - a[0]); }
struct Edge {
    XY a, b;
    auto operator<=>(const Edge &) const = default;
};
bool opposite(Wide x, Wide y) { return (x < 0 && y > 0) || (x > 0 && y < 0); }
Nm exact(Wide n, Wide d) {
    check(n % d == 0, "off-lattice planar subdivision");
    return Nm(n / d);
}
using Tri = std::array<XY, 3>;
struct Slice {
    Tri t;
    Nm lo, hi;
};
struct Label {
    int material = 0, net = 0, priority = 0;
    bool antipad = false, drill = false;
};
void add_outline(std::vector<Edge> &edges, const Polygon &p) {
    check(p.size() >= 3, "missing outline");
    Wide area = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        XY a = p[i], b = p[(i + 1) % p.size()];
        check(a != b, "zero length edge");
        area += cross({0, 0}, a, b);
        for (std::size_t j = 0; j < p.size(); ++j) {
            auto u = p[j], v = p[(j + 1) % p.size()];
            check(!opposite(cross(a, b, u), cross(a, b, v)) || !opposite(cross(u, v, a), cross(u, v, b)),
                  "self crossing polygon");
            if (j != i && j != (i + 1) % p.size())
                check(cross(a, b, u) != 0 || u < std::min(a, b) || u > std::max(a, b),
                      "self touching polygon");
        }
        edges.push_back({std::min(a, b), std::max(a, b)});
    }
    check(area != 0, "zero area polygon");
}

// Every crossing splits a vertical strip. Zip all stations on both
// sides of each trapezoid, including T junctions from adjacent strips.
std::vector<Tri> planar(const std::vector<Edge> &edges) {
    std::map<Nm, std::set<Nm>> cuts;
    for (auto [a, b] : edges) {
        cuts[a[0]].insert(a[1]);
        cuts[b[0]].insert(b[1]);
        for (auto [u, v] : edges) {
            auto f = cross(u, v, a), g = cross(u, v, b);
            if (opposite(f, g) && opposite(cross(a, b, u), cross(a, b, v)))
                cuts[a[0] + exact(f * (b[0] - a[0]), f - g)].insert(a[1] + exact(f * (b[1] - a[1]), f - g));
        }
    }
    for (auto &[x, ys] : cuts)
        for (auto [a, b] : edges)
            if (a[0] < x && x < b[0])
                ys.insert(a[1] + exact(Wide(b[1] - a[1]) * (x - a[0]), b[0] - a[0]));
    std::vector<Tri> result;
    for (auto it = cuts.begin(); std::next(it) != cuts.end(); ++it) {
        auto &[l, left] = *it;
        auto &[r, right] = *std::next(it);
        std::set<std::pair<Nm, Nm>> lines;
        for (auto [a, b] : edges)
            if (a[0] <= l && b[0] >= r) {
                auto y = [&](Nm x) { return a[1] + exact(Wide(b[1] - a[1]) * (x - a[0]), b[0] - a[0]); };
                lines.emplace(y(l), y(r));
            }
        for (auto line = lines.begin(); std::next(line) != lines.end(); ++line) {
            auto i = left.find(line->first), j = right.find(line->second);
            auto [u, v] = *std::next(line);
            while (*i < u || *j < v) {
                XY a{l, *i}, b{r, *j};
                if (*i < u && (*j == v || *std::next(i) <= *std::next(j)))
                    result.push_back({a, b, XY{l, *++i}});
                else
                    result.push_back({a, b, XY{r, *++j}});
            }
        }
    }
    return result;
}
// Ray crossing at the exact centroid, scaled by three.
bool inside(const Polygon &polygon, const Tri &t) {
    XY p{};
    for (auto q : t)
        for (int k = 0; k < 2; ++k)
            p[k] += q[k];
    bool in = false;
    XY a = polygon.back();
    for (auto b : polygon) {
        if ((3 * a[1] > p[1]) != (3 * b[1] > p[1]) &&
            (cross({3 * a[0], 3 * a[1]}, {3 * b[0], 3 * b[1]}, p) > 0) == (b[1] > a[1]))
            in = !in;
        a = b;
    }
    return in;
}
// Keep all occupied priorities until the final placement has been merged.
// Otherwise a high-priority cut can mask an ambiguous pair below it.
using Layers = std::vector<Label>;
void overlay(Layers &layers, Label src) {
    auto it = std::lower_bound(layers.begin(), layers.end(), src.priority,
                               [](const Label &a, int p) { return a.priority < p; });
    if (it != layers.end() && it->priority == src.priority) {
        check(it->material == src.material && it->net == src.net,
              "conflicting same-priority overlapping materials or nets");
        it->antipad |= src.antipad;
        it->drill |= src.drill;
    } else
        layers.insert(it, src);
}
Layers resolve(const std::vector<Solid> &solids, const Slice &cell) {
    Layers result;
    for (const auto &s : solids)
        if (s.bottom <= cell.lo && cell.hi <= s.top && inside(s.outline, cell.t) &&
            std::none_of(s.cutouts.begin(), s.cutouts.end(), [&](const Polygon &p) { return inside(p, cell.t); }))
            overlay(result, {s.material, s.net, s.priority, s.antipad, s.drill});
    return result;
}
XY rotate(XY p, int turns) {
    for (int k = 0; k < turns; ++k)
        p = {-p[1], p[0]};
    return p;
}

struct Placement {
    XYZ shift{};
    int turns = 0, offset = 0;
    XY world(XY p) const {
        auto [x, y] = rotate(p, turns);
        return {x + shift[0], y + shift[1]};
    }
    Slice local(Slice s) const {
        for (auto &p : s.t)
            p = rotate({p[0] - shift[0], p[1] - shift[1]}, 4 - turns);
        s.lo -= shift[2];
        s.hi -= shift[2];
        return s;
    }
    Placement child(const Instance &i, Box3 parent) const {
        bounds(i.envelope);
        for (auto v : i.translation)
            coordinate(v);
        check(i.quarter_turns >= 0 && i.quarter_turns < 4 && i.net_offset >= 0 &&
                  i.net_offset <= std::numeric_limits<int>::max() - offset, "invalid instance transform");
        for (auto p : {i.envelope.low, i.envelope.high}) {
            auto [x, y] = rotate({p[0], p[1]}, i.quarter_turns);
            XYZ q{x, y, p[2]};
            for (int k = 0; k < 3; ++k) {
                q[k] += i.translation[k];
                check(parent.low[k] <= q[k] && q[k] <= parent.high[k], "instance outside domain");
            }
        }
        auto [x, y] = world({i.translation[0], i.translation[1]});
        return {{x, y, shift[2] + i.translation[2]}, (turns + i.quarter_turns) % 4, offset + i.net_offset};
    }
};
bool contains(Box3 b, const Slice &s) {
    if (s.lo < b.low[2] || s.hi > b.high[2])
        return false;
    for (auto p : s.t)
        for (int k = 0; k < 2; ++k)
            if (p[k] < b.low[k] || p[k] > b.high[k])
                return false;
    return true;
}
// Cache the labelled local prisms before the board adds interface cuts.
// Each world triangle lies in one material region. Its centroid can lie
// on an auxiliary diagonal. The two prisms then have the same labels.
struct Submesh {
    std::map<Nm, std::map<Nm, std::vector<std::pair<Tri, Layers>>>> slabs;

    Submesh(const std::vector<Edge> &edges, const std::set<Nm> &z, const std::vector<Solid> &parts) {
        auto triangles = planar(edges);
        check(triangles.size() <= 2000000 / (z.size() - 1), "mesh budget exceeded");
        for (auto it = z.begin(); std::next(it) != z.end(); ++it)
            for (auto t : triangles)
                slabs[*it][t[0][0]].emplace_back(t, resolve(parts, {t, *it, *std::next(it)}));
    }

    const Layers &lookup(const Slice &s) const {
        XY sum{};
        for (auto p : s.t)
            for (int k = 0; k < 2; ++k)
                sum[k] += p[k];
        const auto &strips = std::prev(slabs.upper_bound(s.lo))->second;
        const Nm x = sum[0] / 3 - (sum[0] % 3 < 0);
        for (const auto &[t, labels] : std::prev(strips.upper_bound(x))->second) {
            bool in = true;
            for (int i = 0; i < 3; ++i) {
                auto a = t[i], b = t[(i + 1) % 3];
                in &= cross({3 * a[0], 3 * a[1]}, {3 * b[0], 3 * b[1]}, sum) >= 0;
            }
            if (in)
                return labels;
        }
        throw std::invalid_argument("unmatched instance interface");
    }
};

struct Dsu {
    std::vector<int> p;
    explicit Dsu(int n) : p(n) { std::iota(p.begin(), p.end(), 0); }
    int root(int x) {
        while (p[x] != x) {
            p[x] = p[p[x]];
            x = p[x];
        }
        return x;
    }
};
using Face = std::array<int, 3>;
void audit(Mesh &m, Box3 box, const std::set<int> &nets) {
    std::map<Face, std::pair<int, Face>> faces;
    std::set<std::pair<int, int>> edges;
    std::vector<int> contact(m.nodes.size());
    Dsu sets(int(m.elements.size()));
    Wide volume6 = 0;
    for (int i = 0; i < int(m.elements.size()); ++i) {
        auto &e = m.elements[i];
        auto n = e.nodes;
        auto offset = [&](int j) {
            auto p = m.nodes[n[j]];
            for (int k = 0; k < 3; ++k)
                p[k] -= m.nodes[n[0]][k];
            return p;
        };
        auto a = offset(1), b = offset(2), c = offset(3);
        Wide det = 0;
        for (int k = 0; k < 3; ++k) {
            int u = (k + 1) % 3, v = (k + 2) % 3;
            det += a[k] * (Wide(b[u]) * c[v] - Wide(b[v]) * c[u]);
        }
        check(det > 0, "non-positive tetrahedral Jacobian");
        volume6 += det;
        for (int k = 0; k < 4; ++k) {
            if (e.net) {
                int &other = contact[n[k]];
                check(!other || other == e.net, "conductor short");
                other = e.net;
            }
            for (int j = 0; j < k; ++j)
                edges.insert(std::minmax(n[j], n[k]));
            Face oriented{n[(k + 1) % 4], n[(k + 2) % 4], n[(k + 3) % 4]};
            if (k % 2)
                std::swap(oriented[1], oriented[2]);
            auto key = oriented;
            std::sort(key.begin(), key.end());
            auto [it, added] = faces.try_emplace(key, i, oriented);
            if (!added) {
                auto &j = it->second.first;
                check(j >= 0, "non-manifold face");
                auto winding = [](Face f) {
                    return (f[0] < f[1]) ^ (f[1] < f[2]) ^ (f[2] < f[0]);
                };
                check(winding(oriented) != winding(it->second.second), "folded interface");
                if (m.elements[j].material != e.material)
                    ++m.interfaces;
                if (e.net && e.net == m.elements[j].net)
                    sets.p[sets.root(j)] = sets.root(i);
                j = -1;
            }
        }
    }
    check(volume6 == Wide(6) * (box.high[0] - box.low[0]) * (box.high[1] - box.low[1]) *
                         (box.high[2] - box.low[2]), "incomplete mesh volume");
    for (auto &[f, owner] : faces)
        if (owner.first >= 0) {
            bool outside = false;
            for (int k = 0; k < 3; ++k)
                for (auto p : {box.low, box.high})
                    outside |= std::all_of(f.begin(), f.end(), [&](int n) { return m.nodes[n][k] == p[k]; });
            check(outside, "unstitched interior face");
            m.exterior.push_back(owner.second);
        }
    check(m.nodes.size() + faces.size() == edges.size() + m.elements.size() + 1, "volume Euler check failed");
    std::set<int> connected;
    for (int i = 0; i < int(m.elements.size()); ++i)
        if (sets.root(i) == i && m.elements[i].net)
            check(connected.insert(m.elements[i].net).second, "conductor open");
    check(connected == nets, "missing conductor");
}
} // namespace

Polygon rectangle(Nm x, Nm y, Nm u, Nm v) {
    check(x < u && y < v, "empty rectangle");
    return {{x, y}, {u, y}, {u, v}, {x, v}};
}
// Round sqrt(four_square) / 2 to the nearest nm. Round a tie up.
static Nm rounded_root(Wide four_square, Nm high) {
    Nm low = 0;
    while (low < high) {
        Nm mid = (low + high) / 2;
        if (Wide(2 * mid + 1) * (2 * mid + 1) <= four_square)
            low = mid + 1;
        else
            high = mid;
    }
    return low;
}
Polygon octagon(XY c, Nm r) {
    coordinate(c[0]);
    coordinate(c[1]);
    coordinate(r);
    check(r >= 2, "undersized radius");
    Nm h = rounded_root(Wide(8) * r * r, 2 * r) - r;
    return {{c[0] - r, c[1] - h}, {c[0] - h, c[1] - r}, {c[0] + h, c[1] - r}, {c[0] + r, c[1] - h},
            {c[0] + r, c[1] + h}, {c[0] + h, c[1] + r}, {c[0] - h, c[1] + r}, {c[0] - r, c[1] + h}};
}
Polygon track(XY start, XY end, Nm r) {
    auto points = octagon(start, r);
    for (auto p : octagon(end, r))
        points.push_back(p);
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    Polygon hull;
    for (int side = 0; side < 2; ++side) {
        auto base = hull.size();
        for (auto p : points) {
            while (hull.size() >= base + 2 && cross(hull[hull.size() - 2], hull.back(), p) <= 0)
                hull.pop_back();
            hull.push_back(p);
        }
        hull.pop_back();
        std::reverse(points.begin(), points.end());
    }
    return hull;
}

// Clip each edge on the integer grid. Reject a fractional intersection.
Polygon clip(Polygon poly, XY low, XY high) {
    for (auto q : poly)
        for (auto v : q)
            coordinate(v);
    for (int k = 0; k < 2; ++k)
        for (auto bound : {low[k], high[k]}) {
            if (poly.empty())
                return {};
            coordinate(bound);
            Polygon out;
            auto append = [&](XY q) {
                if (out.empty() || out.back() != q)
                    out.push_back(q);
            };
            auto in = [&](XY q) { return bound == low[k] ? q[k] >= bound : q[k] <= bound; };
            auto a = poly.back();
            for (auto b : poly) {
                if (in(a) != in(b)) {
                    auto q = a;
                    q[k] = bound;
                    q[1-k] += exact(Wide(bound - a[k]) * (b[1-k] - a[1-k]), b[k] - a[k]);
                    append(q);
                }
                if (in(b))
                    append(b);
                a = b;
            }
            if (!out.empty() && out.front() == out.back())
                out.pop_back();
            poly = std::move(out);
        }
    if (poly.size() < 3)
        return {};
    return poly;
}

std::vector<Solid> barrel(XY c, Nm r, Nm t, Nm lo, Nm hi, int metal, int air, int net, int p) {
    coordinate(t);
    coordinate(r);
    check(t > 0 && net > 0 && p < std::numeric_limits<int>::max(), "invalid plating");
    return {{octagon(c, r + t), lo, hi, metal, net, p, false, true},
            {octagon(c, r), lo, hi, air, 0, p + 1, false, true}};
}
std::vector<Solid> ball(XYZ c, Nm r, int count, int metal, int net, int p) {
    coordinate(r);
    coordinate(c[2]);
    check(count >= 2 && count <= 10000 && count <= 2 * r && net > 0, "invalid ball sampling");
    std::vector<Solid> parts;
    auto z = [&](int i) { return Nm(Wide(2 * r) * i / count) - r; };
    for (int i = 0; i < count; ++i) {
        Nm dz = z(i) + z(i + 1);
        parts.push_back({octagon({c[0], c[1]}, rounded_root(Wide(4) * r * r - Wide(dz) * dz, r)), c[2] + z(i),
                         c[2] + z(i + 1), metal, net, p});
    }
    return parts;
}
static std::vector<Solid> sample_wire(const std::vector<XYZ> &loop, Nm r, int metal, int net, int p,
                                      bool swept) {
    coordinate(r);
    check(loop.size() >= 2 && r > 0 && net > 0, "invalid wire");
    std::vector<Solid> parts;
    for (auto q : loop)
        for (auto v : q)
            coordinate(v);
    for (std::size_t i = 1; i < loop.size(); ++i) {
        auto a = loop[i - 1], b = loop[i];
        bool diagonal = a[0] != b[0] && a[1] != b[1];
        check(a != b && (swept || !diagonal), "invalid loop segment");
        Nm span = std::abs(b[2] - a[2]);
        if (diagonal)
            span = std::max({span, std::abs(b[0] - a[0]), std::abs(b[1] - a[1])});
        Nm n = 1 + span / r;
        check(n <= 10000, "wire sampling limit");
        auto at = [&](int k, Nm j) { return a[k] + Nm(Wide(b[k] - a[k]) * j / n); };
        for (Nm j = 0; j < n; ++j) {
            auto range = [&](int k) {
                auto u = at(k, j), v = at(k, j + 1);
                return std::pair{std::min(u, v) - r, std::max(u, v) + r};
            };
            auto [x, u] = range(0);
            auto [y, v] = range(1);
            auto [z, w] = range(2);
            parts.push_back({rectangle(x, y, u, v), z, w, metal, net, p});
        }
    }
    return parts;
}

std::vector<Solid> bondwire(const std::vector<XYZ> &loop, Nm r, int metal, int net, int p) {
    return sample_wire(loop, r, metal, net, p, false);
}
std::vector<Solid> package_wire(const package::Wire &wire, XYZ origin, Nm r, int metal, int net, int p) {
    std::vector<XYZ> loop;
    for (auto v : origin)
        coordinate(v);
    for (auto pt : wire.profile) {
        auto nm = [](double mm) {
            check(std::abs(mm) <= limit / 1e6, "invalid wire coordinate");
            return std::llround(mm * 1e6);
        };
        loop.push_back({origin[0] + nm(pt.x), origin[1] + nm(pt.y), origin[2] - nm(pt.z)});
    }
    return sample_wire(loop, r, metal, net, p, true);
}

Mesh assemble(const Assembly &a, unsigned workers) {
    check(a.background > 0 && workers > 0 && workers <= 64, "invalid assembly options");
    bounds(a.bounds);
    Mesh m;
    std::vector<Edge> edges;
    std::set<Nm> z;
    std::set<int> nets;
    std::map<std::string, Submesh> cache;
    struct Binding {
        Box3 box;
        Placement placement;
        const Submesh &mesh;
    };
    std::vector<Binding> bindings;
    std::vector<std::pair<const Solid *, Placement>> holes;
    auto prepare = [&](Box3 box, Placement place, const std::vector<Solid> &parts, bool component) {
        std::set<Nm> cuts{box.low[2], box.high[2]};
        std::vector<Edge> local;
        add_outline(local, rectangle(box.low[0], box.low[1], box.high[0], box.high[1]));
        std::ostringstream key;
        key.imbue(std::locale::classic());
        for (auto corner : {box.low, box.high})
            for (auto v : corner)
                key << v << ' ';
        auto polygon = [&](const Polygon &poly) {
            key << 'P';
            for (auto q : poly) {
                for (int k = 0; k < 2; ++k)
                    check(q[k] >= box.low[k] && q[k] <= box.high[k], "solid outside envelope");
                key << ',' << q[0] << ' ' << q[1];
            }
            add_outline(local, poly);
        };
        for (const auto &s : parts) {
            check(s.material > 0 && s.net >= 0 && s.net <= std::numeric_limits<int>::max() - place.offset &&
                      (!s.antipad || (!s.net && !s.drill && s.cutouts.empty())) &&
                      s.bottom >= box.low[2] && s.bottom < s.top && s.top <= box.high[2], "invalid solid");
            key << 'S' << s.bottom << ' ' << s.top << ' ' << s.material << ' ' << s.net << ' ' << s.priority
                << ' ' << s.antipad << ' ' << s.drill;
            polygon(s.outline);
            for (const auto &hole : s.cutouts)
                polygon(hole);
            cuts.insert(s.bottom);
            cuts.insert(s.top);
            if (s.net)
                nets.insert(s.net + place.offset);
            if (s.antipad)
                holes.emplace_back(&s, place);
        }
        for (auto h : cuts)
            z.insert(h + place.shift[2]);
        for (auto e : local) {
            auto u = place.world(e.a), v = place.world(e.b);
            edges.push_back({std::min(u, v), std::max(u, v)});
        }
        if (component) {
            m.instance_keys.push_back(input_sha256(key.str()));
            auto [it, miss] = cache.try_emplace(m.instance_keys.back(), local, cuts, parts);
            m.hits += !miss;
            bindings.push_back({box, place, it->second});
        }
    };
    prepare(a.bounds, {}, a.solids, false);
    auto visit = [&](auto &self, const Instance &i, Box3 parent, Placement base) -> void {
        auto place = base.child(i, parent);
        prepare(i.envelope, place, i.solids, true);
        for (const auto &child : i.children)
            self(self, child, i.envelope, place);
    };
    for (const auto &i : a.instances)
        visit(visit, i, a.bounds, {});
    for (auto [lo, hi] : a.sheets) {
        int flat = 0;
        for (int k = 0; k < 3; ++k) {
            check(a.bounds.low[k] < lo[k] && lo[k] <= hi[k] && hi[k] < a.bounds.high[k],
                  "sheet outside domain");
            flat += lo[k] == hi[k];
        }
        check(flat == 1, "invalid port sheet");
        z.insert(lo[2]);
        z.insert(hi[2]);
        if (lo[2] == hi[2])
            add_outline(edges, rectangle(lo[0], lo[1], hi[0], hi[1]));
        else
            edges.push_back({{lo[0], lo[1]}, {hi[0], hi[1]}});
    }
    std::vector<int> axes;
    for (auto &patch : a.patches) {
        auto [lo, hi] = patch.box;
        int axis = -1;
        check(patch.attribute > 1, "reserved boundary attribute");
        for (int k = 0; k < 3; ++k) {
            check(lo[k] >= a.bounds.low[k] && hi[k] <= a.bounds.high[k] && lo[k] <= hi[k],
                  "patch outside domain");
            if (lo[k] == hi[k]) {
                check(axis == -1 && (lo[k] == a.bounds.low[k] || lo[k] == a.bounds.high[k]),
                      "invalid patch plane");
                axis = k;
            }
        }
        check(axis != -1, "patch must be planar");
        axes.push_back(axis);
        z.insert(lo[2]);
        z.insert(hi[2]);
        if (axis == 2)
            add_outline(edges, rectangle(lo[0], lo[1], hi[0], hi[1]));
        else
            edges.push_back({{lo[0], lo[1]}, {hi[0], hi[1]}});
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    auto triangles = planar(edges);
    check(triangles.size() <= 2000000 / (z.size() - 1), "mesh budget exceeded");
    std::vector<Slice> cells;
    for (auto it = z.begin(); std::next(it) != z.end(); ++it)
        for (auto t : triangles)
            cells.push_back({t, *it, *std::next(it)});
    std::vector<Layers> layers(cells.size());
    std::vector<std::future<void>> jobs;
    for (unsigned w = 0; w < workers; ++w)
        jobs.push_back(std::async(std::launch::async, [&, w] {
            for (auto j = w; j < cells.size(); j += workers)
                layers[j] = resolve(a.solids, cells[j]);
        }));
    for (auto &job : jobs)
        job.get();

    for (const auto &[box, place, mesh] : bindings)
        for (std::size_t j = 0; j < cells.size(); ++j) {
            auto c = place.local(cells[j]);
            if (!contains(box, c))
                continue;
            for (auto label : mesh.lookup(c)) {
                if (label.net)
                    label.net += place.offset;
                overlay(layers[j], label);
            }
        }
    std::vector<Label> labels;
    labels.reserve(cells.size());
    for (const auto &stack : layers) {
        auto top = stack.empty() ? Label{} : stack.back();
        for (auto label : stack)
            if (label.antipad)
                check(top.drill || (top.antipad && top.material == label.material), "dropped antipad");
        labels.push_back(top);
    }
    // A drill must leave some clearance on every ply.
    for (const auto &[hole, place] : holes) {
        std::set<Nm> seen;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (!labels[i].antipad || labels[i].material != hole->material)
                continue;
            auto c = place.local(cells[i]);
            if (hole->bottom <= c.lo && c.hi <= hole->top && inside(hole->outline, c.t))
                seen.insert(cells[i].lo);
        }
        for (auto it = z.find(hole->bottom + place.shift[2]); *it < hole->top + place.shift[2]; ++it)
            check(seen.contains(*it), "dropped antipad");
        ++m.antipads;
    }
    std::map<XYZ, int> index;
    auto node = [&](XY p, Nm h) {
        XYZ v{p[0], p[1], h};
        auto [it, added] = index.emplace(v, int(index.size()));
        if (added)
            m.nodes.push_back(v);
        return it->second;
    };
    for (std::size_t j = 0; j < cells.size(); ++j) {
        auto [t, lo, hi] = cells[j];
        // All side diagonals run from the lesser XY at bottom to greater at top.
        std::sort(t.begin(), t.end());
        int u[3], v[3];
        for (int k = 0; k < 3; ++k) {
            u[k] = node(t[k], lo);
            v[k] = node(t[k], hi);
        }
        auto emit = [&](std::array<int, 4> n) {
            if (cross(t[0], t[1], t[2]) < 0)
                std::swap(n[0], n[1]);
            m.elements.push_back({n, labels[j].material ? labels[j].material : a.background, labels[j].net});
        };
        emit({u[0], u[1], u[2], v[2]});
        emit({u[0], u[1], v[2], v[1]});
        emit({u[0], v[0], v[1], v[2]});
    }
    audit(m, a.bounds, nets);
    m.boundary_attributes.assign(m.exterior.size(), 1);
    for (std::size_t i = 0; i < axes.size(); ++i) {
        auto [lo, hi] = a.patches[i].box;
        int u = (axes[i] + 1) % 3, v = (axes[i] + 2) % 3;
        Wide area = 0;
        for (std::size_t j = 0; j < m.exterior.size(); ++j) {
            auto f = m.exterior[j];
            if (!std::all_of(f.begin(), f.end(), [&](int id) {
                    for (int k = 0; k < 3; ++k)
                        if (m.nodes[id][k] < lo[k] || m.nodes[id][k] > hi[k])
                            return false;
                    return true;
                }))
                continue;
            check(m.boundary_attributes[j] == 1, "overlapping boundary patches");
            m.boundary_attributes[j] = a.patches[i].attribute;
            auto xy = [&](int n) { return XY{m.nodes[n][u], m.nodes[n][v]}; };
            area += cross(xy(f[0]), xy(f[1]), xy(f[2]));
        }
        Wide expected = Wide(2) * (hi[u] - lo[u]) * (hi[v] - lo[v]);
        check(area == (lo[axes[i]] == a.bounds.low[axes[i]] ? -expected : expected),
              "incomplete port interface");
    }
    return m;
}
std::string Mesh::msh() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    // Gmsh legacy ASCII format, two tags per element.
    out << "$MeshFormat\n"
        << 2.2 << " 0 8\n$EndMeshFormat\n$Nodes\n"
        << nodes.size() << '\n'
        << std::setprecision(17);
    int i = 0;
    for (auto q : nodes)
        out << ++i << ' ' << q[0] * 1e-6 << ' ' << q[1] * 1e-6 << ' ' << q[2] * 1e-6 << '\n';
    out << "$EndNodes\n$Elements\n" << elements.size() + exterior.size() << '\n';
    i = 0;
    auto emit = [&](int type, int tag, auto ids) {
        out << ++i << ' ' << type << " 2 " << tag << ' ' << tag;
        for (int n : ids)
            out << ' ' << n + 1;
        out << '\n';
    };
    for (std::size_t j = 0; j < exterior.size(); ++j)
        emit(2, boundary_attributes.at(j), exterior[j]);
    for (auto &e : elements)
        emit(4, e.material, e.nodes);
    out << "$EndElements\n";
    return out.str();
}
std::string Mesh::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"schema\":\"kr.em3d.mesh\",\"schema_version\":1,\"units\":\"nm\",\"y_axis\":\"down\",\"nodes\":"
           "[";
    bool first = true;
    for (auto q : nodes) {
        out << (first ? "[" : ",[") << q[0] << ',' << q[1] << ',' << q[2] << ']';
        first = false;
    }
    out << "],\"tetrahedra\":[";
    first = true;
    for (auto &e : elements) {
        out << (first ? "[" : ",[");
        for (auto n : e.nodes)
            out << n << ',';
        out << e.material << ',' << e.net << ']';
        first = false;
    }
    out << "],\"boundary\":[";
    for (std::size_t j = 0; j < exterior.size(); ++j) {
        auto f = exterior[j];
        out << (j ? ",[" : "[") << f[0] << ',' << f[1] << ',' << f[2] << ',' << boundary_attributes.at(j)
            << ']';
    }
    out << "],\"interfaces\":" << interfaces << ",\"antipads\":" << antipads << '}';
    return out.str();
}
} // namespace kr::layered
