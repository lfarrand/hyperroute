// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/scene_worker.hpp"

#include <array>
#include <span>
#include <string_view>

namespace kr {

// Local STEP coordinates in micrometres. Use SceneAssetRequest's row-major convention.
using StepTransform = std::array<double, 12>;
inline constexpr StepTransform step_identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
using StepTriangle = std::array<Vec3, 3>;

struct StepFaceRun {
    std::uint64_t face_id;
    bool curved;
    std::vector<StepTriangle> triangles;  // Consistent outward winding within the face.
};

struct StepEdgeSample {
    Vec3 a, b, midpoint;  // Half-parameter point evaluated on the CAD edge or surface.
    std::uint64_t strip = 0;  // Split matching nonzero IDs together across a curved strip.
};

struct StepSolid {
    std::uint32_t rgba;
    std::vector<StepFaceRun> faces;
    std::vector<StepEdgeSample> samples;  // Unlisted edges use the chord midpoint.
};

struct StepPlacement {
    const StepSolid* solid;
    StepTransform transform = step_identity;
};

struct StepVertex {
    Vec3 position_um, normal;
};

struct StepMesh {
    std::uint32_t rgba;
    std::vector<StepVertex> vertices;
    std::vector<std::array<std::size_t, 3>> triangles;
};

struct StepInstance {
    std::size_t prototype;
    StepTransform transform;
};

struct StepFocus {
    Scene3DCamera camera;
    Box3 box_um;  // World-space box at the camera target depth.
    double max_edge_pixels = 24;
};

struct StepAssembly {
    std::vector<StepMesh> prototypes;
    std::vector<StepInstance> instances;
    std::size_t stored_triangles = 0;
    std::size_t refined_instances = 0;
    std::string budget_diagnostic;
};

// Charge each distinct render mesh once. Retry at base detail on overflow.
// Invalid geometry or a non-rigid placement throws std::invalid_argument.
StepAssembly build_step_assembly(std::span<const StepPlacement> placements,
                                 std::size_t triangle_budget = 600'000,
                                 const StepFocus* focus = nullptr);

// Rectangular pads in a component-local frame. X runs between the two pads.
// Supply the four measured corners of each face, in either winding.
struct SolderPad {
    Vec2 min_um, max_um;        // Saved XY outline.
    double z_um;               // Saved pad surface.
    double terminal_x_um;      // Nominal vertical contact plane inside the outline.
    std::array<Vec3, 4> pad_face;
    std::array<Vec3, 4> terminal_face;
};

struct SolderComponent {
    std::string reference;
    bool smd = false;
    std::vector<SolderPad> pads;
    StepTransform transform = step_identity;
};

// Render this sibling separately. It has no selection IDs or mechanical bounds.
struct SolderPreview {
    static constexpr std::string_view group = "illustrative";
    bool enabled = false;
    bool accumulation_reset_required = false;
    std::size_t joints = 0, components = 0, skipped = 0;
    std::vector<StepMesh> meshes;

    // Rebuild from the supplied snapshot. The reset flag describes this transition.
    void set_enabled(bool enable, std::span<const SolderComponent> parts);
};

}  // namespace kr
