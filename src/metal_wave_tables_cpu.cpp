// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal_wave_tables.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <utility>

#if defined(__APPLE__) && !defined(KR_WAVE_CPU_ONLY)
#include <mach/vm_page_size.h>
#endif

namespace kr::wave_tables {
namespace detail {
#if defined(__APPLE__) && !defined(KR_WAVE_CPU_ONLY)
std::size_t page_bytes(std::size_t bytes) {
    const auto page = vm_page_size;
    if (bytes > SIZE_MAX - (page - 1)) throw std::bad_alloc();
    return (bytes + page - 1) / page * page;
}

void* allocate(std::size_t bytes) {
    void* p = nullptr;
    if (posix_memalign(&p, vm_page_size, page_bytes(bytes))) throw std::bad_alloc();
    return p;
}
void release(void* p) noexcept { std::free(p); }
#else
void* allocate(std::size_t bytes) { return ::operator new(bytes); }
void release(void* p) noexcept { ::operator delete(p); }
std::unique_ptr<Command> submit(const FrozenWave&, Tables& out, std::size_t) {
    out.report.reason = "Metal wave tables unavailable in this build";
    return {};
}
#endif
}  // namespace detail

void FrozenWave::exclude_net(std::int32_t net) {
    if (net < 0) throw std::invalid_argument("invalid wave net");
    std::erase_if(copper, [net](const Copper& c) { return c.net == net; });
}

namespace {
using I = std::int64_t;
using U = std::uint64_t;

std::size_t cells(Grid g) {
    auto fits = [&](I start, U count) {
        return count && (count - 1) * g.pitch <= U(INT32_MAX - start);
    };
    if (!g.pitch || !g.layers || g.layers > 32 || !fits(g.x0, g.nx) || !fits(g.y0, g.ny) ||
        U(g.nx) * g.ny > UINT32_MAX / g.layers)
        throw std::invalid_argument("invalid wave grid");
    return U(g.nx) * g.ny * g.layers;
}

Tables prepare(const FrozenWave& w) {
    const auto n = cells(w.grid);
    if (w.copper.size() > UINT32_MAX) throw std::length_error("too many wave primitives");
    for (const auto& c : w.copper) {
        if (U(c.width) + 2 * U(c.clearance) > UINT32_MAX ||
            (c.kind != Kind::Segment && c.kind != Kind::Via && c.kind != Kind::Pad && c.kind != Kind::Zone))
            throw std::invalid_argument("invalid wave copper");
    }
    Tables t{w.stamp, w.grid, {}, {}, {}, {}};
    t.count.resize(n);
    t.occupancy.resize(n);
    t.distance_nm.resize(n);
    return t;
}

// Differences of signed 32-bit coordinates have 32 magnitude bits. The
// products fit unsigned words, but a signed dot product may need 66 bits.
U mag(I x) { return x < 0 ? U(-x) : U(x); }
U square(I x) { return mag(x) * mag(x); }

bool before(I x, I y, I dx, I dy) {
    const U a = mag(x) * mag(dx), b = mag(y) * mag(dy);
    const bool neg_a = (x < 0) != (dx < 0), neg_b = (y < 0) != (dy < 0);
    if (neg_a != neg_b) return neg_a ? a >= b : b >= a;
    return neg_a || (!a && !b);
}

// High half of a 64 x 64 product, including the carry out of the middle.
U high(U a, U b) {
    const U al = std::uint32_t(a), bl = std::uint32_t(b), ah = a >> 32, bh = b >> 32;
    const U mid = (al * bl >> 32) + std::uint32_t(ah * bl) + std::uint32_t(al * bh);
    return ah * bh + (ah * bl >> 32) + (al * bh >> 32) + (mid >> 32);
}

bool disk(I x, I y, U diameter) {
    const U r = diameter / 2;
    return mag(x) <= r && mag(y) <= r && square(x) + square(y) <= diameter * diameter / 4;
}

bool capsule(I x, I y, I dx, I dy, U diameter) {
    if (before(x, y, dx, dy)) return disk(x, y, diameter);
    if (before(x - dx, y - dy, -dx, -dy)) return disk(x - dx, y - dy, diameter);

    // |cross| is twice a triangle area in a UINT32_MAX square, so fits U.
    const U a = mag(x) * mag(dy), b = mag(y) * mag(dx);
    const U cross = ((x < 0) != (dy < 0)) != ((y < 0) != (dx < 0)) ? a + b : std::max(a, b) - std::min(a, b);
    // Compare cross^2 with floor(diameter^2 * length^2 / 4). Split
    // length^2 before adding (65 bits). Each square mod 4 is 0 or 1.
    const U xx = square(dx), yy = square(dy), d2 = diameter * diameter;
    const U q = xx / 4 + yy / 4, rem = xx % 4 + yy % 4;
    const U extra = d2 / 4 * rem;  // (d2 % 4) * rem < 4
    const U lo = q * d2 + extra, hi = high(q, d2) + (lo < extra);
    return std::pair{high(cross, cross), cross * cross} <= std::pair{hi, lo};
}

I gap(I p, I a, I b) {
    return std::max({I(0), std::min(a, b) - p, p - std::max(a, b)});
}

void fill(const FrozenWave& w, Tables& t) {
    const auto g = w.grid;
    for (std::size_t i = 0; i < t.count.size(); ++i) {
        const I x = g.x0 + I(i % g.nx) * g.pitch, y = g.y0 + I(i / g.nx % g.ny) * g.pitch;
        const auto mask = 1u << (i / g.nx / g.ny);
        std::uint32_t count = 0, nearest = UINT32_MAX;
        std::uint16_t flags = 0;
        for (const auto& c : w.copper) {
            if (!(mask & c.layers)) continue;
            const I ax = c.ax, ay = c.ay;
            const I bx = c.kind == Kind::Via ? ax : c.bx, by = c.kind == Kind::Via ? ay : c.by;
            const I gx = gap(x, ax, bx), gy = gap(y, ay, by);
            // Every obstacle is inside its bounding box expanded by the
            // radius. L-infinity gap to this superset <= true Euclidean gap.
            const I diameter = I(c.width) + 2 * I(c.clearance);
            const I lower = std::max(gx, gy) - (diameter + 1) / 2;
            nearest = std::min(nearest, std::uint32_t(std::max(I(0), lower)));
            if (lower > 0) continue;
            const bool hit = c.kind == Kind::Segment
                                 ? capsule(x - ax, y - ay, bx - ax, by - ay, diameter)
                                 : disk(gx, gy, diameter);
            if (hit) {
                ++count;
                flags |= static_cast<std::uint16_t>(c.kind);
            }
        }
        t.count[i] = count;
        t.occupancy[i] = flags;
        t.distance_nm[i] = nearest;
    }
}
}  // namespace

Tables reference(const FrozenWave& wave) {
    auto t = prepare(wave);
    fill(wave, t);
    return t;
}

Parity compare(const Tables& cpu, const Tables& candidate) {
    const auto n = cells(cpu.grid);
    auto valid = [n](const Tables& t) {
        return t.count.size() == n && t.occupancy.size() == n && t.distance_nm.size() == n;
    };
    if (cpu.stamp != candidate.stamp || cpu.grid != candidate.grid || !valid(cpu) || !valid(candidate))
        throw std::invalid_argument("incompatible wave tables");
    Parity p;
    for (std::size_t i = 0; i < n; ++i) {
        p.mismatched_cells += cpu.count[i] != candidate.count[i] || cpu.occupancy[i] != candidate.occupancy[i];
        p.distance_mismatches += cpu.distance_nm[i] != candidate.distance_nm[i];
        p.overestimated_cells += candidate.distance_nm[i] > cpu.distance_nm[i];
    }
    return p;
}

struct detail::Slot {
    Snapshot wave;
    Tables tables;
    // Destroy (and drain) the command before either backing store.
    std::unique_ptr<Command> command;
    Slot(Snapshot w, std::size_t limit)
        : wave(std::move(w)), tables(prepare(*wave)), command(submit(*wave, tables, limit)) {}
    void complete() {
        if (!command || !command->wait(tables.report)) {
            tables.report.backend = Backend::CpuFallback;
            tables.report.zero_copy_verified = false;
            fill(*wave, tables);
        }
        command.reset();
    }
};

template <std::size_t N>
WaveTableRing<N>::WaveTableRing(std::size_t limit) : byte_limit_(limit) {}
template <std::size_t N>
WaveTableRing<N>::~WaveTableRing() = default;

template <std::size_t N>
void WaveTableRing<N>::prefetch(Snapshot wave) {
    if (!wave) throw std::invalid_argument("missing frozen wave");
    auto& slot = slots_[wave->stamp.wave % N];
    if (slot && slot->wave == wave && slot->tables.stamp == wave->stamp) return;
    if (slot) {
        slot.reset();
        ++discarded_;
    }
    slot = std::make_unique<detail::Slot>(std::move(wave), byte_limit_);
}

template <std::size_t N>
Tables WaveTableRing<N>::acquire(const std::function<Snapshot()>& current) {
    for (;;) {
        auto wave = current();
        prefetch(wave);
        auto slot = std::move(slots_[wave->stamp.wave % N]);
        slot->complete();
        const auto published = current();
        if (published == wave && published->stamp == slot->tables.stamp) return std::move(slot->tables);
        ++discarded_;
    }
}

template class WaveTableRing<2>;
}  // namespace kr::wave_tables
