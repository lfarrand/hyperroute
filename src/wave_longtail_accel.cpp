// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/wave_longtail_accel.hpp"

#include <algorithm>
#include <barrier>
#include <exception>
#include <numeric>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace kr::longtail {

double Wave::mean_worker_utilization() const {
    if (worker_work.empty()) return 0;
    const auto peak = *std::max_element(worker_work.begin(), worker_work.end());
    if (!peak) return 0;
    return std::accumulate(worker_work.begin(), worker_work.end(), 0.0) /
           (static_cast<double>(peak) * static_cast<double>(worker_work.size()));
}

Wave route_wave(std::span<const Net> nets, std::size_t workers, const std::function<Route(const Net&)>& route,
                Order order) {
    if (!workers) throw std::invalid_argument("wave requires a worker");
    Wave result;
    result.worker_work.resize(workers);
    result.committed.resize(nets.size());
    std::vector<Net> sorted(nets.begin(), nets.end());
    std::sort(sorted.begin(), sorted.end(), [](const Net& a, const Net& b) { return a.net_id < b.net_id; });
    for (std::size_t i = 1; i < sorted.size(); ++i)
        if (sorted[i - 1].net_id == sorted[i].net_id) throw std::invalid_argument("duplicate net id");

    std::vector<std::size_t> slots(nets.size());
    std::iota(slots.begin(), slots.end(), std::size_t{});
    if (order == Order::Lpt) {
        std::stable_sort(slots.begin(), slots.end(), [&](auto a, auto b) {
            return sorted[a].estimated_work() > sorted[b].estimated_work();
        });
    }

    // List scheduling with a deterministic worker-index tie. OS scheduling cannot
    // change the queues or the slots that receive the results.
    std::vector<Cost> load(workers);
    std::vector<std::vector<std::size_t>> queues(workers);
    for (auto slot : slots) {
        const auto w = static_cast<std::size_t>(std::min_element(load.begin(), load.end()) - load.begin());
        const auto estimate = std::max<Cost>(1, sorted[slot].estimated_work());
        if (estimate > UINT64_MAX - load[w]) throw std::overflow_error("wave estimate");
        load[w] += estimate;
        queues[w].push_back(slot);
        result.dispatch.push_back(sorted[slot].net_id);
    }

    std::vector<std::exception_ptr> errors(workers);
    {
        std::vector<std::jthread> pool;
        for (std::size_t w = 0; w < workers; ++w) {
            if (queues[w].empty()) continue;
            pool.emplace_back([&, w] {
                try {
                    for (auto slot : queues[w]) {
                        auto& output = result.committed[slot];
                        output = route(sorted[slot]);
                        if (output.net_id != sorted[slot].net_id) throw std::logic_error("wrong net id");
                        if (output.work > UINT64_MAX - result.worker_work[w]) throw std::overflow_error("wave work");
                        result.worker_work[w] += output.work;
                    }
                } catch (...) {
                    errors[w] = std::current_exception();
                }
            });
        }
    }
    for (const auto& error : errors)
        if (error) std::rethrow_exception(error);
    return result;
}

namespace {
struct Front {
    std::vector<Cost> distance;
    std::vector<Id> parent;
    const std::vector<Id>& h;
    std::map<Cost, std::set<Id>> buckets;
    std::vector<Id> changed;
    Cost expansions{};
    std::exception_ptr error;

    Front(Id root, const std::vector<Id>& heuristic)
        : distance(heuristic.size(), UINT64_MAX), parent(heuristic.size(), UINT32_MAX), h(heuristic) {
        distance[root] = 0;
        buckets[h[root]].insert(root);
    }

    // Meet-in-the-middle priority. At a solution cost C only vertices with
    // g <= C/2 and g+h <= C still need expansion. Every shortest path has
    // either a midpoint vertex or a crossing edge between the two halves.
    Cost priority(Id u) const {
        const auto g = distance[u];
        return std::max(g + h[u], g > UINT64_MAX / 2 ? UINT64_MAX : 2 * g);
    }

    Cost minimum() const { return buckets.empty() ? UINT64_MAX : buckets.begin()->first; }

    void advance(const Graph& graph, Cost limit) noexcept {
        try {
            changed.clear();
            if (buckets.empty() || minimum() > limit) return;
            const Cost key = minimum();
            auto& nodes = buckets.begin()->second;
            // A consistent heuristic can yield zero reduced cost. Drain all new
            // entries at this key before publishing the bucket to the other side.
            while (!nodes.empty()) {
                const Id u = *nodes.begin();
                nodes.erase(nodes.begin());
                if (priority(u) != key) continue;
                ++expansions;
                changed.push_back(u);
                for (auto [v, weight] : graph.edges[u]) {
                    const Cost next = distance[u] + weight;
                    if (next < distance[v]) {
                        distance[v] = next;
                        parent[v] = u;
                        buckets[priority(v)].insert(v);
                        // A crossing edge can reach a node beyond the midpoint.
                        // Publish the label even if this side never expands it.
                        changed.push_back(v);
                    } else if (next == distance[v] && u < parent[v]) {
                        parent[v] = u;
                    }
                }
            }
            buckets.erase(buckets.begin());
        } catch (...) {
            error = std::current_exception();
        }
    }
};
}  // namespace

Search bidirectional(const Graph& graph, Id source, Id target, Cost threshold) {
    const auto n = graph.edges.size();
    if (source >= n || target >= n || n > UINT32_MAX || graph.to_source.size() != n || graph.to_target.size() != n ||
        graph.to_source[source] || graph.to_target[target]) throw std::invalid_argument("invalid search endpoints");
    for (std::size_t u = 0; u < n; ++u) {
        for (auto [v, cost] : graph.edges[u]) {
            if (v >= n || !cost || graph.to_target[u] > Cost(cost) + graph.to_target[v] ||
                graph.to_source[u] > Cost(cost) + graph.to_source[v])
                throw std::invalid_argument("invalid edge or inconsistent bound");
        }
    }
    Front f(source, graph.to_target), b(target, graph.to_source);
    Search result;
    Id meeting = UINT32_MAX;
    Cost radius = UINT64_MAX;
    auto finish_bucket = [&] {
        if (f.error || b.error) return true;
        // Compare both endpoints of crossing edges. Drain equal-cost buckets
        // before choosing the closest midpoint, then the smallest node ID.
        for (const auto* side : {&f, &b}) {
            for (Id u : side->changed) {
                const auto a = f.distance[u], z = b.distance[u];
                if (a == UINT64_MAX || z == UINT64_MAX || a > UINT64_MAX - z) continue;
                const auto candidate = std::tuple{a + z, std::max(a, z), u};
                if (candidate < std::tie(result.cost, radius, meeting))
                    std::tie(result.cost, radius, meeting) = candidate;
            }
        }
        if (meeting == UINT32_MAX) return f.buckets.empty() || b.buckets.empty();
        return f.minimum() > result.cost && b.minimum() > result.cost;
    };

    for (;;) {
        if (threshold == 0 || f.expansions + b.expansions > threshold) {
            result.parallel = true;
            bool done = false;
            std::barrier sync(2);
            // The caller owns f. The helper owns b. Neither reads the other
            // frontier while its owner is advancing or modifying its labels.
            std::jthread helper([&] {
                do {
                    b.advance(graph, result.cost);
                    sync.arrive_and_wait();
                    sync.arrive_and_wait();
                } while (!done);
            });
            do {
                f.advance(graph, result.cost);
                sync.arrive_and_wait();
                done = finish_bucket();
                sync.arrive_and_wait();
            } while (!done);
            break;
        }
        f.advance(graph, result.cost);
        b.advance(graph, result.cost);
        if (finish_bucket()) break;
    }
    if (f.error) std::rethrow_exception(f.error);
    if (b.error) std::rethrow_exception(b.error);
    result.forward = f.expansions;
    result.backward = b.expansions;
    if (meeting != UINT32_MAX) {
        for (Id u = meeting; u != UINT32_MAX; u = f.parent[u]) result.path.push_back(u);
        std::reverse(result.path.begin(), result.path.end());
        for (Id u = b.parent[meeting]; u != UINT32_MAX; u = b.parent[u]) result.path.push_back(u);
    }
    return result;
}

Occupancy::Occupancy(Id classes, Id cells, std::span<const Occupant> occupied)
    : cells_(cells), stride_(cells / 64 + (cells % 64 != 0)) {
    if (stride_ && classes > planes_.max_size() / stride_) throw std::length_error("occupancy dimensions");
    planes_.resize(classes * stride_);
    std::vector<Occupant> sorted(occupied.begin(), occupied.end());
    std::sort(sorted.begin(), sorted.end(), [](const Occupant& a, const Occupant& b) {
        return std::tie(a.net_class, a.cell, a.owner) < std::tie(b.net_class, b.cell, b.owner);
    });
    for (std::size_t i = 0; i < sorted.size();) {
        const auto [cls, cell, owner] = sorted[i];
        if (cls >= classes || cell >= cells) throw std::out_of_range("occupant");
        const auto word = cls * stride_ + cell / 64;
        const auto bit = Cost{1} << (cell % 64);
        planes_[word] |= bit;
        do {
            ++i;
        } while (i < sorted.size() && sorted[i].net_class == cls && sorted[i].cell == cell);
        if (sorted[i - 1].owner == owner) exclusive_[{owner, word}] |= bit;
    }
}

bool Occupancy::blocked(Id net_class, Id cell, Id self, Reads& reads) const {
    if (cell >= cells_ || net_class >= planes_.size() / stride_) {
        ++reads.misses;
        throw std::out_of_range("wave lookup");
    }
    ++reads.hits;
    const auto word = net_class * stride_ + cell / 64;
    const auto bit = Cost{1} << (cell % 64);
    if (!(planes_[word] & bit)) return false;
    const auto it = exclusive_.find({self, word});
    return it == exclusive_.end() || !(it->second & bit);
}

}  // namespace kr::longtail
