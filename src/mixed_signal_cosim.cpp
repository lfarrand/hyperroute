// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mixed_signal_cosim.hpp"
#include "sparse_lu.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace kr {
namespace {
using Sim = MixedSignalCoSimulator;
using Time = Sim::Time;
using Logic = Sim::Logic;
using Kind = Sim::Kind;
using enum Sim::Logic;
using Values = std::vector<double>;
constexpr Time limit = std::numeric_limits<Time>::max() / 4;
constexpr double fs = 1e-15;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid mixed-signal model or event");
}
bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
bool binary(Logic v) {
    return v == zero || v == one;
}
Logic bit(bool high) {
    return high ? one : zero;
}
Logic invert(Logic v) {
    return binary(v) ? bit(v == zero) : X;
}

void validate(const Sim::Circuit& c, Sim::Options o) {
    require(positive(c.supply) && o.stop > 0 && o.stop <= limit && o.max_step > 0 && o.max_delta_cycles &&
            o.max_events && o.max_samples && c.stimuli.size() <= o.max_events);
    const auto n = c.initial_volts.size();
    require(n && n <= 4096 && c.initial_volts.front() == 0);
    for (double v : c.initial_volts) require(std::isfinite(v));
    for (const auto* group : {&c.resistors, &c.capacitors, &c.inductors})
        for (auto b : *group)
            require(b.a < n && b.b < n && b.a != b.b && positive(b.value) &&
                    std::isfinite(b.initial_current));
    for (auto b : c.biases) require(b.node && b.node < n && std::isfinite(b.volts) && positive(b.ohms));
    for (auto d : c.diodes)
        require(d.anode < n && d.cathode < n && d.anode != d.cathode && positive(d.saturation) &&
                positive(d.emission));
    for (auto m : c.mosfets)
        require(m.drain < n && m.gate < n && m.source < n && m.drain != m.source && positive(m.threshold) &&
                positive(m.beta));
    auto duration = [](Time t) { return t >= 0 && t <= limit; };
    for (const auto& d : c.outputs)
        require(d.node && d.node < n && d.v_ol >= 0 && d.v_ol < d.v_oh.value_or(c.supply) &&
                d.v_oh.value_or(c.supply) <= c.supply && positive(d.r_high) && positive(d.r_low) &&
                positive(d.r_hi_z) && duration(d.t_rise) && duration(d.t_fall));
    for (const auto& a : c.inputs)
        require(a.node && a.node < n && a.v_il >= 0 && a.v_il < a.v_ih && a.v_ih <= c.supply &&
                duration(a.max_transition_time));
    for (const auto& g : c.gates) {
        require(duration(g.t_pd_lh) && duration(g.t_pd_hl) && duration(g.setup) && duration(g.hold) &&
                (g.delay == Sim::Delay::inertial || g.delay == Sim::Delay::transport) && g.initial >= zero &&
                g.initial <= Z && g.kind >= Kind::AND && g.kind <= Kind::OPEN_DRAIN);
        auto size = g.inputs.size();
        switch (g.kind) {
        case Kind::PWM_GEN: require(!size && duration(g.period) && g.high > 0 && g.high < g.period); break;
        case Kind::COUNTER: require((size == 1 || size == 2) && g.counter_bit < 64); break;
        case Kind::D_FF: require(size == 2 || size == 4); break;
        case Kind::MUX: require(size == 3); break;
        case Kind::SR_LATCH:
        case Kind::TRIBUF: require(size == 2); break;
        default: require(g.kind <= Kind::XNOR ? size >= 2 : size == 1);
        }
    }
}

struct Ramp {
    Time start{}, end{};
    double from{}, to{}, conductance{};
    double at(Time t) const {
        if (t >= end) return to;
        return std::lerp(from, to, static_cast<double>(t - start) / static_cast<double>(end - start));
    }
};
using Drives = std::vector<std::vector<Ramp>>;
struct State {
    Values v, current;
};

// Variable-step BDF2. Restart with backward Euler at a discontinuity or
// after a very short breakpoint step. Trials never mutate accepted history.
struct Analog {
    const Sim::Circuit& c;
    const Drives& drives;
    State last, older;
    Time previous_step{};
    SpiceSparseLU<double> lu;
    std::vector<Sim::Branch> constraints;

    Analog(const Sim::Circuit& circuit, const Drives& d) : c(circuit), drives(d) {
        last.v = c.initial_volts;
        for (auto l : c.inductors) last.current.push_back(l.initial_current);
        // At zero elapsed time hold capacitor voltages with ideal voltage
        // sources. A spanning forest avoids redundant constraints in loops.
        std::vector<std::size_t> group(last.v.size());
        std::iota(group.begin(), group.end(), 0);
        for (auto cap : c.capacitors) {
            auto a = group[cap.a], b = group[cap.b];
            if (a != b) {
                constraints.push_back(cap);
                std::replace(group.begin(), group.end(), b, a);
            }
        }
    }

    State solve(Time now, Time dt) {
        const auto n = last.v.size();
        if (n == 1) return {{0}, {}};
        const double ratio = previous_step && dt <= 2 * previous_step
                                 ? static_cast<double>(dt) / static_cast<double>(previous_step)
                                 : 0;
        const double h = dt * fs * (1 + ratio) / (1 + 2 * ratio);
        auto history = [&](const Values& x, const Values& old, std::size_t i) {
            return ratio ? x[i] + ratio * ratio / (1 + 2 * ratio) * (x[i] - old[i]) : x[i];
        };
        Values v = last.v;
        for (unsigned iteration = 0; iteration < 100; ++iteration) {
            Values rhs(n + (dt ? 0 : constraints.size()));
            SpiceCsc<double> matrix(rhs.size(), [&](auto add) {
                add(0, 0, 1);  // ground row
                auto pair = [&](auto a, auto b, auto col, double value) {
                    if (a) add(a, col, value);
                    if (b) add(b, col, -value);
                };
                auto branch = [&](std::size_t a, std::size_t b, double g, double injection) {
                    pair(a, b, a, g);
                    pair(a, b, b, -g);
                    if (a) rhs[a] += injection;
                    if (b) rhs[b] -= injection;
                };
                for (auto b : c.biases) branch(b.node, 0, 1 / b.ohms, b.volts / b.ohms);
                for (std::size_t i = 0; i < drives.size(); ++i) {
                    const auto& d = drives[i].back();
                    branch(c.outputs[i].node, 0, d.conductance, d.at(now + dt) * d.conductance);
                }
                for (auto r : c.resistors) branch(r.a, r.b, 1 / r.value, 0);
                if (dt) {
                    for (auto cap : c.capacitors) {
                        double g = cap.value / h;
                        branch(cap.a, cap.b, g,
                               g * (history(last.v, older.v, cap.a) - history(last.v, older.v, cap.b)));
                    }
                } else {
                    auto row = n;
                    for (auto cap : constraints) {
                        pair(cap.a, cap.b, row, 1);
                        add(row, cap.a, 1);
                        add(row, cap.b, -1);
                        rhs[row++] = last.v[cap.a] - last.v[cap.b];
                    }
                }
                for (std::size_t i = 0; i < c.inductors.size(); ++i) {
                    auto l = c.inductors[i];
                    branch(l.a, l.b, h / l.value, -history(last.current, older.current, i));
                }
                // Newton linearization of Shockley junctions at 27 C and
                // symmetric square-law MOS channels (no body effect).
                for (auto d : c.diodes) {
                    double u = v[d.anode] - v[d.cathode], vt = 0.0258649 * d.emission;
                    double e = d.saturation * std::exp(std::min(40.0, u / vt));
                    branch(d.anode, d.cathode, e / vt, e / vt * u - e + d.saturation);
                }
                for (auto m : c.mosfets) {
                    double sign = m.p_channel ? -1 : 1;
                    if (sign * (v[m.drain] - v[m.source]) < 0) std::swap(m.drain, m.source);
                    double gs = sign * (v[m.gate] - v[m.source]), ds = sign * (v[m.drain] - v[m.source]);
                    double over = std::max(0.0, gs - m.threshold), channel = std::min(over, ds);
                    double gm = m.beta * channel, gd = m.beta * (over - channel);
                    double id = gm * (over - 0.5 * channel);
                    branch(m.drain, m.source, gd, sign * (gm * gs + gd * ds - id));
                    pair(m.drain, m.source, m.gate, gm);
                    pair(m.drain, m.source, m.source, -gm);
                }
            });
            auto x = lu.solve(matrix, rhs, iteration);
            x.resize(n);
            double error = 0;
            for (std::size_t i = 0; i < n; ++i) error = std::max(error, std::abs(x[i] - v[i]));
            if (error < 1e-10 || (c.diodes.empty() && c.mosfets.empty())) {
                Values currents;
                for (std::size_t i = 0; i < c.inductors.size(); ++i) {
                    auto l = c.inductors[i];
                    currents.push_back(history(last.current, older.current, i) +
                                       h * (x[l.a] - x[l.b]) / l.value);
                }
                return {std::move(x), std::move(currents)};
            }
            double damping = 1;
            for (auto d : c.diodes) {
                double change = (x[d.anode] - x[d.cathode]) - (v[d.anode] - v[d.cathode]);
                if (change > 0.1) damping = std::min(damping, 0.1 / change);
            }
            for (std::size_t i = 0; i < n; ++i) v[i] += damping * (x[i] - v[i]);
        }
        throw std::runtime_error("Mixed-signal Newton iteration limit");
    }
};

struct Driver {
    Logic value = Z, requested = Z;
    std::size_t pending{};
};
struct Net {
    std::vector<std::size_t> drivers, loads;
    Logic value = Z;
    Time changed = -limit;
    std::size_t changed_delta{};
    bool contention{};
};
struct Event {
    Time time;
    std::size_t delta, driver, serial;
    Logic value;
    bool inertial;
    bool operator>(const Event& e) const {
        return std::tie(time, delta, driver, serial) > std::tie(e.time, e.delta, e.driver, e.serial);
    }
};
struct Memory {
    Logic q = X, clock = X;
    Time edge = -limit, toggle{};
    std::uint64_t count{};
    bool high{};
};
struct Sensor {
    Logic zone = Z;
    Time deadline = 2 * limit;
};
Logic region(const Sim::A2D& a, double volts) {
    return volts >= a.v_ih ? one : volts <= a.v_il ? zero : X;
}

struct Run {
    const Sim::Circuit& c;
    Sim::Options o;
    Sim::Result result;
    std::map<std::string, Net> nets;
    std::vector<Driver> drivers;
    std::vector<Memory> memory;
    std::set<std::size_t> active;
    std::vector<Sensor> sensors;
    std::priority_queue<Event, std::vector<Event>, std::greater<>> events;
    std::size_t serial{};
    Time now{};
    std::size_t delta{};
    Drives drives;
    std::vector<Logic> driven;
    Analog analog;

    Run(const Sim::Circuit& circuit, Sim::Options options)
        : c(circuit), o(options), memory(c.gates.size()), sensors(c.inputs.size()), drives(c.outputs.size()),
          driven(c.outputs.size(), Z), analog(c, drives) {
        for (std::size_t i = 0; i < c.gates.size(); ++i) {
            const auto& g = c.gates[i];
            add_driver(g.output, g.initial);
            memory[i].q = g.initial == Z ? (g.kind == Kind::COUNTER ? zero : X) : g.initial;
            if (g.kind == Kind::COUNTER && g.initial == one)
                memory[i].count = std::uint64_t{1} << g.counter_bit;
            active.insert(i);
            for (const auto& name : g.inputs) nets[name].loads.push_back(i);
        }
        for (const auto& a : c.inputs) add_driver(a.net, Z);
        for (const auto& d : c.outputs) nets.try_emplace(d.net);
        std::map<std::pair<std::string, unsigned>, std::size_t> sources;
        for (const auto& s : c.stimuli) {
            require(s.time >= 0 && s.time <= o.stop && s.value >= zero && s.value <= Z);
            auto [it, fresh] = sources.try_emplace({s.net, s.driver}, drivers.size());
            if (fresh) add_driver(s.net, Z);
            enqueue(it->second, s.value, s.time, 0, false);
        }
        for (const auto& [name, net] : nets) {
            constexpr std::string_view letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_";
            require(!name.empty() && letters.find(name.front()) != letters.npos &&
                    name.find_first_not_of(
                        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_0123456789$") == name.npos);
        }
    }

    void add_driver(const std::string& name, Logic value) {
        nets[name].drivers.push_back(drivers.size());
        drivers.push_back({value, value});
    }
    void fault(const std::string& name, const char* kind) { result.violations.push_back({now, name, kind}); }
    void enqueue(std::size_t id, Logic v, Time t, std::size_t cycle, bool inertial) {
        if (serial >= o.max_events) throw std::runtime_error("Mixed-signal event budget");
        events.push({t, cycle, id, ++serial, v, inertial});
        if (inertial) drivers[id].pending = serial;
    }
    void apply_events() {
        std::size_t previous = drivers.size();
        while (!events.empty() && events.top().time == now && events.top().delta == delta) {
            auto e = events.top();
            events.pop();
            auto& d = drivers[e.driver];
            if (e.inertial && d.pending != e.serial) continue;
            if (previous == e.driver && d.value != e.value)
                throw std::runtime_error("Ambiguous simultaneous updates to one driver");
            previous = e.driver;
            d.value = e.value;
            d.pending = 0;
        }
    }
    void resolve() {
        for (auto& [name, n] : nets) {
            bool low = false, high = false, unknown = false;
            for (auto id : n.drivers) {
                auto v = drivers[id].value;
                low |= v == zero;
                high |= v == one;
                unknown |= v == X;
            }
            if (low && high && !n.contention) fault(name, "bus_contention");
            n.contention = low && high;
            Logic v = unknown || n.contention ? X : low ? zero : high ? one : Z;
            if (v != n.value || (!now && !delta)) {
                if (v != n.value) {
                    n.changed = now;
                    n.changed_delta = delta;
                }
                n.value = v;
                active.insert(n.loads.begin(), n.loads.end());
                result.digital.push_back({now, delta, name, v});
            }
        }
    }

    Logic evaluate(std::size_t i) {
        const auto& g = c.gates[i];
        auto& m = memory[i];
        auto input = [&](std::size_t j) { return nets.at(g.inputs[j]).value; };
        if (g.kind == Kind::PWM_GEN) {
            if (m.toggle == now) {
                m.high = !m.high;
                m.toggle += m.high ? g.high : g.period - g.high;
            }
            return bit(m.high);
        }
        Logic a = input(0);
        switch (g.kind) {
        case Kind::BUF: return binary(a) ? a : X;
        case Kind::INV: return invert(a);
        case Kind::OPEN_DRAIN: return a == one ? Z : a == zero ? zero : X;
        case Kind::TRIBUF: return input(1) == zero ? Z : input(1) == one && binary(a) ? a : X;
        case Kind::MUX:
            if (input(2) == zero || a == input(1)) return a;
            return input(2) == one ? input(1) : X;
        case Kind::SCHMITT_TRIG:
            if (binary(a)) m.q = a;
            return m.q;
        case Kind::SR_LATCH:
            if (a != zero || input(1) != zero) m.q = binary(a) && binary(input(1)) && a != input(1) ? a : X;
            return m.q;
        case Kind::COUNTER:
        case Kind::D_FF: {
            bool ff = g.kind == Kind::D_FF;
            Logic clk = ff ? input(1) : a;
            Logic set = g.inputs.size() == 4 ? input(2) : zero;
            Logic reset = g.inputs.size() > (ff ? 2u : 1u) ? input(g.inputs.size() - 1) : zero;
            bool rising = m.clock == zero && clk == one;
            bool possible = (m.clock == zero && !binary(clk)) || (!binary(m.clock) && clk == one);
            m.clock = clk;
            if (set != zero || reset != zero) {
                m.edge = -limit;
                m.count = 0;
                m.q = binary(set) && binary(reset) && set != reset ? set : X;
            } else if (possible) {
                m.q = X;
            } else if (!ff) {
                if (rising && binary(m.q)) m.q = bit((++m.count >> g.counter_bit) & 1);
            } else if (rising) {
                m.edge = now;
                m.q = binary(a) ? a : X;
                if (now - nets.at(g.inputs[0]).changed < g.setup) {
                    fault(g.output, "setup");
                    m.q = X;
                }
            } else if (nets.at(g.inputs[0]).changed == now && now - m.edge < g.hold &&
                       nets.at(g.inputs[0]).changed_delta == delta) {
                fault(g.output, "hold");
                m.edge = -limit;
                m.q = X;
            }
            return m.q;
        }
        default: {
            bool is_and = g.kind == Kind::AND || g.kind == Kind::NAND;
            bool is_or = g.kind == Kind::OR || g.kind == Kind::NOR;
            Logic v = bit(is_and);
            for (const auto& name : g.inputs) {
                Logic b = nets.at(name).value;
                if ((is_and && b == zero) || (is_or && b == one)) {
                    v = b;
                    break;
                }
                if (!binary(b))
                    v = X;
                else if (!is_and && !is_or && b == one)
                    v = invert(v);
            }
            return g.kind == Kind::NAND || g.kind == Kind::NOR || g.kind == Kind::XNOR ? invert(v) : v;
        }
        }
    }

    void propagate(std::size_t i) {
        const auto& g = c.gates[i];
        auto& d = drivers[i];
        Logic v = evaluate(i);
        if (v == d.requested) return;
        d.requested = v;
        bool inertial = g.delay == Sim::Delay::inertial;
        if (d.pending) {
            d.pending = 0;
            fault(g.output, "inertial_glitch");
        }
        if (inertial && v == d.value) return;
        Time delay = v == one ? g.t_pd_lh : v == zero ? g.t_pd_hl : std::min(g.t_pd_lh, g.t_pd_hl);
        enqueue(i, v, now + delay, delay ? 0 : delta + 1, inertial);
    }

    bool drive() {
        bool changed = false;
        for (std::size_t i = 0; i < drives.size(); ++i) {
            const auto& d = c.outputs[i];
            auto& trace = drives[i];
            auto v = nets.at(d.net).value;
            if (!trace.empty() && driven[i] == v) continue;
            double hi = d.v_oh.value_or(c.supply);
            double target = v == one ? hi : v == X ? std::midpoint(hi, d.v_ol) : d.v_ol;
            double r = v == Z      ? d.r_hi_z
                       : v == one  ? d.r_high
                       : v == zero ? d.r_low
                                   : std::midpoint(d.r_low, d.r_high);
            double from = trace.empty() ? d.v_ol : trace.back().at(now);
            Time slew = target > from ? d.t_rise : d.t_fall;
            if (v == Z || target == from) slew = 0;
            if (!trace.empty() && trace.back().start == now) trace.pop_back();
            trace.push_back({now, now + slew, from, target, 1 / r});
            driven[i] = v;
            changed = true;
        }
        return changed;
    }

    void sense(std::size_t cycle) {
        for (std::size_t i = 0; i < sensors.size(); ++i) {
            const auto& a = c.inputs[i];
            auto& s = sensors[i];
            auto zone = region(a, analog.last.v[a.node]);
            auto id = c.gates.size() + i;
            auto& d = drivers[id];
            Logic v = zone;
            if (zone == X) {
                if (s.zone != X && a.max_transition_time) s.deadline = now + a.max_transition_time + 1;
                if (s.deadline == now) {
                    fault(a.net, "slow_edge");
                    s.deadline = -1;
                }
                if (a.hysteresis && binary(d.requested) && now < s.deadline) v = d.requested;
            } else {
                s.deadline = 2 * limit;
            }
            s.zone = zone;
            if (v != d.requested) {
                d.requested = v;
                enqueue(id, v, now, cycle, false);
            }
        }
    }

    void advance() {
        Time next = o.stop;
        if (!events.empty()) next = std::min(next, events.top().time);
        for (std::size_t i = 0; i < memory.size(); ++i)
            if (c.gates[i].kind == Kind::PWM_GEN) next = std::min(next, memory[i].toggle);
        for (auto s : sensors)
            if (s.deadline > now) next = std::min(next, s.deadline);
        for (const auto& trace : drives)
            if (trace.back().end > now) next = std::min(next, trace.back().end);
        Time dt = next - now;
        if (analog.last.v.size() > 1) dt = std::min(dt, o.max_step);
        auto trial = analog.solve(now, dt);
        auto crossing = [&](const State& state) {
            for (std::size_t i = 0; i < sensors.size(); ++i) {
                const auto& a = c.inputs[i];
                if (region(a, state.v[a.node]) != sensors[i].zone) return true;
            }
            return false;
        };
        // Find the first tick in the new region. Re-solve from the same
        // accepted history on every trial, including the final short step.
        if (crossing(trial)) {
            Time low = 0;
            while (dt - low > 1) {
                Time mid = std::midpoint(low, dt);
                auto probe = analog.solve(now, mid);
                if (crossing(probe)) {
                    dt = mid;
                    trial = std::move(probe);
                } else
                    low = mid;
            }
        }
        analog.older = std::move(analog.last);
        analog.last = std::move(trial);
        analog.previous_step = dt;
        now += dt;
        sense(0);
        for (std::size_t i = 0; i < memory.size(); ++i)
            if (memory[i].toggle == now) active.insert(i);
    }

    void check_release() {
        // A passive path to a positive bias or an active high driver can
        // supply a released wired bus. Capacitors alone cannot sustain it.
        std::vector<bool> pulled(c.initial_volts.size());
        for (auto b : c.biases)
            if (b.volts > 0) pulled[b.node] = true;
        for (std::size_t i = 0; i < driven.size(); ++i)
            if (driven[i] == one) pulled[c.outputs[i].node] = true;
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto group : {&c.resistors, &c.inductors})
                for (auto r : *group) {
                    if (r.a && r.b && pulled[r.a] != pulled[r.b]) {
                        pulled[r.a] = pulled[r.b] = true;
                        changed = true;
                    }
                }
        }
        std::set<std::string> released;
        for (const auto& g : c.gates)
            if (g.kind == Kind::OPEN_DRAIN && nets.at(g.output).value == Z) released.insert(g.output);
        for (const auto& d : c.outputs)
            if (pulled[d.node]) released.erase(d.net);
        for (const auto& name : released) fault(name, "missing_pull_up");
    }

    void simulate() {
        for (;;) {
            if (result.analog.size() >= o.max_samples) throw std::runtime_error("Mixed-signal sample budget");
            for (delta = 0;; ++delta) {
                if (delta >= o.max_delta_cycles)
                    throw std::runtime_error("Mixed-signal delta-cycle oscillation");
                apply_events();
                resolve();
                if (drive() || (!now && !delta)) {
                    analog.last = analog.solve(now, 0);
                    analog.previous_step = 0;
                    sense(delta + 1);
                }
                // Seed receivers before evaluating the first gate. An
                // uninitialized ADC must not create a spurious glitch.
                if (now || delta || sensors.empty()) {
                    for (auto i : active) propagate(i);
                    active.clear();
                }
                if (events.empty() || events.top().time != now) break;
            }
            result.analog.push_back({now, analog.last.v});
            if (now == o.stop) break;
            advance();
        }
        check_release();
    }
};

// Replay the solved drive history. Two PWL controls per pin encode independent
// Thevenin voltage and conductance, including interrupted ramps and releases.
std::string deck(const Run& run) {
    const auto& c = run.c;
    if (c.initial_volts.size() == 1) return {};
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << "Mixed signal transient replay\n";
    for (std::size_t i = 0; i < c.biases.size(); ++i) {
        auto b = c.biases[i];
        out << "Vb" << i << " b" << i << " 0 " << b.volts << "\nRb" << i << " b" << i << ' ' << b.node << ' '
            << b.ohms << '\n';
    }
    auto passive = [&](char type, const auto& branches) {
        std::size_t i = 0;
        for (auto b : branches) {
            out << type << ++i << ' ' << b.a << ' ' << b.b << ' ' << b.value;
            if (type == 'C') out << " IC=" << c.initial_volts[b.a] - c.initial_volts[b.b];
            if (type == 'L') out << " IC=" << b.initial_current;
            out << '\n';
        }
    };
    passive('R', c.resistors);
    passive('L', c.inductors);
    passive('C', c.capacitors);
    for (std::size_t i = 0; i < c.diodes.size(); ++i) {
        auto d = c.diodes[i];
        out << "D" << i << ' ' << d.anode << ' ' << d.cathode << " md" << i << "\n.model md" << i
            << " D(IS=" << d.saturation << " N=" << d.emission << ")\n";
    }
    for (std::size_t i = 0; i < c.mosfets.size(); ++i) {
        auto m = c.mosfets[i];
        out << "M" << i << ' ' << m.drain << ' ' << m.gate << ' ' << m.source << ' ' << m.source << " mm" << i
            << " W=1u L=1u\n.model mm" << i << (m.p_channel ? " PMOS" : " NMOS")
            << "(LEVEL=1 VTO=" << (m.p_channel ? -m.threshold : m.threshold) << " KP=" << m.beta << ")\n";
    }
    for (std::size_t i = 0; i < run.drives.size(); ++i) {
        const auto& trace = run.drives[i];
        for (char part : {'v', 'g'}) {
            out << "V" << part << i << ' ' << part << i << " 0 PWL(";
            for (std::size_t j = 0; j < trace.size(); ++j) {
                const auto& r = trace[j];
                Time end = j + 1 < trace.size() ? trace[j + 1].start - 1 : run.o.stop;
                auto point = [&](Time t) {
                    out << "\n+ " << t * fs << ' ' << (part == 'g' ? r.conductance : r.at(t));
                };
                point(r.start);
                if (r.end > r.start && r.end < end) point(r.end);
                if (end > r.start) point(end);
            }
            out << ")\n";
        }
        auto node = c.outputs[i].node;
        out << "Bpin" << i << ' ' << node << " 0 I=(v(" << node << ")-v(v" << i << "))*v(g" << i << ")\n";
    }
    for (std::size_t i = 0; i < c.inputs.size(); ++i) {
        const auto& a = c.inputs[i];
        out << "Aadc" << i << " [" << a.node << "] [d" << i << "] adc" << i << "\n.model adc" << i
            << " adc_bridge(in_low=" << a.v_il << " in_high=" << a.v_ih << ")\n";
    }
    double step = std::min(run.o.stop, run.o.max_step) * fs;
    out << ".tran " << step << ' ' << run.o.stop * fs << " 0 " << step << " UIC\n";
    for (std::size_t i = 1; i < c.initial_volts.size(); ++i) out << ".print tran v(" << i << ")\n";
    out << ".end\n";
    return out.str();
}

void export_trace(Run& run) {
    auto& r = run.result;
    std::ostringstream vcd, json;
    vcd.imbue(std::locale::classic());
    json.imbue(std::locale::classic());
    json << std::setprecision(17) << "{\"digital\":[";
    vcd << "$timescale 1 fs $end\n$scope module logic $end\n";
    std::map<std::string, std::size_t> ids;
    for (const auto& [name, net] : run.nets) {
        auto id = ids.size();
        ids.emplace(name, id);
        vcd << "$var wire 1 n" << id << ' ' << name << " $end\n";
    }
    vcd << "$upscope $end\n$enddefinitions $end\n#0\n$dumpvars\n";
    Time time = 0;
    std::size_t changes = 0;
    for (const auto& d : r.digital) {
        char value = "01xz"[static_cast<unsigned>(d.value)];
        if (d.time != time) vcd << '#' << d.time << '\n';
        time = d.time;
        vcd << value << 'n' << ids.at(d.net) << '\n';
        if (++changes == ids.size()) vcd << "$end\n";
        if (changes > 1) json << ',';
        json << "{\"fs\":" << d.time << ",\"delta\":" << d.delta << ",\"net\":\"" << d.net
             << "\",\"value\":\"" << value << "\"}";
    }
    if (ids.empty()) vcd << "$end\n";
    if (time < run.o.stop) vcd << '#' << run.o.stop << '\n';
    json << "],\"analog\":[";
    for (const auto& s : r.analog) {
        if (s.time) json << ',';
        json << "{\"fs\":" << s.time << ",\"volts\":[";
        for (std::size_t i = 0; i < s.volts.size(); ++i) json << (i ? "," : "") << s.volts[i];
        json << "]}";
    }
    json << "],\"violations\":[";
    bool first = true;
    for (const auto& f : r.violations) {
        if (!first) json << ',';
        first = false;
        json << "{\"fs\":" << f.time << ",\"net\":\"" << f.net << "\",\"kind\":\"" << f.kind << "\"}";
    }
    json << "]}\n";
    r.vcd = vcd.str();
    r.json = json.str();
    r.ngspice_deck = deck(run);
}
}  // namespace

MixedSignalCoSimulator::Result MixedSignalCoSimulator::run(const Circuit& circuit, Options options) {
    validate(circuit, options);
    Run run(circuit, options);
    run.simulate();
    export_trace(run);
    return std::move(run.result);
}

MixedSignalCoSimulator::CaptureCheck MixedSignalCoSimulator::compare_capture(
    const BenchCapture& c, const Result& reference) {
    using Status = CaptureCheck::Status;
    using Word = CaptureWord::Kind;
    CaptureCheck check;
    constexpr std::size_t fifo_depth = 8192;
    if (c.words.size() > fifo_depth ||
        std::any_of(c.words.begin(), c.words.end(), [](const auto& w) { return w.kind == Word::overflow; })) {
        check.status = Status::overflow;
        if (c.samples > 0) check.unknown.push_back({0, c.samples});
        return check;
    }
    if (c.net.empty() || c.period_fs <= 0 || c.samples <= 0 || !c.counter_bits || c.counter_bits > 32)
        return check;

    const Time modulus = Time{1} << c.counter_bits;
    Time count = 0;
    for (const auto& word : c.words) {
        const Time length = word.kind == Word::wrap ? modulus : word.count;
        if (length > c.samples - count) return check;
        if (word.kind == Word::wrap) {
            if (word.count != 0) return check;
        } else if ((word.kind != Word::run && word.kind != Word::unknown) || !length || length >= modulus) {
            return check;
        }
        if (word.kind == Word::unknown || !binary(word.value))
            check.unknown.push_back({count, count + length});
        count += length;
    }
    if (count != c.samples) return check;
    if (!check.unknown.empty()) {
        check.status = Status::unknown;
        return check;
    }

    if (!c.marker_sample || !c.latency_samples || !c.trigger_fs || *c.latency_samples < 0 ||
        *c.marker_sample < *c.latency_samples || *c.marker_sample >= count || *c.trigger_fs < 0 ||
        reference.analog.empty() || reference.analog.front().time != 0)
        return check;
    const Time trigger = *c.marker_sample - *c.latency_samples;
    if (trigger > *c.trigger_fs / c.period_fs) return check;
    const Time first = *c.trigger_fs - trigger * c.period_fs;
    const Time stop = reference.analog.back().time;
    if (first > stop || count - 1 > (stop - first) / c.period_fs) return check;

    // Compare whole runs without expanding the counter. Reject an unknown
    // state even when it starts and ends between two samples.
    check.first_fs = first;
    const Time last = first + (count - 1) * c.period_fs;
    std::size_t i = 0;
    Time sample = 0;
    Time end = 0;
    Time previous = -1;
    Logic level = Logic::X;
    bool mismatch = false;
    auto compare_until = [&](Time until) {
        while (sample < until) {
            if (sample == end) {
                const auto& w = c.words[i++];
                end += w.kind == Word::wrap ? modulus : w.count;
            }
            mismatch |= c.words[i - 1].value != level;
            sample = std::min(until, end);
        }
    };
    for (const auto& change : reference.digital) {
        if (change.net != c.net) continue;
        if (change.time < 0 || change.time < previous || change.time > stop) return check;
        previous = change.time;
        if (change.time > last) continue;
        if (change.time >= first && !binary(change.value)) return check;
        if (change.time > first) {
            if (!binary(level)) return check;
            // A change at a sample takes effect at that sample.
            compare_until(1 + (change.time - first - 1) / c.period_fs);
        }
        level = change.value;
    }
    if (!binary(level)) return check;
    compare_until(count);
    check.status = mismatch ? Status::mismatch : Status::match;
    return check;
}
}  // namespace kr
