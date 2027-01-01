// SPDX-License-Identifier: AGPL-3.0-or-later
#include "exact_raster.hpp"
#include "kr/exact_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

#if defined(KR_EXACT_SIMD_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
#if defined(_MSC_VER) && !defined(__clang__)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#endif

namespace kr::raster {

#if !defined(__APPLE__) || !defined(KR_ENABLE_METAL)
bool metal_mask(const Params&, const Table<Point>&, Mask&) { return false; }
bool metal_union(unsigned, Table<int>&) { return false; }
bool metal_edt(unsigned, unsigned, Table<std::uint64_t>&) { return false; }
#endif

namespace {
std::size_t cells(int nx, int ny) {
    if (nx <= 0 || ny <= 0 || nx > std::numeric_limits<int>::max() / ny)
        throw std::invalid_argument("invalid raster dimensions");
    return static_cast<std::size_t>(nx) * ny;
}

// Keep |coordinate| < 2^30. Each difference then fits 31 magnitude bits,
// a dot/cross product fits signed 64 bits and its square fits unsigned 128.
// Scale before subtraction so a large common offset cannot hide a fraction.
bool pack(Grid g, const Shape& s, Test test, double clearance, Params& p, Table<Point>& points) {
    const bool polygon = s.kind == Shape::Kind::Polygon;
    if (!s.holes.empty() || (polygon && (s.pts.size() < 3 || s.pts.size() > UINT32_MAX))) return false;
    const auto n = polygon ? static_cast<unsigned>(s.pts.size()) : 2u;
    points.resize(n);
    for (double unit = 1; unit <= 65536; unit *= 2) {
        auto integral = [unit](double v) { return std::abs(v * unit) <= 0x1p52 && std::trunc(v * unit) == v * unit; };
        if (!integral(g.first.x) || !integral(g.first.y) || !integral(g.pitch) ||
            !integral(clearance) || (!polygon && !integral(s.r))) continue;
        const double pitch = g.pitch * unit, radius = (clearance + (polygon ? 0 : s.r)) * unit;
        if (pitch >= 0x1p30 || pitch * (std::max(g.nx, g.ny) - 1) >= 0x1p30 ||
            radius < 0 || radius >= 0x1p30) return false;
        unsigned i = 0;
        for (; i < n; ++i) {
            const Vec2 v = polygon ? s.pts[i] : (i == 0 || s.kind == Shape::Kind::Circle ? s.a : s.b);
            if (!integral(v.x) || !integral(v.y)) break;
            const double x = (v.x - g.first.x) * unit, y = (v.y - g.first.y) * unit;
            if (std::abs(x) >= 0x1p30 || std::abs(y) >= 0x1p30) return false;
            points[i] = {static_cast<int>(x), static_cast<int>(y)};
        }
        if (i != n) continue;
        p = {static_cast<unsigned>(g.nx), static_cast<unsigned>(g.ny), static_cast<unsigned>(pitch),
             static_cast<unsigned>(radius), n, polygon, static_cast<unsigned>(test)};
        return true;
    }
    return false;
}

bool hit(const Params& p, const Table<Point>& points, exact::Point q, Test test) {
    bool inside = false;
    for (unsigned i = 0, j = p.vertices - 1; i < p.vertices; j = i++) {
        const exact::Point a{points[j].x, points[j].y}, b{points[i].x, points[i].y};
        if (test != Test::Ring) {
            const auto d = exact::contact(a, b, q, p.radius);
            if (d == exact::Contact::Inside || (test == Test::Closed && d == exact::Contact::Tangent)) return true;
        }
        if (!p.polygon) break;
        if ((a.y > q.y) != (b.y > q.y) && exact::orientation(a, b, q) == (b.y > a.y ? 1 : -1))
            inside = !inside;
    }
    return inside;
}
#if defined(KR_EXACT_SIMD_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
// pack() limits each difference to 31 magnitude bits. Widen before the square.
void circle_mask(const Params& p, Point centre, Test test, Mask& out) {
    const auto r2 = std::uint64_t{p.radius} * p.radius;
    const bool closed = test == Test::Closed;
    constexpr int32_t offsets[] = {0, 1, 2, 3};
    const auto lanes = vld1q_s32(offsets);
    for (unsigned y = 0; y < p.ny; ++y) {
        const auto dy = static_cast<std::int64_t>(y * p.pitch) - centre.y;
        const auto dy2 = static_cast<std::uint64_t>(dy * dy);
        auto* row = out.data() + static_cast<std::size_t>(y) * p.nx;
        if (dy2 > r2) {
            // A failed Metal command can leave data in the output buffer.
            std::fill_n(row, p.nx, 0);
            continue;
        }
        // Convert the closed test to a strict test on integer squares.
        const auto limit = r2 - dy2 + closed;
        const auto bound = vdupq_n_u64(limit);
        unsigned x = 0;
        for (; x + 4 <= p.nx; x += 4) {
            const auto dx = vmlaq_n_s32(vdupq_n_s32(static_cast<int>(x * p.pitch) - centre.x),
                                        lanes, static_cast<int>(p.pitch));
            const auto lo = vmull_s32(vget_low_s32(dx), vget_low_s32(dx));
            const auto hi = vmull_high_s32(dx, dx);
            const auto hits = vcombine_u32(vmovn_u64(vcltq_u64(vreinterpretq_u64_s64(lo), bound)),
                                           vmovn_u64(vcltq_u64(vreinterpretq_u64_s64(hi), bound)));
            const auto bytes = vmovn_u16(vcombine_u16(vshrn_n_u32(hits, 16), vdup_n_u16(0)));
            const auto flags = vshr_n_u8(bytes, 7);
            std::memcpy(row + x, &flags, 4);
        }
        for (; x < p.nx; ++x) {
            const auto dx = static_cast<std::int64_t>(x * p.pitch) - centre.x;
            row[x] = static_cast<std::uint64_t>(dx * dx) < limit;
        }
    }
}
#endif
}  // namespace

Mask mask(Audit& audit, Grid g, const Shape& s, Test test, double clearance) {
    const auto n = cells(g.nx, g.ny);
    if (!(g.pitch > 0) || !std::isfinite(g.pitch) || !(clearance >= 0) || !std::isfinite(clearance) ||
        (test == Test::Ring && s.kind != Shape::Kind::Polygon))
        throw std::invalid_argument("invalid raster geometry");
    if (test == Test::Clearance && clearance == 0) return Mask(n);
    if (test == Test::Ring && !s.holes.empty()) {
        auto out = mask(audit, g, Shape::polygon(s.pts), test);
        for (const auto& hole : s.holes) {
            const auto cut = mask(audit, g, hole, test);
            for (std::size_t i = 0; i < out.size(); ++i) out[i] &= !cut[i];
        }
        return out;
    }
    Mask out(n);
    Params p{};
    Table<Point> points;
    const bool packed = pack(g, s, test, clearance, p, points);
    if (packed && audit.request_metal && metal_mask(p, points, out)) {
        (test == Test::Clearance ? audit.stamps : audit.zones) += out.size();
        return out;
    }
    audit.cpu_cells += out.size();
#if defined(KR_EXACT_SIMD_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
    if (packed && s.kind == Shape::Kind::Circle) {
        circle_mask(p, points.front(), test, out);
        return out;
    }
#endif
    for (int y = 0; y < g.ny; ++y)
        for (int x = 0; x < g.nx; ++x) {
            const auto i = static_cast<std::size_t>(y) * g.nx + x;
            if (packed) {
                out[i] = hit(p, points, {x * p.pitch, y * p.pitch}, test);
            } else {
                const Vec2 q{g.first.x + x * g.pitch, g.first.y + y * g.pitch};
                if (test == Test::Ring) out[i] = point_in_polygon(q, s.pts);
                else out[i] = test == Test::Closed ? dist_point_shape(q, s) <= clearance
                                                   : dist_point_shape(q, s) < clearance;
            }
        }
    return out;
}

bool checked(bool candidate, bool reference) {
    if (candidate != reference) throw std::logic_error("integer raster disagrees with CPU cell");
    return candidate;
}

void Islands::check(const std::vector<int>& expected_ids, const std::vector<int>& expected_sizes,
                    int expected_main, int expected_count) const {
    if (ids != expected_ids || sizes != expected_sizes || main != expected_main || count != expected_count)
        throw std::logic_error("integer raster disagrees with CPU islands");
}

// Every link decreases. In row order a non-root's parent has already been
// assigned its compact ID, even without a path compression pass.
Islands canonical(std::span<const int> parent) {
    Islands r;
    r.ids.assign(parent.size(), -1);
    for (std::size_t i = 0; i < parent.size(); ++i) {
        const int a = parent[i];
        if (a == -1) continue;
        const auto j = static_cast<std::size_t>(a);
        if (j == i) {
            r.ids[i] = static_cast<int>(r.sizes.size());
            r.sizes.push_back(0);
        } else {
            if (j > i || r.ids[j] < 0) throw std::logic_error("invalid island parent");
            r.ids[i] = r.ids[j];
        }
        ++r.sizes[static_cast<std::size_t>(r.ids[i])];
        ++r.count;
    }
    if (r.count) r.main = static_cast<int>(std::max_element(r.sizes.begin(), r.sizes.end()) - r.sizes.begin());
    return r;
}

Islands islands(Audit& audit, int nx, int ny, std::span<const std::uint8_t> surviving) {
    const auto n = cells(nx, ny);
    if (surviving.size() != n) throw std::invalid_argument("wrong island mask size");
    if (audit.request_metal) {
        Table<int> parent(n);
        for (std::size_t i = 0; i < n; ++i) parent[i] = surviving[i] ? static_cast<int>(i) : -1;
        if (metal_union(static_cast<unsigned>(nx), parent)) {
            audit.labels += n;
            return canonical(parent);
        }
    }
    audit.cpu_cells += n;
    return cpu_islands(nx, ny, surviving);
}

Table<std::uint64_t> edt(Audit& audit, int nx, int ny, std::span<const std::uint8_t> seeds) {
    const auto n = cells(nx, ny);
    if (seeds.size() != n) throw std::invalid_argument("wrong distance mask size");
    Table<std::uint64_t> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = seeds[i] ? 0 : UINT64_MAX;
    if (audit.request_metal && metal_edt(static_cast<unsigned>(nx), static_cast<unsigned>(ny), out)) {
        audit.distances += n;
        return out;
    }
    audit.cpu_cells += n;
    std::vector<int> sites;
    for (std::size_t i = 0; i < n; ++i)
        if (seeds[i]) sites.push_back(static_cast<int>(i));
    for (int i = 0; i < static_cast<int>(n); ++i) {
        std::uint64_t best = UINT64_MAX;
        for (int j : sites) {
            const std::int64_t dx = i % nx - j % nx, dy = i / nx - j / nx;
            best = std::min(best, static_cast<std::uint64_t>(dx * dx + dy * dy));
        }
        out[i] = best;
    }
    return out;
}
}  // namespace kr::raster
