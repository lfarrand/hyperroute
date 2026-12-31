// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "kr/exact_geometry.hpp"

namespace kr::probe {

// Each audit throws std::invalid_argument if a declaration is missing.
// Never infer isolation from the return graph. Keep all protective bonds intact.
struct Fixture {
    bool isolation_declared = false;
    bool low_voltage_declared = false;
    bool protective_bonds_intact = false;
};

struct Nodes {
    std::string a, b;
};

struct Lead {
    std::string id;
    // A single cable can connect both the USB shield and the USB ground.
    std::vector<Nodes> conductors;
};

struct Conflict {
    Nodes forbidden;
    std::vector<std::string> leads;
};

// Supply all earth bonds and permanent returns as fixed connections.
// The result gives each minimal set per forbidden pair. The shortest set comes first.
// An empty set identifies a short through fixed connections alone.
std::vector<Conflict> enumerate_shorts(Fixture fixture, const std::vector<Nodes>& fixed,
                                      const std::vector<Lead>& leads, const std::vector<Nodes>& forbidden);

struct ProbeModel {
    double source_ohm = 0, input_ohm = 0, tip_f = 0, ground_h = -1;
};

struct TracePoint {
    double time_s, unloaded_v, loaded_tip_v, indicated_v;
    friend bool operator==(const TracePoint&, const TracePoint&) = default;
};

struct Waveform {
    std::vector<TracePoint> trace;
    // Indices refer to the unloaded edges. Check the indicated voltage on the sample grid.
    std::vector<std::size_t> ringing_edges, lost_crossings;
};

// Start at DC equilibrium. Hold each source value for one step.
// The probe indicates the voltage across its parallel input resistance and capacitance.
Waveform compare_waveforms(Fixture fixture, ProbeModel probe, double step_s,
                           const std::vector<double>& source_v, double threshold_v);

std::string waveform_csv(const Waveform& waveform);

// The interval excludes the first endpoint and includes the last. Zero wraps to the frame end.
struct PhaseWindow {
    std::int64_t after_ps = 0, through_ps = 0;
    friend bool operator==(const PhaseWindow&, const PhaseWindow&) = default;
};

struct Timing {
    // Omitted dead time gives no guarantee. Declare zero for a continuous acquisition.
    std::int64_t sample_period_ps = 0, frame_ps = 0, dead_ps = -1;
    // Bound the pulse start phase. Use the whole frame if no bound is available.
    std::optional<PhaseWindow> phase = std::nullopt;
};

struct Pulse {
    std::int64_t width_ps = 0;
    double low_v = 0, high_v = 0;
    double trigger_v = std::numeric_limits<double>::quiet_NaN();
    double logic_v = std::numeric_limits<double>::quiet_NaN();
};

enum class CaptureStatus { UnknownTiming, ThresholdMismatch, MissedPhases, Guaranteed };

struct Capture {
    CaptureStatus status;
    std::vector<PhaseWindow> missed;
};

// Sample at zero and at each period before the dead interval at the end of each frame.
// The voltage is high from the rising edge up to, but excluding, the falling edge.
// Limit each query to fewer than one million full sample gaps for narrow pulses.
Capture audit_capture(Fixture fixture, Pulse pulse, std::optional<Timing> timing);

struct Track {
    exact::Point a, b;
    std::int32_t radius_nm = 0;
};

struct LandPair {
    exact::Point signal, ground;
    std::int32_t radius_nm = 0;
    double added_pf = -1;  // Include both pads.
};

struct Extraction {
    // Supply the complete single-layer signal tree. Split the tracks at each junction.
    exact::Point source, sink;
    std::vector<Track> signal, ground, other;
};

struct Limits {
    std::int32_t clearance_nm = 0, max_return_pitch_nm = 0;
    double max_stub_mm = -1, stub_pf_per_mm = -1, max_added_pf = -1;
};

struct Preview {
    bool path_ok = false, clearance_ok = false, return_ok = false, zero_stub = false;
    double stub_mm = 0, added_pf = 0;
    bool signal_ok = false;
    bool accepted() const { return path_ok && clearance_ok && return_ok && signal_ok; }
};

// Set max_stub_mm to zero to require a branch-free path. Leave the header unpopulated.
Preview preview_landing(Fixture fixture, const Extraction& copper, LandPair spring, Limits limits,
                        std::optional<LandPair> header = std::nullopt);

}  // namespace kr::probe
