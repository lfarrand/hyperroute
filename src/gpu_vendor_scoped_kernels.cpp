// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_vendor_scoped_kernels.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr::gpu::scoped {
namespace {

using I = std::int64_t;
using U = std::uint64_t;
using Word = std::uint32_t;
using exact::Point;

std::string_view engine_name(const Probe& p) {
    const bool wave32 = p.lanes == 32;
    const bool xe = p.vendor == Vendor::Intel && (wave32 || p.lanes == 16);
    const bool rdna = p.vendor == Vendor::Amd && (wave32 || p.lanes == 64);
    switch (p.tier) {
    case Tier::NvidiaCuda:
        if (p.vendor == Vendor::Nvidia && p.sm >= 80 && wave32 && p.shuffle) return "cuda";
        break;
    case Tier::IntelLevelZero:
        if (xe && p.arithmetic) return "level-zero";
        break;
    case Tier::AmdHipVulkan:
        if (rdna) return "hip";
        break;
    case Tier::VulkanSubgroup:
        if (p.vulkan12 && p.arithmetic && (xe || rdna || (p.vendor == Vendor::Nvidia && wave32))) return "vulkan";
        break;
    case Tier::AppleMetal:
        if (p.vendor == Vendor::Apple && wave32) return "metal";
        break;
    case Tier::CpuAuthoritative:
        break;
    }
    return {};
}

Selection capabilities(const Probe& p, Kernel k) {
    Selection s{k, p.tier, p.id};
    if (p.ray_api && p.device.flags.ray_traversal == Flag::Yes) {
        if (p.tier == Tier::NvidiaCuda) s.traversal = Traversal::Optix;
        if (p.tier == Tier::VulkanSubgroup) s.traversal = Traversal::VulkanRayQuery;
        if (p.tier == Tier::AmdHipVulkan) s.traversal = Traversal::HipRt;
        if (p.tier == Tier::AppleMetal) s.traversal = Traversal::MetalRayTracing;
    }
    if (p.solver_library) {
        if (p.vendor == Vendor::Nvidia) s.solver = Solver::CuDss;
        if (p.vendor == Vendor::Intel) s.solver = Solver::OneMklPardiso;
        if (p.vendor == Vendor::Amd) s.solver = Solver::RocSolver;
        if (p.vendor == Vendor::Apple) s.solver = Solver::AccelerateSparse;
    }
    s.bytes_no_copy = p.tier == Tier::AppleMetal && p.bytes_no_copy && p.device.flags.unified_memory == Flag::Yes;
    return s;
}

void validate(std::span<const Shape> shapes) {
    if (shapes.size() > UINT32_MAX) throw std::length_error("too many shapes");
    for (const Shape& s : shapes)
        if (s.kind != Kind::Segment && s.kind != Kind::Box) throw std::invalid_argument("unknown copper shape");
}

// Unsigned subtraction after ordering is exact even across the sign boundary.
U span_nm(I a, I b) {
    return U(std::max(a, b)) - U(std::min(a, b));
}

Word cell_count(Grid grid) {
    if (!grid.pitch) throw std::invalid_argument("zero raster pitch");
    const U count = U(grid.width) * grid.height;
    if (!count) return 0;
    const auto fits = [&](I start, Word size) { return U(size - 1) * grid.pitch <= span_nm(start, INT64_MAX); };
    if (count > UINT32_MAX || !fits(grid.first.x, grid.width) || !fits(grid.first.y, grid.height))
        throw std::overflow_error("raster extent");
    return Word(count);
}

Point sample(Grid g, Word i) {
    return {I(U(g.first.x) + U(i % g.width) * g.pitch), I(U(g.first.y) + U(i / g.width) * g.pitch)};
}

struct Bounds {
    Point low, high;
    Point clamp(Point p) const { return {std::clamp(p.x, low.x, high.x), std::clamp(p.y, low.y, high.y)}; }
};

Bounds bounds(const Shape& s) {
    return {{std::min(s.a.x, s.b.x), std::min(s.a.y, s.b.y)}, {std::max(s.a.x, s.b.x), std::max(s.a.y, s.b.y)}};
}

bool eligible(const Shape& a, const Shape& b) {
    return a.net != b.net && (a.layers & b.layers);
}
I separation(const Shape& a, const Shape& b) {
    return I(a.radius) + b.radius + std::max(a.clearance, b.clearance);
}

bool overlap(const Shape& a, const Shape& b) {
    const auto x = bounds(a), y = bounds(b);
    const auto near = [limit = U(separation(a, b))](I lo, I hi) { return lo <= hi || span_nm(lo, hi) <= limit; };
    return near(x.low.x, y.high.x) && near(y.low.x, x.high.x) && near(x.low.y, y.high.y) && near(y.low.y, x.high.y);
}

bool within(Point a, Point b, Point p, I r) {
#if defined(__SIZEOF_INT128__)
    // For local differences below 2^30, each dot/cross is below 2^61.
    // Even the largest combined radius (three uint32 values) needs a
    // wider product, so use the full-range oracle for large radii too.
    constexpr U limit = 1u << 30;
    if (std::max({span_nm(a.x, b.x), span_nm(a.y, b.y), span_nm(a.x, p.x), span_nm(a.y, p.y), U(r)}) < limit) {
        __extension__ using Wide = __int128;
        const I x = b.x - a.x, y = b.y - a.y, u = p.x - a.x, v = p.y - a.y;
        const I length = x * x + y * y, dot = x * u + y * v;
        if (dot <= 0) return u * u + v * v <= r * r;
        if (dot >= length) return (u - x) * (u - x) + (v - y) * (v - y) <= r * r;
        const I cross = x * v - y * u;
        return Wide(cross) * cross <= Wide(r) * r * length;
    }
#endif
    return exact::contact(a, b, p, r) != exact::Contact::Apart;
}

bool covers(const Shape& s, Point p, I radius) {
    if (s.kind == Kind::Segment) return within(s.a, s.b, p, radius);
    const Point nearest = bounds(s).clamp(p);
    return within(nearest, nearest, p, radius);
}

bool conflict(const Shape& a, const Shape& b) {
    if (!eligible(a, b)) return false;
    const I r = separation(a, b);
    if (covers(a, b.a, r) || covers(b, a.a, r)) return true; // includes containment
    // Intersecting edges attain zero even if every endpoint is far away.
    // Disjoint edges attain their minimum at an endpoint of at least one.
    const auto path = [](const Shape& s) {
        return std::array<Point, 5>{s.a, s.kind == Kind::Box ? Point{s.b.x, s.a.y} : s.b, s.b, Point{s.a.x, s.b.y},
                                    s.a};
    };
    const auto x = path(a), y = path(b);
    for (int i = 0; i < (a.kind == Kind::Box ? 4 : 1); ++i)
        for (int j = 0; j < (b.kind == Kind::Box ? 4 : 1); ++j) {
            if (exact::crossing(x[i], x[i + 1], y[j], y[j + 1]) != exact::Crossing::Apart ||
                within(x[i], x[i + 1], y[j], r) || within(x[i], x[i + 1], y[j + 1], r) ||
                within(y[j], y[j + 1], x[i], r) || within(y[j], y[j + 1], x[i + 1], r))
                return true;
        }
    return false;
}

template <typename Test> Pairs enumerate(std::span<const Shape> shapes, Test test) {
    validate(shapes);
    Pairs pairs;
    for (Word u = 0; u < shapes.size(); ++u)
        for (Word v = u + 1; v < shapes.size(); ++v)
            if (test(shapes[u], shapes[v])) pairs.push_back({u, v});
    return pairs;
}

Status check(Selection s, Kernel k, Completion c) {
    if (s.tier == Tier::CpuAuthoritative) return Status::Cpu;
    if (s.kernel != k || s.unavailable) return Status::InvalidTrace;
    if (c == Completion::SubmissionFailed) return Status::SubmissionFailed;
    return c == Completion::Completed ? Status::Verified : Status::CompletionFailed;
}
} // namespace

Selection select(std::span<const Probe> probes, Kernel k, std::string_view engine) {
    Selection cpu{};
    cpu.kernel = k;
    if (engine == "cpu") return cpu;
    if (engine == "auto") engine = {};
    const auto index = static_cast<Word>(k);
    const auto rank = [index](const Probe& p) {
        return std::tuple{!p.discrete, p.evidence[index].calibration_ns, p.tier, p.id};
    };
    const Probe* best = nullptr;
    for (const auto& p : probes) {
        const auto name = engine_name(p);
        if (name.empty() || (!engine.empty() && name != engine) || !p.enabled || !p.runtime || !p.device.name[0] ||
            !p.device.driver[0] || p.id.empty() || !p.ballot || p.device.flags.int64 != Flag::Yes ||
            index >= p.evidence.size())
            continue;
        const auto& e = p.evidence[index];
        const auto limit = p.device.flags.watchdog_ms;
        if (!e.passed || !e.calibration_ns || !e.dispatch_bound_ms || e.dispatch_bound_ms > 2000 ||
            (limit && e.dispatch_bound_ms > limit))
            continue;
        if (!best || rank(p) < rank(*best)) best = &p;
    }
    if (best) return capabilities(*best, k);
    cpu.unavailable = !engine.empty();
    return cpu;
}

Pairs adjacency(std::span<const Shape> shapes) {
    return enumerate(shapes, [](const Shape& a, const Shape& b) { return eligible(a, b) && overlap(a, b); });
}
Pairs exact_pairs(std::span<const Shape> shapes) {
    return enumerate(shapes, conflict);
}

Raster raster(std::span<const Shape> shapes, Grid grid) {
    validate(shapes);
    Raster masks(cell_count(grid));
    for (Word i = 0; i < masks.size(); ++i) {
        const Point p = sample(grid, i);
        for (const Shape& s : shapes)
            if (covers(s, p, s.radius)) masks[i] |= s.layers;
    }
    return masks;
}

Result<Pairs> verify_pairs(Selection s, Kernel k, std::span<const Shape> shapes, Completion c, Pairs trace) {
    if (k != Kernel::Adjacency && k != Kernel::Broadphase) throw std::invalid_argument("not a pair kernel");
    Result<Pairs> result{k == Kernel::Adjacency ? adjacency(shapes) : exact_pairs(shapes)};
    result.status = check(s, k, c);
    if (result.status != Status::Verified) return result;
    if (k == Kernel::Broadphase) {
        for (auto& [u, v] : trace) {
            if (u >= shapes.size() || v >= shapes.size() || u == v) {
                result.status = Status::InvalidTrace;
                return result;
            }
            if (v < u) std::swap(u, v);
        }
        std::sort(trace.begin(), trace.end());
        trace.erase(std::unique(trace.begin(), trace.end()), trace.end());
        std::erase_if(trace, [&](Pair p) { return !conflict(shapes[p.u], shapes[p.v]); });
    }
    if (trace != result.value) {
        result.status = Status::Mismatch;
        std::sort(trace.begin(), trace.end());
        for (Pair p : result.value)
            if (!std::binary_search(trace.begin(), trace.end(), p)) ++result.missed;
        return result;
    }
    return {std::move(trace), s.tier, Status::Verified};
}

Result<Raster> verify_raster(Selection s, std::span<const Shape> shapes, Grid grid, Completion c, Raster trace) {
    Result<Raster> result{raster(shapes, grid)};
    result.status = check(s, Kernel::Raster, c);
    if (result.status != Status::Verified) return result;
    if (trace != result.value) {
        result.status = Status::Mismatch;
        return result;
    }
    return {std::move(trace), s.tier, Status::Verified};
}

std::optional<Launch> describe(Tier tier, Kernel k, std::span<const Shape> shapes, Grid grid) {
    validate(shapes);
    const bool cuda = tier == Tier::NvidiaCuda;
    if ((!cuda && tier != Tier::VulkanSubgroup) || shapes.empty() || k > Kernel::Broadphase) return {};
    const Word n = Word(shapes.size());
    const Word cells = k == Kernel::Raster ? cell_count(grid) : 0;
    U groups, words;
    if (k == Kernel::Raster) {
        if (!cells) return {};
        // Translation is unrestricted. A local delta of at most INT32_MAX
        // keeps the sum of two signed products below INT64_MAX. The device
        // compares the squared cross and r² times length² as 128-bit products.
        const Point last = sample(grid, cells - 1);
        for (const Shape& s : shapes) {
            const auto b = bounds(s);
            if (span_nm(std::min(b.low.x, grid.first.x), std::max(b.high.x, last.x)) > INT32_MAX ||
                span_nm(std::min(b.low.y, grid.first.y), std::max(b.high.y, last.y)) > INT32_MAX)
                return {};
        }
        groups = (U(cells) + 31) / 32;
        words = cells;
    } else {
        groups = U(n) * ((U(n) + 127) / 128);
        if (groups > UINT32_MAX / 129) return {};
        words = groups * 129;
    }
    constexpr std::string_view names[] = {"kr_adjacency", "kr_raster", "kr_broadphase"};
    return Launch{cuda ? "src/gpu_vendor_scoped_kernels.cu" : "src/gpu_vendor_scoped_kernels_subgroup.comp",
                  cuda ? names[Word(k)] : "main",
                  {grid.first, grid.pitch, grid.width, cells, n, k, 0},
                  Word(groups),
                  Word(words)};
}

std::optional<Pairs> unpack(std::span<const Word> records, Word count) {
    const U columns = (U(count) + 127) / 128;
    const U groups = U(count) * columns;
    if (groups > UINT32_MAX / 129 || records.size() != groups * 129) return {};
    Pairs pairs;
    for (std::size_t i = 0; i < records.size(); i += 129) {
        const Word u = Word(i / 129 / columns), col = Word(i / 129 % columns);
        if (records[i] > 128) return {};
        Word previous = u;
        for (Word j = 1; j <= records[i]; ++j) {
            const Word v = records[i + j];
            if (v <= previous || v >= count || v / 128 != col) return {};
            pairs.push_back({u, v});
            previous = v;
        }
    }
    return pairs;
}

} // namespace kr::gpu::scoped
