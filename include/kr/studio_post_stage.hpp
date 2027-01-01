// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/studio_component_pbr.hpp"
#include "kr/studio_pcb_surface_baker.hpp"

namespace kr {
enum class StudioTone { AgX, ACES };
enum class StudioStage { DarkCuttingMat, BrushedAluminumBench, WarmWalnutDesk, InfiniteStudioSweep };
struct StudioAov {
    unsigned width = 0, height = 0;
    std::vector<Vec3> radiance, albedo, normal;
    bool valid() const;
};
// Scene-linear in, display-encoded RGB out. EXR always bypasses this transform.
Vec3 studio_tone(Vec3 rgb, StudioTone tone = StudioTone::AgX, double stops = 0);
std::vector<Vec3> studio_denoise(const StudioAov&, unsigned levels = 3, const StudioOidn& plugin = {},
                                 const StudioCancel& cancel = {});
void studio_png(const StudioAov&, const std::filesystem::path&, unsigned bits = 16,
                StudioTone tone = StudioTone::AgX, double stops = 0, const StudioCancel& cancel = {});
void studio_exr(const StudioAov&, const std::filesystem::path&, bool rle = false, const StudioCancel& cancel = {});
// XY and projected full pixel widths in millimetres.
StudioOptics studio_table(StudioStage, Vec2 xy, Vec2 footprint);

enum class StudioPreset { HeroMacro, Studio, Iso, Top, Bottom };
enum class StudioRig { Softbox, Rim, Overcast };
struct StudioShot {
    StudioPreset preset = StudioPreset::Studio;
    StudioRig rig = StudioRig::Softbox;
    StudioStage stage = StudioStage::DarkCuttingMat;
    StudioOptics mask = studio_optics(StudioSurface::Mask);
    studio::Mask colour = studio::Mask::Green;
    studio::Finish finish = studio::Finish::ENIG;
    StudioTone tone = StudioTone::AgX;
    StudioFilter filter = StudioFilter::Local;
    bool emblem = false, accelerate = true;
    unsigned bits = 8, threads = 0;
    double focal_mm = 65, f_stop = 8, focus_um = 0;
    unsigned width = 960, height = 540, spp = 32;
    double yaw_deg = 0, pitch_deg = 0, zoom = 1, pan_x = 0, pan_y = 0;
};
struct StudioLens {
    Vec3 eye, forward, right, down, target;
    double focus_um, pixel_slope, radius_um;
};
StudioLens studio_lens(const Box3&, const StudioShot&);
struct StudioExport {
    StudioShot shot;
    std::uint64_t revision;
    StudioTone tone = StudioTone::AgX;
    unsigned bits = 16;
};
// UI-thread model. Workers take immutable requests, check cancelled between
// tiles and post completed batches back to the UI thread for accumulation.
struct StudioBatch {
    StudioShot shot;
    unsigned first_sample;
    std::uint64_t revision;
    StudioCancel cancelled;
};
struct StudioScene {
    studio::Board board;
    StudioParts parts;
    Box3 bounds;
};
StudioScene studio_scene(const KiCadPcb&, const StudioModelRoots&, const StudioShot&);
StudioAov studio_trace(const StudioScene&, const StudioBatch&, bool& used_gpu);
StudioFilter studio_filter(StudioAov&, StudioFilter, const StudioCancel& cancel = {});
void studio_save(const StudioAov&, const StudioShot&, const std::filesystem::path&, const StudioCancel& = {});
class StudioDock {
    StudioShot shot_;
    std::shared_ptr<std::atomic_uint64_t> epoch_ = std::make_shared<std::atomic_uint64_t>(1);
    StudioAov frame_;
    unsigned count_ = 0;

  public:
    StudioDock() = default;
    StudioDock(const StudioDock&) = delete;
    StudioDock& operator=(const StudioDock&) = delete;
    ~StudioDock() { cancel(); }
    void configure(StudioShot shot);
    void cancel();
    StudioBatch request() const;
    bool present(const StudioBatch&, StudioAov batch);
    const StudioAov& frame() const { return frame_; }
    bool focus(const Box3&, const StudioParts&, Vec2 pixel, std::span<const studio::Triangle> board = {});
    StudioExport still(bool four_k) const;
};
#ifdef __APPLE__
// Blocking worker entry. Returns an empty frame on cancellation and throws
// on device failure. The caller can retain the last completed viewport.
StudioAov studio_metal_rt(const StudioParts&, const Box3&, const StudioBatch&);
#endif
} // namespace kr
