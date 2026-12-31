// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/emc_system_receiver.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace kr {
namespace {

using Complex = std::complex<double>;
using Profile = EmcReceiverProfile;
using Limit = std::optional<double>;
constexpr double pi = std::numbers::pi;
constexpr double light = 299792458;
constexpr Complex j{0, 1};

bool automotive(Profile p) {
    return p == Profile::Cispr25Class3 || p == Profile::Cispr25Class5;
}

bool valid_profile(Profile p) {
    return p >= Profile::Cispr32A && p <= Profile::Cispr25Class5;
}

bool positive(double x) { return x > 0 && std::isfinite(x); }
bool passive(double x) { return x >= 0 && std::isfinite(x); }

bool valid(const EmcCapacitor& c) {
    return passive(c.capacitance_f) && passive(c.esr_ohm) && passive(c.esl_h);
}

bool valid(const EmcInductor& l) {
    return passive(l.inductance_h) && passive(l.resistance_ohm) && passive(l.epc_f);
}

bool valid(const EmcCableMode& m, bool field) {
    return positive(m.source_ohm) && positive(m.characteristic_ohm) &&
           (!field || positive(m.termination_ohm)) && valid(m.filter.input) &&
           valid(m.filter.series) && valid(m.filter.output);
}

bool calibrated(const std::optional<EmcCalibration>& cal, double low, double high) {
    return cal && positive(cal->low_hz) && positive(cal->high_hz) &&
           cal->low_hz <= low && high <= cal->high_hz && std::isfinite(cal->correction_db);
}

Complex admittance(const EmcCapacitor& c, Complex s) {
    const auto y = s * c.capacitance_f;
    return y / (1.0 + y * (c.esr_ohm + s * c.esl_h));
}

Complex impedance(const EmcInductor& l, Complex s) {
    const auto z = l.resistance_ohm + s * l.inductance_h;
    return z / (1.0 + s * l.epc_f * z);
}

double db(double amplitude) { return 20 * std::log10(amplitude); }

double sinc(double x) { return x == 0 ? 1 : std::sin(x) / x; }

// Integrate the derivative of a trapezoid. A ramp centred on an edge contributes
// a signed sinc. Reducing the phase first preserves exact even-harmonic nulls.
Complex harmonic_rms(const EmcSwitchingSource& source, unsigned order, double hz) {
    const double cycles = std::remainder(order * source.duty, 1.0);
    return (sinc(pi * hz * source.rise_s) -
            std::polar(1.0, -2 * pi * cycles) * sinc(pi * hz * source.fall_s)) /
           (j * std::numbers::sqrt2 * pi * double(order));
}

// Propagate a unit load voltage back along the lossless line, then through
// the output shunt, series branch and input shunt to the Thevenin generator.
EmcModeResponse solve(const EmcCableMode& mode, Complex load, Complex source,
                      Complex s, double length, double theta, Complex clamp) {
    const double z0 = mode.characteristic_ohm;
    const auto v = std::cos(theta) + j * z0 * std::sin(theta) / load;
    const auto i = std::cos(theta) / load + j * std::sin(theta) / z0;
    const auto& filter = mode.filter;
    const auto series_current = i + admittance(filter.output, s) * v;
    const auto input_v = v + (impedance(filter.series, s) + clamp) * series_current;
    const auto drive = input_v + mode.source_ohm * (series_current + admittance(filter.input, s) * input_v);
    const auto load_v = source / drive;
    // Integral of I_load cos(beta*x) + j V_load sin(beta*x) / Z0 from the load.
    const auto integral = length * load_v *
        (sinc(theta) / load + j * std::sin(theta / 2) * sinc(theta / 2) / z0);
    return {v / i, load_v, i * load_v, integral, db(std::abs(drive / (v + mode.source_ohm * i)))};
}

bool finite(const EmcModeResponse& r) {
    return std::isfinite(std::abs(r.cable_input_ohm)) && std::isfinite(std::abs(r.load_v)) &&
           std::isfinite(std::abs(r.feed_a)) && std::isfinite(std::abs(r.current_integral_am)) &&
           std::isfinite(r.insertion_loss_db);
}

// Broadside transverse Hertzian field with the 1/r^2 and 1/r^3 terms.
// Each wire has half the common current and opposite differential currents.
Complex electric_field(const EmcReceiverFixture& fixture, double k, Complex cm, Complex dm) {
    const double distance = fixture.distance_m;
    const auto path = [&](double r) {
        const double kr = k * r;
        const double phase = k * fixture.cable.spacing_m * distance / (2 * r);
        const auto moment = cm * std::cos(phase) - 2.0 * j * dm * std::sin(phase);
        return moment * std::polar(1.0, -kr) * (1.0 - j / kr - 1.0 / (kr * kr)) / r;
    };
    const double image = std::hypot(distance, 2 * fixture.cable.h_m);
    return j * (376.730313668 * k / (4 * pi)) * (path(distance) + fixture.reflection * path(image));
}

struct Weight {
    double rate;
    double db_below_peak;
};

// CISPR 16-1-1 relative pulse-response points. Reference PK-QP offsets
// at 25 Hz (A) and 100 Hz (B, C/D) are 5.6, 6.1 and 11.4 dB respectively.
double pulse_loss(double rate, std::span<const Weight> points) {
    if (rate <= points.front().rate) return points.front().db_below_peak;
    auto prev = points.front();
    for (auto next : points.subspan(1)) {
        if (rate <= next.rate) {
            const double t = std::log(rate / prev.rate) / std::log(next.rate / prev.rate);
            return std::lerp(prev.db_below_peak, next.db_below_peak, t);
        }
        prev = next;
    }
    return 0;
}

double bandwidth(EmcRbw rbw, double hz) {
    switch (rbw) {
        case EmcRbw::Automatic: return hz < 150e3 ? 200 : (hz < 30e6 ? 9e3 : 120e3);
        case EmcRbw::Hz200: return 200;
        case EmcRbw::Khz9: return 9e3;
        case EmcRbw::Khz120: return 120e3;
        case EmcRbw::Mhz1: return 1e6;
    }
    return 0;
}

struct Limits {
    Limit peak;
    Limit qp;
    Limit average;
};

struct Service {
    double low_mhz;
    double high_mhz;
    double peak5;
    double qp5;  // zero denotes no QP line
    double average5;
    double class3_increment;
};

// CISPR 25 service bands. A TV service without a QP line must not
// mask a mobile or broadcast service that specifies one at the same frequency.
Limits automotive_limits(Profile profile, bool field, double hz) {
    static constexpr Service voltage[] = {
        {0.15, 0.30, 70, 57, 50, 20}, {0.53, 1.8, 54, 41, 34, 16},
        {5.9, 6.2, 53, 40, 33, 12}, {26, 28, 44, 31, 24, 12},
        {30, 54, 44, 31, 24, 12}, {41, 88, 34, 0, 24, 12},
        {68, 87, 38, 25, 18, 12}, {76, 108, 38, 25, 18, 12}
    };
    static constexpr Service alse[] = {
        {30, 54, 40, 27, 20, 12}, {41, 88, 28, 0, 18, 12},
        {68, 87, 35, 22, 15, 12}, {76, 108, 38, 25, 18, 12},
        {142, 175, 35, 22, 15, 12}, {171, 245, 26, 0, 16, 12},
        {174, 230, 32, 0, 22, 12}, {300, 330, 32, 0, 18, 12},
        {380, 512, 38, 25, 18, 12}, {420, 450, 32, 0, 18, 12},
        {468, 944, 41, 0, 31, 12}, {470, 770, 45, 0, 35, 12},
        {820, 960, 44, 31, 24, 12}
    };
    const std::span<const Service> bands = field ? std::span<const Service>(alse)
                                                  : std::span<const Service>(voltage);
    Limits result;
    for (const auto& band : bands) {
        if (hz < band.low_mhz * 1e6 || hz > band.high_mhz * 1e6) continue;
        const auto lower = [&](Limit& line, double value) {
            if (profile == Profile::Cispr25Class3) value += band.class3_increment;
            if (!line || value < *line) line = value;
        };
        lower(result.peak, band.peak5);
        if (band.qp5 > 0) lower(result.qp, band.qp5);
        lower(result.average, band.average5);
    }
    return result;
}

Limits limits(Profile profile, bool field, double hz, double distance) {
    if (automotive(profile)) return automotive_limits(profile, field, hz);
    const bool class_a = profile == Profile::Cispr32A || profile == Profile::Fcc15A;
    if (!field) {
        // CISPR 32 A.9/A.10 and 47 CFR 15.107. Lower limit at a transition.
        if (class_a) return hz < 500e3 ? Limits{{}, 79, 66} : Limits{{}, 73, 60};
        const double qp = hz < 500e3 ? 66 - 10 * std::log(hz / 150e3) / std::log(500.0 / 150)
                                      : (hz <= 5e6 ? 56 : 60);
        return {{}, qp, qp - 10};
    }
    if (profile == Profile::Cispr32A || profile == Profile::Cispr32B) {
        const double qp = (hz <= 230e6 ? 30 : 37) + (class_a ? 10 : 0) + (distance == 3 ? 10 : 0);
        return {{}, qp, {}};
    }
    // 47 CFR 15.109 gives microvolts/metre at 10 m (A) or 3 m (B).
    // For another distance use the 20 dB/decade field extrapolation.
    const double a = hz <= 88e6 ? 90 : hz <= 216e6 ? 150 : hz <= 960e6 ? 210 : 300;
    const double b = hz <= 88e6 ? 100 : hz <= 216e6 ? 150 : hz <= 960e6 ? 200 : 500;
    return {{}, db((class_a ? a * 10 : b * 3) / distance), {}};
}

EmcIndication indication(double level, Limit limit) {
    return {level, limit, limit ? Limit{*limit - level} : std::nullopt};
}

}  // namespace

std::optional<Complex> EmcSystemReceiverModel::lisn_impedance(Profile profile, double hz) {
    const bool auto_lisn = automotive(profile);
    if (!valid_profile(profile) || !(hz >= 150e3 && hz <= (auto_lisn ? 108e6 : 30e6))) return {};
    const auto xl = j * (2 * pi * hz * (auto_lisn ? 5e-6 : 50e-6));
    return 50.0 * xl / (50.0 + xl);
}

std::optional<EmcDetectorResponse> EmcSystemReceiverModel::detector(
        double hz, double rate, EmcRbw rbw, double spread) {
    const double width = bandwidth(rbw, hz);
    if (!(hz >= 9e3 && hz <= 1e9) || !passive(rate) || !(spread >= 0 && spread < 1) || !width)
        return {};
    // Dense, uniform FM sidebands. The tuned bin collects its share of total power.
    const double peak = std::sqrt(width / std::max(width, 2 * hz * spread));
    if (rate == 0) return EmcDetectorResponse{width, peak, peak, peak};
    static constexpr Weight a[] = {{1,22.6}, {2,18.6}, {5,13.1}, {10,9.6}, {25,5.6},
                                   {60,2.6}, {100,1.6}, {200,0}};
    static constexpr Weight b[] = {{1,28.6}, {2,26.6}, {10,16.1}, {20,12.6}, {100,6.1},
                                   {1000,1.6}, {9000,0}};
    static constexpr Weight cd[] = {{1,39.9}, {2,37.4}, {10,25.4}, {20,20.4}, {100,11.4},
                                    {1000,3.4}, {120000,0}};
    const bool band_b = hz < 30e6 || (hz == 30e6 && width == 9e3);
    const double loss = hz < 150e3 ? pulse_loss(rate, a)
                                   : band_b ? pulse_loss(rate, b) : pulse_loss(rate, cd);
    const double average = peak * std::min(1.0, rate / width);
    return EmcDetectorResponse{width, peak, std::max(average, peak * std::pow(10, -loss / 20)), average};
}

EmcReceiverResult EmcSystemReceiverModel::measure(const EmcReceiverFixture& fixture, unsigned order) {
    const auto& source = fixture.source;
    const auto& cable = fixture.cable;
    const double hz = source.switching_hz * order;
    const auto withhold = [&](std::string_view reason) -> EmcReceiverResult {
        return {order, positive(hz) ? hz : 0, reason, {}};
    };
    const bool field = fixture.observation == EmcObservation::Radiated;
    if (!valid_profile(fixture.profile) || (!field && fixture.observation != EmcObservation::Conducted))
        return withhold("unknown fixture");
    const bool vehicle = automotive(fixture.profile);
    const double spread = source.spread_fraction;
    if (!positive(hz) || !(spread >= 0 && spread < 1) ||
        !std::isfinite(source.line_step_v) || !std::isfinite(source.return_step_v) ||
        !(source.duty > 0 && source.duty < 1) || !passive(source.rise_s) || !passive(source.fall_s) ||
        (source.rise_s + source.fall_s) * source.switching_hz * (1 + spread) >
            2 * std::min(source.duty, 1 - source.duty))
        return withhold("invalid switching waveform or order");
    const double low = hz * (1 - spread);
    const double high = hz * (1 + spread);
    if (low < (field ? 30e6 : 150e3) || high > (field ? 1e9 : vehicle ? 108e6 : 30e6))
        return withhold("outside fixture frequency band");
    if (!calibrated(fixture.source_calibration, low, high)) return withhold("missing source calibration");
    if (!calibrated(fixture.detector_calibration, low, high)) return withhold("missing detector calibration");
    if (!cable.reference_conductor) return withhold("missing reference conductor");
    if (!positive(cable.length_m) || !(cable.velocity_factor > 0 && cable.velocity_factor <= 1) ||
        !valid(cable.common, field) || !valid(cable.differential, field) ||
        !valid(cable.ferrite) || !positive(cable.core_loss_ohm))
        return withhold("invalid cable or passive network");
    const double distance = fixture.distance_m;
    if (field) {
        if (vehicle ? distance != 1 : (distance != 3 && distance != 10))
            return withhold("unsupported observation distance");
        if (!positive(cable.h_m) || !positive(cable.spacing_m) || !(std::abs(fixture.reflection) <= 1) ||
            cable.spacing_m > 0.1 * light / high ||
            2 * cable.length_m * cable.length_m > distance * light / high)
            return withhold("outside broadside approximation");
    }
    const EmcRbw standard = (hz < 30e6 || (!field && hz == 30e6)) ? EmcRbw::Khz9 : EmcRbw::Khz120;
    const auto rbw = fixture.rbw == EmcRbw::Automatic ? standard : fixture.rbw;
    const auto response = detector(hz, fixture.pulse_rate_hz, rbw, spread);
    if (!response) return withhold("invalid detector");
    if (source.switching_hz < response->rbw_hz + 2 * hz * spread)
        return withhold("unresolved switching harmonics");

    const auto scale = harmonic_rms(source, order, hz) *
                       std::pow(10, fixture.source_calibration->correction_db / 20);
    const auto cm_source = scale * (0.5 * source.line_step_v + 0.5 * source.return_step_v);
    const auto dm_source = scale * (source.line_step_v - source.return_step_v);
    const auto s = j * (2 * pi * hz);
    const auto winding = impedance(cable.ferrite, s);
    const auto clamp = winding / (1.0 + winding / cable.core_loss_ohm);
    const double k = 2 * pi * hz / light;
    const double theta = k * cable.length_m / cable.velocity_factor;
    const auto port = field ? Complex{} : *lisn_impedance(fixture.profile, hz);
    const auto cm = solve(cable.common, field ? cable.common.termination_ohm : port / 2.0,
                          cm_source, s, cable.length_m, theta, clamp);
    const auto dm = solve(cable.differential, field ? cable.differential.termination_ohm : 2.0 * port,
                          dm_source, s, cable.length_m, theta, {});
    if (!finite(cm) || !finite(dm)) return withhold("singular network");
    const double amplitude = field
        ? std::abs(electric_field(fixture, k, cm.current_integral_am, dm.current_integral_am))
        : std::max(std::abs(cm.load_v + dm.load_v / 2.0), std::abs(cm.load_v - dm.load_v / 2.0));
    const double base = 120 + db(amplitude) + fixture.detector_calibration->correction_db;
    const double peak = base + db(response->peak);
    const double qp = base + db(response->quasi_peak);
    const double avg = base + db(response->average);
    if (!std::isfinite(peak) || !std::isfinite(qp) || !std::isfinite(avg))
        return withhold("no finite signal at receiver");
    const auto lines = rbw == standard ? limits(fixture.profile, field, hz, distance) : Limits{};
    return {order, hz, {}, EmcReceiverReading{cm, dm, clamp, field ? "dBuV/m" : "dBuV",
            response->rbw_hz, indication(peak, lines.peak), indication(qp, lines.qp),
            indication(avg, lines.average)}};
}

std::vector<EmcReceiverResult> EmcSystemReceiverModel::spectrum(
        const EmcReceiverFixture& fixture, std::span<const unsigned> harmonics) {
    std::vector<EmcReceiverResult> results;
    results.reserve(harmonics.size());
    for (unsigned order : harmonics) results.push_back(measure(fixture, order));
    return results;
}

namespace {

// Four equal RC sections. Each impulse excites all later sections through
// exp(-x) times a cubic polynomial. Advance directly between events.
struct ReplayFilter {
    Complex a{}, b{}, c{}, d{};
    double time_s{};

    void advance(double time, double pole) {
        const double x = (time - time_s) * pole;
        const double decay = std::exp(-x);
        d = decay * (d + x * (c + x / 2 * (b + x / 3 * a)));
        c = decay * (c + x * (b + x / 2 * a));
        b = decay * (b + x * a);
        a *= decay;
        time_s = time;
    }
};

}  // namespace

std::optional<EmcReplayResult> EmcSystemReceiverModel::replay(
        const EmcReplaySettings& s, std::span<const EmcPulse> pulses) {
    const double hz = s.tuned_hz;
    const double width = bandwidth(s.rbw, hz);
    if (!(hz >= 9e3 && hz <= 1e9) || !width || !positive(s.dwell_s) ||
        !passive(s.max_pwm_period_s) || !calibrated(s.detector, hz - width/2, hz + width/2))
        return {};
    // The full IF width spans the two half-amplitude points.
    const double pole = pi * width / std::sqrt(std::numbers::sqrt2 - 1);
    const double steps = std::ceil(32 * width * s.dwell_s);
    if (!(steps >= 1 && steps <= 100000000)) return {};
    const double dt = s.dwell_s / steps;
    const double gain = std::numbers::sqrt2 * pole * std::pow(10., s.detector.correction_db / 20);
    if (!positive(gain) || !positive(dt)) return {};

    const bool band_b = hz < 30e6 || width == 9e3;
    const double charge = -std::expm1(-dt / (hz < 150e3 ? 0.045 : 0.001));
    const double discharge = -std::expm1(-dt / (hz < 150e3 ? 0.5 : band_b ? 0.16 : 0.55));
    EmcReplayResult out{hz, s.dwell_s, width};
    ReplayFilter filter;
    double last = 0, qp = 0;
    auto pulse = pulses.begin();
    for (int i = 1; i <= static_cast<int>(steps); ++i) {
        const double time = i == steps ? s.dwell_s : i * dt;
        while (pulse != pulses.end() && pulse->time_s <= time) {
            if (pulse->time_s < last || !std::isfinite(pulse->area_vs)) return {};
            out.longest_gap_s = std::max(out.longest_gap_s, pulse->time_s - last);
            last = pulse->time_s;
            filter.advance(last, pole);
            // Mix before detection. All sidebands share the same complex state.
            filter.a += gain * pulse->area_vs * std::polar(1., -2 * pi * std::remainder(hz * last, 1.));
            ++pulse;
        }
        filter.advance(time, pole);
        const double envelope = std::abs(filter.d);
        if (!std::isfinite(envelope)) return {};
        out.peak_v = std::max(out.peak_v, envelope);
        out.average_v += (envelope - out.average_v) / i;
        qp += (envelope - qp) * (envelope > qp ? charge : discharge);
        out.quasi_peak_v = std::max(out.quasi_peak_v, qp);
    }
    if (pulse != pulses.end()) return {};
    out.longest_gap_s = std::max(out.longest_gap_s, s.dwell_s - last);
    out.pwm_dropout = s.max_pwm_period_s > 0 && out.longest_gap_s > s.max_pwm_period_s;
    return out;
}

}  // namespace kr
