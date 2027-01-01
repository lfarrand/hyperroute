// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct RouteSite {
    std::int64_t x_nm = 0, y_nm = 0;
    int layer = 0;
    bool operator==(const RouteSite&) const = default;
};

// Local search graph. Capacities are usable diameters after the required
// clearances, at fixed geometry and at removable copper respectively.
// Edges are undirected legal moves. Include intervening pinch sites as vertices.
struct PassageCell {
    RouteSite site;
    int fixed_nm, movable_nm;
    std::vector<std::size_t> neighbours;
};
enum class ProbeStatus { Unknown, Measured };
enum class BlockerCause { Unknown, FixedGap, ContestedCopper, FitsLocally };
struct PassageProbe {
    ProbeStatus status = ProbeStatus::Unknown;
    int widest_gap_fixed_only_nm = -1, widest_gap_all_copper_nm = -1;
    RouteSite fixed_site, all_site;
    BlockerCause cause = BlockerCause::Unknown;
    bool operator==(const PassageProbe&) const = default;
};
// Budget counts settled vertices across both searches. A clipped window
// or incomplete search yields no width claim, even if one search finished.
PassageProbe probe_passage(std::span<const PassageCell> cells, std::size_t start, std::size_t goal,
                           int required_nm, std::size_t budget, bool clipped = false);

class HeatGrid {
public:
    HeatGrid(int columns, int rows);
    void add(int x, int y, std::int64_t expansions, std::int64_t history);
    // Bin an original search-grid cell, including partial edge bins.
    void add_cell(int x, int y, int grid_width, int grid_height, std::int64_t expansions, std::int64_t history);
    std::vector<int> normalized(bool history) const; // sqrt, 0..255 per channel
    int columns() const { return columns_; }
    int rows() const { return rows_; }
    const auto& counts(bool history) const { return history ? history_ : expansions_; }
    bool operator==(const HeatGrid&) const = default;
private:
    int columns_ = 0, rows_ = 0;
    std::vector<std::int64_t> expansions_, history_;
};

enum class RouteEventKind { AttemptStart, RejectedPath, BlockerSite, PassSnapshot, Verdict, OverflowResync, End };
enum class AttemptOutcome { None, Failed, Improved, BudgetExhausted, Success };
struct RouteEvent {
    std::int64_t seq = 0;
    RouteEventKind kind = RouteEventKind::AttemptStart;
    int net = -1, attempt = 0, pass = 0;
    std::int64_t expansions = 0;
    AttemptOutcome outcome = AttemptOutcome::None;
    PassageProbe probe;
    std::vector<RouteSite> path;
    std::optional<HeatGrid> heat;
    bool operator==(const RouteEvent&) const = default;
};

// Single ordered producer (after canonical worker reduction), single viewer.
// No compression, file IO, locks or waits on the routing thread. A failed
// publish consumes its sequence number. Even a dropped tail is observable.
class RouteEventQueue {
public:
    explicit RouteEventQueue(std::size_t capacity);
    bool publish(RouteEvent event) noexcept;
    std::optional<RouteEvent> poll();
private:
    std::vector<RouteEvent> ring_;
    std::atomic<std::size_t> head_{0}, tail_{0};
    std::atomic<std::int64_t> published_{0};
    std::int64_t issued_ = 0, consumed_ = 0;
};

// Owned entirely by the viewer. A resync marker takes the last missing
// sequence number. Request a full snapshot before applying further deltas.
class StallFreeze {
public:
    StallFreeze(unsigned failures, std::size_t capacity);
    void receive(const RouteEvent&);
    bool single_step();
    bool seek(std::int64_t seq);
    std::optional<RouteEvent> dismiss_and_catch_up();
    bool frozen() const { return frozen_; }
    const RouteEvent& display() const { return display_; }
    // Held across the verdict, even if buffered input evicts the path.
    const std::optional<RouteEvent>& rejected_path() const { return rejected_; }
    const std::optional<RouteEvent>& last_gap() const { return gap_; }
private:
    unsigned threshold_, streak_ = 0;
    std::size_t capacity_;
    std::deque<RouteEvent> ring_;
    RouteEvent display_;
    bool frozen_ = false;
    void show(const RouteEvent&);
    std::optional<RouteEvent> gap_, rejected_;
};

struct ReplayLog {
    std::vector<RouteEvent> events;
    std::vector<std::size_t> offsets; // byte positions for independent frame reads
    bool truncated = false;
    bool invalid = false;
};
// --live-record appends one returned frame at a time to a binary file.
// --live-replay can start at any recorded offset. Without KR_HAS_ZSTD
// the same canonical JSONL is written uncompressed. Reader auto-detects.
std::string replay_frame(const RouteEvent&, bool compress = true);
ReplayLog read_replay(std::string_view bytes, std::size_t* consumed = nullptr);
bool replay_stream(std::istream& in, std::ostream& out, std::ostream& err);
}  // namespace kr
