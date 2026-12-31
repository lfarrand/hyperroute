// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct KiCadPcb;
struct InsulationRecord;
struct InsulationCheck;

struct InsulationPoint3D {
    double x, y, z;  // Use um. Measure Z from the top of the front foil towards the back.
};

struct InterlayerMeasurement {
    std::string layer_a, layer_b;
    double dz_um, dist_3d_um, overlap_area_mm2, field_kv_per_mm;
    std::array<InsulationPoint3D, 2> witness_xyz;
};

namespace detail {
// Keep each pad or fill as one union. Use the original arc for a curved track.
struct ArcStroke3D {
    Vec2 start, mid, end;
    double radius;  // Half the track width.
};
struct InterlayerCopper {
    std::vector<Shape> solids;
    std::vector<std::string> layers;
    std::optional<ArcStroke3D> arc = std::nullopt;
    bool barrel = false;
};

std::vector<InsulationCheck> check_interlayer(const KiCadPcb& pcb, const InsulationRecord& record,
                                              const std::vector<InterlayerCopper>& a,
                                              const std::vector<InterlayerCopper>& b);
}  // namespace detail
}  // namespace kr
