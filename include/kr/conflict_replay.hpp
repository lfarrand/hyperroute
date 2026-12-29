// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstddef>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct Board;
struct Progress;
struct RouteResult;
struct RouterOptions;

namespace grid_router {
class GridRouter;
class AiRouteTrace;

// Item 553. These are grid indices. They cannot specify a wire or a via padstack.
struct ConflictCell {
    int layer, x, y, net;
    bool via;
    int competitors;  // Other nets only. Count each net once.
    auto operator<=>(const ConflictCell&) const = default;
};

class ConflictReplay {
public:
    static constexpr std::size_t max_cells = 65536;
    static constexpr int max_passes = 4096;

    ConflictReplay(std::string_view board_sha256, std::string_view rules_sha256,
                   std::size_t limit = max_cells);

    // One CLI route. Bind the options digest to the prepared item 209 grid.
    RouteResult route(const Board& board, const RouterOptions& options, AiRouteTrace* trace = nullptr);

    // Call from the progress function of one GridRouter on its routing thread.
    void observe(const GridRouter& router, const Progress& progress);
    void write_json(std::ostream& out) const;
    std::size_t storage_bytes() const;
    std::span<const ConflictCell> cells(int pass) const;
    bool complete(int pass) const;

private:
    struct Pass {
        std::size_t begin, count;
        bool complete;
        bool truncated;
    };
    std::string board_, rules_;
    std::size_t limit_;
    int last_pass_ = 0;
    bool truncated_ = false;
    std::vector<Pass> passes_;
    std::vector<ConflictCell> cells_;
};
}  // namespace grid_router
}  // namespace kr
