// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/exact_raster_amd.hpp"

#include <climits>
#include <stdexcept>

namespace kr::raster::amd {
namespace {
std::size_t cells(int nx, int ny) {
    if (nx <= 0 || ny <= 0 || nx > INT_MAX / ny) throw std::invalid_argument("invalid raster dimensions");
    return static_cast<std::size_t>(nx) * ny;
}

// Same acceptance domain as the private pack() in exact_raster.cpp. Do not
// round a coordinate to make it fit. Scaling is binary and precedes translation.
bool pack(Grid g, const Shape& s, Test test, double clearance, Params& p, std::vector<Point>& points) {
    const bool polygon = s.kind == Shape::Kind::Polygon;
    if ((polygon && (s.pts.size() < 3 || s.pts.size() > UINT32_MAX)) || (!polygon && test == Test::Ring))
        return false;
    const unsigned n = polygon ? static_cast<unsigned>(s.pts.size()) : 2;
    const auto start = points.size();
    points.resize(start + n);
    for (double unit = 1; unit <= 65536; unit *= 2) {
        auto integral = [unit](double x) {
            return std::abs(x * unit) <= 0x1p52 && std::trunc(x * unit) == x * unit;
        };
        if (!integral(g.first.x) || !integral(g.first.y) || !integral(g.pitch) || !integral(clearance) ||
            (!polygon && !integral(s.r)))
            continue;
        const double pitch = g.pitch * unit, radius = (clearance + (polygon ? 0 : s.r)) * unit;
        if (pitch >= 0x1p30 || pitch * (std::max(g.nx, g.ny) - 1) >= 0x1p30 || radius < 0 || radius >= 0x1p30)
            return false;
        unsigned i = 0;
        for (; i < n; ++i) {
            const Vec2 v = polygon ? s.pts[i] : (i && s.kind == Shape::Kind::Capsule ? s.b : s.a);
            if (!integral(v.x) || !integral(v.y)) break;
            const double x = v.x * unit - g.first.x * unit, y = v.y * unit - g.first.y * unit;
            if (std::abs(x) >= 0x1p30 || std::abs(y) >= 0x1p30) return false;
            points[start + i] = {static_cast<int>(x), static_cast<int>(y)};
        }
        if (i != n) continue;
        p = {static_cast<unsigned>(g.nx),
             static_cast<unsigned>(g.ny),
             static_cast<unsigned>(pitch),
             static_cast<unsigned>(radius),
             n,
             polygon,
             static_cast<unsigned>(test)};
        return true;
    }
    return false;
}
}  // namespace

#ifndef KR_ENABLE_HIP_RASTER
Backend::~Backend() = default;
Fallback Backend::hip_masks(std::span<const Stamp>, std::span<const Point>, Mask&) {
    return Fallback::Unavailable;
}
Fallback Backend::hip_labels(int, std::span<const std::uint8_t>, Islands&) { return Fallback::Unavailable; }
Fallback Backend::hip_edt(int, int, std::span<const std::uint8_t>, Table<std::uint64_t>&) {
    return Fallback::Unavailable;
}
#endif

Mask Backend::static_build(Grid g, std::span<const Shape> obstacles, double clearance) {
    return masks(g, obstacles, Test::Clearance, clearance);
}

Mask Backend::make_raster_grid(Grid g, const Shape& zone, Test boundary) {
    if (boundary != Test::Ring && boundary != Test::Closed) throw std::invalid_argument("invalid zone boundary");
    return masks(g, {&zone, 1}, boundary, 0);
}

Mask Backend::masks(Grid g, std::span<const Shape> shapes, Test test, double clearance) {
    const auto n = cells(g.nx, g.ny);
    if (!(g.pitch > 0) || !std::isfinite(g.pitch) || !(clearance >= 0) || !std::isfinite(clearance))
        throw std::invalid_argument("invalid raster geometry");
    Mask out(n);
    last_ = Fallback::Disabled;
    if (options_.enabled) {
        std::vector<Stamp> stamps;
        std::vector<Point> points;
        auto add = [&](const Shape& s) {
            stamps.push_back({{}, points.size()});
            return pack(g, s, test, clearance, stamps.back().params, points);
        };
        // A zero-clearance static stamp is empty even inside the copper.
        bool supported = true;
        if (test != Test::Clearance || clearance > 0) {
            for (const auto& s : shapes) {
                supported = add(s) && (s.holes.empty() || test == Test::Ring);
                if (!supported) break;
                for (const auto& hole : s.holes)
                    if (!hole.holes.empty() || !add(hole)) supported = false;
                if (!supported) break;
            }
        }
        last_ = supported ? hip_masks(stamps, points, out) : Fallback::Geometry;
        if (last_ == Fallback::None) return out;
        std::fill(out.begin(), out.end(), std::uint8_t{0});  // discard any partial device readback
    }
    Audit cpu;
    cpu.request_metal = false;
    for (const auto& s : shapes) {
        const auto layer = mask(cpu, g, s, test, clearance);
        for (std::size_t i = 0; i < n; ++i) out[i] |= layer[i];
    }
    return out;
}

Islands Backend::flood_fill_zone_raster(int nx, int ny, std::span<const std::uint8_t> surviving) {
    if (cells(nx, ny) != surviving.size()) throw std::invalid_argument("wrong island mask size");
    Islands out;
    last_ = options_.enabled ? hip_labels(nx, surviving, out) : Fallback::Disabled;
    if (last_ == Fallback::None) return out;
    return cpu_islands(nx, ny, surviving);
}

Table<std::uint64_t> Backend::squared_edt(int nx, int ny, std::span<const std::uint8_t> seeds) {
    if (cells(nx, ny) != seeds.size()) throw std::invalid_argument("wrong distance mask size");
    Table<std::uint64_t> out;
    last_ = options_.enabled ? hip_edt(nx, ny, seeds, out) : Fallback::Disabled;
    if (last_ == Fallback::None) return out;
    Audit cpu;
    cpu.request_metal = false;
    return edt(cpu, nx, ny, seeds);
}
}  // namespace kr::raster::amd
