// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"
#include "kr/kicad_pcb.hpp"

#include <map>
#include <memory>

namespace kr::copper {

enum class Voiding { Thermal, Solid, Isolate };
struct Override {
    // Foreign copper always clears. These modes control same-net pads.
    std::optional<Voiding> mode;
    std::optional<std::int64_t> clearance_nm, spoke_width_nm;
    std::optional<unsigned> spokes;
};
using Overrides = std::map<std::string, Override>; // zone UUID

struct Tile {
    std::string zone, layer;
    std::int64_t x, y; // signed grid indices
    auto operator<=>(const Tile&) const = default;
};

struct Polygon {
    // Canonical horizontal trapezoid. One base may collapse to a point.
    std::int64_t bottom, top, left_bottom, right_bottom, left_top, right_top;
    std::size_t island;
    bool operator==(const Polygon&) const = default;
};

struct Fill {
    std::map<Tile, std::vector<Polygon>> polygons;
    std::size_t islands = 0, pruned = 0;
    // SHA-256 of the ordered tile directory, island counts and per-tile
    // SHA-256 hashes of all visible coordinates and canonical island IDs.
    std::string sha256;
    bool operator==(const Fill&) const = default;
    std::vector<KiCadFilledPolygon> for_zone(const KiCadZone&) const;
};

// Editor-thread controller. Supply complete unsaved board snapshots, with
// unique zone IDs, explicit pad/via layer spans and pre-split plane outlines.
// Round boundaries use conservative tangent polygons, arcs use enclosing
// chords. Standard rectangular, round, oval and bounding rectangles for
// rounded rectangular lands are supported. Tile indices, event vertices and published coordinates are nm.
class Healer {
  public:
    explicit Healer(std::int64_t tile_nm = 4000000);
    const Fill& incremental_heal(const KiCadPcb&, const Overrides& = {}, unsigned workers = 1);
    const Fill& fill() const;
    const std::vector<Tile>& dirty_tiles() const;
    bool undo();
    bool redo();

  private:
    struct State;
    std::int64_t pitch_;
    std::shared_ptr<const State> current_, prior_, future_;
};

Fill full_refill(const KiCadPcb&, const Overrides& = {}, unsigned workers = 1,
                 std::int64_t tile_nm = 4000000);

} // namespace kr::copper
