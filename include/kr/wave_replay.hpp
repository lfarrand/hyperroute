// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Plan item 209: record one wave of wide-batch negotiation, and replay it against a kernel.
//
// The searches of a wave read the same frozen occupancy and history maps, so each of them can run
// again alone. A record holds those maps, the routes in place, and for each search its arguments,
// its marks and the CPU's result. It holds no name and no path. The static maps are not in it: a
// replay builds them again from the same board and options, and a fingerprint checks them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"

namespace kr {

struct RouterOptions;

// Raise this when the layout or the meaning of the file changes. A reader refuses other versions.
inline constexpr std::uint32_t kWaveFormatVersion = 1;

// Grid nodes are numbered (layer * ny + y) * nx + x, and 2D cells y * nx + x.
struct WaveResult {
    bool found = false;
    std::vector<int> path;     // nodes from a source to a goal; empty when nothing was found
    float cost = 0.0f;         // cost of the path; 0 when nothing was found
    long long expansions = 0;  // nodes expanded; a kernel that does not count them gives -1
    bool operator==(const WaveResult&) const = default;
};

struct WaveSearch {
    int net = 0;                        // index into Board::nets
    std::array<int, 4> window{};        // x0, y0, x1, y1, all included
    std::uint32_t no_track_layers = 0;  // bit per layer that takes no track
    bool own_stamp = false;             // take the net's own route out of the counts
    bool corridor_on = false;           // stay in the coarse cells of `corridor`
    std::vector<int> corridor;
    std::vector<int> sources, goals;
    std::vector<int> own_via_sites;      // 2D cells too near the net's own vias for another via
    std::vector<int> heuristic_sources;  // sources of the backward heuristic kept from an earlier search
    WaveResult result;                   // what the CPU found in the live run
};

struct WaveConnection {
    std::vector<int> nodes;
    std::vector<std::uint8_t> narrow;  // per node: routed at the neck-down width
};

struct WaveRoute {
    int net = 0;
    bool stamped = false;  // counted in the occupancy maps
    std::vector<WaveConnection> connections;
};

struct WaveRecord {
    int wave = 0;  // place among the waves of the run, from 1
    int pass = 0;  // negotiation pass, from 0
    int layers = 0, nx = 0, ny = 0;
    int nets = 0;            // nets of the board
    int corridor_cells = 0;  // coarse 2D cells
    std::uint64_t fingerprint = 0;  // of the static maps, the net plans and the cost options
    std::uint64_t grid_hash = 0;    // of the three maps below, taken in the live run
    float pressure = 0.0f;
    double via_cost = 0.0;
    bool soft_margin = false, penalised = false;
    std::vector<std::uint16_t> count, margin;  // per node: nets on it, exact and with the margin
    std::vector<float> history;                // per node
    std::vector<WaveRoute> routes;
    std::vector<WaveSearch> searches;
};

// The bytes of a record, the same on every platform. decode_wave throws std::runtime_error for
// another version, a damaged file or a value out of range.
std::string encode_wave(const WaveRecord& record);
WaveRecord decode_wave(std::string_view bytes);

// Set RouterOptions::wave_capture to one of these to record a wave. The routes do not change.
struct WaveCapture {
    int wave = 1;  // which wave to record, from 1
    // Called on the routing thread as soon as the wave has run.
    std::function<void(const WaveRecord&)> sink;
    // Set by the router:
    bool started = false;    // a run has taken this request; later runs of the same call leave it
    int waves_seen = 0;      // waves up to and including the recorded one
    bool recorded = false;   // `sink` has been called
    std::string error;       // why the wave could not be recorded
};

// What a kernel may read besides the record. Both maps have the router's own encoding.
struct WaveStatics {
    std::span<const std::uint32_t> cells;  // per node: static clearance state
    std::span<const std::uint8_t> no_via;  // per 2D cell
};

struct WaveKernel {
    // Gives one result per search, in order. Empty: the router's own search on the CPU.
    std::function<std::vector<WaveResult>(const WaveRecord&, const WaveStatics&)> run;
    // A filter (class B) only says which searches cannot succeed. Its one error is to miss a route.
    bool filter = false;
};

struct WaveReplay {
    std::size_t searches = 0;    // compared
    std::size_t mismatched = 0;  // searches that differ
    long long expansions = 0;    // in the record
    // The first differences, one line each (at most 20).
    std::vector<std::string> differences;
    bool grids_match = true;  // the maps in the record are those of the live run
    bool ok() const { return grids_match && mismatched == 0; }
};

// Compare results with those in the record. A wrong number of results throws std::runtime_error.
WaveReplay compare_wave(const WaveRecord& record, const std::vector<WaveResult>& results, bool filter = false);

// Run the searches of a record again. `opt` must have the routing options of the live run; the
// thread count is free. Throws std::runtime_error when the record is of another board or options.
WaveReplay replay_wave(const Board& board, const RouterOptions& opt, const WaveRecord& record,
                       const WaveKernel& kernel = {});

}  // namespace kr