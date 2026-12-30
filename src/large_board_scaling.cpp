// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/large_board_scaling.hpp"

#include <algorithm>
#include <barrier>
#include <bit>
#include <exception>
#include <limits>
#include <queue>
#include <thread>

#include "heuristic.hpp"
#include "kr/router.hpp"
#include "reverse_bar.hpp"
#include "scheduler.hpp"

namespace kr::detail {
namespace {

int squares(int n) { return n / 4 + (n % 4 != 0); }

std::size_t square_count(int layers, int nx, int ny) {
    if (layers <= 0 || nx <= 0 || ny <= 0 || layers > std::numeric_limits<int>::max() / nx / ny)
        throw std::invalid_argument("invalid coarse grid dimensions");
    return static_cast<std::size_t>(layers) * squares(nx) * squares(ny);
}

// Every binary32 edge >= 1 is an integer multiple of 2^-23. Accumulate in
// these units, rounding a path extension once to 24 significant bits, ties
// to even, just as in CoarseHeuristic. All comparisons and merges are integer.
using Distance = std::uint64_t;
constexpr Distance unit = Distance{1} << 23;
constexpr Distance infinity = std::numeric_limits<Distance>::max();

Distance extend(Distance d, float edge) {
    const auto increment = static_cast<Distance>(edge * unit);
    if (d >= infinity - increment) throw std::overflow_error("coarse path exceeds fixed point range");
    const auto sum = d + increment;
    const auto bits = std::bit_width(sum);
    if (bits <= 24) return sum;
    const Distance quantum = Distance{1} << (bits - 24);
    const auto remainder = sum & (quantum - 1);
    const auto floor = sum - remainder;
    if (remainder < quantum / 2 || (remainder == quantum / 2 && !(floor & quantum))) return floor;
    if (floor > infinity - quantum) throw std::overflow_error("rounded coarse path exceeds fixed point range");
    return floor + quantum;
}

using Entry = std::pair<Distance, std::size_t>;
struct Band {
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    std::vector<Entry> outgoing;
};

}  // namespace

SharedCoarseHeuristicTable::SharedCoarseHeuristicTable(int layers, int nx, int ny, std::vector<float> values)
    : layers_(layers), nx_(nx), ny_(ny), sx_(squares(nx)), sy_(squares(ny)), values_(std::move(values)) {}

SharedCoarseHeuristicTable::SharedCoarseHeuristicTable(CoarseHeuristic& dense, int layers, int nx, int ny)
    : SharedCoarseHeuristicTable(layers, nx, ny, {}) {
    const auto count = square_count(layers, nx, ny);
    if (!dense.active() || dense.shift() != 2 || dense.sx() != sx_ || dense.sy() != sy_)
        throw std::invalid_argument("expected an active matching B=4 heuristic");
    values_.reserve(count);
    for (int l = 0; l < layers; ++l)
        for (int y = 0; y < sy_; ++y)
            for (int x = 0; x < sx_; ++x) values_.push_back(dense.lookup(l, x * 4, y * 4));
}

CoarseMemory SharedCoarseHeuristicTable::memory() const noexcept {
    const auto shared = sizeof(*this) + values_.capacity() * sizeof(float);
    return {shared, sizeof(CoarseHeuristicView), shared + 16 * sizeof(CoarseHeuristicView)};
}

float CoarseHeuristicView::lookup(int layer, int x, int y) {
    if (layer < 0 || layer >= table_.layers_ || x < 0 || x >= table_.nx_ || y < 0 || y >= table_.ny_)
        throw std::out_of_range("coarse lookup outside grid");
    const auto index = (static_cast<std::size_t>(layer) * table_.sy_ + y / 4) * table_.sx_ + x / 4;
    const auto width = pages_.front().cells.size();
    const auto tag = index / width;
    auto& page = pages_[tag % pages_.size()];
    if (page.tag != tag) {
        const auto start = tag * width;
        std::copy_n(table_.values_.data() + start, std::min(width, table_.values_.size() - start), page.cells.data());
        page.tag = tag;
    }
    return page.cells[index % width];
}

SharedCoarseHeuristicTable build_coarse_heuristic_sharded(const CoarseGrid& grid, int num_shards) {
    const auto count = square_count(grid.layers, grid.nx, grid.ny);
    if (num_shards < 1 || num_shards > 8 || grid.costs.size() != count || grid.goals.empty() || grid.sources.empty())
        throw std::invalid_argument("invalid coarse costs, terminals or shard count");
    const int sx = squares(grid.nx), sy = squares(grid.ny);
    const int vx = sx + 1, vy = sy + 1;
    const auto plane = static_cast<std::size_t>(vx) * vy;
    const auto shards = static_cast<std::size_t>(std::min(num_shards, vy));
    std::vector<Band> bands(shards);
    std::vector<Distance> distance(plane * grid.layers, infinity);
    std::vector<std::uint8_t> source(distance.size());
    auto owner = [&](std::size_t v) { return (v % plane / vx) * shards / vy; };
    auto vertex = [&](int l, int x, int y) { return l * plane + static_cast<std::size_t>(y) * vx + x; };
    auto square = [&](int l, int x, int y) { return (static_cast<std::size_t>(l) * sy + y) * sx + x; };
    auto offer = [&](std::size_t v, Distance d) {
        if (d >= distance[v]) return;
        distance[v] = d;
        bands[owner(v)].queue.emplace(d, v);
    };
    auto mark = [&](int n, bool goal) {
        if (n < 0 || n >= grid.layers * grid.nx * grid.ny) throw std::out_of_range("invalid coarse terminal");
        const int l = n / grid.nx / grid.ny, x = n % grid.nx / 4, y = n / grid.nx % grid.ny / 4;
        for (int dy = 0; dy <= 1; ++dy)
            for (int dx = 0; dx <= 1; ++dx) {
                const auto v = vertex(l, x + dx, y + dy);
                if (goal) offer(v, 0);
                else source[v] = 1;
            }
    };
    for (int n : grid.sources) mark(n, false);
    for (int n : grid.goals) mark(n, true);

    // All layers of a corner row belong to one band. Never even read a
    // neighbouring band's mutable distances until the pool has joined.
    auto drain = [&](std::size_t, std::size_t b) {
        auto& band = bands[b];
        while (!band.queue.empty()) {
            const auto [du, u] = band.queue.top();
            band.queue.pop();
            if (du != distance[u]) continue;
            const int l = static_cast<int>(u / plane);
            const int x = static_cast<int>(u % vx), y = static_cast<int>(u % plane / vx);
            auto relax = [&](std::size_t v, float edge) {
                const auto d = extend(du, edge);
                if (owner(v) == b) offer(v, d);
                else band.outgoing.emplace_back(d, v);
            };
            for (int j = std::max(y - 1, 0); j <= std::min(y, sy - 1); ++j) {
                for (int i = std::max(x - 1, 0); i <= std::min(x, sx - 1); ++i) {
                    const auto cost = grid.costs[square(l, i, j)];
                    if (cost.step && (l >= 32 || !(grid.no_track_layers & (1u << l)))) {
                        const int w = std::min(4, grid.nx - 4 * i), h = std::min(4, grid.ny - 4 * j);
                        const int ox = i + (x == i), oy = j + (y == j);
                        relax(vertex(l, ox, y), static_cast<float>(w * cost.step));
                        relax(vertex(l, x, oy), static_cast<float>(h * cost.step));
                        relax(vertex(l, ox, oy), coarse_diag_len_dir(w, h, 1, 1, kHeurSqrt2F, 1) * cost.step);
                    }
                    if (!cost.via) continue;
                    for (int other = 0; other < grid.layers; ++other) {
                        if (other == l) continue;
                        const auto v = vertex(other, x, y);
                        if (source[v] || grid.costs[square(other, i, j)].step) relax(v, cost.via);
                    }
                }
            }
        }
    };
    WorkerPool pool(shards);
    do {
        pool.run(shards, drain, [] { return false; });
        for (auto& band : bands) {
            for (const auto& [d, v] : band.outgoing) offer(v, d);
            band.outgoing.clear();
        }
    } while (std::any_of(bands.begin(), bands.end(), [](const Band& b) { return !b.queue.empty(); }));

    std::vector<float> values(count, kHeurInf);
    for (int l = 0; l < grid.layers; ++l)
        for (int y = 0; y < sy; ++y)
            for (int x = 0; x < sx; ++x) {
                const auto v = vertex(l, x, y);
                const auto d = std::min({distance[v], distance[v + 1], distance[v + vx], distance[v + vx + 1]});
                if (d == infinity) continue;
                const float f = static_cast<float>(d) / unit;
                values[square(l, x, y)] = std::max(0.0f, f * kHeurRoundSlack - kHeurAbsSlack);
            }
    return SharedCoarseHeuristicTable(grid.layers, grid.nx, grid.ny, std::move(values));
}

OverlayRetries run_overlay_retries(bool enabled, const std::function<bool()>& search,
                                   const std::function<int()>& bar, const std::function<void()>& reset) {
    if (!enabled) {
        search();
        return {1, 0, false};
    }
    const auto run = run_forbid_rounds(kForbidRounds - 1, search, bar, reset);
    return {run.searches, run.barred_rounds, run.exhausted};
}

PortfolioThreadPoolRebalancer::Result PortfolioThreadPoolRebalancer::run(
    int workers, std::span<const std::size_t> widths, std::span<PortfolioAttemptReport> reports,
    const Work& work, const Commit& commit) {
    if (workers < 1 || workers > 32 || widths.empty() || widths.size() > 16 || reports.size() != widths.size() ||
        std::find(widths.begin(), widths.end(), 0) != widths.end())
        throw std::invalid_argument("invalid portfolio size, worker count or initial frontier");
    const auto n = widths.size();
    const auto w = static_cast<std::size_t>(workers);
    std::vector<std::size_t> remaining(widths.begin(), widths.end()), next(n);
    struct Slot {
        std::size_t attempt, unit = 0;
        std::exception_ptr error;
    };
    std::vector<Slot> slots(w, Slot{n, 0, {}});
    std::barrier fence(workers);
    bool stopping = false;
    auto execute = [&](std::size_t t) {
        auto& slot = slots[t];
        try {
            if (slot.attempt != n) work(slot.attempt, slot.unit);
        } catch (...) {
            slot.error = std::current_exception();
        }
    };
    // A fixed physical slot keeps its attempt until it finishes. Then it
    // joins the least represented live attempt, ties by index. Slot zero is
    // the caller. Only the coordinator writes assignments and commits.
    std::vector<std::jthread> threads;
    threads.reserve(w - 1);
    Result result;
    try {
        for (std::size_t t = 1; t < w; ++t) {
            threads.emplace_back([&, t] {
                for (;;) {
                    fence.arrive_and_wait();
                    if (stopping) return;
                    execute(t);
                    fence.arrive_and_wait();
                }
            });
        }
        std::size_t live = n;
        std::vector<std::size_t> assigned(n);
        while (live) {
            std::fill(assigned.begin(), assigned.end(), 0);
            auto assign = [&](Slot& s, std::size_t a) {
                s.attempt = a;
                s.unit = next[a]++;
                --remaining[a];
                ++assigned[a];
            };
            for (auto& s : slots) {
                if (s.attempt != n && remaining[s.attempt]) assign(s, s.attempt);
                else s.unit = static_cast<std::size_t>(-1);
            }
            for (auto& s : slots) {
                if (s.unit != static_cast<std::size_t>(-1)) continue;
                auto a = n;
                for (std::size_t i = 0; i < n; ++i)
                    if (remaining[i] && (a == n || assigned[i] < assigned[a])) a = i;
                if (a == n) {
                    s.attempt = n;
                    continue;
                }
                if (s.attempt != n && !next[s.attempt] && !remaining[s.attempt] && assigned[a])
                    ++result.reassigned_work_units;
                assign(s, a);
            }
            fence.arrive_and_wait();
            execute(0);
            fence.arrive_and_wait();
            for (const auto& s : slots)
                if (s.error) std::rethrow_exception(s.error);
            for (std::size_t a = 0; a < n; ++a) {
                if (remaining[a] || !next[a]) continue;
                auto& report = reports[a];
                report.index = static_cast<int>(a);
                remaining[a] = commit(a, report);
                // A commit can replace the whole report. Its identity still
                // belongs to the scheduler, including on an exact tie.
                report.index = static_cast<int>(a);
                next[a] = 0;
                if (!remaining[a]) --live;
            }
        }
    } catch (...) {
        // Missing participants must also leave the startup barrier if a
        // thread could not be created.
        for (auto i = threads.size() + 1; i < w; ++i) fence.arrive_and_drop();
        stopping = true;
        fence.arrive_and_wait();
        throw;
    }
    stopping = true;
    fence.arrive_and_wait();
    result.winner = std::min_element(reports.begin(), reports.end(), portfolio_better)->index;
    return result;
}

}  // namespace kr::detail
