// SPDX-License-Identifier: AGPL-3.0-or-later
#include "router_internal.hpp"
#include "persistent.hpp"
#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <deque>
#include <string_view>
#include <thread>

namespace kr::grid_router {
namespace {
std::mutex g_persistent_rt_summary_mutex;
PersistentRaySummary g_persistent_rt_summary;
} // namespace

void reset_persistent_rt_summary() {
    std::lock_guard lock(g_persistent_rt_summary_mutex);
    g_persistent_rt_summary = {};
}

PersistentRaySummary persistent_rt_summary() {
    std::lock_guard lock(g_persistent_rt_summary_mutex);
    return g_persistent_rt_summary;
}

constexpr int tile_width = 16;
static_assert(tile_width * tile_width * 8 <= PersistentRayIndex::capacity);

struct LiveRayTiles {
    std::unique_ptr<PersistentRayIndex> index;
    std::unique_ptr<std::atomic_bool[]> visited;
    std::mutex dispatch;
    std::array<Ray, PersistentRayIndex::capacity> rays{};
    std::array<uint32_t, PersistentRayIndex::capacity> possible{};
    std::array<size_t, PersistentRayIndex::capacity> cache_keys{};
    unsigned long long batches{}, probes{}, free_edges{};
    bool asynchronous{};
    std::mutex queue_mutex;
    std::condition_variable ready;
    // Bound pending speculation. CPU searches can answer any dropped request.
    std::deque<int> pending;
    std::thread worker;
    bool stopping{};
    uint64_t queued{}, dropped{}, late{}, conflicts{};
    bool failed{};
    std::string device_name;

    ~LiveRayTiles() {
        {
            std::lock_guard lock(g_persistent_rt_summary_mutex);
            ++g_persistent_rt_summary.rt_reports;
            g_persistent_rt_summary.builds += static_cast<std::uint64_t>(bool(index));
            g_persistent_rt_summary.batches += batches;
            g_persistent_rt_summary.probes += probes;
            g_persistent_rt_summary.free_edges += free_edges;
            if (!device_name.empty()) g_persistent_rt_summary.device_name = device_name;
            if (asynchronous) {
                ++g_persistent_rt_summary.async_reports;
                g_persistent_rt_summary.queued += queued;
                g_persistent_rt_summary.dropped += dropped;
                g_persistent_rt_summary.late += late;
                g_persistent_rt_summary.conflicts += conflicts;
                g_persistent_rt_summary.failed += static_cast<std::uint64_t>(failed);
            }
        }
        if (asynchronous)
            std::fprintf(stderr, "rt_async queued=%llu dropped=%llu late=%llu conflicts=%llu failed=%d\n",
                static_cast<unsigned long long>(queued), static_cast<unsigned long long>(dropped),
                static_cast<unsigned long long>(late), static_cast<unsigned long long>(conflicts), int(failed));
        std::fprintf(stderr, "persistent_rt builds=%d batches=%llu probes=%llu free_edges=%llu\n",
                     int(bool(index)), batches, probes, free_edges);
    }
};

void GridRouter::init_ray_tiles() {
    const char* shader = std::getenv("HYPERROUTE_RT_SHADER");
    if (!shader || !*shader) return;
    auto tiles = std::make_shared<LiveRayTiles>();
    const char* mode = std::getenv("HYPERROUTE_RT_ASYNC");
    tiles->asynchronous = mode && std::string_view(mode) == "1";
    std::vector<::Box> boxes;
    // Translate to board-local coordinates before converting to FP32. Use
    // the largest possible reach of the default-width edge predicate.
    const double extent = std::max(nx_, ny_) * g_;
    const double pad = std::max(opt_.edge_clearance_um, max_item_clearance_) + w_def_ / 2
                     + 1 + extent * 32 * std::numeric_limits<float>::epsilon();
    for (const auto& item : items_) {
        if (item.kind == StaticItem::Kind::ViaKeepout) continue;
        const auto box = item.shape.bbox().inflated(pad);
        boxes.push_back({{float(box.x0-origin_.x),float(box.y0-origin_.y),
                          float(item.layer < 0 ? 0 : item.layer)-0.25f,0},
                         {float(box.x1-origin_.x),float(box.y1-origin_.y),
                          float(item.layer < 0 ? nl_-1 : item.layer)+0.25f,0}});
    }
    if (boxes.empty()) return;
    tiles->index = std::make_unique<PersistentRayIndex>(boxes, shader);
    tiles->device_name = tiles->index->device_name();
    const size_t ntiles = size_t((nx_+15)/16) * ((ny_+15)/16) * nl_;
    tiles->visited = std::make_unique<std::atomic_bool[]>(ntiles);
    for (size_t i = 0; i < ntiles; ++i) tiles->visited[i].store(false, std::memory_order_relaxed);
    ray_tiles_ = std::move(tiles);
    if (ray_tiles_->asynchronous)
        ray_tiles_->worker = std::thread([this] { run_ray_worker(); });
}

void GridRouter::query_ray_tile(int n) {
    auto& t = *ray_tiles_;
    const int x0 = node_x(n) / tile_width * tile_width;
    const int y0 = node_y(n) / tile_width * tile_width;
    const int l = node_l(n);
    const size_t key = (size_t(l) * ((ny_+15)/16) + y0/16) * ((nx_+15)/16) + x0/16;
    if (t.visited[key].load(std::memory_order_relaxed) ||
        t.visited[key].exchange(true, std::memory_order_relaxed)) return;
    if (t.asynchronous) {
        {
            std::lock_guard lock(t.queue_mutex);
            if (t.stopping || t.pending.size() >= 64) {
                ++t.dropped;
                return;
            }
            t.pending.push_back(n);
            ++t.queued;
        }
        t.ready.notify_one();
        return;
    }
    std::lock_guard lock(t.dispatch);
    uint32_t count = 0;
    gather_ray_tile(n, count);
    publish_ray_batch(count);
}

void GridRouter::stop_ray_worker() {
    if (!ray_tiles_ || !ray_tiles_->worker.joinable()) return;
    auto& t = *ray_tiles_;
    {
        std::lock_guard lock(t.queue_mutex);
        t.stopping = true;
        t.pending.clear();
    }
    t.ready.notify_one();
    t.worker.join();
}

void GridRouter::run_ray_worker() {
    auto& t = *ray_tiles_;
    try {
        for (;;) {
            std::array<int, 4> tiles;
            size_t items = 0;
            {
                std::unique_lock lock(t.queue_mutex);
                t.ready.wait(lock, [&] { return t.stopping || !t.pending.empty(); });
                if (t.stopping) return;
                while (items < tiles.size() && !t.pending.empty()) {
                    tiles[items++] = t.pending.front();
                    t.pending.pop_front();
                }
            }
            uint32_t count = 0;
            for (size_t i = 0; i < items; ++i) gather_ray_tile(tiles[i], count);
            publish_ray_batch(count);
        }
    } catch (const std::exception& err) {
        // Unpublished cells remain unknown. The foreground can compute them.
        std::fprintf(stderr, "async RT worker failed: %s\n", err.what());
        std::lock_guard lock(t.queue_mutex);
        t.failed = t.stopping = true;
        t.pending.clear();
    }
}

void GridRouter::gather_ray_tile(int n, uint32_t& count) {
    auto& t = *ray_tiles_;
    const int x0 = node_x(n) / tile_width * tile_width;
    const int y0 = node_y(n) / tile_width * tile_width;
    const int l = node_l(n);
    for (int y = y0; y < std::min(y0+tile_width,ny_); ++y) {
        for (int x = x0; x < std::min(x0+tile_width,nx_); ++x) {
            const int slot = edge_slot_[idx(l,x,y)];
            if (slot < 0) continue;
            for (int d = 0; d < 8; ++d) {
                const int dx = kDx[d], dy = kDy[d];
                if (x+dx < 0 || y+dy < 0 || x+dx >= nx_ || y+dy >= ny_) continue;
                const size_t cache_key = size_t(slot)*8 + d;
                if (edge_val_[cache_key].load(std::memory_order_relaxed) != kUnknown) continue;
                if (count == PersistentRayIndex::capacity) {
                    publish_ray_batch(count);
                    count = 0;
                }
                t.cache_keys[count] = cache_key;
                t.rays[count++] = {{float(x*g_),float(y*g_),float(l),0},
                                   {float(dx*g_),float(dy*g_),0,0}};
            }
        }
    }
}

void GridRouter::publish_ray_batch(uint32_t count) {
    auto& t = *ray_tiles_;
    if (!count) return;
    t.index->query(t.rays.data(), count, t.possible.data());
    ++t.batches;
    t.probes += count;
    for (uint32_t i = 0; i < count; ++i) {
        if (!t.possible[i]) {
            auto& slot = edge_val_[t.cache_keys[i]];
            if (t.asynchronous) {
                int32_t expected = kUnknown;
                if (!slot.compare_exchange_strong(expected, kFree, std::memory_order_relaxed)) {
                    ++t.late;
                    if (expected != kFree) ++t.conflicts;
                    continue;
                }
            } else {
                slot.store(kFree, std::memory_order_relaxed);
            }
            ++t.free_edges;
        }
    }
}
} // namespace kr::grid_router
