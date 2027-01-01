// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/component_derating.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace kr {

DeratingPolicy derating_policy(DeratingProfile profile) {
    // Project starting points, not qualification or standards compliance limits.
    const bool high = profile == DeratingProfile::HighReliability;
    const bool auto_grade = profile == DeratingProfile::Automotive;
    const DeratingLimits base = high ? DeratingLimits{.65, .60, .50, .50, .50, 30}
                        : auto_grade ? DeratingLimits{.75, .75, .65, .65, .65, 20}
                                     : DeratingLimits{.80, .80, .75, .75, .75, 10};
    DeratingPolicy policy{profile, {}};
    for (auto kind : {StressClass::Resistor, StressClass::MLCC, StressClass::Tantalum,
                      StressClass::Electrolytic, StressClass::MOSFET, StressClass::BJT,
                      StressClass::Diode, StressClass::IC, StressClass::Regulator, StressClass::Inductor})
        policy.limits.emplace(kind, base);
    policy.limits.at(StressClass::Resistor).power = high ? .50 : auto_grade ? .60 : .70;
    policy.limits.at(StressClass::MLCC).voltage = high ? .50 : auto_grade ? .60 : .75;
    policy.limits.at(StressClass::Tantalum).voltage = high ? .40 : .50;
    return policy;
}

namespace {

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool valid(const std::optional<double>& x) { return x && positive(*x); }
bool temperature(double x) { return std::isfinite(x) && x >= -273.15; }

bool valid(const DeratingLimits& limits) {
    for (double f : {limits.voltage, limits.current, limits.power, limits.soa, limits.energy})
        if (!positive(f) || f > 1) return false;
    return std::isfinite(limits.temperature_margin_c) && limits.temperature_margin_c >= 0;
}

bool valid_waveform(const std::vector<StressSample>& samples) {
    if (samples.size() < 2 || !positive(samples.back().t_s - samples.front().t_s)) return false;
    double previous = -std::numeric_limits<double>::infinity();
    for (const auto& s : samples) {
        if (!std::isfinite(s.t_s) || s.t_s <= previous || !std::isfinite(s.voltage_v * s.current_a)
            || (s.loss_w && (!std::isfinite(*s.loss_w) || *s.loss_w < 0))
            || (s.clamp_a && !std::isfinite(*s.clamp_a))) return false;
        previous = s.t_s;
    }
    return true;
}

// Diagonalize C^(-1/2) G C^(-1/2) once for a grounded thermal ladder.
// Only the junction row of the eigenvectors enters the driving-point impedance.
std::vector<FosterStage> convert_ladder(const std::vector<CauerStage>& ladder) {
    const auto n = ladder.size();
    if (n > 32) return {};
    std::vector<std::vector<double>> a(n, std::vector<double>(n));
    std::vector<double> row(n);
    row[0] = 1;
    double total_r = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto [r, c] = ladder[i];
        if (!positive(r) || !positive(c)) return {};
        total_r += r;
        a[i][i] = (1 / r + (i ? 1 / ladder[i - 1].resistance_k_per_w : 0)) / c;
        if (i) {
            const auto [prev_r, prev_c] = ladder[i - 1];
            a[i - 1][i] = a[i][i - 1] = -1 / (prev_r * std::sqrt(c) * std::sqrt(prev_c));
        }
    }
    for (int sweep = 0; sweep < 64; ++sweep) {
        bool done = true;
        for (std::size_t p = 0; p < n; ++p) {
            for (std::size_t q = p + 1; q < n; ++q) {
                const double off = a[p][q];
                if (std::abs(off) <= 1e-14 * std::sqrt(a[p][p]) * std::sqrt(a[q][q])) continue;
                done = false;
                const double d = (a[q][q] - a[p][p]) / (2 * off);
                const double t = std::copysign(1.0, d) / (std::abs(d) + std::hypot(1.0, d));
                const double c = 1 / std::hypot(1.0, t);
                const auto rotate = [c, t](double& x, double& y) {
                    const double tmp = c * (x - t * y);
                    y = c * (y + t * x);
                    x = tmp;
                };
                rotate(row[p], row[q]);
                a[p][p] -= t * off;
                a[q][q] += t * off;
                a[p][q] = a[q][p] = 0;
                for (std::size_t k = 0; k < n; ++k) {
                    if (k == p || k == q) continue;
                    rotate(a[k][p], a[k][q]);
                    a[p][k] = a[k][p];
                    a[q][k] = a[k][q];
                }
            }
        }
        if (!done) continue;
        std::vector<FosterStage> stages;
        double dc = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const double tau = 1 / a[i][i];
            const double r = tau * row[i] * row[i] / ladder.front().capacitance_j_per_k;
            stages.push_back({r, tau});
            dc += r;
        }
        if (positive(total_r) && std::abs(dc - total_r) <= 1e-8 * total_r) return stages;
        break;
    }
    return {};
}

std::vector<TemperatureSample> temperatures(const ComponentMission& part) {
    const auto& model = part.thermal;
    if (model.theta_ja.has_value() + model.theta_jc.has_value() + !model.foster.empty()
        + !model.cauer.empty() != 1 || !temperature(part.ambient_c)) return {};
    const auto theta = model.theta_jc ? model.theta_jc : model.theta_ja;
    if (theta && !valid(theta)) return {};
    if (model.theta_jc && (!model.case_c || !temperature(*model.case_c))) return {};
    const double base = model.theta_jc ? *model.case_c : part.ambient_c;
    const auto stages = model.cauer.empty() ? model.foster : convert_ladder(model.cauer);
    if (!theta && stages.empty()) return {};
    for (const auto& stage : stages)
        if (!positive(stage.resistance_k_per_w) || !positive(stage.tau_s)) return {};

    std::vector<TemperatureSample> trace;
    trace.reserve(part.waveform.size());
    std::vector<double> rise(stages.size());
    double previous_loss = 0;
    for (const auto& sample : part.waveform) {
        const double loss = sample.loss_w.value_or(std::abs(sample.voltage_v * sample.current_a));
        double tj = base + theta.value_or(0) * loss;
        const double dt = trace.empty() ? 0 : sample.t_s - trace.back().t_s;
        for (std::size_t i = 0; i < stages.size(); ++i) {
            const auto [r, tau] = stages[i];
            // Exact convolution on a held interval, including exponential cooling.
            rise[i] += (r * previous_loss - rise[i]) * -std::expm1(-dt / tau);
            tj += rise[i];
        }
        if (!temperature(tj)) return {};
        trace.push_back({sample.t_s, tj});
        previous_loss = loss;
    }
    return trace;
}

StressInterval interval(const std::vector<StressSample>& samples, std::size_t i) {
    return {samples[i].t_s, samples[std::min(i + 1, samples.size() - 1)].t_s};
}

void measure(const ComponentMission& part, ComponentStress& out) {
    const auto& samples = part.waveform;
    const double duration = samples.back().t_s - samples.front().t_s;
    double mean = 0, variance = 0;
    bool pulsing = false;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto& s = samples[i];
        const double power = s.voltage_v * s.current_a * (part.current_leaves_positive_terminal ? -1 : 1);
        out.peak_voltage_v = std::max(out.peak_voltage_v, std::abs(s.voltage_v));
        out.peak_current_a = std::max(out.peak_current_a, std::abs(s.current_a));
        out.peak_power_w = std::max(out.peak_power_w, std::abs(power));
        if (i + 1 == samples.size()) break;
        const auto span = interval(samples, i);
        const double dt = span.end_s - span.start_s;
        const double delta = s.current_a - mean;
        mean += delta * (dt / (span.end_s - samples.front().t_s));
        variance += (dt / duration) * delta * (s.current_a - mean);
        out.energy_j += power * dt;
        if (power != 0) {
            if (!pulsing) out.pulses.push_back({span, 0, 0, {}, {}, {}});
            auto& pulse = out.pulses.back();
            pulse.interval.end_s = span.end_s;
            pulse.peak_power_w = std::max(pulse.peak_power_w, std::abs(power));
            pulse.energy_j += power * dt;
        }
        pulsing = power != 0;
    }
    out.measured = true;
    out.ripple_rms_a = std::sqrt(std::max(variance, 0.0));
    out.rms_a = std::hypot(out.ripple_rms_a, mean);
    out.trajectory = temperatures(part);
    for (const auto& s : out.trajectory)
        if (!out.peak_temperature || s.temperature_c > out.peak_temperature->temperature_c)
            out.peak_temperature = s;
}

// Each check retains the worst utilization and both first crossings.
void observe(StressCheck& check, double value, double rated, double derated, StressInterval span,
             std::optional<StressInterval> crossing = {}) {
    const auto status = value > rated ? StressStatus::AbsMaxViolation
                      : value > derated ? StressStatus::DeratingWarn : StressStatus::Pass;
    if (status != StressStatus::Pass && !check.first_offending)
        check.first_offending = crossing.value_or(span);
    if (status == StressStatus::AbsMaxViolation && !check.first_absolute)
        check.first_absolute = crossing.value_or(span);
    check.status = std::max(status, check.status);
    if (check.rated == 0 || value / rated > check.measured / check.rated) {
        check.measured = value;
        check.rated = rated;
        check.derated = derated;
        check.limiting = span;
    }
}

template<class Probe>
void check_samples(ComponentStress& out, const ComponentMission& part, const std::string& metric,
                   std::optional<double> rated, double fraction, Probe probe) {
    if (!valid(rated)) {
        out.missing.push_back(metric);
        return;
    }
    auto& check = out.checks.emplace_back();
    check.metric = metric;
    for (std::size_t i = 0; i < part.waveform.size(); ++i)
        observe(check, probe(part.waveform[i]), *rated, *rated * fraction, interval(part.waveform, i));
}

void check_rms(ComponentStress& out, const ComponentMission& part, const std::string& metric,
               double value, std::optional<double> rated, double fraction) {
    if (!valid(rated)) {
        out.missing.push_back(metric);
        return;
    }
    auto& check = out.checks.emplace_back();
    check.metric = metric;
    observe(check, value, *rated, *rated * fraction,
            {part.waveform.front().t_s, part.waveform.back().t_s});
}

bool valid_soa(const std::vector<SoaLimit>& curve) {
    double last_width = 0, last_power = std::numeric_limits<double>::infinity();
    for (const auto& [width, power] : curve) {
        if (!positive(width) || !positive(power) || width <= last_width || power > last_power)
            return false;
        last_width = width;
        last_power = power;
    }
    return !curve.empty();
}

double log_interpolate(double x, double x0, double x1, double y0, double y1) {
    if (x == x1 || y0 == y1) return y1;
    const auto log_ratio = [](double a, double b) {
        return std::abs(a - b) < .5 * b ? std::log1p((a - b) / b) : std::log(a) - std::log(b);
    };
    const double f = log_ratio(x, x0) / log_ratio(x1, x0);
    return std::exp(std::lerp(std::log(y0), std::log(y1), f));
}

void minimize(std::optional<double>& result, double value) {
    if (!result || value < *result) result = value;
}

void check_soa(ComponentStress& out, const ComponentMission& part, double fraction) {
    const auto& curve = part.ratings.soa;
    const auto& samples = part.waveform;
    if (!valid_soa(curve)) {
        out.missing.emplace_back("soa_curve");
        return;
    }
    StressCheck check;
    check.metric = "soa_w";
    bool outside = false;
    std::size_t i = 0;
    for (auto& pulse : out.pulses) {
        const auto [start, end] = pulse.interval;
        const double width = end - start;
        if (width < curve.front().width_s || width > curve.back().width_s) {
            outside = true;
            continue;
        }
        // Check successive prefixes to locate the first offending sample.
        // A later peak must not move that crossing back to the pulse start.
        while (samples[i].t_s < start) ++i;
        double peak = 0;
        for (; samples[i].t_s < end; ++i) {
            const auto span = interval(samples, i);
            const double elapsed = span.end_s - start;
            peak = std::max(peak, std::abs(samples[i].voltage_v * samples[i].current_a));
            if (elapsed < curve.front().width_s) continue;
            const auto upper = std::lower_bound(curve.begin(), curve.end(), elapsed,
                [](const SoaLimit& p, double w) { return p.width_s < w; });
            const auto& lo = upper == curve.begin() ? *upper : *(upper - 1);
            const double limit = log_interpolate(elapsed, lo.width_s, upper->width_s,
                                                 lo.power_w, upper->power_w);
            observe(check, peak, limit, limit * fraction, {start, span.end_s}, span);
            pulse.soa_limit_w = limit;
            pulse.soa_margin_w = limit - peak;
        }
        minimize(out.soa_margin_w, *pulse.soa_margin_w);

        // Invert the curve only where it brackets the measured pulse power.
        if (peak > curve.front().power_w || peak < curve.back().power_w) continue;
        const auto below = std::upper_bound(curve.begin(), curve.end(), peak,
            [](double p, const SoaLimit& point) { return p > point.power_w; });
        const auto& a = *(below - 1);
        const double allowed = a.power_w == peak ? a.width_s :
            log_interpolate(peak, a.power_w, below->power_w, a.width_s, below->width_s);
        pulse.soa_width_margin_s = allowed - width;
        minimize(out.soa_width_margin_s, allowed - width);
    }
    if (outside) out.missing.emplace_back("soa_duration");
    if (check.rated > 0) out.checks.push_back(check);
}

// The rolling integral is linear between events at sample boundaries and
// boundaries shifted by one window. Merge those two sorted streams in O(N).
void check_energy(ComponentStress& out, const std::vector<StressSample>& samples,
                  EnergyLimit limit, double fraction) {
    const auto [window, rated] = limit;
    const double start = samples.front().t_s, end = samples.back().t_s;
    if (!positive(window) || !positive(rated) || window > end - start ||
        start + window <= start || end - window >= end) {
        out.missing.emplace_back("energy_window");
        return;
    }
    auto& check = out.checks.emplace_back();
    check.metric = "window_energy_j";
    const auto power = [&](std::size_t i) {
        return std::abs(samples[i].voltage_v * samples[i].current_a);
    };
    std::size_t right = 0, left = 0;
    double now = start, energy = 0;
    while (right + 1 < samples.size()) {
        const double enter = samples[right + 1].t_s;
        const double leave = samples[left].t_s + window;
        const double next = std::min(enter, leave);
        energy += (next - now) * (power(right) - (left ? power(left - 1) : 0));
        if (next >= start + window)
            observe(check, std::max(0.0, energy), rated, rated * fraction, {next - window, next});
        if (next == enter) ++right;
        if (next == leave) ++left;
        now = next;
    }
}

void check_temperature(ComponentStress& out, const StressRatings& ratings, double margin) {
    const auto max_c = ratings.max_temperature_c;
    if (!out.peak_temperature) out.missing.emplace_back("thermal_impedance");
    if (!valid(max_c) || *max_c <= margin) {
        out.missing.emplace_back("max_temperature_c");
        return;
    }
    if (!out.peak_temperature) return;
    auto& check = out.checks.emplace_back();
    check.metric = "temperature_c";
    bool outside = false;
    for (const auto& [t, tj] : out.trajectory) {
        observe(check, tj, *max_c, *max_c - margin, {t, t});
        if (ratings.min_temperature_c &&
            (!temperature(*ratings.min_temperature_c) || tj < *ratings.min_temperature_c)) {
            outside = true;
        }
    }
    if (outside) out.missing.emplace_back("temperature_range");
}

void check_life(ComponentStress& out, const ComponentMission& part) {
    const auto& ratings = part.ratings;
    if (!valid(ratings.life_hours) || !ratings.life_min_c || !temperature(*ratings.life_min_c)) {
        out.missing.emplace_back("life_rating");
        return;
    }
    if (!out.peak_temperature || !valid(ratings.max_temperature_c)) return;
    const double core = out.peak_temperature->temperature_c;
    if (core < *ratings.life_min_c || core > *ratings.max_temperature_c ||
        (ratings.min_temperature_c && core < *ratings.min_temperature_c)) {
        out.missing.emplace_back("life_temperature_range");
        return;
    }
    if (part.kind == StressClass::Electrolytic) {
        const double base = part.thermal.theta_jc ? *part.thermal.case_c : part.ambient_c;
        out.seal = seal_life_at_rise(*ratings.life_hours, *ratings.max_temperature_c, base, core - base,
                                     ratings.ripple_heating, ratings.seal_years,
                                     ratings.manufacturer_qualification);
        if (!out.seal || !positive(out.seal->years * 8760)) out.missing.emplace_back("seal_life");
        else out.life_hours = out.seal->years * 8760;
        return;
    }
    const double life = *ratings.life_hours * std::exp2((*ratings.max_temperature_c - core) / 10);
    if (positive(life)) out.life_hours = life;
    else out.missing.emplace_back("life_overflow");
}

// A surge rating only applies for the specified duration. Count the entire
// contiguous excursion above working voltage, even if its amplitude changes.
void check_surge(ComponentStress& out, const ComponentMission& part, double fraction) {
    const auto& r = part.ratings;
    if (!valid(r.voltage_v) || !valid(r.surge_voltage_v) || !valid(r.surge_duration_s) ||
        *r.surge_voltage_v < *r.voltage_v) {
        out.missing.emplace_back("surge_envelope");
        return;
    }
    StressCheck voltage, duration;
    voltage.metric = "voltage_v";
    duration.metric = "surge_duration_s";
    std::optional<double> start;
    for (std::size_t i = 0; i < part.waveform.size(); ++i) {
        const auto span = interval(part.waveform, i);
        const double v = std::max(part.waveform[i].voltage_v, 0.0);
        const bool surge = v > *r.voltage_v;
        const double rated = surge ? *r.surge_voltage_v : *r.voltage_v;
        observe(voltage, v, rated, rated * fraction, span);
        if (!surge) {
            start.reset();
            continue;
        }
        if (!start) start = span.start_s;
        observe(duration, span.end_s - *start, *r.surge_duration_s, *r.surge_duration_s,
                {*start, span.end_s}, span);
    }
    if (start) out.missing.emplace_back("incomplete_surge");
    out.checks.push_back(voltage);
    if (duration.rated > 0) out.checks.push_back(duration);
}

void check_part(ComponentStress& out, const ComponentMission& part, const DeratingLimits& limits) {
    const auto& r = part.ratings;
    const auto current = [](const StressSample& s) { return std::abs(s.current_a); };
    const auto power = [](const StressSample& s) { return std::abs(s.voltage_v * s.current_a); };
    check_temperature(out, r, limits.temperature_margin_c);
    for (const auto& limit : r.energy_limits)
        check_energy(out, part.waveform, limit, limits.energy);
    const bool polarized = part.kind == StressClass::Tantalum || part.kind == StressClass::Electrolytic;
    if (polarized && (r.surge_voltage_v || r.surge_duration_s))
        check_surge(out, part, limits.voltage);
    else if (part.kind != StressClass::Inductor)
        check_samples(out, part, "voltage_v", r.voltage_v, limits.voltage, [polarized](const auto& s) {
            return polarized ? std::max(s.voltage_v, 0.0) : std::abs(s.voltage_v);
        });
    switch (part.kind) {
    case StressClass::Resistor: {
        const double knee = r.resistor_knee_c.value_or(limits.resistor_knee_c);
        if (!valid(r.max_temperature_c) || !temperature(knee) || knee >= *r.max_temperature_c ||
            !temperature(part.ambient_c) || part.ambient_c >= *r.max_temperature_c ||
            (r.min_temperature_c && part.ambient_c < *r.min_temperature_c)) {
            out.missing.emplace_back("resistor_curve");
            break;
        }
        const double factor = part.ambient_c <= knee ? 1 :
            (*r.max_temperature_c - part.ambient_c) / (*r.max_temperature_c - knee);
        check_samples(out, part, "power_w", r.power_w, factor * limits.power, power);
        break;
    }
    case StressClass::MLCC:
        check_rms(out, part, "ripple_rms_a", out.ripple_rms_a, r.ripple_rms_a, limits.current);
        break;
    case StressClass::Tantalum:
    case StressClass::Electrolytic:
        if (std::any_of(part.waveform.begin(), part.waveform.end(),
                        [](const auto& s) { return s.voltage_v < 0; }))
            check_samples(out, part, "reverse_voltage_v", r.reverse_voltage_v, limits.voltage,
                          [](const auto& s) { return std::max(-s.voltage_v, 0.0); });
        check_samples(out, part, "surge_a", r.surge_a, limits.current, current);
        check_life(out, part);
        break;
    case StressClass::MOSFET:
    case StressClass::BJT:
    case StressClass::Diode:
        check_samples(out, part, "current_a", r.current_a, limits.current, current);
        check_samples(out, part, "power_w", r.power_w, limits.power, power);
        check_soa(out, part, limits.soa);
        if (power(part.waveform.back()) > 0 && power(part.waveform[part.waveform.size() - 2]) == 0)
            out.missing.emplace_back("incomplete_pulse");
        break;
    case StressClass::IC:
    case StressClass::Regulator:
        if (std::any_of(part.waveform.begin(), part.waveform.end(),
                        [](const auto& s) { return !s.clamp_a; }))
            out.missing.emplace_back("clamp_probe");
        else
            check_samples(out, part, "clamp_a", r.clamp_a, limits.current,
                          [](const auto& s) { return std::abs(*s.clamp_a); });
        break;
    case StressClass::Inductor:
        check_samples(out, part, "saturation_a", r.saturation_a, limits.current, current);
        check_rms(out, part, "rms_a", out.rms_a, r.rms_a, limits.current);
        break;
    case StressClass::Unknown:
        out.missing.emplace_back("component_class");
        break;
    }
}

int priority(StressStatus status) {
    return status == StressStatus::AbsMaxViolation ? 0 : status == StressStatus::Unassessed ? 1 : 2;
}

void summarize(ComponentStressReport& report, ComponentStress& part) {
    for (const auto& check : part.checks) {
        const double rated = check.measured / check.rated * 100;
        const double derated = check.measured / check.derated * 100;
        part.worst_rated_percent = std::max(part.worst_rated_percent.value_or(0), rated);
        part.worst_derated_percent = std::max(part.worst_derated_percent.value_or(0), derated);
        if (check.status == StressStatus::Pass) continue;
        part.status = std::max(part.status, check.status);
        report.violations.push_back({part.reference, check.metric, check.status,
                                     check.first_absolute ? check.first_absolute : check.first_offending});
    }
    for (const auto& reason : part.missing) {
        part.status = StressStatus::Unassessed;
        report.violations.push_back({part.reference, reason, part.status, {}});
    }
}

}  // namespace

ComponentStressReport ComponentStressDeratingAnalyzer::analyze(
    std::span<const ComponentMission> missions, const DeratingPolicy& policy) {
    ComponentStressReport report{policy.profile, {}, {}};
    std::map<std::string, const ComponentMission*> fitted;
    for (const auto& part : missions) {
        if (!part.fitted) continue;
        if (part.reference.empty() || !fitted.emplace(part.reference, &part).second)
            throw std::invalid_argument("Expected a unique, nonempty fitted component reference");
    }
    for (const auto& [ref, part] : fitted) {
        auto& out = report.parts.emplace_back();
        out.reference = ref;
        out.kind = part->kind;
        const auto it = policy.limits.find(part->kind);
        if (!valid_waveform(part->waveform)) out.missing.emplace_back("waveform");
        else if (it == policy.limits.end() || !valid(it->second)) out.missing.emplace_back("class_policy");
        else {
            measure(*part, out);
            if (!std::isfinite(out.energy_j) || !std::isfinite(out.rms_a))
                out.missing.emplace_back("waveform_overflow");
            else check_part(out, *part, it->second);
        }
        summarize(report, out);
    }
    std::stable_sort(report.violations.begin(), report.violations.end(), [](const auto& a, const auto& b) {
        return std::tuple{priority(a.status), std::string_view(a.reference), std::string_view(a.metric)}
             < std::tuple{priority(b.status), std::string_view(b.reference), std::string_view(b.metric)};
    });
    return report;
}

namespace {

const char* status_name(StressStatus status) {
    switch (status) {
    case StressStatus::Pass: return "PASS";
    case StressStatus::DeratingWarn: return "DERATING_WARN";
    case StressStatus::AbsMaxViolation: return "ABS_MAX_VIOLATION";
    case StressStatus::Unassessed: return "UNASSESSED";
    }
    throw std::invalid_argument("Invalid stress status");
}

std::string quote(const std::string& text) {
    std::string result = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : text) {
        if (c < 32) {
            result += "\\u00";
            result += hex[c / 16];
            result += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') result += '\\';
            result += static_cast<char>(c);
        }
    }
    return result + '"';
}

void number(std::ostream& stream, std::optional<double> value) {
    if (value && std::isfinite(*value)) stream << *value;
    else stream << "null";
}

void times(std::ostream& stream, const std::optional<StressInterval>& span) {
    if (span) stream << '[' << span->start_s << ',' << span->end_s << ']';
    else stream << "null";
}

template<class T, class Write>
void array(std::ostream& stream, const std::vector<T>& items, Write write) {
    stream << '[';
    for (const auto& item : items) {
        if (&item != &items.front()) stream << ',';
        write(item);
    }
    stream << ']';
}

void write_part(std::ostream& s, const ComponentStress& p) {
    constexpr std::array kinds = {"Unknown", "Resistor", "MLCC", "Tantalum", "Electrolytic",
                                     "MOSFET", "BJT", "Diode", "IC", "Regulator", "Inductor"};
    const auto measurement = [&](double value) {
        if (p.measured) number(s, value);
        else s << "null";
    };
    s << "{\"reference\":" << quote(p.reference)
      << ",\"class\":\"" << kinds.at(static_cast<unsigned>(p.kind))
      << "\",\"status\":\"" << status_name(p.status) << "\",\"peak_voltage_v\":";
    measurement(p.peak_voltage_v);
    s << ",\"peak_current_a\":";
    measurement(p.peak_current_a);
    s << ",\"peak_power_w\":";
    measurement(p.peak_power_w);
    s << ",\"rms_a\":";
    measurement(p.rms_a);
    s << ",\"ripple_rms_a\":";
    measurement(p.ripple_rms_a);
    s << ",\"energy_j\":";
    measurement(p.energy_j);
    s << ",\"worst_rated_percent\":";
    number(s, p.worst_rated_percent);
    s << ",\"worst_derated_percent\":";
    number(s, p.worst_derated_percent);
    s << ",\"peak_temperature_c\":";
    if (p.peak_temperature) s << p.peak_temperature->temperature_c;
    else s << "null";
    s << ",\"peak_temperature_time_s\":";
    if (p.peak_temperature) s << p.peak_temperature->t_s;
    else s << "null";
    s << ",\"life_hours\":";
    number(s, p.life_hours);
    if (p.seal) {
        s << ",\"seal_limited\":" << (p.seal->limited ? "true" : "false")
          << ",\"ambient_clamped\":" << (p.seal->ambient_clamped ? "true" : "false")
          << ",\"outside_life_validity\":" << (p.seal->outside_validity ? "true" : "false")
          << ",\"self_heating_c\":" << p.seal->rise_c;
    }
    s << ",\"soa_margin_w\":";
    number(s, p.soa_margin_w);
    s << ",\"soa_width_margin_s\":";
    number(s, p.soa_width_margin_s);
    s << ",\"missing\":";
    array(s, p.missing, [&](const auto& reason) { s << quote(reason); });
    s << ",\"pulses\":";
    array(s, p.pulses, [&](const StressPulse& pulse) {
        s << "{\"interval_s\":";
        times(s, pulse.interval);
        s << ",\"peak_power_w\":" << pulse.peak_power_w << ",\"energy_j\":";
        number(s, pulse.energy_j);
        s << ",\"soa_limit_w\":";
        number(s, pulse.soa_limit_w);
        s << ",\"soa_margin_w\":";
        number(s, pulse.soa_margin_w);
        s << ",\"soa_width_margin_s\":";
        number(s, pulse.soa_width_margin_s);
        s << '}';
    });
    s << ",\"checks\":";
    array(s, p.checks, [&](const StressCheck& check) {
        s << "{\"metric\":" << quote(check.metric) << ",\"status\":\"" << status_name(check.status)
          << "\",\"measured\":";
        number(s, check.measured);
        s << ",\"rated\":" << check.rated << ",\"derated\":" << check.derated << ",\"limiting_s\":";
        times(s, check.limiting);
        s << ",\"first_offending_s\":";
        times(s, check.first_offending);
        s << ",\"first_absolute_s\":";
        times(s, check.first_absolute);
        s << '}';
    });
    s << '}';
}

}  // namespace

std::string format_component_stress_json(const ComponentStressReport& report) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(15);
    const auto profile = report.profile == DeratingProfile::HighReliability ? "High-Reliability/ECSS-Q-ST-30-11C"
                       : report.profile == DeratingProfile::Automotive ? "Automotive/AEC-Q" : "Commercial/Industrial";
    s << "{\"schema\":\"kr.component_stress\",\"schema_version\":1,\"profile\":\"" << profile
      << "\",\"screening_only\":true,\"parts\":";
    array(s, report.parts, [&](const auto& part) { write_part(s, part); });
    s << ",\"violations\":";
    array(s, report.violations, [&](const StressFinding& finding) {
        s << "{\"reference\":" << quote(finding.reference) << ",\"metric\":" << quote(finding.metric)
          << ",\"status\":\"" << status_name(finding.status) << "\",\"interval_s\":";
        times(s, finding.interval);
        s << '}';
    });
    s << "}\n";
    return s.str();
}

}  // namespace kr
