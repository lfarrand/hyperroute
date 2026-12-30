// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_wave_tables_metal.hpp"

#include <algorithm>
#include <cstdlib>
#include <queue>
#include <stdexcept>
#ifdef __APPLE__
#include <mach/vm_page_size.h>
#elif defined(_WIN32)
#include <malloc.h>
#else
#include <unistd.h>
#endif

namespace kr::gpu::metal {
namespace detail {
#ifdef __APPLE__
static const std::size_t page = vm_page_size;
#elif defined(_WIN32)
static constexpr std::size_t page = 4096;
#else
static const std::size_t page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
#endif

std::size_t page_bytes(std::size_t bytes) {
    if (bytes > SIZE_MAX - (page - 1)) throw std::bad_array_new_length();
    return ((bytes + page - 1) / page) * page;
}

void* allocate_pages(std::size_t bytes) {
#ifdef _WIN32
    if (auto p = _aligned_malloc(page_bytes(bytes), page)) return p;
#else
    void* p = nullptr;
    if (posix_memalign(&p, page, page_bytes(bytes)) == 0) return p;
#endif
    throw std::bad_alloc();
}
void free_pages(void* p) noexcept {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}

#ifdef KR_METAL_TABLES
void compute(const Wave&, Occupancy&);
void compute(const StaticGraph&, Distances&);
#endif
} // namespace detail

namespace {
template <class Input, class Output> bool dispatched(const Input& in, Output& out, Mode mode) {
    if (mode == Mode::cpu) return false;
#ifdef KR_METAL_TABLES
    try {
        detail::compute(in, out);
        return true;
    } catch (const std::runtime_error& e) {
        if (mode == Mode::required) throw;
        out.run = {};
        out.run.reason = e.what();
    }
#else
    (void)in;
    out.run.reason = "Metal tables not built";
    if (mode == Mode::required) throw std::runtime_error(out.run.reason);
#endif
    return false;
}
} // namespace

Occupancy occupancy(const Wave& w, Mode mode) {
    const auto n = w.cells.size();
    if (!w.width || !w.height || !w.layers || n > UINT32_MAX || uint64_t(w.width) * w.height > UINT32_MAX ||
        uint64_t(w.width) * w.height * w.layers != n || w.count.size() != n || w.rim_conflict.size() != n ||
        w.disk.size() > UINT32_MAX ||
        std::none_of(w.disk.begin(), w.disk.end(), [](Offset o) { return !o.dx && !o.dy; }))
        throw std::invalid_argument("invalid frozen wave");
    Occupancy out{{}, Pages<uint32_t>(n), Pages<uint16_t>(n)};
    if (dispatched(w, out, mode)) return out;

    const auto plane = w.width * w.height;
    for (std::size_t i = 0; i < n; ++i) {
        uint32_t blocker = UINT32_MAX;
        uint16_t maximum = 0;
        for (auto [dx, dy] : w.disk) {
            const int64_t x = int64_t(i % w.width) + dx, y = int64_t(i % plane / w.width) + dy;
            if (x < 0 || y < 0 || x >= w.width || y >= w.height) {
                blocker = UINT32_MAX - 1;
                continue;
            }
            const auto j = i / plane * plane + y * w.width + x;
            maximum = std::max(maximum, w.count[j]);
            const uint32_t word = w.cells[j], owner = word & 0x0fffffff;
            if ((word & (1u << 28)) || owner == 0x0ffffffe)
                blocker = UINT32_MAX - 1;
            else if (owner != 0x0fffffff && owner != blocker)
                blocker = blocker == UINT32_MAX ? owner : UINT32_MAX - 1;
        }
        out.blocker[i] = blocker;
        out.maximum[i] = (w.count[i] || w.rim_conflict[i]) ? maximum : 0;
    }
    return out;
}

Distances distances(const StaticGraph& g, Mode mode) {
    if (g.row.size() < 2 || g.row.size() - 1 > UINT32_MAX || g.row.front() || g.row.back() != g.edges.size() ||
        !std::is_sorted(g.row.begin(), g.row.end()))
        throw std::invalid_argument("invalid static graph offsets");
    const auto n = g.row.size() - 1;
    for (auto e : g.edges)
        if (e.to >= n) throw std::invalid_argument("invalid static landing");
    Distances out{{}, Pages<uint64_t>(n, UINT64_MAX)};
    for (auto goal : g.goals) {
        if (goal >= n) throw std::invalid_argument("invalid static goal");
        out.cost[goal] = 0;
    }
    if (dispatched(g, out, mode)) return out;

    // Reinitialize even after a failed command. A partial relaxation is not a result.
    std::fill(out.cost.begin(), out.cost.end(), UINT64_MAX);
    std::vector<std::vector<Edge>> incoming(n);
    for (uint32_t u = 0; u < n; ++u)
        for (auto j = g.row[u]; j < g.row[u + 1]; ++j) incoming[g.edges[j].to].push_back({u, g.edges[j].cost});
    using Label = std::pair<uint64_t, uint32_t>;
    std::priority_queue<Label, std::vector<Label>, std::greater<>> heap;
    for (auto v : g.goals) {
        out.cost[v] = 0;
        heap.emplace(0, v);
    }
    while (!heap.empty()) {
        const auto [cost, v] = heap.top();
        heap.pop();
        if (cost != out.cost[v]) continue;
        // At most n edges of uint32 cost, including this tentative edge.
        for (auto [u, price] : incoming[v]) {
            if (cost + price >= out.cost[u]) continue;
            out.cost[u] = cost + price;
            heap.emplace(out.cost[u], u);
        }
    }
    return out;
}
} // namespace kr::gpu::metal
