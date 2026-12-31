// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hip_wave_tables.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace kr::hip_wave {
namespace {

using I = std::int64_t;
using U = std::uint64_t;

std::size_t cell_count(Grid g) {
    if (g.width <= 0 || g.height <= 0 || g.layers <= 0 || g.pitch_nm <= 0 ||
        I(g.width) * g.height > INT32_MAX / g.layers ||
        I(g.width - 1) * g.pitch_nm + g.origin_x_nm > INT32_MAX ||
        I(g.height - 1) * g.pitch_nm + g.origin_y_nm > INT32_MAX)
        throw std::invalid_argument("invalid wave grid");
    return g.width * g.height * g.layers;
}

std::size_t validate(const FrozenWave& wave) {
    const Grid g = wave.grid;
    const auto n = cell_count(g);
    if (wave.copper.size() > UINT32_MAX) throw std::length_error("wave count overflow");
    I left = g.origin_x_nm, right = left + I(g.width - 1) * g.pitch_nm;
    I bottom = g.origin_y_nm, top = bottom + I(g.height - 1) * g.pitch_nm;
    for (const auto& p : wave.copper) {
        if (p.first_layer < 0 || p.first_layer > p.last_layer || p.last_layer >= g.layers ||
            p.radius_nm < 0 || (p.kind == Kind::Zone && p.radius_nm) ||
            (p.kind == Kind::Via && (p.ax != p.bx || p.ay != p.by)) ||
            (p.kind != Kind::Via && p.kind != Kind::Segment && p.kind != Kind::Pad && p.kind != Kind::Zone))
            throw std::invalid_argument("invalid wave copper");
        left = std::min<I>(left, std::min(p.ax, p.bx));
        right = std::max<I>(right, std::max(p.ax, p.bx));
        bottom = std::min<I>(bottom, std::min(p.ay, p.by));
        top = std::max<I>(top, std::max(p.ay, p.by));
    }
    // Two products of coordinate differences must fit in a signed 64-bit sum.
    if (right - left > INT32_MAX || top - bottom > INT32_MAX)
        throw std::invalid_argument("wave extent exceeds signed nm range");
    return n;
}

// Exact high and low words, including on hosts without a 128-bit integer type.
using Wide = std::pair<U, U>;
Wide product(U a, U b) {
    const U al = a & UINT32_MAX, ah = a >> 32, bl = b & UINT32_MAX, bh = b >> 32;
    const U carry = (al * bl >> 32) + (ah * bl & UINT32_MAX) + (al * bh & UINT32_MAX);
    return {ah * bh + (ah * bl >> 32) + (al * bh >> 32) + (carry >> 32), a * b};
}

I gap(I v, I a, I b) {
    return std::max({I(0), std::min(a, b) - v, v - std::max(a, b)});
}

void observe(Cell& cell, I x, I y, const Copper& p) {
    I dx = gap(x, p.ax, p.bx), dy = gap(y, p.ay, p.by);
    const U radius = p.radius_nm;
    // Outside the expanded bounding box this primitive can neither cover
    // the point nor improve its current lower bound.
    if (U(std::max(dx, dy)) > radius + cell.distance_nm) return;

    // Squared distance to the undilated shape as a rational numerator / den.
    Wide numerator = {0, U(dx * dx + dy * dy)};
    U den = 1;
    if (p.kind == Kind::Segment) {
        const I vx = I(p.bx) - p.ax, vy = I(p.by) - p.ay;
        dx = x - p.ax;
        dy = y - p.ay;
        const I len = vx * vx + vy * vy, dot = dx * vx + dy * vy;
        if (dot > 0 && dot < len) {
            const I cross = dx * vy - dy * vx;
            const U magnitude = cross < 0 ? -cross : cross;
            numerator = product(magnitude, magnitude);
            den = len;
        } else {
            if (dot >= len) {
                dx -= vx;
                dy -= vy;
            }
            numerator = {0, U(dx * dx + dy * dy)};
        }
    }
    // Test containment before rounding. A positive sub-nm gap also floors to zero.
    if (numerator <= product(radius * radius, den)) {
        cell.flags |= static_cast<std::uint32_t>(p.kind);
        ++cell.count;
        cell.distance_nm = 0;
    } else if (cell.distance_nm) {
        U lo = radius, hi = std::min<U>(UINT32_MAX, radius + cell.distance_nm);
        while (hi - lo > 1) {
            const U mid = (lo + hi) / 2;
            if (product(mid * mid, den) <= numerator) lo = mid;
            else hi = mid;
        }
        // hi may itself be attainable if a prior shape was closer.
        if (product(hi * hi, den) > numerator) cell.distance_nm = static_cast<std::uint32_t>(lo - radius);
    }
}

std::vector<Cell> compute(const FrozenWave& w, std::size_t n) {
    std::vector<Cell> result(n);
    const Grid g = w.grid;
    for (int l = 0; l < g.layers; ++l)
        for (int y = 0; y < g.height; ++y)
            for (int x = 0; x < g.width; ++x) {
                Cell& cell = result[(l * g.height + y) * g.width + x];
                for (const auto& p : w.copper)
                    if (l >= p.first_layer && l <= p.last_layer)
                        observe(cell, g.origin_x_nm + I(x) * g.pitch_nm, g.origin_y_nm + I(y) * g.pitch_nm, p);
            }
    return result;
}

}  // namespace

std::vector<Cell> cpu_reference(const FrozenWave& wave) {
    return compute(wave, validate(wave));
}

Parity verify(std::span<const Cell> reference, std::span<const Cell> actual) {
    if (reference.size() != actual.size()) throw std::invalid_argument("wave table length mismatch");
    Parity result;
    for (std::size_t i = 0; i < reference.size(); ++i) {
        const auto a = reference[i], b = actual[i];
        result.mismatched_cells += a.flags != b.flags || a.count != b.count;
        result.distance_mismatches += a.distance_nm != b.distance_nm;
        result.overestimated_cells += b.distance_nm > a.distance_nm;
    }
    return result;
}

std::vector<Run> plan_tiles(Grid g, std::span<const TileRect> tiles) {
    cell_count(g);
    std::vector<Run> runs;
    for (auto t : tiles) {
        if (t.layer < 0 || t.layer >= g.layers || t.x0 < 0 || t.x0 > t.x1 || t.x1 >= g.width ||
            t.y0 < 0 || t.y0 > t.y1 || t.y1 >= g.height)
            throw std::invalid_argument("invalid wave tile");
        const int base = (t.layer * g.height + t.y0) * g.width + t.x0;
        const int width = t.x1 - t.x0 + 1;
        if (width == g.width) {
            runs.push_back({unsigned(base), unsigned(width * (t.y1 - t.y0 + 1)), 0});
        } else {
            for (int y = t.y0; y <= t.y1; ++y)
                runs.push_back({unsigned(base + (y - t.y0) * g.width), unsigned(width), 0});
        }
    }
    std::sort(runs.begin(), runs.end(), [](Run a, Run b) { return a.first < b.first; });
    std::size_t used = 0;
    for (auto r : runs) {
        if (used) {
            auto& last = runs[used - 1];
            if (r.first <= last.first + last.count) {
                last.count = std::max(last.count, r.first + r.count - last.first);
                continue;
            }
            r.packed_offset = last.packed_offset + last.count;
        }
        runs[used++] = r;
    }
    runs.resize(used);
    return runs;
}

HipWaveTableRing<2>::HipWaveTableRing() {
#ifdef KR_ENABLE_HIP_WAVE_TABLES
    for (auto& slot : slots_) slot.device = detail::make_device_slot(stats_);
#endif
}

bool HipWaveTableRing<2>::Slot::matches(U k, const Snapshot& s) const {
    return s && state == s && k == wave && epoch == s->epoch && revision == s->revision;
}

void HipWaveTableRing<2>::prefetch(U wave, Snapshot state) {
    if (!state) throw std::invalid_argument("missing frozen wave");
    auto& slot = slots_[wave % 2];
    if (slot.matches(wave, state)) return;
    const auto n = validate(*state);
    if (slot.state && slot.wave == wave) ++stats_.invalidations;
    slot.state.reset();
    if (slot.device) slot.device->start(*state, n, stats_);
    else slot.cpu = compute(*state, n);
    slot.wave = wave;
    slot.epoch = state->epoch;
    slot.revision = state->revision;
    slot.state = std::move(state);
    ++stats_.builds;
}

bool HipWaveTableRing<2>::busy(U wave) const {
    const auto& slot = slots_[wave % 2];
    return slot.state && slot.wave == wave && slot.device && slot.device->busy();
}

Readback HipWaveTableRing<2>::read(U wave, const Source& current, std::span<const TileRect> tiles) {
    auto& slot = slots_[wave % 2];
    for (int attempt = 0; attempt < 8; ++attempt) {
        auto state = current();
        prefetch(wave, state);
        Readback result{slot.epoch, slot.revision, plan_tiles(state->grid, tiles), {},
                        cell_count(state->grid) * sizeof(Cell), 0};
        if (!result.runs.empty()) {
            const auto last = result.runs.back();
            result.cells.resize(last.packed_offset + last.count);
            if (slot.device) {
                // A failed stream operation must invalidate the slot. Its next
                // submission will drain the stream before reusing pinned data.
                slot.state.reset();
                slot.device->read(result, stats_);
                slot.state = state;
            } else {
                for (auto r : result.runs)
                    std::copy_n(slot.cpu.data() + r.first, r.count, result.cells.data() + r.packed_offset);
            }
        }
        if (slot.matches(wave, current())) return result;
    }
    throw std::runtime_error("wave changed throughout readback");
}

}  // namespace kr::hip_wave
