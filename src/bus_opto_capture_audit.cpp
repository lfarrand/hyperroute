// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/bus_opto_capture_audit.hpp"
#include "kr/vmin_signoff.hpp"
#include <cmath>
#include <limits>

namespace kr {
namespace {
using Verdict = SupportVerdict;
bool specified(std::optional<double> x) {
    return x && *x > 0 && std::isfinite(*x);
}
} // namespace

BusAudit audit_bus(const BusPhase &b) {
    if (!specified(b.od_hz) || b.od_hz > 1e6 || !specified(b.supply_v) || !specified(b.capacitance_f) ||
        !specified(b.pullup_ohm) || !specified(b.vol_max_v) || *b.vol_max_v >= b.supply_v || !specified(b.sink_a))
        return {};
    BusAudit a;
    const double limit = b.od_hz <= 1e5 ? 1e-6 : (b.od_hz <= 4e5 ? 300e-9 : 120e-9);
    a.min_ohm = (b.supply_v - *b.vol_max_v) / *b.sink_a;
    a.max_ohm = limit / (0.8473 * b.capacitance_f);
    a.rise_s = 0.8473 * b.pullup_ohm * b.capacitance_f;
    if (!specified(a.min_ohm) || !specified(a.max_ohm) || !specified(a.rise_s)) return {};
    if (b.mixed) {
        if (!b.od_released_before_push_pull || !specified(b.high_pulse_s)) return {};
        a.contention = !*b.od_released_before_push_pull;
        if (b.legacy_present) {
            if (!specified(b.legacy_spike_filter_s)) return {};
            a.legacy_conflict = *b.legacy_spike_filter_s < 50e-9 || *b.high_pulse_s >= 50e-9;
        }
    }
    a.verdict = a.contention || a.legacy_conflict || b.pullup_ohm < a.min_ohm || b.pullup_ohm > a.max_ohm
                    ? Verdict::fail
                    : Verdict::pass;
    return a;
}

OptoAudit audit_opto(const OptoSpec &o) {
    if (!specified(o.supply_v) || !specified(o.led_a) || !specified(o.pullup_ohm) || !specified(o.saturation_v) ||
        *o.saturation_v >= o.supply_v || !specified(o.min_ctr_at_temperature) || !specified(o.output_f) ||
        !specified(o.max_rise_s) || !o.aging_loss_fraction ||
        !(*o.aging_loss_fraction >= 0 && *o.aging_loss_fraction <= 1))
        return {};
    const double margin = o.led_a * *o.min_ctr_at_temperature * (1 - *o.aging_loss_fraction) -
                          (o.supply_v - *o.saturation_v) / o.pullup_ohm;
    const double rise = std::log(9.) * o.pullup_ohm * *o.output_f;
    if (!std::isfinite(margin) || !specified(rise)) return {};
    return {margin > 0 && rise <= *o.max_rise_s ? Verdict::pass : Verdict::fail, margin, rise};
}

JumperAudit audit_jumper(const JumperSpec &j, double current) {
    if (!specified(j.max_ohm) || !specified(j.rated_a) || !specified(j.drop_limit_v) || !std::isfinite(current))
        return {};
    current = std::abs(current);
    const double drop = current * *j.max_ohm;
    const bool over = current > *j.rated_a, high = drop > *j.drop_limit_v;
    if (!std::isfinite(drop * current)) return {};
    return {over || high ? Verdict::fail : Verdict::pass, drop, drop * current, over, high};
}

JumperAudit apply_series_jumper(const JumperSpec &j, PinVminResult &pin, PartHeatSource &heat) {
    auto a = audit_jumper(j, pin.current_a);
    if (a.verdict == Verdict::unassessed || pin.branch_kind != BranchKind::Power || !pin.v_min_v ||
        !std::isfinite(pin.v_pin_v - a.drop_v - *pin.v_min_v) || !std::isfinite(heat.power_w + a.power_w) ||
        !std::isfinite(pin.dv_supply_v + a.drop_v)) {
        pin.vmin_checked = false;
        pin.vmin_passed = false;
        pin.margin_v.reset();
        return {};
    }
    heat.power_w += a.power_w;
    pin.dv_supply_v += a.drop_v;
    pin.v_pin_v -= a.drop_v;
    pin.margin_v = pin.v_pin_v - *pin.v_min_v;
    pin.vmin_passed = (!pin.vmin_checked || pin.vmin_passed) && *pin.margin_v >= 0 && a.verdict == Verdict::pass;
    pin.vmin_checked = true;
    return a;
}

CaptureAudit import_logic_capture(std::span<const CaptureWord> words, CaptureTiming t) {
    if (t.period_fs <= 0 || t.trigger_word >= words.size() || t.trigger_latency_samples.value_or(-1) < 0)
        return {};
    constexpr auto max_time = std::numeric_limits<std::int64_t>::max();
    std::int64_t tick = 0, trigger = 0;
    std::size_t pending = 0;
    CaptureAudit a;
    a.comparable = true;
    for (std::size_t i = 0; i < words.size(); ++i) {
        auto w = words[i];
        if (w.drained_before > pending) return {};
        pending -= w.drained_before;
        if (pending == 8192 || w.loss_marker)
            a.overflow = true;
        else
            ++pending;
        if (i == t.trigger_word) trigger = tick;
        const std::int64_t count = 1LL + w.repeats;
        if (count > max_time / t.period_fs - tick) return {};
        // A loss marker destroys alignment for all subsequent words.
        // Unknown levels with a known duration preserve the time axis.
        std::optional<std::uint16_t> levels;
        if (!a.overflow && !w.unknown)
            levels = w.levels;
        else
            a.comparable = false;
        if (!a.runs.empty() && a.runs.back().levels == levels)
            a.runs.back().end_fs = (tick + count) * t.period_fs;
        else
            a.runs.push_back({tick * t.period_fs, (tick + count) * t.period_fs, levels});
        tick += count;
    }
    if (*t.trigger_latency_samples > trigger) return {};
    auto origin = (trigger - *t.trigger_latency_samples) * t.period_fs;
    for (auto &run : a.runs) {
        run.begin_fs -= origin;
        run.end_fs -= origin;
    }
    return a;
}

SupportVerdict compare_capture(std::span<const CaptureWord> words, CaptureTiming t, unsigned channel,
                               std::span<const MixedSignalCoSimulator::Change> trace, std::string_view net) {
    const auto capture = import_logic_capture(words, t);
    if (!capture.comparable || channel >= 16 || net.empty()) return Verdict::unassessed;
    using Logic = MixedSignalCoSimulator::Logic;
    std::vector<MixedSignalCoSimulator::Change> events;
    for (auto &e : trace)
        if (e.net == net) {
            if (!events.empty() &&
                (e.time < events.back().time || (e.time == events.back().time && e.delta <= events.back().delta)))
                return Verdict::unassessed;
            if (e.time >= capture.runs.front().begin_fs && e.time < capture.runs.back().end_fs &&
                e.value != Logic::zero && e.value != Logic::one)
                return Verdict::unassessed;
            events.push_back(e);
        }
    auto state = Logic::X;
    auto next = events.begin();
    bool mismatch = false;
    for (auto &run : capture.runs) {
        auto expected = (*run.levels & (1u << channel)) ? Logic::one : Logic::zero;
        // Jump between changes, avoiding expansion of long constant runs.
        for (auto time = run.begin_fs; time < run.end_fs;) {
            while (next != events.end() && next->time <= time) state = (next++)->value;
            if (state != Logic::zero && state != Logic::one) return Verdict::unassessed;
            mismatch |= state != expected;
            if (next == events.end() || next->time >= run.end_fs) break;
            time += ((next->time - time - 1) / t.period_fs + 1) * t.period_fs;
        }
    }
    return mismatch ? Verdict::fail : Verdict::pass;
}
} // namespace kr
