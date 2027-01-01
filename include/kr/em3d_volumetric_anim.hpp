// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/fdtd_cpu.hpp"
#include "kr/studio_pcb_surface_baker.hpp"

#include <filesystem>
#include <optional>

namespace kr {

// Use FieldMesh axes in micrometres. Positive Z points into the PCB.
using EmVector = std::array<double, 3>;
enum class EmVolumeField { E, H, S };
enum class EmVolumeMap { Turbo, Viridis, CyanAmber };

struct EmVolumeSample {
    EmVector e, h; // V/m and A/m at the same time and position.
    EmVector vector(EmVolumeField field) const;
};

struct EmVolumeSnapshot {
    double t_ns;
    std::array<std::size_t, 3> cells;
    std::vector<EmVolumeSample> samples; // Cell centres, X first and fastest.
};

struct EmVolumeView {
    EmVector eye_um{40000, 90000, -80000}, target_um{};
    double fov_y_deg = 42;
    unsigned width = 960, height = 540;
    EmVolumeField field = EmVolumeField::E;
    EmVolumeMap map = EmVolumeMap::Turbo;
    double low_db = -55, high_db = 0;
    std::optional<double> reference_si; // Omit to use the peak of the complete series.
    double opacity_per_mm = 0.12;
    std::array<unsigned, 3> stride{3, 3, 3};
    double arrow_floor_db = -36, arrow_length_um = 5000;
    bool arrows = true;
};

struct EmVolumeArrow {
    EmVector base_um, direction;
    double length_um, opacity;
};

struct EmVolumeFrame {
    std::vector<std::uint8_t> rgba;
    std::vector<EmVolumeArrow> arrows; // Before the depth test.
    std::size_t volume_pixels = 0, arrow_pixels = 0;
    std::string legend;
};

class Em3dVolumetricAnimator {
public:
    Em3dVolumetricAnimator(const FieldMesh &mesh, studio::Board board, double excitation_hz,
                           std::string title);
    // Supply consecutive solver results from the same run. Copy only the
    // required first step in FdtdRequest::observe. The second step centres H.
    void capture(const FieldMesh &mesh, const FdtdResult &first, const FdtdResult &next);
    void append(EmVolumeSnapshot snapshot);
    std::size_t size() const { return frames_.size(); }
    const EmVolumeSnapshot &snapshot() const { return frames_.at(index_); }
    EmVector peaks_si() const { return peaks_.at(index_); }

    void seek(std::size_t frame);
    void scrub(double ns); // Select the last sample at or before ns.
    void play(bool enabled);
    bool playing() const { return playing_; }
    void set_rate(double rate);
    void set_loop(bool enabled) { loop_ = enabled; }
    void set_reduce_motion(bool enabled);
    void tick(); // One recorded frame per host tick at 1x.

    double level_db(double magnitude, const EmVolumeView &view) const;
    EmVolumeFrame render(const EmVolumeView &view, unsigned workers = 1) const;
    // Write one PNG per sample, animation.png (APNG) and manifest.json.
    // Use a new directory. Playback controls do not change the recorded data.
    void export_animation(const std::filesystem::path &directory, const EmVolumeView &view,
                          unsigned workers = 1, unsigned fps = 30) const;

private:
    std::array<std::vector<double>, 3> axes_;
    std::array<std::size_t, 3> dims_{};
    std::vector<FieldBody> bodies_;
    studio::Board board_;
    double hz_;
    std::string title_;
    std::vector<EmVolumeSnapshot> frames_;
    std::vector<EmVector> peaks_;
    EmVector peak_{};
    std::size_t index_ = 0;
    unsigned quarters_ = 4, phase_ = 0;
    bool playing_ = false, loop_ = false, reduced_ = false;

    double reference(const EmVolumeView &) const;
    EmVolumeFrame draw(std::size_t index, const EmVolumeView &, unsigned workers) const;
};
} // namespace kr
