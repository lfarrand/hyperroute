// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr::photoelectric {

enum class Package { Unknown, Wlcsp, BareDie };
enum class State { Unknown, Advertising, DirectTestMode, DeepSleep };
enum class Observable { Unknown, Reset, LeakageCurrent, LostAdvertising, ClockGlitch };
enum class PlaneKind { Unknown, Aperture, Seam, LightPipe, Window, Mask, Copper, Fr4, Specular, Diffuse };
enum class Verdict { Incomplete, GeometryOnly, BelowThreshold, Possible, Predicted };

struct Range {
    std::int64_t lo = 0, hi = 0;
    bool operator==(const Range&) const = default;
};

struct Box {
    Range x, y;
    bool operator==(const Box&) const = default;
};

struct Target {
    std::string reference, region, package_revision, silicon_revision;
    Package package = Package::Unknown;
    State state = State::Unknown;
    Box die_nm;
    bool operator==(const Target&) const = default;
};

// Times start at entry into the specified state. Each band is a closed interval.
struct Pulse {
    std::string source;
    std::int64_t start_us = -1, duration_us = 0;
    std::vector<Range> bands_nm;
    bool operator==(const Pulse&) const = default;
};

// Each bin bounds the full band and all incidence angles in the ray bundle.
struct Bin {
    Range nm, ppm{0, -1};
    bool operator==(const Bin&) const = default;
};

struct Plane {
    std::string id;
    PlaneKind kind = PlaneKind::Unknown;
    std::int64_t z_um = -1;
    // The union of these rectangles transmits light. Empty means solid.
    std::vector<Box> openings_nm;
    std::int64_t alignment_nm = -1;
    // Copper and apertures use geometry alone. Other planes need measured bins.
    std::vector<Bin> transfer;
    bool operator==(const Plane&) const = default;
};

struct Path {
    std::string id;
    // Use the physical front-to-back order. A reverse path starts at depth_um.
    std::int64_t depth_um = 0;
    bool reverse = false, through_board = false, bounded = false;
    Box origin_nm{{0, -1}, {0, -1}}, slope_nm_per_um{{0, -1}, {0, -1}}; // signed displacement per unit of travel
    std::vector<Plane> planes;
    // One incident contribution per pulse band. Do not count the same energy twice.
    std::vector<Range> incident_nw_cm2;
    bool operator==(const Path&) const = default;
};

struct Experiment {
    Target target;
    Pulse pulse;
    std::vector<Path> paths;
    bool all_paths_bounded = false; // includes stray light and reflections
    bool operator==(const Experiment&) const = default;
};

struct Calibration {
    Target target;
    Pulse pulse;
    // Bounds on the photoelectric response in millionths of pA per (nW/cm^2).
    std::vector<Bin> response;
    Observable observable = Observable::Unknown;
    std::int64_t trip_ac = 0; // attocoulombs
    // The response bounds apply to all slopes in this box in the unfolded frame.
    Box measured_slope_nm_per_um{{0, -1}, {0, -1}};
};

struct Reading {
    std::int64_t current_na = -1, resets = -1, packets = -1, clock_glitches = -1;
    std::optional<int> temperature_mc;
};

struct Trial {
    Experiment experiment;
    Reading light_on, light_off, opaque_baffle;
    bool blinded = false, thermal_control = false;
    int max_temperature_delta_mc = -1;
    std::int64_t current_noise_na = -1;
};

struct Exposure {
    Range irradiance_nw_cm2, dose_fj_cm2;
};

struct Report {
    Verdict verdict = Verdict::Incomplete;
    std::string reason;
    std::optional<Experiment> geometry;
    std::vector<Exposure> paths; // in experiment order
    Exposure total;
    std::optional<Calibration> calibration;
    std::optional<Range> photocurrent_pa, charge_ac;
    std::optional<Observable> fault;
    std::vector<std::string> interventions;
    std::optional<Trial> trial;
    std::string json() const;
};

Report audit(const Experiment&, const Calibration&, const std::optional<Trial>& = std::nullopt);

} // namespace kr::photoelectric
