// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <vector>

namespace kr::longtail {

using Id = std::uint32_t;
using Cost = std::uint64_t;
struct Net {
    Id net_id, pins, hpwl, previous_expansions;
    Cost estimated_work() const { return Cost(pins) * hpwl + previous_expansions; }
};
struct Route {
    Id net_id;
    std::vector<Id> path;
    Cost work;
    bool operator==(const Route&) const = default;
};
struct Wave {
    std::vector<Id> dispatch;
    std::vector<Route> committed;
    std::vector<Cost> worker_work;
    // Work-unit simulation. Each worker starts its queue at zero.
    double mean_worker_utilization() const;
};
enum class Order { Lpt, Canonical };
// The callback reads only the frozen snapshot. Consume committed after the join.
Wave route_wave(std::span<const Net> nets, std::size_t workers, const std::function<Route(const Net&)>& route,
                Order order = Order::Lpt);

struct Edge {
    Id to;
    Id cost;
};
// Undirected graph with strictly positive costs. Include both directions for each edge.
// A lower bound per node to each endpoint must be consistent and zero at that endpoint.
struct Graph {
    std::vector<std::vector<Edge>> edges;
    std::vector<Id> to_source, to_target;
};
struct Search {
    Cost cost = UINT64_MAX;
    std::vector<Id> path;
    Cost forward{}, backward{};
    bool parallel{};
};
// Choose the minimum (total cost, larger half cost, meeting ID), then the
// lowest predecessor ID on each tight edge towards each root.
// Switch at a bucket boundary after this many combined expansions. Zero starts with two workers,
// UINT64_MAX runs the same bucket sequence on one thread.
Search bidirectional(const Graph& graph, Id source, Id target, Cost threshold = 50000);

struct Occupant {
    Id net_class, cell, owner;
};
struct Reads {
    Cost hits{}, misses{};
};
// Populate once with all (query class, obstructed cell, owner) triples after clearance
// expansion. A private Reads per search keeps the shared bitplanes immutable.
class Occupancy {
   public:
    Occupancy(Id classes, Id cells, std::span<const Occupant> occupied);
    bool blocked(Id net_class, Id cell, Id self, Reads& reads) const;
    std::size_t words_per_class() const { return stride_; }

   private:
    Id cells_;
    std::size_t stride_;
    std::vector<Cost> planes_;
    // Sparse masks for cells blocked exclusively by a single owner.
    std::map<std::pair<Id, std::size_t>, Cost> exclusive_;
};

}  // namespace kr::longtail
