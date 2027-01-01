// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/board.hpp"

#include <atomic>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::ai_spatial {

// The host supplies a validated, immutable board (including fixed copper and
// filled plane polygons) and the SHA-256 of its source bytes. All five calls
// return a compact schema_version 1 JSON object. Board coordinates are um,
// reported coordinates are mm. Inductances are uncalibrated screening estimates.
struct Snapshot {
    const Board& board;
    std::string board_sha256;
    const std::atomic_bool* cancelled = nullptr;
};

// Union of the copper bounds on all layers. A pad can have no copper.
std::optional<Box> pad_bounds(const Pad& pad);

// Shortest planar copper centreline between two board pads on one net.
// Missing pads, different nets and open circuits have no length.
std::optional<double> routed_pad_length_um(const Board&, std::size_t from, std::size_t to);

struct PowerStage {
    std::string vin_net, sw_net, gnd_net;
    std::string input_cap, switcher, inductor;
    // Empty for an integrated switch pair. The inductor branch must reach
    // SW but carries continuous current and is excluded from the hot loop.
    std::string low_switch{};
};

// Shortest routed centrelines, with straight package closures between pads.
// The polygon and perimeter are planar projections, excluding barrel height.
std::string measure_switching_loop_area(const Snapshot&, const PowerStage&);

struct Reference {
    std::string signal_net, reference_net;
    int signal_layer, reference_layer;
    double via_diameter_mm = 0.5, clearance_mm = 0.2;
};

// One span per maximal uncovered interval of each straight signal segment.
// A null via means no clear landing was found in the local search.
std::string find_return_path_splits(const Snapshot&, const Reference&);

struct Fanout {
    std::string refdes;
    // Empty lists select the canonical supply and ground names.
    std::vector<std::string> power_nets{}, ground_nets{};
    double threshold_mm = 3.0, plane_height_mm = 0.2, via_height_mm = 1.6;
};

// Blocked means no clear local exit in the eight routing directions.
// Distance is the longer of the two shortest planar copper paths. Both
// legs contribute to the placement estimate and via count.
std::string inspect_pad_fanout(const Snapshot&, const Fanout&);

struct Connection {
    int start_pad, end_pad;  // Board::pads indices
    std::string net;
    double required_width_mm, required_clearance_mm;
    int layer = 0;
    // Only a host-approved equivalent pin may be suggested for a swap.
    int alternate_start_pad = -1;
};

std::string explain_unrouted_bottleneck(const Snapshot&, const Connection&);

struct Slice {
    std::vector<std::string> seeds;
    int hops = 1;
    // R, C, L and DC V values in SI units, keyed by reference. D uses a
    // generic diode model. D and V use pin 1 as the positive terminal.
    std::map<std::string, double> values{};
    std::size_t max_parts = 64;
};

// Nodes touching omitted parts, stubs or only one pin are external ports.
// The caller supplies stimuli and ground when instantiating the subcircuit.
std::string extract_subcircuit_spice_slice(const Snapshot&, const Slice&);

}  // namespace kr::ai_spatial
