// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

class ZoneRefillPreview;

// Distances start at the edge of the signal copper.
struct ZoneVoidLimit {
    std::string name;
    double min_um = 0;
    std::optional<double> max_um;
    bool operator==(const ZoneVoidLimit&) const = default;
};

struct ZoneVoidCheck {
    std::string layer, zone_uuid, object_uuid;
    ZoneVoidLimit default_limit;
    std::optional<ZoneVoidLimit> exception;
    const ZoneVoidLimit& rule() const { return exception ? *exception : default_limit; }

    std::string status = "unknown";  // pass, fail or unknown
    std::string reason, native_rule;
    std::optional<Vec2> location_um;
    std::optional<double> native_min_um, effective_min_um;
    std::optional<double> missing_um2, excess_um2;  // No excess measurement without a maximum.
};

// Read a local schema_version 1 specification. Invalid or duplicate limits throw
// std::invalid_argument. Return one row per requested scope in layer, zone and
// object order. A stale preview or an unresolved scope gives no area measurement.
std::vector<ZoneVoidCheck> audit_zone_voids(const ZoneRefillPreview& preview, std::string_view specification);

}  // namespace kr
