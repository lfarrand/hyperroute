// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/scene_worker.hpp"

#include <filesystem>
#include <span>

namespace kr {

enum class StudioCamera { Fit, Iso, Top, Bottom, Front, Right, Back, Studio };
enum class StudioFilter { None, Local, Oidn };

struct StudioSettings {
    StudioCamera camera = StudioCamera::Studio;
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    std::uint32_t sample_count = 32;
    std::uint64_t seed = 1;
    StudioFilter filter = StudioFilter::Local;
    bool use_gpu = false;
    double aperture_um = 0;  // Lens radius. Zero gives an exact parallel projection.
    double focus_offset_um = 0;  // From the board centre towards the camera.
    double mask_transmission = 0.38;
};

// The pixel axes have unit length. The grid and the board use the same origin.
struct StudioView {
    Vec3 centre_um, right, down, towards_eye;
    double um_per_pixel;
    double distance_um;
};

StudioView studio_view(const Box3& bounds, const StudioSettings& settings);

using StudioCancel = std::function<bool()>;

// Each function runs on the studio thread. Check cancel between tiles.
// Write one linear RGB sample per pixel. The first sample has index zero.
// Return false if the device is unavailable. The worker then starts again on the CPU.
using StudioGpu = std::function<bool(const Scene3DGeometry&, const StudioSettings&,
                                     std::uint32_t, std::span<Vec3>, const StudioCancel&)>;
// Read linear RGB values and write the result to a separate buffer.
using StudioOidn = std::function<bool(std::uint32_t, std::uint32_t, std::span<const Vec3>,
                                      std::span<Vec3>, const StudioCancel&)>;

struct StudioFrame {
    std::uint64_t revision = 0;
    StudioSettings settings;
    std::uint32_t spp = 0;
    bool used_gpu = false;
    StudioFilter filter = StudioFilter::None;  // The filter that produced the image.
    bool oidn_fallback = false;
    std::vector<std::uint8_t> rgba;
};

struct StudioProgress {
    std::shared_ptr<const StudioFrame> frame;
    bool busy = false;
    std::string error;
    std::string label() const;
};

// Share the immutable geometry from a frame lease. Do not keep the texture lease.
// A new submission cancels the previous job, even for the same board revision.
class StudioRenderer {
public:
    explicit StudioRenderer(StudioGpu gpu = {}, StudioOidn oidn = {}, StudioGpu cpu = {});
    ~StudioRenderer();
    StudioRenderer(const StudioRenderer&) = delete;
    StudioRenderer& operator=(const StudioRenderer&) = delete;

    void submit(std::shared_ptr<const Scene3DGeometry> geometry, StudioSettings settings);
    void cancel();
    StudioProgress progress() const;

private:
    struct Job {
        std::shared_ptr<const Scene3DGeometry> geometry;
        StudioSettings settings;
    };
    void run();
    void render(const Job& job, std::uint64_t generation);

    StudioGpu gpu_, cpu_;
    StudioOidn oidn_;
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::atomic<std::uint64_t> generation_{0};
    std::optional<Job> pending_;
    StudioProgress progress_;
    bool stop_ = false;
    std::thread worker_;
};

// Call this function off the interface thread with a complete frame.
// It writes the PNG file and a .json file next to it. It throws on failure.
void write_studio_still(const StudioFrame& frame, const std::filesystem::path& png);

}  // namespace kr
