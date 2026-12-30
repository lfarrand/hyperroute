// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hip_exact_raster.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace kr::hip_raster {
namespace {
using namespace detail;
using I64 = std::int64_t;
constexpr I64 limit = I64{1} << 30;
constexpr int max_cells = std::numeric_limits<int>::max();

I64 relative(I64 x, I64 origin) {
    // Unsigned subtraction preserves the magnitude even across the signed limits.
    const auto a = static_cast<std::uint64_t>(x), b = static_cast<std::uint64_t>(origin);
    if ((x < origin ? b - a : a - b) >= limit)
        throw std::invalid_argument("point outside exact raster range");
    return x - origin;
}

Ring append(Packed& p, const Path& path, Point first) {
    if (path.size() > max_cells - p.points.size())
        throw std::invalid_argument("too many raster vertices");
    const Ring ring{static_cast<int>(p.points.size()), static_cast<int>(path.size())};
    for (auto v : path) p.points.push_back({relative(v.x, first.x), relative(v.y, first.y)});
    return ring;
}

void add(Packed& p, const Stamp& s, Point first, bool zone) {
    const bool polygon = s.path.size() >= 3;
    if (s.path.empty() || s.radius < 0 || s.clearance < 0 || s.radius >= limit ||
        s.clearance >= limit - s.radius || (polygon && s.radius != 0) ||
        (s.test == Test::Ring && (!polygon || s.clearance)) ||
        (s.test != Test::Ring && !s.holes.empty()) ||
        (s.test != Test::Ring && s.test != Test::Closed && s.test != Test::Clearance))
        throw std::invalid_argument("invalid raster stamp");
    const auto outer = append(p, s.path, first);
    if (s.holes.size() > max_cells - p.holes.size() || p.shapes.size() >= max_cells)
        throw std::invalid_argument("too many raster shapes");
    const Ring holes{static_cast<int>(p.holes.size()), static_cast<int>(s.holes.size())};
    for (const auto& hole : s.holes) {
        if (hole.size() < 3) throw std::invalid_argument("invalid cutout");
        p.holes.push_back(append(p, hole, first));
    }
    if (s.test == Test::Clearance && !s.clearance) return;
    const I64 r = s.radius + s.clearance;
    Point lo{limit, limit}, hi{-limit, -limit};
    for (int i = 0; i < outer.count; ++i) {
        const auto v = p.points[outer.start + i];
        lo = {std::min(lo.x, v.x - r), std::min(lo.y, v.y - r)};
        hi = {std::max(hi.x, v.x + r), std::max(hi.y, v.y + r)};
    }
    p.shapes.push_back({outer, holes, lo, hi, r, s.test, zone});
}

bool contains(const Packed& p, Ring ring, Point q, Test test, I64 radius) {
    Point a = p.points[ring.start + ring.count - 1];
    bool inside = false;
    for (int i = 0; i < ring.count; ++i) {
        const Point b = p.points[ring.start + i];
        if (test != Test::Ring) {
            const auto d = exact::contact(a, b, q, radius);
            if (d == exact::Contact::Inside || (test == Test::Closed && d == exact::Contact::Tangent))
                return true;
        }
        if (ring.count <= 2) break;
        if ((a.y > q.y) != (b.y > q.y) && exact::orientation(a, b, q) == (b.y > a.y ? 1 : -1))
            inside = !inside;
        a = b;
    }
    return inside;
}

void stamp(const Packed& p, const Shape& s, std::uint8_t* mask) {
    const auto& g = p.grid;
    const auto begin = [&](I64 v) { return std::max<I64>(0, (v + g.pitch - 1) / g.pitch); };
    for (I64 y = begin(s.lo.y); y < g.ny && y * g.pitch <= s.hi.y; ++y) {
        for (I64 x = begin(s.lo.x); x < g.nx && x * g.pitch <= s.hi.x; ++x) {
            const Point q{x * g.pitch, y * g.pitch};
            if (mask[y * g.nx + x] || !contains(p, s.outer, q, s.test, s.radius)) continue;
            bool cut = false;
            for (int h = 0; h < s.holes.count && !cut; ++h)
                cut = contains(p, p.holes[s.holes.start + h], q, Test::Ring, 0);
            if (!cut) mask[y * g.nx + x] = 1;
        }
    }
}

void flood(Grid g, const std::vector<bool>& sites, int* labels) {
    int id = 0;
    std::vector<int> queue;
    for (int i = 0; i < g.plane; ++i) {
        if (!sites[i] || labels[i]) continue;
        labels[i] = ++id;
        queue.assign(1, i);
        for (std::size_t j = 0; j < queue.size(); ++j) {
            const int x = queue[j] % g.nx, y = queue[j] / g.nx;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx && dy && g.connectivity == Connectivity::Four) continue;
                    if (x + dx < 0 || x + dx >= g.nx || y + dy < 0 || y + dy >= g.ny) continue;
                    const int k = (y + dy) * g.nx + (x + dx);
                    if (sites[k] && !labels[k]) {
                        labels[k] = id;
                        queue.push_back(k);
                    }
                }
            }
        }
    }
}

I64 square(I64 x) { return x * x; }

// Independent of the device envelope. For sorted columns the minimising
// column is monotone in x. Split at the midpoint and narrow each search.
void row(const std::vector<I64>& vertical, std::uint64_t* out, int left, int right, int lo, int hi) {
    if (left > right) return;
    const int mid = left + (right - left) / 2;
    int best = lo;
    I64 value = INT64_MAX;
    for (int i = lo; i <= hi; ++i) {
        if (vertical[i] == INT64_MAX) continue;
        const I64 cost = vertical[i] + square(mid - i);
        if (cost < value) {
            best = i;
            value = cost;
        }
    }
    out[mid] = value == INT64_MAX ? UINT64_MAX : static_cast<std::uint64_t>(value);
    row(vertical, out, left, mid - 1, lo, best);
    row(vertical, out, mid + 1, right, best, hi);
}

void distances(Grid g, const std::vector<bool>& sites, std::uint64_t* out) {
    std::vector<I64> vertical(g.nx);
    for (int x = 0; x < g.nx; ++x) {
        int last = -1;
        for (int y = 0; y < g.ny; ++y) {
            const int i = y * g.nx + x;
            if (sites[i]) last = y;
            out[i] = last < 0 ? UINT64_MAX : static_cast<std::uint64_t>(square(y - last));
        }
    }
    std::vector<int> next(g.nx, -1);
    for (int y = g.ny - 1; y >= 0; --y) {
        auto* line = out + y * g.nx;
        for (int x = 0; x < g.nx; ++x) {
            if (sites[y * g.nx + x]) next[x] = y;
            vertical[x] = next[x] < 0 ? INT64_MAX : square(next[x] - y);
            if (line[x] < static_cast<std::uint64_t>(vertical[x])) vertical[x] = static_cast<I64>(line[x]);
        }
        row(vertical, line, 0, g.nx - 1, 0, g.nx - 1);
    }
}
}  // namespace

detail::Packed detail::pack(const Board& b) {
    // The total bound also keeps dx² + dy² below INT64_MAX for the EDT.
    if (b.nx <= 0 || b.ny <= 0 || b.nx > max_cells / b.ny || b.layers.empty() ||
        b.layers.size() > static_cast<std::size_t>(max_cells / (b.nx * b.ny)) ||
        b.pitch <= 0 || b.pitch >= limit || (std::max(b.nx, b.ny) - 1) * b.pitch >= limit ||
        b.first.x > INT64_MAX - (b.nx - 1) * b.pitch ||
        b.first.y > INT64_MAX - (b.ny - 1) * b.pitch ||
        (b.connectivity != Connectivity::Four && b.connectivity != Connectivity::Eight) ||
        (b.source != Source::Copper && b.source != Source::Zones && b.source != Source::Union))
        throw std::invalid_argument("invalid exact raster grid");
    Packed p;
    p.grid = {b.nx, b.ny, b.nx * b.ny, b.nx * b.ny * static_cast<int>(b.layers.size()),
              b.pitch, b.connectivity, b.source};
    p.offsets.push_back(0);
    for (const auto& layer : b.layers) {
        for (const auto& s : layer.copper) add(p, s, b.first, false);
        for (const auto& s : layer.zones) add(p, s, b.first, true);
        p.offsets.push_back(static_cast<int>(p.shapes.size()));
    }
    return p;
}

Result cpu(const Board& board) {
    const auto p = detail::pack(board);
    const auto g = p.grid;
    Result out;
    out.copper.resize(g.total);
    out.zones.resize(g.total);
    out.labels.resize(g.total);
    out.squared.resize(g.total);
    std::vector<bool> sites(g.plane);
    for (int base = 0; base < g.total; base += g.plane) {
        const int layer = base / g.plane;
        for (int j = p.offsets[layer]; j < p.offsets[layer + 1]; ++j) {
            const auto& s = p.shapes[j];
            stamp(p, s, (s.zone ? out.zones : out.copper).data() + base);
        }
        for (int i = 0; i < g.plane; ++i)
            sites[i] = (g.source != Source::Zones && out.copper[base + i]) ||
                       (g.source != Source::Copper && out.zones[base + i]);
        flood(g, sites, out.labels.data() + base);
        distances(g, sites, out.squared.data() + base);
    }
    return out;
}

std::vector<int> Result::router_ids() const {
    auto ids = labels;
    for (auto& id : ids) {
        if (id < 0) throw std::invalid_argument("negative exact raster label");
        --id;
    }
    return ids;
}

Differences compare(const Result& a, const Result& b) {
    const auto count = [&](const auto& x, const auto& y) {
        if (x.size() != a.copper.size() || y.size() != x.size() || x.empty())
            throw std::invalid_argument("inconsistent exact raster results");
        std::size_t n = 0;
        for (std::size_t i = 0; i < x.size(); ++i) n += x[i] != y[i];
        return n;
    };
    return {count(a.copper, b.copper), count(a.zones, b.zones),
            count(a.labels, b.labels), count(a.squared, b.squared)};
}

#ifndef KR_ENABLE_HIP_EXACT_RASTER
Result gpu(const Board&) {
    throw std::runtime_error("HIP exact raster is disabled");
}
#endif

Result verified_gpu(const Board& board) {
    auto candidate = gpu(board);
    if (!compare(cpu(board), candidate).equal())
        throw std::logic_error("HIP exact raster differs from CPU");
    return candidate;
}
}  // namespace kr::hip_raster
