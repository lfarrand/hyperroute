// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/studio_pcb_surface_baker.hpp"
#include "kr/studio_post_stage.hpp"
#include <optional>

namespace kr::studio {
struct Camera {
    Float3 eye_um{0, 0, 100000}, target_um{}, down{0, 1, 0};
    float focal_length_mm = 50, fov_deg = 0; // Horizontal FOV overrides focal length
    float f_stop = 0, focus_distance_um = 0; // Zero: pinhole, focus on target
    std::optional<Float3> focus_point_um;
    unsigned blades = 0;
    float ortho_width_um = 0;
};
struct Ray {
    Float3 origin, direction;
};
struct Softbox {
    Float3 centre_um, half_u_um, half_v_um, radiance;
};
struct Settings {
    Camera camera;
    unsigned width = 640, height = 480, spp = 16, seed = 1, bounces = 4;
    std::vector<Softbox> lights; // Up to eight double-sided rectangles
    float dome = 1, clearcoat = 1, ior = 1.5f;
    std::optional<float> clearcoat_roughness; // Defaults to the baked mask preset
    bool white_furnace = false;               // Unit incident radiance, retains actual BSDF
    bool gpu = false, metal = false;
    unsigned threads = 0, first_sample = 0;
    StudioCancel cancelled;
    std::optional<StudioStage> stage;
    bool emblem = false;
    float floor_z = 0;
    std::string device;                   // Optional device name substring
    std::span<const std::uint32_t> spirv; // Compiled studio_rt_vulkan.comp
};
struct Frame {
    bool used_gpu = false;
    std::string device, error;
    std::vector<Float3> rgb, albedo, normal;
};
Ray camera_ray(const Settings&, unsigned pixel, unsigned pass);
Settings studio_setup(const Board&, unsigned width, unsigned height);
// Invalid inputs throw. GPU failures return an empty frame with an error.
Frame render(const Board&, const Settings&, const StudioParts& parts = {});
#ifdef __APPLE__
Frame metal_frame(const Settings&, std::span<const Triangle>, studio_detail::Bytes parameters,
                  studio_detail::Bytes normals, studio_detail::Bytes texels);
#endif
Frame render_pcb(const KiCadPcb&, const Settings&, const StudioModelRoots& roots = {});
} // namespace kr::studio
