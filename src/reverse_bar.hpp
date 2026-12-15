// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Internal: the pure parts of the reverse-conflict re-search (see GridRouter's
// bar_reverse_conflicts and the second chance in router_endgame.cpp). A penalised search can find a
// path whose own vertices are clean but which lies inside a wider net's padded conflict disk:
// that net's disk reaches further than this net's own. Its cells near the wider net's
// conflicting vertices are barred and the search is run again, a bounded number of times.
// Kept here, free of the router's state, so the edge cases are unit-tested directly.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <set>
#include <vector>

namespace kr::detail {

// Re-searches after barring a wider net's clearance, per second-chance pass.
inline constexpr int kForbidRounds = 6;

// A vertex of another net that a just-routed path pushed into conflict.
struct ReverseHit {
    int node = 0;   // grid node, layer-major: l * nx * ny + y * nx + x
    int reach = 0;  // Chebyshev distance, in cells, within which a path cell is barred
    bool via = false;  // a via of its net: its copper is on every layer
};

// Start a new generation of a mark array (a cell is marked when its value equals `gen`).
// `size` zeroed marks are allocated on first use; when the counter wraps to zero every mark
// is cleared and the count restarts at 1, so no stale mark survives the wrap.
// `Marks` is a vector of uint32_t with any allocator: the array keeps the one it has.
template <class Marks>
void next_generation(Marks& marks, uint32_t& gen, std::size_t size) {
    if (marks.empty()) marks.assign(size, 0);
    if (++gen == 0) {
        marks.assign(marks.size(), 0);
        gen = 1;
    }
}

// Bars the vertices of a net's connections (`conns`, each with a `nodes` list) that lie within
// a hit's reach: on the hit's layer, or on any layer when the path vertex or the hit is a via.
// The net's own pad terminals (`terms`) stay open, and a vertex already barred in this
// generation is not counted again. Returns the number of vertices newly barred.
template <class Conns, class Marks>
int bar_near_hits(int nx, int ny, const Conns& conns, const std::set<int>& terms, const std::vector<ReverseHit>& hits,
                  Marks& marks, uint32_t gen) {
    if (hits.empty()) return 0;
    const int plane = nx * ny;
    auto lay = [&](int n) { return n / plane; };
    auto px = [&](int n) { return n % nx; };
    auto py = [&](int n) { return (n / nx) % ny; };
    auto is_marked = [&](std::size_t idx) -> bool {
        if constexpr (requires { marks.get_idx(idx); }) return marks.get_idx(idx) == gen;
        else return marks[idx] == gen;
    };
    auto set_mark = [&](std::size_t idx) {
        if constexpr (requires { marks.mut_idx(idx); }) marks.mut_idx(idx) = gen;
        else marks[idx] = gen;
    };
    int barred = 0;
    for (const auto& c : conns) {
        const auto& nodes = c.nodes;
        for (std::size_t k = 0; k < nodes.size(); ++k) {
            const int u = nodes[k];
            if (terms.count(u) || is_marked(static_cast<std::size_t>(u))) continue;
            const int l = lay(u), x = px(u), y = py(u);
            const bool via = (k + 1 < nodes.size() && lay(nodes[k + 1]) != l) || (k > 0 && lay(nodes[k - 1]) != l);
            for (const auto& h : hits) {
                // Another layer only through a via: this net's, or (stamped on every layer)
                // the other net's.
                if (!via && lay(h.node) != l && !h.via) continue;
                if (std::max(std::abs(px(h.node) - x), std::abs(py(h.node) - y)) > h.reach) continue;
                set_mark(static_cast<std::size_t>(u));
                ++barred;
                break;
            }
        }
    }
    return barred;
}

// Whether a sharing-allowed search that failed to reach a pad may record the pad as boxed in
// (NetState::unreachable, which later passes skip and the report calls "boxed in"). Not when
// cells were barred in the current series: the temporary bar, not the board, may be what cut
// the pad off, and the flag would outlive it if the rest of the result is kept.
inline bool may_mark_unreachable(bool hard, bool forbid_on, bool barred_any) {
    return !hard && !(forbid_on && barred_any);
}

// How one series of re-searches went.
struct ForbidRun {
    int searches = 0;        // searches run, the first included
    int barred_rounds = 0;   // re-searches that followed a bar
    bool exhausted = false;  // the last search still pushed a wider net into conflict
};

// Runs `search` (returns true when it routed more than before, so its path is worth checking),
// then `bar` (stamps the result, bars the cells near the wider nets it pushed into conflict and
// returns how many) and `reset` (puts the net back as it was before the search), until a
// search gains nothing, nothing more is barred, or `max_retries` re-searches have been run.
// After the last allowed re-search `bar` is still called, only to tell whether the series ran
// out; the marks it sets are not used, because the caller turns barring off afterwards.
template <class Search, class Bar, class Reset>
ForbidRun run_forbid_rounds(int max_retries, Search&& search, Bar&& bar, Reset&& reset) {
    ForbidRun r;
    for (int round = 0;; ++round) {
        ++r.searches;
        if (!search()) break;
        const int barred = bar();
        if (barred == 0) break;
        if (round >= max_retries) {
            r.exhausted = true;
            break;
        }
        ++r.barred_rounds;
        reset();
    }
    return r;
}

}  // namespace kr::detail
