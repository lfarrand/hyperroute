// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/adc_quiet_scheduler.hpp"

#include "kr/parallel_runs.hpp"
#include "kr/pdn_cavity.hpp"
#include "kr/shared_return_pdn_pcie7.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::adc_quiet {
namespace {

using Time = std::uint64_t;
using Curve = std::vector<Noise>;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void charge(Limits& limits, Time cost) {
    require(cost <= limits.work, "Work limit");
    limits.work -= cost;
}

bool magnitude(double x) { return x >= 0 && x <= 1e12; }

bool identifier(const std::string& name) {
    return !name.empty() && name.size() <= 64 &&
           name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") ==
               std::string::npos;
}

Time width(const Timer& t) { return t.duration_ns + 2ULL * t.jitter_ns; }

struct Grid {
    unsigned step = 0;
    Time period = 1;
    std::set<std::string> signals, channels;

    void add(const Timer& t) {
        require(identifier(t.signal) && identifier(t.channel) && t.channel != "_" &&
                    signals.insert(t.signal).second && channels.insert(t.channel).second,
                "Missing or duplicate signal or timer");
        require(t.period_ns && t.tick_ns && t.period_ns % t.tick_ns == 0 && t.duration_ns &&
                    t.release_ns <= t.deadline_ns && t.deadline_ns <= t.period_ns &&
                    t.initial_ns < t.period_ns && t.initial_ns % t.tick_ns == 0,
                "Invalid timing");
        for (unsigned x : {t.tick_ns, t.jitter_ns, t.duration_ns}) step = std::gcd(step, x);
        const Time multiple = period / std::gcd(period, Time(t.period_ns));
        require(multiple <= 32768ULL * step / t.period_ns, "Common period exceeds the grid limit");
        period = multiple * t.period_ns;
    }
};

double lsb(const Input& pin) { return std::ldexp(pin.span_uv, -static_cast<int>(pin.bits)); }

double budget(const Input& pin) {
    require(pin.bits && pin.bits <= 32 && magnitude(pin.span_uv) && pin.span_uv >= 1 &&
                magnitude(pin.floor_uv) && magnitude(pin.max_lsb) && pin.max_lsb > 0 &&
                pin.min_enob > 0 && pin.min_enob <= pin.bits && magnitude(pin.max_uv) && pin.max_uv > 0,
            "Invalid ADC budget");
    // Reserve the ideal quantization variance. Bound the extra RMS error by its peak.
    const double ratio = std::exp2(pin.bits - pin.min_enob);
    return std::min({pin.max_uv, pin.max_lsb * lsb(pin), lsb(pin) * std::sqrt((ratio * ratio - 1) / 12)});
}

bool valid(const Path& p) {
    return magnitude(p.ripple_uv) && magnitude(p.pdn_mohm) && magnitude(p.return_mohm) &&
           p.coupling >= 0 && p.coupling <= 1 && magnitude(p.tau_ns) && p.tau_ns > 0;
}

double amplitude(const Activity& source, const Path& p) {
    return p.ripple_uv + source.step_ma * (p.pdn_mohm + p.return_mohm) + 1000 * source.swing_mv * p.coupling;
}

// Inject C * V at each leading edge. Supply V / R through the last active
// point. The 1 ohm load then discharges the capacitor. Start at zero and
// discard at least 20 time constants before reading the last period.
Curve response(const Timer& t, const Path& p, double uv, unsigned grid, Limits& limits) {
    const Time cells = t.period_ns / grid;
    charge(limits, cells);
    Curve result(cells);
    if (uv == 0) return result;

    const double tau = p.tau_ns;
    const double ratio = t.period_ns / tau;
    const double divisions = std::max(2., std::ceil(grid / tau * std::max(128., 8 * ratio)));
    const double warm = std::ceil(20 / ratio);
    require(divisions * static_cast<double>(cells) * (warm + 1) <= 200000, "SPICE time grid exceeds the limit");
    const auto stride = static_cast<Time>(divisions);
    const Time period = stride * cells;
    const Time first = static_cast<Time>(warm) * period + 1;
    const Time stop = first + period - 1;
    charge(limits, stop + 1);

    const double dt = grid / divisions;
    const double volts = uv * 1e-6;
    std::ostringstream deck;
    deck.imbue(std::locale::classic());
    deck << std::setprecision(17) << "* ADC input envelope\nR1 pin 0 1\nC1 pin 0 " << tau << "n\n";
    const auto pulse = [&](double amps, Time hold) {
        deck << "pulse(0 " << amps << ' ' << dt / 2 << "n " << dt / 4 << "n " << dt / 4 << "n "
             << static_cast<double>(hold) + dt / 2 << "n " << t.period_ns << "n)\n";
    };
    deck << "Iedge 0 pin ";
    pulse(volts * tau / dt, 0);
    deck << "Ihold 0 pin ";
    if (width(t) == t.period_ns) deck << volts << '\n';
    else pulse(volts, width(t));
    deck << ".probe pin\n.tran " << dt << "n " << static_cast<double>(stop) * dt << "n\n.end\n";
    PreparedSpice solver(deck.str(), {}, limits.threads);
    TransientRecord trace;
    require(solver.run({}, &trace).passed && trace.volts.contains("pin") && trace.accepted_points > stop &&
                trace.volts.at("pin").size() == trace.accepted_points,
            "Incomplete SPICE transient");

    // Sum every earlier pulse as a geometric series. Between leading edges
    // the sum cannot increase. The grid contains all edges and aperture ends.
    for (Time i = 0; i < cells; ++i) {
        const double age = static_cast<double>(i * grid) - static_cast<double>(width(t));
        const double tail = std::exp(-(age + t.period_ns) / tau) / -std::expm1(-ratio);
        const double model = uv * (std::exp(-std::max(0., age) / tau) + tail);
        const double spice = trace.volts.at("pin")[first + i * stride] * 1e6;
        require(std::isfinite(spice) && std::abs(model - spice) <= 0.1 * spice,
                "SPICE and the phase bound differ by more than 10 percent");
        result[i] = {model, spice};
    }
    return result;
}

Curve combine(const std::vector<Curve>& paths, const std::vector<Activity>& sources,
              const std::vector<unsigned>& phases, const Grid& grid, double floor, Limits& limits) {
    const Time size = grid.period / grid.step;
    charge(limits, size * paths.size());
    Curve phase(size, {floor, floor});
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const auto& path = paths[i];
        const Time offset = (grid.period + sources[i].timer.jitter_ns - phases[i]) / grid.step;
        for (Time k = 0; k < size; ++k) {
            const auto& value = path[(k + offset) % path.size()];
            phase[k].predicted_uv += value.predicted_uv;
            phase[k].spice_uv += value.spice_uv;
        }
    }
    return phase;
}

bool measure(Measurement& m, const Input& pin, unsigned phase, const Grid& grid, Limits& limits) {
    const auto& t = pin.sample;
    const Time start = (grid.period + phase - t.jitter_ns) / grid.step;
    const Time length = width(t) / grid.step;
    charge(limits, (length + 1) * (grid.period / t.period_ns));
    m.peak = {};
    for (Time k = 0; k < m.phase.size(); k += t.period_ns / grid.step) {
        for (Time j = 0; j <= length; ++j) {
            const auto& point = m.phase[(start + k + j) % m.phase.size()];
            m.peak.predicted_uv = std::max(m.peak.predicted_uv, point.predicted_uv);
            m.peak.spice_uv = std::max(m.peak.spice_uv, point.spice_uv);
        }
    }
    const double limit = budget(pin);
    require((m.peak.predicted_uv <= limit) == (m.peak.spice_uv <= limit),
            "SPICE and the model disagree on the acquisition");
    const double peak = std::max(m.peak.predicted_uv, m.peak.spice_uv);
    m.error_lsb = peak / lsb(pin);
    m.enob = pin.bits - 0.5 * std::log2(1 + 12 * m.error_lsb * m.error_lsb);
    m.margin_uv = limit - peak;
    return m.margin_uv >= 0;
}

Time earliest(const Timer& t) {
    const Time start = Time(t.release_ns) + t.jitter_ns;
    return ((start + t.tick_ns - 1) / t.tick_ns) * t.tick_ns;
}

bool fits(const Timer& t, Time phase) {
    return phase + t.duration_ns + t.jitter_ns <= t.deadline_ns;
}

struct Search {
    const std::vector<Activity>& sources;
    const std::vector<Input>& inputs;
    Limits limits;
    Grid grid;
    Report report;
    std::vector<std::vector<Curve>> paths;
    std::vector<unsigned> phases;

    // Each input has its own timer. For fixed source phases, a change to
    // one ADC trigger cannot change the bound at another input.
    bool solve(std::size_t index) {
        if (index < sources.size()) {
            const auto& t = sources[index].timer;
            for (Time x = earliest(t); fits(t, x); x += t.tick_ns) {
                charge(limits, 1);
                phases[index] = static_cast<unsigned>(x);
                if (solve(index + 1)) return true;
            }
            return false;
        }
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const auto& pin = inputs[i];
            const auto& t = pin.sample;
            auto& m = report.pins[i].after;
            m.phase = combine(paths[i], sources, phases, grid, pin.floor_uv, limits);
            Time x = earliest(t);
            while (fits(t, x) && !measure(m, pin, static_cast<unsigned>(x), grid, limits)) x += t.tick_ns;
            if (!fits(t, x)) return false;
            phases[sources.size() + i] = static_cast<unsigned>(x);
        }
        return true;
    }

    void emit() {
        std::ostringstream c, rust;
        c.imbue(std::locale::classic());
        rust.imbue(std::locale::classic());
        c << "#ifndef KR_ADC_QUIET_H\n#define KR_ADC_QUIET_H\n#include <stdint.h>\n"
             "struct kr_trigger { const char *signal, *channel; uint32_t tick_ns, period_ticks, compare_ticks, "
             "duration_ns, jitter_ns; };\n";
        rust << "// Signal, channel, tick_ns, period_ticks, compare_ticks, duration_ns, jitter_ns.\n";
        std::string rows;
        for (std::size_t i = 0; i < phases.size(); ++i) {
            const auto& t = i < sources.size() ? sources[i].timer : inputs[i - sources.size()].sample;
            const auto number = [](Time x) { return std::to_string(x); };
            const auto ticks = number(phases[i] / t.tick_ns);
            const auto tick = number(t.tick_ns);
            const auto period = number(t.period_ns / t.tick_ns);
            const auto fields = "\"" + t.signal + "\", \"" + t.channel + "\", " + tick + ", " + period + ", " +
                                ticks + ", " + number(t.duration_ns) + ", " + number(t.jitter_ns);
            const auto check = [&](const std::string& suffix) {
                const auto phase = ticks + suffix + " * " + tick;
                return phase + " >= " + number(Time(t.release_ns) + t.jitter_ns) + " && " + phase + " + " +
                       number(Time(t.duration_ns) + t.jitter_ns) + " <= " + number(t.deadline_ns) + " && " +
                       period + suffix + " * " + tick + " == " + number(t.period_ns);
            };
            c << "_Static_assert(" << check("ULL") << ", \"" << t.channel << "\");\n";
            rust << "const _: () = assert!(" << check("u64") << ");\n";
            rows += "    {" + fields + "},\n";
        }
        c << "static const struct kr_trigger kr_triggers[] = {\n" << rows << "};\n#endif\n";
        std::replace(rows.begin(), rows.end(), '{', '(');
        std::replace(rows.begin(), rows.end(), '}', ')');
        rust << "pub const KR_TRIGGERS: &[(&str, &str, u32, u32, u32, u32, u32)] = &[\n" << rows << "];\n";
        report.c_header = c.str();
        report.rust = rust.str();
        report.phase_ns = phases;
    }

    Report run() {
        require(!sources.empty() && !inputs.empty() && sources.size() <= 32 && inputs.size() <= 16 &&
                    limits.threads && limits.threads <= 64,
                "Invalid task or thread count");
        bool possible = true;
        for (const auto& s : sources) {
            require(s.kind >= Kind::Buck && s.kind <= Kind::Radio && magnitude(s.step_ma) && magnitude(s.swing_mv),
                    "Invalid activity");
            grid.add(s.timer);
            possible &= fits(s.timer, earliest(s.timer));
            phases.push_back(s.timer.initial_ns);
        }
        for (const auto& pin : inputs) {
            grid.add(pin.sample);
            possible &= fits(pin.sample, earliest(pin.sample));
            require(pin.paths.size() == sources.size(), "Missing or extra path");
            for (const auto& path : pin.paths) require(valid(path), "Invalid coupling or time constant");
            report.pins.push_back({pin.sample.signal, budget(pin), {}, {}});
            phases.push_back(pin.sample.initial_ns);
        }
        report.grid_ns = grid.step;
        if (!possible) {
            report.verdict = Verdict::Infeasible;
            report.diagnostic = "No timer tick meets the release and deadline";
            report.pins.clear();
            return std::move(report);
        }
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const auto& pin = inputs[i];
            auto& row = paths.emplace_back();
            for (std::size_t j = 0; j < sources.size(); ++j) {
                const auto& p = pin.paths[j];
                row.push_back(response(sources[j].timer, p, amplitude(sources[j], p), grid.step, limits));
            }
            auto& m = report.pins[i].before;
            m.phase = combine(row, sources, phases, grid, pin.floor_uv, limits);
            measure(m, pin, pin.sample.initial_ns, grid, limits);
        }
        if (solve(0)) {
            emit();
            report.verdict = Verdict::Verified;
        } else {
            for (auto& pin : report.pins) pin.after = {};
            report.verdict = Verdict::Infeasible;
            report.diagnostic = "No timer assignment meets all ADC budgets";
        }
        return std::move(report);
    }
};
} // namespace

std::optional<Path> board_path(const Activity& activity, const PdnCavityReport& supply, const pdn::Bounce& ground,
                               const BackwardCouplingEstimate& field, double ripple_uv, double tau_ns) {
    const auto it = ground.contribution_mv.find(supply.request.net);
    if (!supply.step || supply.request.net.empty() || it == ground.contribution_mv.end() || !field.available ||
        !magnitude(activity.step_ma) || activity.step_ma == 0) return std::nullopt;
    const auto& step = *supply.step;
    if (!(step.dv_min <= step.dv_max) || !magnitude(step.refinement_error_v)) return std::nullopt;
    const double droop = std::max(std::abs(step.dv_min), std::abs(step.dv_max)) + step.refinement_error_v;
    Path path{ripple_uv, 1e6 * droop / activity.step_ma, 1000 * std::abs(it->second) / activity.step_ma,
              field.kb, tau_ns};
    if (!valid(path)) return std::nullopt;
    return path;
}

Report schedule(const std::vector<Activity>& sources, const std::vector<Input>& inputs, Limits limits) {
    try {
        return Search{sources, inputs, limits, {}, {}, {}, {}}.run();
    } catch (const std::runtime_error& error) {
        Report report;
        report.diagnostic = error.what();
        return report;
    }
}

} // namespace kr::adc_quiet
