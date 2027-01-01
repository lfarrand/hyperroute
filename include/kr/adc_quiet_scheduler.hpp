// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr {
struct PdnCavityReport;
struct BackwardCouplingEstimate;
namespace pdn {
struct Bounce;
}
} // namespace kr

namespace kr::adc_quiet {

// Use one Item 960 timer channel per signal. All timers have the same epoch.
// The release and deadline include the maximum interrupt error on each side.
struct Timer {
    std::string signal, channel;
    unsigned period_ns, tick_ns, release_ns, deadline_ns, duration_ns, jitter_ns;
    unsigned initial_ns; // Trigger phase before the change.
};

enum class Kind { Buck, Pwm, Dma, Spi, Gpio, Radio };
struct Activity {
    Timer timer;
    Kind kind;
    double step_ma, swing_mv;
};

// Give peak magnitudes at the ADC input. Include one path per activity,
// in input order. Use explicit zeros for an isolated path.
struct Path {
    double ripple_uv, pdn_mohm, return_mohm, coupling, tau_ns;
};

// Use the same current step for both board reports and this activity.
// The return report must include the supply net from the cavity request.
std::optional<Path> board_path(const Activity&, const PdnCavityReport&, const pdn::Bounce&,
                               const BackwardCouplingEstimate&, double ripple_uv, double tau_ns);

struct Input {
    Timer sample; // The duration includes the complete acquisition interval.
    unsigned bits;
    double span_uv, floor_uv, max_lsb, min_enob, max_uv;
    std::vector<Path> paths;
};

struct Limits {
    std::uint64_t work = 10000000;
    unsigned threads = 1;
};

enum class Verdict { Unknown, Infeasible, Verified };
struct Noise {
    double predicted_uv = 0, spice_uv = 0;
    bool operator==(const Noise&) const = default;
};

struct Measurement {
    std::vector<Noise> phase; // Instantaneous bounds at multiples of grid_ns.
    Noise peak;               // All acquisitions in one common period.
    double error_lsb = 0, enob = 0, margin_uv = 0;
    bool operator==(const Measurement&) const = default;
};

struct Pin {
    std::string signal;
    double budget_uv;
    Measurement before, after;
    bool operator==(const Pin&) const = default;
};

struct Report {
    Verdict verdict = Verdict::Unknown;
    std::string diagnostic;
    unsigned grid_ns = 0;
    std::vector<Pin> pins;
    // Only a verified report has timer values. Activities precede ADC inputs.
    std::vector<unsigned> phase_ns;
    std::string c_header, rust;
    bool operator==(const Report&) const = default;
};

Report schedule(const std::vector<Activity>&, const std::vector<Input>&, Limits = {});

} // namespace kr::adc_quiet
