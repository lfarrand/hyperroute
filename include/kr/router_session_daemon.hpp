// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace kr {
struct Board;
struct RouterOptions;
struct RouteResult;

enum class SessionExit { EndOfInput, Shutdown, Idle, BrokenPipe };

// One JSON object per line. The editor uses stdin pipes. Other streams must
// report available bytes via in_avail() and EOF via -1 (or be finite buffers).
SessionExit run_router_session(std::istream& input, std::ostream& output, int idle_timeout_ms = 300000);
int run_editor_session(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

namespace detail {
// Snapshot just before selection-dependent via access. Never retain a router,
// a page allocator, or a reference to the router's private board copy.
struct SessionGrid {
    struct Key {
        int nx, ny, layers, gap_reach;
        double x, y, pitch, width, clearance, excess;
        std::optional<std::vector<std::string>> access_selection;
        bool operator==(const Key&) const = default;
    };
    Key key{};
    std::vector<std::uint32_t> cells;
    std::vector<std::uint8_t> no_via;
    std::vector<float> gap;
    double min_radius = 0;
};

struct SessionGridRequest {
    const Board* board;
    const SessionGrid& previous;
    SessionGrid replacement;
    bool hit = false;
};

// Null outside the synchronous route_board call or for a derived board.
SessionGridRequest* session_grid_for(const Board* board);
RouteResult route_with_session_grid(SessionGridRequest& grid, const RouterOptions& options);
}  // namespace detail
}  // namespace kr
