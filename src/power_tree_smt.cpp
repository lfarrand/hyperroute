// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/power_tree_smt.hpp"

#include "kr/input_sha256.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::power_tree {
namespace {

struct Order {
    std::size_t before, after;
    int delay_us;
};

constexpr int maximum = 100000;

bool range(Ends e, int low = 1) {
    return low <= e.low && e.low <= e.high && e.high <= maximum;
}

bool valid(const Tree& t, const ai_design::IntentContract& contract, std::vector<Order>& orders) {
    const auto n = t.rails.size();
    if (!n || n > 16 || t.resets.empty() || t.resets.size() > 16 || t.clamps.size() > 32 ||
        t.scenarios.size() > 64 || t.tick_us < 1 || t.tick_us > 10000 || t.on_ticks < 1 || t.on_ticks > 512 ||
        t.off_ticks < 1 || t.off_ticks > 512)
        return false;

    std::map<std::string, std::size_t> nets;
    for (const Rail& r : t.rails) {
        if (r.net.empty() || r.net.find(':') != std::string::npos || !nets.emplace(r.net, nets.size()).second ||
            !range(r.rise_mv) || !range(r.fall_mv) || r.load_nf <= 0 || r.load_nf > maximum || r.bleed_ohm < 0 ||
            r.bleed_ohm > maximum || r.enable.size() > n ||
            !(0 < r.uv_off_mv && r.uv_off_mv < r.uv_on_mv && r.uv_on_mv <= r.nominal_mv &&
              r.nominal_mv <= r.ov_return_mv && r.ov_return_mv < r.ov_trip_mv && r.ov_trip_mv <= maximum))
            return false;
        for (auto g : r.enable)
            if (g.rail >= n || g.delay_us < 0) return false;
    }
    for (const auto& [id, pin] : contract.pins()) {
        if (pin.metric != ai_design::Metric::MinSequenceUs) continue;
        auto p = pin.object.find(':');
        if (p == std::string::npos || pin.limit < 0 || pin.limit > 5120000 || orders.size() >= 64) return false;
        auto a = nets.find(pin.object.substr(0, p)), b = nets.find(pin.object.substr(p + 1));
        if (a == nets.end() || b == nets.end() || a == b) return false;
        orders.push_back({a->second, b->second, static_cast<int>(pin.limit)});
    }
    for (const auto& c : t.clamps)
        if (c.io >= n || c.core >= n || c.io == c.core || c.limit_mv < 0 || c.limit_mv > maximum ||
            c.series_ohm <= 0)
            return false;
    const auto bad = [n](const auto& pins) {
        return pins.empty() || pins.size() > n || *std::max_element(pins.begin(), pins.end()) >= n;
    };
    for (std::size_t i = 0; i < t.resets.size(); ++i) {
        const auto& r = t.resets[i];
        if (bad(r.sense) || bad(r.required) || !range(r.hold_ticks, 0) || (r.parent && *r.parent >= i) ||
            (r.rearm_mv && (*r.rearm_mv < 0 || *r.rearm_mv >= t.rails[r.sense.front()].uv_off_mv)))
            return false;
    }
    for (const auto& events : t.scenarios) {
        if (events.empty() || events.size() > 64) return false;
        std::vector<int> end(n);
        for (auto e : events) {
            if (e.rail >= n || e.start < end[e.rail] || e.end <= e.start || e.end > t.on_ticks) return false;
            end[e.rail] = e.end;
            const int v = t.rails[e.rail].nominal_mv;
            switch (e.kind) {
            case Event::Dip:
                if (e.target_mv <= 0 || e.target_mv >= v) return false;
                break;
            case Event::Surge:
                if (e.target_mv <= v || e.target_mv > maximum) return false;
                break;
            case Event::Short:
            case Event::Loss:
                if (e.target_mv != 0) return false;
                break;
            default:
                return false;
            }
        }
    }
    return true;
}

// After the Boolean choices, each voltage is affine in the same real clock x.
// Intersect a + (b-a)x >= 0 with 0 <= x <= 1. Keep exact rational bounds.
// Each product is at most (3 * maximum)^2.
struct Bound {
    std::int64_t num, den;
    bool operator<(Bound b) const { return num * b.den < b.num * den; }
};

struct Window {
    Bound low{0, 1}, high{1, 1};
    bool intersect(int a, int b) {
        if (a < 0 && b < 0) return false;
        if (a < 0) low = std::max(low, Bound{-a, b - a});
        if (b < 0) high = std::min(high, Bound{a, a - b});
        return !(high < low);
    }

    // A strict upper limit fails iff the maximum on this closed interval exceeds it.
    Bound peak(int a, int b) const { return b > a ? high : low; }
    bool exceeds(int a, int b, int limit) const {
        const auto x = peak(a, b);
        return (a - limit) * x.den + (b - a) * x.num > 0;
    }
};

bool good(const Rail& r, int mv, bool previous) {
    return previous ? mv > r.uv_off_mv && mv < r.ov_trip_mv : mv >= r.uv_on_mv && mv <= r.ov_return_mv;
}

int drive_mv(const Tree& t, const Witness& w, const Sample& s, std::size_t i, int clock) {
    const auto& r = t.rails[i];
    bool enabled = clock < t.on_ticks;
    for (auto gate : r.enable) {
        int since = s.good_since[gate.rail];
        enabled &= since >= 0 && (clock - since) * t.tick_us >= gate.delay_us;
    }
    int goal = enabled ? r.nominal_mv : 0;
    if (!w.events.empty()) {
        for (const auto& e : w.events) {
            if (e.rail != i || clock < e.start || clock >= e.end) continue;
            if (e.kind == Event::Short) return -s.mv[i];
            if (e.kind == Event::Surge || enabled) goal = e.target_mv;
        }
    }
    const int v = s.mv[i];
    if (v <= goal) return std::min(goal - v, w.rise_mv[i]);
    // Linear discharge envelope at the UVLO threshold.
    const auto bleed =
        goal || !r.bleed_ohm ? 0 : (1000LL * t.tick_us * r.uv_off_mv) / (1LL * r.bleed_ohm * r.load_nf);
    return std::max(goal - v, -w.fall_mv[i] - static_cast<int>(std::min<std::int64_t>(maximum, bleed)));
}

bool charge(const Reset& r, const Sample& sample, std::size_t i) {
    if (sample.latched[i] || (r.parent && !sample.released[*r.parent])) return false;
    return std::all_of(r.sense.begin(), r.sense.end(), [&](auto pin) { return sample.good_since[pin] >= 0; });
}

void supervisor(const Tree& t, const Witness& w, const Sample& prev, Sample& s) {
    for (std::size_t i = 0; i < t.resets.size(); ++i) {
        const auto& r = t.resets[i];
        if (r.rearm_mv) {
            if (prev.released[i] && !charge(r, s, i)) s.latched[i] = true;
            if (s.mv[r.sense.front()] <= *r.rearm_mv) s.latched[i] = false;
        }
        s.timer[i] = charge(r, s, i) ? prev.timer[i] + 1 : 0;
        // A newly valid input starts the timer at elapsed time zero.
        s.released[i] = s.timer[i] > w.hold_ticks[i];
    }
}

void invariants(const Tree& t, const std::vector<Order>& orders, const Sample& prev, const Sample& s, int tick,
                std::vector<Violation>& out) {
    for (std::size_t i = 0; i < t.clamps.size(); ++i) {
        const auto& c = t.clamps[i];
        int a = prev.mv[c.core], b = s.mv[c.core];
        int trip = c.isolate_below_uv ? t.rails[c.core].uv_off_mv : 0;
        Window active;
        if (active.intersect(a - trip, b - trip) && active.exceeds(prev.mv[c.io] - a, s.mv[c.io] - b, c.limit_mv))
            out.push_back({Hazard::BackPower, i, tick});
    }
    for (std::size_t i = 0; i < orders.size(); ++i) {
        const auto& o = orders[i];
        const int since = s.good_since[o.before];
        if ((s.good_since[o.after] == tick && (since < 0 || (tick - since) * t.tick_us < o.delay_us)) ||
            (tick > t.on_ticks && since < 0 && s.good_since[o.after] >= 0))
            out.push_back({Hazard::Order, i, tick});
    }
    for (std::size_t i = 0; i < t.resets.size(); ++i) {
        const auto& r = t.resets[i];
        if (s.released[i] &&
            std::any_of(r.required.begin(), r.required.end(), [&](auto pin) { return s.good_since[pin] < 0; }))
            out.push_back({Hazard::EarlyReset, i, tick});
        if (tick == t.on_ticks && !s.released[i]) out.push_back({Hazard::Deadlock, i, tick});
    }
    for (std::size_t i = 0; i < s.mv.size(); ++i) {
        if (tick == t.on_ticks && s.good_since[i] < 0)
            out.push_back({Hazard::Deadlock, t.resets.size() + i, tick});
        if (tick == t.on_ticks + t.off_ticks && s.mv[i] != 0) out.push_back({Hazard::Shutdown, i, tick});
    }
}

void unroll(const Tree& t, const std::vector<Order>& orders, Witness& w) {
    Sample start;
    start.mv.resize(t.rails.size());
    start.good_since.resize(t.rails.size(), -1);
    start.timer.resize(t.resets.size());
    start.latched.resize(t.resets.size());
    start.released.resize(t.resets.size());
    w.samples.push_back(start);
    for (int tick = 1; tick <= t.on_ticks + t.off_ticks; ++tick) {
        const auto& prev = w.samples.back();
        Sample s = prev;
        for (std::size_t i = 0; i < t.rails.size(); ++i) {
            s.mv[i] += drive_mv(t, w, prev, i, tick - 1);
            const int since = prev.good_since[i];
            s.good_since[i] = good(t.rails[i], s.mv[i], since >= 0) ? (since < 0 ? tick : since) : -1;
        }
        supervisor(t, w, prev, s);
        invariants(t, orders, prev, s, tick, w.violations);
        w.samples.push_back(std::move(s));
    }
}

// The native solver uses backward Euler. Put every current edge between samples.
// At each quarter period, the capacitor receives one quarter of the charge.
std::string netlist(const Tree& t, const Witness& w) {
    std::ostringstream deck, probes;
    deck.imbue(std::locale::classic());
    probes.imbue(std::locale::classic());
    deck << std::setprecision(17) << "* Power tree. Clock us " << t.tick_us << " scenario " << w.scenario << '\n';
    if (!w.events.empty()) {
        for (auto e : w.events)
            deck << "* event " << static_cast<int>(e.kind) << " rail " << e.rail << " edges " << e.start << ' '
                 << e.end << " target mV " << e.target_mv << '\n';
    }
    const int stop = (t.on_ticks + t.off_ticks) * t.tick_us;
    const auto capacitor = [&](const std::string& node, int nf, auto current) {
        deck << 'C' << node << ' ' << node << " 0 " << nf << "n\n" << 'R' << node << ' ' << node << " 0 1e16\n";
        probes << ' ' << node;
        for (std::size_t k = 1; k < w.samples.size(); ++k) {
            const double amps = current(k);
            if (amps == 0) continue;
            deck << 'I' << node << '_' << k << " 0 " << node << " pulse(0 " << amps << ' ' << (k - 1) * t.tick_us
                 << "u " << t.tick_us / 8.0 << "u " << t.tick_us / 16.0 << "u " << t.tick_us << "u " << stop * 2
                 << "u)\n";
        }
    };
    for (std::size_t i = 0; i < t.rails.size(); ++i) {
        deck << "* rail " << i << " rise/fall mV " << w.rise_mv[i] << ' ' << w.fall_mv[i] << '\n';
        const int nf = t.rails[i].load_nf;
        capacitor("v" + std::to_string(i), nf, [&](std::size_t k) {
            const int drive = drive_mv(t, w, w.samples[k - 1], i, static_cast<int>(k) - 1);
            return drive * 1e-6 * nf / t.tick_us;
        });
    }
    for (std::size_t i = 0; i < t.resets.size(); ++i) {
        deck << "* POR " << i << " hold ticks " << w.hold_ticks[i] << '\n';
        // A 1 mA source charges the delay capacitor to 1 V in the hold time.
        const int nf = std::max(1, w.hold_ticks[i]) * t.tick_us;
        capacitor("p" + std::to_string(i), nf, [&](std::size_t k) {
            int previous = w.samples[k - 1].timer[i];
            if (!charge(t.resets[i], w.samples[k], i)) return -0.001 * std::max(0, previous - 1);
            return previous ? 0.001 : 0.0;
        });
    }
    for (std::size_t i = 0; i < t.clamps.size(); ++i) {
        const auto& c = t.clamps[i];
        // A unity gain sensor keeps the linear clamp branch off the supply nodes.
        deck << 'E' << i << " d" << i << " 0 v" << c.io << " v" << c.core << " 1\n"
             << 'V' << i << " f" << i << " 0 " << c.limit_mv << "m\n"
             << 'R' << i << " d" << i << " f" << i << ' ' << c.series_ohm << '\n';
        probes << " d" << i << " f" << i;
    }
    deck << ".probe" << probes.str() << "\n.tran " << t.tick_us / 4.0 << "u " << stop << "u\n.end\n";
    return deck.str();
}

// Verify both terminals of each clamp. A negative current means that the diode is off.
bool clamps_match(const Tree& t, Witness& w, const TransientRecord& rec, std::size_t k) {
    const auto first = std::lower_bound(w.violations.begin(), w.violations.end(), static_cast<int>(k),
                                        [](auto v, int tick) { return v.tick < tick; });
    const auto last =
        std::find_if(first, w.violations.end(), [k](auto v) { return v.tick != static_cast<int>(k); });
    for (std::size_t i = 0; i < t.clamps.size(); ++i) {
        const auto& c = t.clamps[i];
        const auto& d = rec.volts.at("d" + std::to_string(i));
        const auto& f = rec.volts.at("f" + std::to_string(i));
        const int a = w.samples[k - 1].mv[c.core], b = w.samples[k].mv[c.core];
        const int trip = c.isolate_below_uv ? t.rails[c.core].uv_off_mv : 0;
        if (std::max(a, b) < trip) continue;
        const auto row = 4 * k;
        // Check the two endpoints of the active part of the measured segment.
        const double edge = a == b ? 0 : static_cast<double>(trip - a) / (b - a);
        bool violation = false;
        for (double x : {a < trip ? edge : 0.0, b < trip ? edge : 1.0}) {
            const double mv = std::lerp(d[row - 4], d[row], x) * 1000;
            const double over = mv - 1000 * f[row];
            const double ma = std::max(0.0, over) / c.series_ohm;
            w.peak_ma = std::max(w.peak_ma, ma);
            if (mv > w.peak_delta_mv) {
                w.peak_delta_mv = mv;
                w.peak_us = std::lerp(rec.time_s[row - 4], rec.time_s[row], x) * 1e6;
            }
            violation |= over > 1e-6;
        }
        const Violation expected{Hazard::BackPower, i, static_cast<int>(k)};
        if (violation != (std::find(first, last, expected) != last)) return false;
    }
    return true;
}

bool confirm(const Tree& t, const std::vector<Order>& orders, Witness& w, std::size_t threads) {
    w.deck = netlist(t, w);
    PreparedSpice arena(w.deck, {}, threads);
    TransientRecord rec;
    if (!arena.run({}, &rec).passed || rec.time_s.size() != 4 * (w.samples.size() - 1) + 1) return false;
    Sample prev = w.samples.front();
    std::vector<Violation> measured;
    for (std::size_t k = 0; k < w.samples.size(); ++k) {
        Sample s = prev;
        auto& row = w.waveform.emplace_back();
        const int tick = static_cast<int>(k);
        for (std::size_t i = 0; i < t.rails.size(); ++i) {
            double mv = 1000 * rec.volts.at("v" + std::to_string(i))[4 * k];
            if (!std::isfinite(mv) || std::abs(mv - w.samples[k].mv[i]) > 0.001) return false;
            row.push_back(mv);
            s.mv[i] = static_cast<int>(std::round(mv));
            int since = prev.good_since[i];
            s.good_since[i] = good(t.rails[i], s.mv[i], since >= 0) ? (since < 0 ? tick : since) : -1;
        }
        if (k) supervisor(t, w, prev, s);
        for (std::size_t i = 0; i < t.resets.size(); ++i) {
            double timer = rec.volts.at("p" + std::to_string(i))[4 * k];
            const double expected =
                static_cast<double>(std::max(0, s.timer[i] - 1)) / std::max(1, w.hold_ticks[i]);
            if (!std::isfinite(timer) || std::abs(timer - expected) > 1e-6) return false;
            row.push_back(timer);
            s.released[i] = w.hold_ticks[i] ? timer >= 1.0 - 1e-6 : charge(t.resets[i], s, i);
        }
        if (s != w.samples[k] || (k && !clamps_match(t, w, rec, k))) return false;
        if (k) invariants(t, orders, prev, s, tick, measured);
        prev = std::move(s);
    }
    return measured == w.violations;
}

} // namespace

Report check(const Tree& t, const ai_design::IntentContract& contract, Limits limits) {
    Report result;
    std::vector<Order> orders;
    if (!valid(t, contract, orders) || !limits.threads || limits.threads > 64) {
        result.diagnostic = "Invalid power tree, sequence pin or worker count.";
        return result;
    }
    const int steps = t.on_ticks + t.off_ticks;
    if (steps > limits.steps || steps > 512) {
        result.diagnostic = "The cycle exceeds the step limit.";
        return result;
    }

    Witness corner;
    corner.rise_mv.resize(t.rails.size());
    corner.fall_mv.resize(t.rails.size());
    corner.hold_ticks.resize(t.resets.size());
    std::vector<std::pair<Ends, int*>> variables;
    for (std::size_t i = 0; i < t.rails.size(); ++i) {
        variables.emplace_back(t.rails[i].rise_mv, &corner.rise_mv[i]);
        variables.emplace_back(t.rails[i].fall_mv, &corner.fall_mv[i]);
    }
    for (std::size_t i = 0; i < t.resets.size(); ++i)
        variables.emplace_back(t.resets[i].hold_ticks, &corner.hold_ticks[i]);

    // Branch on each independent tolerance once. Keep that choice for the entire cycle.
    auto visit = [&](auto& self, std::size_t index) -> bool {
        if (index < variables.size()) {
            auto [ends, slot] = variables[index];
            *slot = ends.low;
            if (!self(self, index + 1)) return false;
            if (ends.low == ends.high) return true;
            *slot = ends.high;
            return self(self, index + 1);
        }
        for (std::size_t scenario = 0; scenario <= t.scenarios.size(); ++scenario) {
            if (limits.nodes - result.nodes < static_cast<unsigned>(steps)) {
                result.diagnostic = "The next cycle exceeds the node limit.";
                return false;
            }
            result.nodes += steps;
            Witness w = corner;
            w.scenario = scenario;
            if (scenario) w.events = t.scenarios[scenario - 1];
            unroll(t, orders, w);
            ++result.traces;
            bool ok = false;
            try {
                ok = confirm(t, orders, w, limits.threads);
                if (!ok) result.diagnostic = "The native waveform differs from the model.";
            } catch (const std::runtime_error& e) {
                result.diagnostic = e.what();
            }
            if (ok) ++result.confirmed;
            if (!ok || !w.violations.empty()) {
                if (!w.violations.empty()) result.verdict = Verdict::Counterexample;
                result.spice = ok ? Confirmation::Confirmed : Confirmation::Unconfirmed;
                result.witness = std::move(w);
                return false;
            }
        }
        return true;
    };
    if (visit(visit, 0)) {
        result.verdict = Verdict::VerifiedSafe;
        result.spice = Confirmation::Confirmed;
    }
    return result;
}

std::optional<Proposal> synthesize(const Tree& source, const ai_design::IntentContract& contract,
                                   const ai_design::Revision& revision, Limits limits) {
    const auto initial = check(source, contract, limits);
    if (initial.verdict != Verdict::Counterexample || initial.spice != Confirmation::Confirmed) return {};
    std::vector<Order> orders;
    valid(source, contract, orders);
    for (std::size_t trial = 0; trial < std::min<std::size_t>(limits.candidates, 4); ++trial) {
        Tree tree = source;
        std::vector<int> delay;
        for (auto& r : tree.resets) {
            r.rearm_mv.reset(); // Use a supervisor with automatic retry.
            for (auto pin : r.required)
                if (std::find(r.sense.begin(), r.sense.end(), pin) == r.sense.end()) r.sense.push_back(pin);
            const int hold = std::max(1, r.hold_ticks.low);
            r.hold_ticks = {hold, std::max(hold, r.hold_ticks.high)};
            delay.push_back(hold * tree.tick_us);
        }
        auto gate = [&](std::size_t before, std::size_t after, int us) {
            auto& en = tree.rails[after].enable;
            for (auto& g : en) {
                if (g.rail != before) continue;
                g.delay_us = std::max(g.delay_us, us);
                return;
            }
            en.push_back({before, us});
        };
        for (auto o : orders)
            gate(o.before, o.after, o.delay_us);
        if (trial >= 1) {
            for (auto& c : tree.clamps) {
                auto& core = tree.rails[c.core];
                core.uv_off_mv = std::max(core.uv_off_mv, tree.rails[c.io].nominal_mv - c.limit_mv);
                core.uv_on_mv = std::max(core.uv_on_mv, core.uv_off_mv + 1);
                c.isolate_below_uv = true;
                gate(c.core, c.io, 0);
            }
        }
        if (trial >= 2) {
            for (auto& rail : tree.rails) {
                if (rail.enable.empty()) continue;
                const int ohm = trial == 2 ? 1000 : 100;
                if (!rail.bleed_ohm || rail.bleed_ohm > ohm) rail.bleed_ohm = ohm;
            }
        }
        auto proof = check(tree, contract, limits);
        if (proof.verdict == Verdict::VerifiedSafe && proof.spice == Confirmation::Confirmed)
            return Proposal{std::move(tree), std::move(proof), revision.digest(), input_sha256(contract.json()),
                            std::move(delay)};
    }
    return {};
}

std::optional<GhostEdit> for_review(const Proposal& proposal, const ai_design::Revision& revision,
                                    const GhostDesign& live, const ai_design::IntentContract& contract,
                                    std::string replacement, const ExtractTree& extract, Limits limits) {
    if (!extract || replacement.empty() || replacement == live.schematic || live.pcb != revision.board ||
        live.schematic != revision.schematic || proposal.revision_sha256 != revision.digest() ||
        proposal.intent_sha256 != input_sha256(contract.json()))
        return {};
    auto copy = extract(replacement);
    if (copy != proposal.candidate || check(copy, contract, limits).verdict != Verdict::VerifiedSafe) return {};
    return GhostEdit{GhostDomain::Schematic, live.sha256(), std::move(replacement)};
}

} // namespace kr::power_tree
