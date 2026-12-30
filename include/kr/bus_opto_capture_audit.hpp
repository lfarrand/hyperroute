// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/mixed_signal_cosim.hpp"
#include <span>
#include <string_view>

namespace kr {
enum class SupportVerdict { unassessed, fail, pass };

struct BusPhase {
    // The open-drain segment uses the I2C clock limit. A mixed bus
    // additionally declares the longest push-pull clock high pulse.
    double od_hz, supply_v, capacitance_f, pullup_ohm;
    std::optional<double> vol_max_v, sink_a;
    bool mixed, legacy_present;
    std::optional<bool> od_released_before_push_pull;
    std::optional<double> high_pulse_s, legacy_spike_filter_s;
};
struct BusAudit {
    SupportVerdict verdict = SupportVerdict::unassessed;
    double min_ohm = 0, max_ohm = 0, rise_s = 0;
    bool contention = false, legacy_conflict = false;
};
BusAudit audit_bus(const BusPhase &);

struct OptoSpec {
    double supply_v, led_a, pullup_ohm;
    std::optional<double> saturation_v, min_ctr_at_temperature, aging_loss_fraction, output_f, max_rise_s;
};
struct OptoAudit {
    SupportVerdict verdict = SupportVerdict::unassessed;
    double saturation_margin_a = 0, rise_10_90_s = 0;
};
OptoAudit audit_opto(const OptoSpec &);

struct JumperSpec {
    std::optional<double> max_ohm, rated_a, drop_limit_v;
};
struct JumperAudit {
    SupportVerdict verdict = SupportVerdict::unassessed;
    double drop_v = 0, power_w = 0;
    bool overcurrent = false, excess_drop = false;
};
JumperAudit audit_jumper(const JumperSpec &, double current_a);
struct PinVminResult;
struct PartHeatSource;
// Apply once to a dedicated series supply path and its package heat source.
// Use the returned verdict together with the pin result for sign-off.
JumperAudit apply_series_jumper(const JumperSpec &, PinVminResult &, PartHeatSource &);

struct CaptureWord {
    std::uint16_t levels, repeats;  // one sample followed by 0..65535 repeats
    std::size_t drained_before = 0; // words removed from the FIFO since the prior word
    bool loss_marker = false, unknown = false;
};
struct CaptureTiming {
    std::int64_t period_fs;
    std::size_t trigger_word;
    std::optional<std::int64_t> trigger_latency_samples;
};
struct CaptureRun {
    std::int64_t begin_fs, end_fs; // half open, relative to corrected trigger
    std::optional<std::uint16_t> levels;
};
struct CaptureAudit {
    bool comparable = false, overflow = false;
    std::vector<CaptureRun> runs;
};
CaptureAudit import_logic_capture(std::span<const CaptureWord>, CaptureTiming);
// Check the requested channel at the acquisition ticks of the capture.
// Unknown simulated levels, gaps and loss markers cannot yield a match.
SupportVerdict compare_capture(std::span<const CaptureWord>, CaptureTiming, unsigned channel,
                               std::span<const MixedSignalCoSimulator::Change>, std::string_view net);
} // namespace kr
