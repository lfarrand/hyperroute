// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/part_heights.hpp"
#include "kr/step_mesh_solder.hpp"
#include "kr/studio_render.hpp"

namespace kr {

enum class StudioSurface { Nylon, Cream, Steel, Ceramic, Lens, Epoxy, Ferrite, Etch, Solder, Mask };
struct StudioOptics {
    StudioSurface surface = StudioSurface::Nylon;
    Vec3 base_rgb{.026, .028, .032};
    double metalness = 0, roughness = .48, clearcoat = 0;
    Vec3 subsurface_tint{};
    double ior = 1.52, transmission = 0;
};
struct StudioModel : StepAssembly {
    // Each footprint can refer to the same library of meshes.
    std::shared_ptr<const std::vector<StepMesh>> library;
    std::vector<StudioOptics> materials;
};

// Keyed by the footprint index in the snapshot. Supply tessellated STEP or
// VRML prototypes with instance transforms into board space (micrometres).
using StudioModels = std::map<std::size_t, StudioModel>;

struct StudioGpuOptions {
    bool cpu_reference = false; // Explicit test/reference mode, never an implicit device fallback.
    unsigned cpu_threads = 1;
    std::uint32_t tile_pixels = 1048576;
    std::shared_ptr<const StudioModels> models;
};

struct StudioMeshReport {
    std::size_t fallback_body_count = 0;
    std::size_t model_body_count = 0;
};

// Pass the same models to the backend. Geometry retains selection identities
// and conservative bounds so device loss can restart the built-in CPU renderer.
Scene3DGeometry enrich_scene_with_component_meshes(const Scene3DGeometry& scene,
                                                   StudioMeshReport& report,
                                                   const PlacementBoard* placement = nullptr,
                                                   const PartHeights* heights = nullptr,
                                                   const StudioModels* models = nullptr,
                                                   const KiCadPcb* artwork = nullptr);

// One callback per studio thread. Sample zero starts a new immutable scene.
StudioGpu make_studio_gpu_backend(StudioGpuOptions options = {});

#ifdef __APPLE__
namespace studio_detail {
// Opaque, immutable acceleration buffers. The CPU and shader share the
// declarations and sampling code in the portable translation unit.
using Bytes = std::span<const std::byte>;
using Dispatch = std::function<bool(Bytes, std::span<Vec3>, const StudioCancel&)>;
Dispatch make_metal_dispatch(const char* source, const char* sample, Bytes nodes, Bytes triangles, Bytes vertices,
                             std::uint32_t tile_pixels);
} // namespace studio_detail
#endif

} // namespace kr
