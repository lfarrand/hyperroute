// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_port.hpp"

#include <array>
#include <functional>

namespace kr {

struct RfCoupon {
    std::string id, geometry_hash, launcher;
    double length_m = 0;  // For open lines.
    bool operator==(const RfCoupon&) const = default;
};

struct RfLimits {
    double resonance_fraction = 0.01, complex_s11 = 0.02;
    double repeat_s11 = 0, max_step_hz = 0;
    bool operator==(const RfLimits&) const = default;
};

struct RfSetup {
    // Identify the full material stack and source (including loads and terminals).
    std::string material_hash, source_hash, plane, calibration_id;
    double plane_um = 0, z0 = 0, pulse_sigma_hz = 0;
    std::optional<double> load_ohms;
    double load_henry = 0, load_farad = 0;
    FdtdDirection direction = FdtdDirection::positive_x;
    FdtdLoss loss = FdtdLoss::conductivity;
    double low_hz = 0, high_hz = 0;
    std::vector<double> hz;
    RfLimits limits;
    bool operator==(const RfSetup&) const = default;
};

struct RfGrid {
    double pitch_um, air_um, shift_cells, duration_s;
    bool operator==(const RfGrid&) const = default;
};

struct RfRun {
    RfCoupon coupon;
    RfSetup setup;
    RfGrid grid;
    bool operator==(const RfRun&) const = default;
};

// Record the actual axes and boundaries, including the time step. A node
// index alone does not identify a physical plane after refinement.
struct RfLaunch {
    std::size_t signal, ground;
    double signal_um, ground_um;
    std::vector<double> strips_um;
    bool operator==(const RfLaunch&) const = default;
};

struct RfAxes {
    std::vector<double> x, y, z;
    std::array<std::size_t, 3> cpml{};
    std::array<bool, 3> magnetic_symmetry{};
    double dt = 0;
    RfLaunch launch{};
    bool operator==(const RfAxes&) const = default;
};

struct RfSample {
    RfRun recorded;
    RfAxes axes;
    FdtdReflection reflection;
    static RfSample record(const RfRun&, const FieldMeshRequest&, const FieldMesh&,
                           const FdtdRequest&, const FdtdPort&, FdtdReflection);
};
using RfSolver = std::function<RfSample(const RfRun&)>;

struct VnaMetadata {
    RfCoupon coupon;
    std::string calibration_id, plane, cable;
    double plane_um = 0;
    bool open = false, shorted = false, load = false, fixture_removed = false;
    double bound_s11 = -1, bound_hz = -1;  // Negative means unspecified.
};

struct VnaCapture {
    std::filesystem::path path;
    VnaMetadata metadata;
    std::string raw;
    std::string read_error{};
    // Local Touchstone 1.x, full S matrix, port 1. Keep bytes even if decoding fails.
    static VnaCapture read(const std::filesystem::path&, const VnaMetadata&);
};

struct RfError {
    double max_complex_s11 = 0, resonance_shift_hz = 0;
};

struct MeshUncertainty {
    RfError spread, last_refinement;
    double low_hz = 0, high_hz = 0;  // Envelope including bin resolution.
    bool claim = false;
};

enum class VnaState { unverified, rejected, within_limits, outside_limits };
struct HardwareUncertainty {
    std::vector<VnaCapture> captures;
    VnaState state = VnaState::unverified;
    std::string reason;
    bool cable_moved = false;
    double repeat_spread = 0, max_sample_variance = 0;
    std::vector<RfError> error;  // Fine-grid prediction vs each repeat.
    // Worst absolute errors including capture bounds and both dip half-bins.
    std::vector<RfError> upper_bound;
};

struct RfReport {
    std::array<MeshUncertainty, 2> numerical;
    std::array<RfError, 6> paired_change;  // Second coupon relative to the first.
    std::array<HardwareUncertainty, 2> hardware;
    std::optional<std::size_t> lower_resonance;  // No ranking for overlapping intervals.
    std::vector<std::array<RfSample, 2>> pairs;
};

struct OpenLineDelay {
    double delay_s, seconds_per_m;
};

class RfStudy {
public:
    RfStudy(std::array<RfCoupon, 2>, RfSetup, std::array<double, 3> pitches_um,
            std::array<double, 2> air_um, std::array<double, 2> durations_s);

    // Coarse, medium, fine, larger box, half-cell shift and longer decay.
    // The last three runs each change just one input of the fine run.
    RfReport compare(const RfSolver&,
                     std::array<std::vector<VnaCapture>, 2> repeats = {}) const;
    // Order the open lines from short to long. Supply an independent upper
    // bound on one-way differential delay to rule out phase aliasing.
    OpenLineDelay delay(const VnaCapture&, const VnaCapture&, double max_delay_s) const;

private:
    const std::array<RfCoupon, 2> coupons_;
    const RfSetup setup_;
    const std::array<RfGrid, 6> grids_;
};

}  // namespace kr
