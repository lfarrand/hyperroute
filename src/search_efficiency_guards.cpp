// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/search_efficiency_guards.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>

namespace kr {
namespace {
constexpr int largest = std::numeric_limits<int>::max();

void validate(const SearchLattice& g, int v) {
    if (v < 0 || v >= g.width*g.height*g.layers ||
        g.cells.size() != static_cast<std::size_t>(g.width*g.height*g.layers))
        throw std::invalid_argument("invalid lattice site");
}

int x(const SearchLattice& g, int v) { return v % g.width; }
int y(const SearchLattice& g, int v) { return v / g.width % g.height; }
int z(const SearchLattice& g, int v) { return v / (g.width * g.height); }

bool contains(SearchWindow w, int col, int row) {
    return col >= w.left && col <= w.right && row >= w.top && row <= w.bottom;
}

SearchWindow around(SearchWindow box, SearchWindow bounds, int margin) {
    return {std::max(box.left - margin, bounds.left), std::max(box.top - margin, bounds.top),
            box.right + std::min(margin, bounds.right - box.right),
            box.bottom + std::min(margin, bounds.bottom - box.bottom)};
}

int count(SearchWindow w, int layers) {
    return (w.right - w.left + 1) * (w.bottom - w.top + 1) * layers;
}
}  // namespace

SearchLattice::SearchLattice(int cols, int rows, int planes)
    : width(cols), height(rows), layers(planes) {
    if (cols <= 0 || rows <= 0 || planes <= 0 || cols > largest / rows / planes)
        throw std::invalid_argument("invalid lattice dimensions");
    cells.resize(static_cast<std::size_t>(cols * rows * planes));
}

void SearchLattice::add_link(int a, int b) {
    validate(*this, a);
    validate(*this, b);
    for (auto [u,v] : {std::pair{a,b}, std::pair{b,a}}) {
        auto& list = jumps[u];
        list.insert(std::lower_bound(list.begin(), list.end(), v), v);
    }
}

std::span<const int> SearchLattice::links(int site) const {
    auto it = jumps.find(site);
    if (it == jumps.end()) return {};
    return it->second;
}

SearchDirection choose_search_direction(const SearchLattice& g, std::span<const int> sources,
                                        std::span<const int> targets, int radius) {
    if (radius < 0 || sources.empty() || targets.empty()) throw std::invalid_argument("invalid crowding inputs");
    auto score = [&](std::span<const int> set) {
        std::uint64_t total = 0;
        const SearchWindow bounds{0, 0, g.width-1, g.height-1};
        for (std::size_t i = 0; i < set.size(); ++i) {
            const int site = set[i];
            validate(g, site);
            const int cx = x(g,site), cy = y(g,site);
            const auto box = around({cx,cy,cx,cy}, bounds, radius);
            for (int row = box.top; row <= box.bottom; ++row) {
                for (int col = box.left; col <= box.right; ++col) {
                    // Count overlapping neighbourhoods only once without a board-sized bitmap.
                    auto covered = [&](int v) {
                        return z(g,v) == z(g,site) && std::abs(x(g,v)-col) <= radius &&
                               std::abs(y(g,v)-row) <= radius;
                    };
                    if (std::any_of(set.begin(), set.begin() + i, covered)) continue;
                    auto c = g.cells[(z(g,site)*g.height + row)*g.width + col];
                    total += static_cast<unsigned>(c.blocked) + c.congestion;
                }
            }
        }
        return total;
    };
    SearchDirection d{score(sources), score(targets)};
    d.reverse = d.target_score > d.source_score ||
                (d.target_score == d.source_score &&
                 *std::min_element(targets.begin(),targets.end()) < *std::min_element(sources.begin(),sources.end()));
    return d;
}

bool SearchMemoryBudget::allocate(const SearchLattice& g, SearchWindow bounds,
                                  std::span<const int> sources, std::span<const int> targets) {
    states.reset();
    profile = {};
    headings = 0;
    lattice = nullptr;
    window = {};
    if (sources.empty() || targets.empty() || bounds.left < 0 || bounds.top < 0 ||
        bounds.right >= g.width || bounds.bottom >= g.height) return false;
    SearchWindow box{bounds.right,bounds.bottom,bounds.left,bounds.top};
    for (auto set : {sources, targets}) {
        for (int v : set) {
            validate(g,v);
            if (!contains(bounds,x(g,v),y(g,v))) return false;
            box = {std::min(box.left,x(g,v)), std::min(box.top,y(g,v)),
                   std::max(box.right,x(g,v)), std::max(box.bottom,y(g,v))};
        }
    }
    const auto capacity = std::min<std::uint64_t>(largest, max_search_bytes / sizeof(GuardSearchState));
    auto allocate_table = [&](SearchWindow area, int directions, MemoryStage stage) {
        const auto slots = static_cast<std::uint64_t>(count(area,g.layers)) * directions;
        if (slots > capacity) return false;
        states.reset(new (std::nothrow) GuardSearchState[slots]{});
        if (!states) return false;
        headings = directions;
        window = area;
        lattice = &g;
        profile.stage = stage;
        profile.peak_bytes = slots * sizeof(GuardSearchState);
        return true;
    };
    if (allocate_table(bounds,8,MemoryStage::Full8Dir) ||
        allocate_table(bounds,4,MemoryStage::Compact4Dir) ||
        allocate_table(bounds,1,MemoryStage::Undirected)) return true;
    // Largest symmetric margin that fits, clipped to the original window.
    int lo = 0, hi = std::max(g.width,g.height);
    while (hi - lo > 1) {
        const int mid = lo + (hi-lo)/2;
        if (static_cast<std::uint64_t>(count(around(box,bounds,mid),g.layers)) <= capacity) lo = mid;
        else hi = mid;
    }
    return allocate_table(around(box,bounds,lo),1,MemoryStage::WindowBounded);
}

int SearchMemoryBudget::index(const SearchLattice& g, int site, int direction) const {
    validate(g,site);
    if (!states || lattice != &g || !contains(window,x(g,site),y(g,site)) || direction < 0 || direction >= 8)
        throw std::out_of_range("outside search allocation");
    const int row = z(g,site) * (window.bottom - window.top + 1) + (y(g,site) - window.top);
    return (row * (window.right - window.left + 1) + (x(g,site) - window.left)) * headings +
           direction % headings;
}

Reachability check_two_sided_reachability(const SearchLattice& g, std::span<const int> sources,
                                         std::span<const int> targets, SearchMemoryBudget& memory,
                                         std::uint64_t expansions, std::uint64_t threshold,
                                         std::uint64_t control_expansions) {
    auto& profile = memory.profile;
    if (expansions < threshold || profile.checked || !memory.states || sources.empty() || targets.empty())
        return Reachability::Skipped;
    auto state = [&](int v) -> GuardSearchState& { return memory.states[memory.index(g,v,0)]; };
    struct Frontier { int head = -1, tail = -1, size = 0; };
    Frontier queues[2];
    auto visit = [&](int v, int side) {
        auto& mark = state(v);
        if (g.cells[v].blocked) return false;
        if (mark.bfs_side) return mark.bfs_side != side+1;
        auto& q = queues[side];
        mark.bfs_side = static_cast<std::uint8_t>(side+1);
        mark.bfs_next = -1;
        if (q.size) state(q.tail).bfs_next = v;
        else q.head = v;
        q.tail = v;
        ++q.size;
        return false;
    };
    profile.checked = true;
    for (int v : sources) visit(v,0);
    for (int v : targets) if (visit(v,1)) return Reachability::Connected;
    constexpr int dx[] = {1,1,0,-1,-1,-1,0,1}, dy[] = {0,1,1,1,0,-1,-1,-1};
    int tie = 0;
    while (queues[0].size && queues[1].size) {
        const int side = queues[0].size == queues[1].size ? tie : (queues[0].size < queues[1].size ? 0 : 1);
        tie = 1-side;
        auto& q = queues[side];
        const int breadth = q.size;
        for (int i = 0; i < breadth; ++i) {
            const int v = q.head;
            q.head = state(v).bfs_next;
            --q.size;
            ++profile.bfs_expansions;
            for (int d = 0; d < 8; ++d) {
                const int col = x(g,v)+dx[d], row = y(g,v)+dy[d];
                if (!contains(memory.window,col,row)) continue;
                const int u = (z(g,v)*g.height + row)*g.width + col;
                // Only omit an edge forbidden in BOTH directions.
                if ((g.cells[v].forbidden & (1 << d)) && (g.cells[u].forbidden & (1 << ((d+4)%8)))) continue;
                if (visit(u,side)) return Reachability::Connected;
            }
            for (int u : g.links(v))
                if (contains(memory.window,x(g,u),y(g,u)) && visit(u,side)) return Reachability::Connected;
        }
    }
    ++profile.reachability_aborts;
    if (control_expansions > expansions) profile.expansions_saved += control_expansions - expansions;
    return Reachability::Disconnected;
}

std::string SearchGuardProfile::json() const {
    constexpr const char* names[] = {"Full8Dir","Compact4Dir","Undirected","WindowBounded","RefusedOverBudget"};
    return std::string("{\"stage\":\"") + names[static_cast<int>(stage)] +
           "\",\"peak_bytes\":" + std::to_string(peak_bytes) +
           ",\"reachability_aborts\":" + std::to_string(reachability_aborts) +
           ",\"expansions_saved\":" + std::to_string(expansions_saved) +
           ",\"bfs_expansions\":" + std::to_string(bfs_expansions) + "}";
}
}  // namespace kr
