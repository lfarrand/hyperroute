// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct Board;
struct LivePartInfo;
struct LiveSnapshot;
}

namespace kr::ai_vlm {

enum class ViewKind { Copper2D, Assembly3D, ThermalIR, EmFieldSlice, Schematic };

// Origin is the unmirrored minimum world corner. Pixel edges run from 0 to
// width/height. A bottom view mirrors x. With y_down, increasing y moves down.
struct Transform {
    double origin_x_mm = 0, origin_y_mm = 0, px_per_mm = 1;
    bool y_down = true, flipped_bottom = false;
};

struct Viewport {
    std::uint32_t width = 0, height = 0;
    std::span<const std::uint8_t> rgba_bytes;  // tightly packed RGBA8, top row first
    ViewKind view = ViewKind::Copper2D;
    std::string board_sha256;
    std::uint64_t layer_mask = ~std::uint64_t{0};  // bit 0 is top copper
    Transform transform;
};

struct Crop {
    ViewKind view;
    std::string board_sha256, pixel_sha256;
    std::uint64_t layer_mask;
    std::uint32_t left, top, width, height;
    Box roi_mm;  // clipped lasso, before outward pixel rounding
    Vec2 origin_mm, pixels_per_mm;  // world location of tile edge (0,0), signed scales
    Vec2 world_to_crop(Vec2 mm) const;
    Vec2 crop_to_world(Vec2 pixel) const;
};

struct Tile {
    Crop crop;
    std::vector<std::uint8_t> rgba_bytes;
};

// Throws invalid_argument for a malformed viewport, empty intersection or
// a tile exceeding 16 Mi pixels. Lasso coordinates are in board millimetres.
Crop crop_bounds(const Viewport&, Box);
Tile crop_roi(const Viewport& viewport, Box lasso_mm);

enum class Claim { Observation, SwitchingLoop, ReturnPath, PeakTemperature, EmPeak, Clearance };

// Trusted host inputs, separate from the model response. Measurements are
// in degrees C, V/m or mm respectively. A negative rule verdict vetoes a claim.
struct Witness {
    Claim claim;
    Vec2 at_mm;
    std::string refdes, net_name;
    std::optional<double> measured{};
    bool supports = true;
};

struct GroundTruth {
    std::string board_sha256;  // revision of the board, routing snapshot and solver results
    const Board& board;
    std::span<const LivePartInfo> parts{};
    const LiveSnapshot* routes = nullptr;
    std::span<const Witness> witnesses{};
};

enum class EntityKind { Component, Pad, Segment, Via, Silkscreen, Polarity, SplitPlane, ThermalCell, Pin, Drawing, Pour };
struct Entity {
    EntityKind kind;
    Shape shape_mm;  // full copper shape, or component placement point
    std::uint64_t layer_mask;
    std::string refdes, net_name, pin, value;
    std::optional<Vec2> pad_mm{};
    double clearance_mm = 0;
    std::optional<double> temperature_c{};
    int net_index = -1;  // compare board identities, even for unnamed nets
    std::optional<std::size_t> crossing_trace{};  // Host proof for one gap in a saved fill.
};

// Convert one trusted canvas object to the wire format. Its shape is in mm.
bool scope_entity(Entity&, const Crop&);

struct Manifest {
    // One row per visible shape. Non-token identifiers have a reversible
    // hex: encoding. Component values are single tokens or redacted.
    std::vector<Entity> entities;
    std::vector<Witness> witnesses;
};

// Unlike the intersection manifest used by Critique, omit any object
// extending beyond the exact selection, including offset pad origins.
Manifest enclosed_manifest(const Crop& crop, const GroundTruth& truth);

// The model can only propose structured claims. It cannot supply provenance,
// evidence, display prose or overlay instructions. A point is a zero-area box.
struct VisualFinding {
    Claim claim;
    Box bounds_mm;
    std::string refdes, net_name;
    std::optional<double> claimed{};
};

using VlmCritiqueCallback = std::function<std::vector<VisualFinding>(
    const Tile&, const Manifest&, std::string_view question)>;

enum class VisualProvenance {
    GeometryAndPhysicsVerified,
    VisualObservationUnverified,
    RejectedHallucination
};

struct CheckedFinding {
    VisualFinding finding;
    VisualProvenance provenance;
    std::string reason;
    std::optional<std::size_t> witness_index{};
};

class Critique {
public:
    // Throws invalid_argument before inference on stale input or a missing callback.
    // Apply a 0.05 mm Euclidean tolerance to geometry, never to lasso containment.
    Critique(const Viewport& viewport, Box lasso_mm, const GroundTruth& truth,
             std::string_view question, const VlmCritiqueCallback& local_model);

    // A stale cache entry exposes neither findings nor overlays.
    std::span<const CheckedFinding> findings(std::string_view current_sha256) const;
    std::optional<std::string> to_json(std::string_view current_sha256) const;

private:
    Crop crop_;
    Manifest manifest_;
    std::vector<CheckedFinding> checked_;
};

}  // namespace kr::ai_vlm
