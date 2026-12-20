#pragma once
// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 149: versioned spatial dirty-region queue with bounded attempts
// for endgame, second chance, and repair.

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace kr {

// Inclusive grid cell bounding box [x0, x1] x [y0, y1].
struct RegionBox {
    int x0 = 0;
    int y0 = 0;
    int x1 = -1;
    int y1 = -1;

    bool empty() const noexcept { return x1 < x0 || y1 < y0; }
    void expand(int x, int y) noexcept;
    void merge(const RegionBox& other) noexcept;
};

// Search regime for endgame and repair repeat tracking.
enum class DirtyRegime : std::uint8_t {
    Hard = 0,       // hard non-sharing endgame and second-chance passes 0-1
    Penalised = 1,  // penalised whole-board detours (passes 2-3, cleanup second chance)
    Repair = 2,     // rip-up repair attempts
};

// Canonical key for one connection attempt in endgame, second chance, or repair.
struct DirtyConnectionKey {
    int net = -1;
    int pad = -1;
    DirtyRegime regime = DirtyRegime::Hard;

    auto operator<=>(const DirtyConnectionKey&) const = default;
};

// Deterministic counters for unchanged-region repeat accounting and bounded skipping.
struct DirtyQueueStats {
    std::uint64_t attempts = 0;
    std::uint64_t repeat_unchanged_attempts = 0;
    std::uint64_t repeat_unchanged_expansions = 0;
    std::uint64_t repeat_skipped = 0;
    std::uint64_t attempt_cap_skipped = 0;
    std::uint64_t region_bumps = 0;
    std::uint64_t requeued = 0;

    DirtyQueueStats& operator+=(const DirtyQueueStats& other) noexcept;
    bool operator==(const DirtyQueueStats&) const = default;
};

// Pre-search decision returned by DirtyRegionQueue::check.
enum class DirtyCheck : std::uint8_t {
    Run = 0,
    UnchangedRepeat = 1,
    AttemptCapHit = 2,
};

// One connection attempt captured on a worker or overlay and replayed on the master
// thread in canonical order so results stay identical for any thread count.
struct DirtyAttemptEvent {
    DirtyConnectionKey key;
    std::uint64_t context_sig = 0;
    RegionBox touched_box;
    int margin_cells = 0;
    std::uint64_t expansions = 0;
    bool succeeded = false;
    bool valid_failure = false;
    bool unchanged_repeat = false;
    bool skipped_unchanged = false;
    bool skipped_cap = false;
};

// Coarse spatial tile version table and deterministic ready queue for failed connections.
class DirtyRegionQueue {
public:
    static constexpr int kDefaultTileCells = 32;
    static constexpr int kDefaultMaxAttempts = 6;

    DirtyRegionQueue() = default;
    DirtyRegionQueue(int nx, int ny, int tile_cells = kDefaultTileCells,
                     int max_attempts = kDefaultMaxAttempts);

    void reset(int nx, int ny, int tile_cells = kDefaultTileCells,
               int max_attempts = kDefaultMaxAttempts);
    void clear_phase_stats() noexcept { phase_stats_ = {}; }

    int nx() const noexcept { return nx_; }
    int ny() const noexcept { return ny_; }
    int tile_cells() const noexcept { return tile_cells_; }
    int tiles_x() const noexcept { return tiles_x_; }
    int tiles_y() const noexcept { return tiles_y_; }
    int max_attempts() const noexcept { return max_attempts_; }
    std::size_t region_count() const noexcept { return versions_.size(); }
    std::uint64_t region_version(int tx, int ty) const noexcept;
    std::uint64_t region_version_for_cell(int x, int y) const noexcept;

    // Set canonical priority rank per net from the deterministic net order.
    void set_net_order(const std::vector<int>& order);

    // Raise monotonic versions for all coarse tiles intersecting box widened by
    // margin_cells, and re-queue failed connections that touched any bumped tile.
    std::size_t bump_box(const RegionBox& box, int margin_cells = 0);
    std::size_t bump_box(int x0, int y0, int x1, int y1, int margin_cells = 0);

    // Read-only query safe to call from worker threads while the grid is frozen.
    DirtyCheck check(const DirtyConnectionKey& key, std::uint64_t context_sig = 0,
                     bool enforce_cap = true) const noexcept;

    // Return true when a net has either never failed in this regime or has at least
    // one failed connection whose touched tile version bumped below max_attempts.
    bool net_has_dirty_work(int net, DirtyRegime regime) const noexcept;

    // Replay one captured attempt event on the master thread.
    void record_attempt(const DirtyAttemptEvent& ev);

    // Direct recording helpers for serial callers and unit tests.
    void record_failure(const DirtyConnectionKey& key, const RegionBox& touched_box,
                        int margin_cells, std::uint64_t expansions,
                        std::uint64_t context_sig = 0, bool valid_failure = true);
    void record_success(const DirtyConnectionKey& key);

    // Deterministic ready-queue operations ordered by (net_rank, net, pad, regime).
    bool empty() const noexcept { return ready_.empty(); }
    std::size_t ready_count() const noexcept { return ready_.size(); }
    bool pop_ready(DirtyConnectionKey& out);
    std::vector<DirtyConnectionKey> drain_ready();
    std::vector<int> ready_nets(DirtyRegime regime) const;

    const DirtyQueueStats& phase_stats() const noexcept { return phase_stats_; }
    const DirtyQueueStats& total_stats() const noexcept { return total_stats_; }

private:
    struct TileRange {
        int tx0 = 0;
        int ty0 = 0;
        int tx1 = -1;
        int ty1 = -1;
        bool empty() const noexcept { return tx1 < tx0 || ty1 < ty0; }
    };

    struct Record {
        int attempts = 0;
        bool has_valid_failure = false;
        std::uint64_t context_sig = 0;
        TileRange tiles;
        std::vector<std::pair<std::size_t, std::uint64_t>> touched_versions;
        bool in_ready = false;
    };

    struct ReadyKey {
        std::size_t net_rank = 0;
        DirtyConnectionKey conn;
        auto operator<=>(const ReadyKey&) const = default;
    };

    TileRange box_to_tiles(const RegionBox& box, int margin_cells) const noexcept;
    std::size_t net_rank(int net) const noexcept;
    bool any_tile_newer(const Record& rec) const noexcept;
    void detach_watchers(const DirtyConnectionKey& key, const Record& rec);
    void attach_watchers(const DirtyConnectionKey& key, const Record& rec);
    void enqueue_ready(const DirtyConnectionKey& key, Record& rec);
    void remove_ready(const DirtyConnectionKey& key, Record& rec);

    int nx_ = 0;
    int ny_ = 0;
    int tile_cells_ = kDefaultTileCells;
    int tiles_x_ = 0;
    int tiles_y_ = 0;
    int max_attempts_ = kDefaultMaxAttempts;
    std::vector<std::uint64_t> versions_;
    std::vector<std::vector<DirtyConnectionKey>> tile_watchers_;
    std::map<DirtyConnectionKey, Record> records_;
    std::map<ReadyKey, DirtyConnectionKey> ready_;
    std::vector<std::size_t> net_ranks_;
    DirtyQueueStats phase_stats_;
    DirtyQueueStats total_stats_;
};

}  // namespace kr
