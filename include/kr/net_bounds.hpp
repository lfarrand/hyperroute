// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct KiCadPad;
struct KiCadPcb;
struct KiCadSExpr;
struct Shape;

struct NetBounds {
    std::optional<double> max_area_mm2;
    std::optional<double> max_length_mm;
    std::optional<double> min_width_mm;
};
using NetBoundsMap = std::map<std::string, NetBounds>;

// Throw std::invalid_argument for invalid JSON or an invalid set of bounds.
NetBoundsMap parse_net_bounds_json(std::string_view text);

struct NetBoundCheck {
    std::string bound;
    std::optional<double> measured;
    double permitted;
    bool passed;
};

struct NetBoundsResult {
    std::string net;
    std::optional<double> pad_gap_tree_mm;
    std::vector<NetBoundCheck> checks;
    std::string reason;
    bool passed = false;
};

using NetBoundsReport = std::vector<NetBoundsResult>;
NetBoundsReport audit_net_bounds(const KiCadPcb& pcb, const NetBoundsMap& bounds);
std::string net_bound_number(std::optional<double> value);
std::string format_net_bounds_json(const NetBoundsReport& report);

namespace detail {
// Accept UTF-8 text with no control codes and at least one character that is not a space.
bool valid_name(std::string_view name);
// Return the exact pad outline, or no shape if the audit does not support the pad.
std::vector<Shape> exact_pad_shapes(const KiCadPad& pad, const KiCadSExpr* node);
}  // namespace detail

}  // namespace kr
