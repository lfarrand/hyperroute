// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace kr {

// Dense layer-major lattice, then row-major. A free site admits all eight
// planar neighbours unless its direction mask forbids the step (E, SE, ...).
// Include every legal via/jump in links. This undirected relaxation must be
// a superset of the strict search in the same window.
struct SearchCell {
    bool blocked = false;
    std::uint8_t forbidden = 0;
    std::uint16_t congestion = 0;
};
struct SearchLattice {
    const int width, height, layers;
    std::vector<SearchCell> cells;
    SearchLattice(int width, int height, int layers);
    void add_link(int a, int b);
    std::span<const int> links(int site) const;
private:
    std::map<int, std::vector<int>> jumps;
};
struct SearchWindow {
    int left, top, right, bottom; // inclusive, all layers
    bool operator==(const SearchWindow&) const = default;
};
struct SearchDirection {
    std::uint64_t source_score = 0, target_score = 0;
    bool reverse = false;
};

SearchDirection choose_search_direction(const SearchLattice&, std::span<const int> sources,
                                        std::span<const int> targets, int radius);

enum class MemoryStage { Full8Dir, Compact4Dir, Undirected, WindowBounded, RefusedOverBudget };

// A fixed indexed heap has one slot per state. Open entries are updated
// in place. Reachability uses independent scratch in the same allocation.
struct GuardSearchState {
    std::uint64_t cost;
    int parent, heap_index, heap_entry;
    int bfs_next;
    std::uint8_t closed, bfs_side;
};

struct SearchGuardProfile {
    MemoryStage stage = MemoryStage::RefusedOverBudget;
    std::uint64_t peak_bytes = 0, reachability_aborts = 0, expansions_saved = 0, bfs_expansions = 0;
    bool checked = false;
    std::string json() const;
};

struct SearchMemoryBudget {
    std::uint64_t max_search_bytes;
    SearchWindow window{};
    int headings = 0;
    SearchGuardProfile profile;
    std::unique_ptr<GuardSearchState[]> states;
    const SearchLattice* lattice = nullptr;

    explicit SearchMemoryBudget(std::uint64_t cap) : max_search_bytes(cap) {}
    // One instance per search. All terminals must be in the requested window.
    bool allocate(const SearchLattice&, SearchWindow, std::span<const int> sources,
                  std::span<const int> targets);
    int index(const SearchLattice&, int site, int direction) const;
};

enum class Reachability { Skipped, Connected, Disconnected };

// Call at each strict expansion. The optional control count is the actual
// expansion count of an equivalent unguarded run, never an unused budget.
Reachability check_two_sided_reachability(const SearchLattice&, std::span<const int> sources,
                                         std::span<const int> targets, SearchMemoryBudget&,
                                         std::uint64_t expansions, std::uint64_t threshold = 100'000,
                                         std::uint64_t control_expansions = 0);

}  // namespace kr
