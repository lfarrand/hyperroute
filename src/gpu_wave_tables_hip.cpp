// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_wave_tables_hip.hpp"
#include <algorithm>
#include <queue>
#include <stdexcept>

namespace kr::gpu {
#ifdef KR_HAS_HIP
namespace detail {
std::unique_ptr<WaveDevice> open_wave(const FrozenWave&);
}
#endif
namespace {
void require(bool condition) {
    if (!condition) throw std::invalid_argument("invalid frozen wave or table request");
}
std::vector<uint32_t> validate(const FrozenWave& b, WaveRequest& q) {
    const auto n = b.cells.size(), area = size_t(b.width) * b.height;
    require(!q.disk.empty() && q.disk.size() <= UINT32_MAX && q.rim_conflict.size() == n &&
            q.directions.size() == n && q.costs.size() == b.layers && !q.goals.empty() &&
            q.vias.size() <= UINT32_MAX);
    bool centre = false;
    for (auto s : q.disk) {
        require(s.left <= s.right);
        centre |= !s.dy && s.left <= 0 && s.right >= 0;
    }
    require(centre);
    for (auto goal : q.goals) require(goal < n);
    for (auto via : q.vias)
        require(via.from < n && via.to < n && via.from != via.to && via.from % area == via.to % area);
    std::vector<uint32_t> indices;
    std::vector<bool> seen(n);
    if (q.tiles.empty())
        for (uint32_t l = 0; l < b.layers; ++l) q.tiles.push_back({l, 0, 0, b.width, b.height});
    for (auto t : q.tiles) {
        require(t.layer < b.layers && t.x < b.width && t.y < b.height && t.width && t.height &&
                t.width <= b.width - t.x && t.height <= b.height - t.y);
        for (uint32_t y = t.y; y < t.y + t.height; ++y)
            for (uint32_t x = t.x; x < t.x + t.width; ++x) {
                const auto i = uint32_t(t.layer * area + y * b.width + x);
                require(!seen[i]);
                seen[i] = true;
                indices.push_back(i);
            }
    }
    return indices;
}

void reference(const FrozenWave& b, const WaveRequest& q, WaveResult& out) {
    const uint32_t area = b.width * b.height;
    for (auto i : out.indices) {
        const int64_t x = i % b.width, y = i % area / b.width;
        uint32_t owner = wave_free;
        uint16_t peak = 0;
        for (auto s : q.disk) {
            const auto row = y + s.dy;
            if (row < 0 || row >= b.height || x + s.left < 0 || x + s.right >= b.width) owner = wave_blocked;
            if (row < 0 || row >= b.height) continue;
            for (auto col = std::max<int64_t>(0, x + s.left); col <= x + s.right && col < b.width; ++col) {
                const auto j = i / area * area + row * b.width + col;
                peak = std::max(peak, b.counts[j]);
                const uint32_t word = b.cells[j], net = word & 0x0fffffff;
                if ((word & (1u << 28)) || net == 0x0ffffffe)
                    owner = wave_blocked;
                else if (net != 0x0fffffff)
                    owner = owner == wave_free || owner == net ? net : wave_blocked;
            }
        }
        out.blocker.push_back(owner);
        out.occupancy.push_back(b.counts[i] || q.rim_conflict[i] ? peak : 0);
    }

    // Reverse Dijkstra. Test u -> v using u's mask and forward price.
    constexpr int dx[] = {1, 1, 0, -1, -1, -1, 0, 1}, dy[] = {0, 1, 1, 1, 0, -1, -1, -1};
    std::vector<std::vector<WaveVia>> incoming(b.cells.size());
    for (auto via : q.vias) incoming[via.to].push_back(via);
    using Label = std::pair<uint64_t, uint32_t>;
    std::priority_queue<Label, std::vector<Label>, std::greater<>> heap;
    std::vector<uint64_t> dist(b.cells.size(), wave_infinity);
    auto offer = [&](uint32_t i, uint64_t cost) {
        if (cost < dist[i]) {
            dist[i] = cost;
            heap.emplace(cost, i);
        }
    };
    for (auto g : q.goals) offer(g, 0);
    while (!heap.empty()) {
        const auto [cost, v] = heap.top();
        heap.pop();
        if (cost != dist[v]) continue;
        for (unsigned d = 0; d < 8; ++d) {
            const int x = int(v % b.width) - dx[d], y = int(v % area / b.width) - dy[d];
            if (x < 0 || y < 0 || unsigned(x) >= b.width || unsigned(y) >= b.height) continue;
            const uint32_t u = v / area * area + y * b.width + x;
            if (q.directions[u] & (1u << d)) offer(u, cost + q.costs[v / area][d]);
        }
        for (auto via : incoming[v]) offer(via.from, cost + via.cost);
    }
    for (auto i : out.indices) out.distance.push_back(dist[i]);
}
} // namespace

HipWaveTables::HipWaveTables(FrozenWave board, bool request_hip) : board_(std::move(board)) {
    const auto& b = board_;
    require(b.width && b.height && b.layers && uint64_t(b.width) * b.height <= INT32_MAX / b.layers &&
            b.cells.size() == size_t(b.width) * b.height * b.layers && b.counts.size() == b.cells.size());
    if (!request_hip) {
        reason_ = "cpu_selected";
        return;
    }
#ifdef KR_HAS_HIP
    try {
        gpu_ = detail::open_wave(b);
    } catch (const std::runtime_error& e) {
        reason_ = e.what();
    }
#else
    reason_ = "HIP not built";
#endif
}

void HipWaveTables::submit(unsigned slot, WaveRequest q) {
    auto& job = jobs_.at(slot);
    if (job.valid()) throw std::logic_error("wave slot busy");
    auto indices = validate(board_, q);
    job = std::async(gpu_ ? std::launch::async : std::launch::deferred,
                     [=, this, q = std::move(q), ids = std::move(indices)]() mutable {
                         WaveResult r;
                         r.indices = std::move(ids);
                         r.reason = reason_;
#ifdef KR_HAS_HIP
                         if (gpu_) {
                             try {
                                 gpu_->run(slot, q, r);
                                 return r;
                             } catch (const std::runtime_error& e) {
                                 auto saved = std::move(r.indices);
                                 r = WaveResult{};
                                 r.indices = std::move(saved);
                                 r.reason = e.what();
                             }
                         }
#endif
                         reference(board_, q, r);
                         return r;
                     });
}
WaveResult HipWaveTables::finish(unsigned slot) {
    auto& job = jobs_.at(slot);
    if (!job.valid()) throw std::logic_error("no wave in slot");
    return job.get();
}
} // namespace kr::gpu
