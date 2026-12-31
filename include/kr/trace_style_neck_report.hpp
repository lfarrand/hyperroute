// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/exact_geometry.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
// Coordinates, widths and distances in nm, magnitude <= 10^12. Supply
// ordered paths with junctions split at every contact and all foreign
// copper in tracks or obstacles. Same-net obstacles identify pad/via contacts.
// Explicit contact flags also cover contacts supplied without geometry.
struct TraceSegment {
    exact::Point a, b;
    int net, layer;
    std::int64_t width_nm, class_width_nm;
    bool contact_a = false, contact_b = false;
    bool length_matched = false, tuned = false, diff_pair = false;
    bool operator==(const TraceSegment&) const = default;
};

// A capsule (coincident ends for a disk), filled axis-aligned rectangle
// or board edge (zero width, net -1). Use layer -1 for through obstacles.
// Extra clearance adds to the board clearance for this object.
struct TraceObstacle {
    exact::Point a, b;
    int net = -1, layer = -1;
    std::int64_t width_nm = 0, extra_clearance_nm = 0;
    bool rectangle = false;
};

struct TraceLayout {
    std::vector<TraceSegment> tracks;
    std::vector<TraceObstacle> obstacles;
    std::int64_t clearance_nm = 0;
};

struct ExcessiveNeckFinding {
    std::size_t segment;
    exact::Point exit, boundary;
    std::int64_t required_nm, max_neck_nm;
};

struct NeckReport {
    std::size_t widened = 0;
    std::vector<ExcessiveNeckFinding> excessive;
};

// Parse --max-neck-mm as a nonnegative fixed decimal, without binary rounding.
std::int64_t parse_max_neck_mm(std::string_view mm);
// Refuse splits beyond the cap and report the required neck instead.
NeckReport split_and_widen_necks(TraceLayout&, std::int64_t max_neck_nm, bool allow_protected = false);

struct TraceStyleOptions {
    std::int64_t min_segment_length_nm = 100000;
    std::int64_t stair_leg_limit_nm = 200000;
    std::int64_t tolerance_nm = 0;
};

struct TraceStyleReport {
    // Indices in input order. Count each maximal ABAB... run once (>=3 legs).
    std::vector<std::size_t> stair_steps, short_segments, off_angle;
};

TraceStyleReport lint_trace_style(const TraceLayout&, TraceStyleOptions = {});
std::size_t trace_clearance_violations(const TraceLayout&);
// --octilinear-cleanup. Returns number of committed replacements.
std::size_t cleanup_octilinear_doglegs(TraceLayout&, unsigned min_leg_widths = 1,
                                       bool allow_protected = false);

std::string escape_pointer_token(std::string_view);
std::string unescape_pointer_token(std::string_view);
enum class MetricOperation { Value, Sum, Difference, Ratio };

struct ReportMetricRecord {
    std::string label, units;
    std::vector<std::string> pointers;
    int decimals = -1; // preserve the original number token by default
    MetricOperation operation = MetricOperation::Value;
};

struct RenderedMetrics {
    std::string html, text;
};

// Resolves every scalar from the verified source. Derived metrics have
// two operands. Unknown, partial and null are never coerced to zero.
RenderedMetrics render_report_metrics(std::string_view source_json, std::string_view source_sha256,
                                      const std::vector<ReportMetricRecord>& records);
} // namespace kr
