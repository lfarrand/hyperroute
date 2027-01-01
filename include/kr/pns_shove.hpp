// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "kr/route_tidy.hpp"

namespace kr {

enum class PnsMode { Walkaround, HugAndPush, PushAndShove };
enum class PnsKind { Track, Arc, Via, Pad, Keepout, Edge, PadClearance };

// Indices in the corresponding board vector, or PnsLayout::arcs. Edge indices
// count boundary segments in declaration order, then cutouts.
struct PnsId {
    PnsKind kind;
    std::size_t index;
    auto operator<=>(const PnsId&) const = default;
};

struct PnsArc {
    int net;
    RoutedArc arc;
    bool locked = false;
};

struct PnsLayout {
    Board board;
    std::vector<PnsArc> arcs{};
};

// The two fixed wire indices identify corresponding runs. Skew is measured
// over both whole nets, including arcs and the supplied signed P minus N
// difference in equivalent length for barrels, packages and other delays.
struct PnsPair {
    std::size_t p, n;
    std::int64_t gap_nm, max_skew_nm;
    std::int64_t fixed_skew_nm = 0;
};

struct PnsRules {
    std::size_t max_depth = 32;
    std::size_t max_steps = 2048;  // Total group placements per sample, including retries.
    ProtectedIntent intent;
    std::vector<PnsPair> pairs;
    std::size_t max_queries = std::numeric_limits<std::size_t>::max();
    std::size_t max_pushed_segments = std::numeric_limits<std::size_t>::max();
};

enum class PnsReason {
    Invalid, Locked, Protected, Clearance, Depth, Steps, Connectivity, PairGap, Skew, Verification, WorkLimit
};

struct PnsBlocker {
    PnsId blocker_id;
    int blocker_net;
    PnsReason kind;
    std::int64_t deficit_nm;  // Positive shortfall rounded up, zero for non-distance failures.
    Vec2 location;            // Board coordinates in um.
};

struct PnsPreview {
    std::vector<PnsId> moved;
    std::optional<PnsBlocker> blocker;
    std::optional<std::int64_t> margin_nm;  // Minimum clearance reserve, absent without neighbours.
    Vec2 applied_um{};
    std::size_t steps = 0;
    // Across all attempts, including refused placements and hug retries.
    // Narrow-phase gap evaluations for advance, collision scans and pair spacing.
    // Excludes contact discovery and the independent final route certificate.
    std::size_t exact_queries = 0;
    // Input track segments placed in victim groups (excludes the dragged group).
    std::size_t pushed_segments = 0;
    bool search_truncated = false;  // Step cap stopped hug refinement before convergence.
    bool legal() const { return !blocker && !moved.empty(); }
};

// Own the transaction's layout. Indices never change. Each sample specifies
// absolute displacement from the committed layout in um. Rejection discards
// the draft, so commit can never accept an earlier, stale cursor position.
class PnsShoveEngine {
public:
    explicit PnsShoveEngine(PnsLayout layout, PnsRules rules = {}, RouterOptions options = {});
    PnsPreview preview(PnsId selected, Vec2 delta_um, PnsMode mode = PnsMode::PushAndShove);
    // Add a new run with fixed ends. The new wire is last in the draft.
    PnsPreview preview_insert(const FixedWire& wire, PnsMode mode);
    const PnsLayout& committed() const { return current_; }
    const PnsLayout& shown() const { return draft_ ? *draft_ : current_; }
    void flip_posture();
    void cancel();
    bool commit();
    bool undo();

private:
    PnsLayout current_;
    PnsRules rules_;
    RouterOptions options_;
    bool flipped_ = false;
    std::optional<PnsLayout> draft_;
    std::vector<PnsLayout> history_;
};

}  // namespace kr
