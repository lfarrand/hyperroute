// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_native_worker_protocol.hpp"
#include "kr/ai_vlm_board_critique.hpp"

#include <atomic>
#include <filesystem>
#include <utility>

namespace kr::ai_vlm {

// The off-screen pass excludes widgets and overlays. Its extent and zoom are
// physical pixels. Pointer coordinates and labels are logical screen pixels.
// Use the active board plane for orthographic 3D and the sheet's own geometry
// for schematic views. No framebuffer bytes are needed for reprojection.
struct LassoCanvas {
    Viewport frame;
    Vec2 screen_origin{};
    double framebuffer_scale = 1;

    Vec2 world_to_screen(Vec2 mm) const;
    Vec2 screen_to_world(Vec2 screen) const;
    std::optional<Box> drag_mm(Vec2 start, Vec2 end) const;
};

// Trusted drawing/solver data in the same revision and coordinate plane as
// GroundTruth. A split is a zero-radius capsule along the break. Its mask
// names signal layers that use the split plane as their return reference.
struct InspectionFeature {
    EntityKind kind;  // Silkscreen, Polarity, SplitPlane or ThermalCell
    Shape shape_mm;
    std::uint64_t layer_mask;
    std::optional<double> temperature_c{};
};

struct LassoInspectionRequest {
    Tile tile;
    Manifest manifest;
    std::vector<std::string> layer_stack;
    double hot_c = 85;
    std::string geometry_context() const;
    // Write to a fresh path in a caller-owned private scratch directory.
    // The worker reads this PNG until its terminal event. Throws on failure.
    ai_worker_proto::Request package(std::string id, const std::filesystem::path& png) const;
};

LassoInspectionRequest capture_lasso(const LassoCanvas&, Vec2 start, Vec2 end,
                                     const GroundTruth&, std::span<const InspectionFeature> = {},
                                     double hot_c = 85);

enum class Hazard { Clearance, Silkscreen, Polarity, ReturnPath, Hotspot, DriverConflict };

struct VisualCritiqueFinding {
    Hazard hazard;
    std::size_t object, peer;  // indices into the scoped manifest, peak cell first for clusters
    std::string explanation;
};

// Use a dedicated, already loaded local worker. Leave this empty when the
// projector is absent. These hooks correspond to NativeWorkerClient::send
// and ::read and also allow a host to multiplex by unique stream ID.
struct VisionStream {
    std::string id;
    std::filesystem::path scratch;
    std::function<void(const ai_worker_proto::Request&)> send;
    std::function<std::optional<ai_worker_proto::Response>(std::chrono::milliseconds)> read;
    std::chrono::milliseconds timeout = std::chrono::minutes(2);
};

enum class InspectionSource { Spatial, Vision, Cancelled, Rejected };
struct CanvasOverlayPolygon {
    std::vector<Vec2> world_mm, screen;
    std::vector<std::vector<Vec2>> holes_screen;
    std::vector<std::size_t> findings; // coalesce multiple issues on the same object
    std::optional<Box> label;         // omit when no free slot remains
    std::size_t page = 0;  // Show intersecting targets on separate pages.
    bool hit(Vec2 screen_point) const;
};

// Only inspect_lasso can populate this result. No geometry supplied by a
// model is ever accepted. Keep the board revision current when projecting.
class LassoInspection {
public:
    InspectionSource source() const { return source_; }
    std::span<const VisualCritiqueFinding> findings() const { return findings_; }
    std::vector<CanvasOverlayPolygon> project(const LassoCanvas&, Vec2 label_size = {112, 20}) const;

private:
    friend LassoInspection inspect_lasso(const LassoInspectionRequest&, const std::atomic<bool>&,
                                         const VisionStream&);
    InspectionSource source_ = InspectionSource::Cancelled;
    std::string revision_;
    ViewKind view_{};
    std::uint64_t layers_ = 0;
    std::vector<VisualCritiqueFinding> findings_;
    std::vector<std::pair<std::size_t, Shape>> targets_;  // first finding and shape per object
};

// Synchronous, intended for a background job. Cancellation drains the worker
// stream and discards partial findings. A missing or failed worker uses C++.
LassoInspection inspect_lasso(const LassoInspectionRequest&, const std::atomic<bool>& cancel,
                              const VisionStream& worker = {});

}  // namespace kr::ai_vlm
