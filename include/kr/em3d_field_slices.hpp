// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/em3d_field_calc.hpp"
#include "kr/field_dataset_pipeline.hpp"
#include "kr/geometry.hpp"

namespace kr {

// Slice distances (including Vec2) are in millimetres. Local and world
// axes are right-handed, +Z out of the board, positive angles counterclockwise.
enum class EmFieldQuantity { B, Bz, E, J };
enum class EmFieldRamp { Viridis, Turbo };
enum class EmFieldAxis { AngleDeg, OffsetMm, PhaseDeg, FrequencyHz };
enum class EmFieldSide { Stationary, Moving };

struct EmFieldKey {
    std::string pose_id, run_id;
    double frequency_hz = 0;
    auto operator<=>(const EmFieldKey&) const = default;
};

struct EmFieldPose {
    EmFieldKey key;
    double pose_angle_deg = 0;
    Vec2 linear_offset_mm;
    // The sweep abscissa. A frequency sweep controls the plot only. Field
    // pairs are available only at the review's exact solve frequency.
    double parameter = 0;
    double reference = 0, measured_or_fitted = 0;
    std::array<double, 2> budget_limit_band{};
};

struct EmFieldGrid {
    EmFieldKey key;
    std::vector<float> magnitudes;  // row-major, +X then +Y, no padding
};

struct EmFieldPlane {
    std::string id, layer;
    EmFieldSide side = EmFieldSide::Stationary;
    EmFieldQuantity quantity = EmFieldQuantity::Bz;
    double z_elevation_mm = 0;
    Vec2 first_center_mm;
    double pitch_mm = 0;
    std::uint32_t width = 0, height = 0;
    std::vector<EmFieldGrid> grids;
};

struct EmFieldBundle {
    std::string solver_name, board_sha256;
    double frequency_hz = 0;
    std::string coordinate_handedness;  // must equal kTransform, never inferred
    static constexpr std::string_view kTransform = "KiCad_Y_down_to_RH_X_right_Y_up_Z_out";
    Vec2 kicad_datum_mm;
    EmFieldAxis axis = EmFieldAxis::AngleDeg;
    std::string curve_unit;
    std::vector<EmFieldPose> poses;  // expected samples, even if both fields are absent
    std::vector<EmFieldPlane> planes;
    std::vector<EmRecipe> recipes;  // Optional. The index is stable across runs.

    Vec2 world_from_kicad(Vec2 board_mm) const;
    Vec2 kicad_from_world(Vec2 world_mm) const;
};

struct EmFieldFiles {
    std::string json, float32_le;
};

// Both the codec and the viewer throw std::invalid_argument on contract errors.
EmFieldFiles encode_em_field_slices(EmFieldBundle bundle);
EmFieldBundle decode_em_field_slices(std::string_view json, std::string_view float32_le);

// The 3D file uses SI units and peak phasors. Keep it separate from the
// binary32 slice magnitudes. Load only the file for the pose in use.
struct EmFieldDump {
    EmFieldKey key;
    std::string board_sha256;
    EmFieldRecord record;
};
EmFieldDump decode_em_field_dump(std::string_view bytes);

struct EmFieldSparkline {
    std::vector<double> parameters, reference_curve, measured_or_fitted_curve;
    std::vector<std::array<double, 2>> budget_limit_band;
    std::optional<std::size_t> active_cursor_index;
    double scrubber = 0;
};

struct EmFieldScale {
    std::string unit;
    double low = 0, high = 0;
    bool log10 = false;
    EmFieldRamp ramp = EmFieldRamp::Viridis;
};

struct EmFieldProbe {
    Vec2 local_mm;
    std::optional<float> magnitude;  // empty outside the sampled rectangle
};

struct EmFieldFrame {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba;  // top row first, transparent outside or in a gap
    std::string gap;                 // empty for a measured frame
    EmFieldScale scale;
};

class EmFieldSliceViewerEngine {
public:
    explicit EmFieldSliceViewerEngine(EmFieldBundle bundle);
    const EmFieldBundle& bundle() const { return bundle_; }
    const EmFieldSparkline& sparkline() const { return plot_; }
    // Ordered by elevation, then ID. The plane IDs are stable pill selectors.
    std::vector<std::string> plane_ids(EmFieldSide side) const;
    void select_plane(std::string_view id);
    const EmFieldPlane& plane(EmFieldSide side) const;
    void set_scale(EmFieldQuantity quantity, EmFieldRamp ramp, bool log10);
    EmFieldScale scale(EmFieldQuantity quantity) const;

    void scrub(double parameter);  // no snapping or interpolation between samples
    void select_cursor(std::size_t index);
    void step(bool forward = true);
    void set_reduce_motion(bool enabled);
    void play(bool enabled);
    void tick();  // one host playback tick, no wall clock
    std::string gap(EmFieldSide side) const;
    EmQuantity evaluate_recipe(std::size_t recipe, const EmFieldDump& dump,
                               std::size_t cell = 0, EmPoint local = {}) const;

    field::Dataset dataset(const EmFieldDump&, field::Domains, field::Part,
                           std::span<const field::Probe> probes = {}) const;

    // Both panes use the same world centre and pixel pitch. Pixel (0,0)
    // is the centre of the upper left pixel. Probe and frame use the same cells.
    void set_view(Vec2 center_mm, double pixels_per_mm);
    Vec2 pixel_to_world(Vec2 pixel, std::uint32_t width, std::uint32_t height) const;
    std::optional<EmFieldProbe> probe(EmFieldSide side, Vec2 world_mm) const;
    EmFieldFrame render(EmFieldSide side, std::uint32_t width, std::uint32_t height) const;
    std::string svg() const;
    std::string telemetry_json() const;

private:
    void check_dump(const EmFieldDump&) const;
    const EmFieldGrid* grid(EmFieldSide side) const;
    EmFieldBundle bundle_;
    EmFieldSparkline plot_;
    std::array<std::size_t, 2> selected_{};
    std::array<EmFieldScale, 4> scales_;
    Vec2 center_mm_;
    double pixels_per_mm_ = 1;
    bool reduce_motion_ = false, playing_ = false;
};

}  // namespace kr
