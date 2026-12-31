// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/probe_instrument_audit.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr::probe {
namespace {

void require(bool valid, const char* reason) {
    if (!valid) throw std::invalid_argument(reason);
}

void check_fixture(Fixture f) {
    require(f.isolation_declared && f.low_voltage_declared, "Declare an isolated low-voltage fixture.");
    require(f.protective_bonds_intact, "Keep all protective earth bonds intact.");
}

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }

using LeadSet = std::set<std::string>;
using Graph = std::map<std::string, std::vector<std::pair<std::string, std::string>>>;

bool contains(const LeadSet& a, const LeadSet& b) {
    return std::includes(a.begin(), a.end(), b.begin(), b.end());
}

// Keep only minimal lead sets at each node. A common continuation preserves inclusion.
std::vector<LeadSet> paths(const Graph& graph, const Nodes& pair) {
    std::map<std::string, std::vector<LeadSet>> reached;
    std::deque<std::pair<std::string, LeadSet>> pending{{pair.a, {}}};
    while (!pending.empty()) {
        auto [node, used] = std::move(pending.front());
        pending.pop_front();
        auto& sets = reached[node];
        if (std::any_of(sets.begin(), sets.end(), [&](const auto& s) { return contains(used, s); }))
            continue;
        std::erase_if(sets, [&](const auto& s) { return contains(s, used); });
        sets.push_back(used);
        if (node == pair.b || !graph.contains(node)) continue;
        for (const auto& [next, id] : graph.at(node)) {
            auto& entry = pending.emplace_back(next, used);
            if (!id.empty()) entry.second.insert(id);
        }
    }
    return reached[pair.b];
}

// Advance the voltage error and its derivative for one constant source interval.
// L C v'' + (Rs C + L/Rp) v' + (1 + Rs/Rp) v = Vs.
struct Transition {
    double vv, vd, dv, dd;
    bool oscillatory;
};

Transition transition(ProbeModel p, double dt) {
    const double gain = 1 + p.source_ohm / p.input_ohm;
    if (p.ground_h == 0)
        return {std::exp(-dt * gain / (p.source_ohm * p.tip_f)), 0, 0, 0, false};
    const double alpha = 0.5 * (p.source_ohm / p.ground_h + 1 / (p.input_ohm * p.tip_f));
    const double omega2 = gain / (p.ground_h * p.tip_f);
    const double delta = omega2 - alpha * alpha;
    const double w = std::sqrt(std::abs(delta));
    require(positive(omega2) && std::isfinite(w), "Check the RLC time constants.");
    double c, s;
    if (delta > 0) {
        require(w * dt <= 0.5, "Reduce the step to resolve the ringing.");
        const double decay = std::exp(-alpha * dt);
        c = decay * std::cos(w * dt);
        s = decay * std::sin(w * dt) / w;
    } else if (delta < 0) {
        // Use the product of the roots to avoid cancellation in the slow pole.
        const double slow = -omega2 / (alpha + w);
        const double a = std::exp(slow * dt);
        c = 0.5 * a * (1 + std::exp(-2 * w * dt));
        s = -0.5 * a * std::expm1(-2 * w * dt) / w;
    } else {
        c = std::exp(-alpha * dt);
        s = dt * c;
    }
    return {c + alpha * s, s, -omega2 * s, c - alpha * s, delta > 0};
}

}  // namespace

std::vector<Conflict> enumerate_shorts(Fixture fixture, const std::vector<Nodes>& fixed,
                                      const std::vector<Lead>& leads, const std::vector<Nodes>& forbidden) {
    check_fixture(fixture);
    Graph graph;
    auto connect = [&](const Nodes& n, const std::string& lead) {
        require(!n.a.empty() && !n.b.empty(), "Name both return nodes.");
        graph[n.a].emplace_back(n.b, lead);
        graph[n.b].emplace_back(n.a, lead);
    };
    for (const auto& n : fixed) connect(n, {});
    LeadSet ids;
    for (const auto& lead : leads) {
        require(!lead.id.empty() && ids.insert(lead.id).second && !lead.conductors.empty(),
                "Supply distinct lead names and their conductors.");
        for (const auto& n : lead.conductors) connect(n, lead.id);
    }
    require(!forbidden.empty(), "Supply the prohibited connections.");
    std::vector<Conflict> result;
    std::set<std::pair<std::string, std::string>> checked;
    for (auto pair : forbidden) {
        require(!pair.a.empty() && !pair.b.empty() && pair.a != pair.b, "Name two distinct nodes.");
        if (pair.b < pair.a) std::swap(pair.a, pair.b);
        if (!checked.emplace(pair.a, pair.b).second) continue;
        for (const auto& set : paths(graph, pair))
            result.push_back({pair, {set.begin(), set.end()}});
    }
    std::sort(result.begin(), result.end(), [](const Conflict& a, const Conflict& b) {
        if (a.leads.size() != b.leads.size()) return a.leads.size() < b.leads.size();
        return std::tie(a.leads, a.forbidden.a, a.forbidden.b) <
               std::tie(b.leads, b.forbidden.a, b.forbidden.b);
    });
    return result;
}

Waveform compare_waveforms(Fixture fixture, ProbeModel p, double step_s,
                           const std::vector<double>& source_v, double threshold_v) {
    check_fixture(fixture);
    require(positive(p.source_ohm) && positive(p.input_ohm) && positive(p.tip_f) &&
                nonnegative(p.ground_h) && positive(step_s) && std::isfinite(threshold_v) &&
                source_v.size() >= 2 && std::all_of(source_v.begin(), source_v.end(),
                                                     [](double v) { return std::isfinite(v); }),
            "Supply a finite trace and valid probe values.");
    const auto t = transition(p, step_s);
    const double divider = 1 / (1 + p.source_ohm / p.input_ohm);
    Waveform result;
    double v = source_v.front() * divider, derivative = 0;
    for (std::size_t i = 0; i < source_v.size(); ++i) {
        const double source = source_v[i];
        const double current = v / p.input_ohm + p.tip_f * derivative;
        const double tip = p.ground_h == 0 ? v : source - p.source_ohm * current;
        const double time = static_cast<double>(i) * step_s;
        require(std::isfinite(tip) && std::isfinite(time) && std::isfinite(v), "Trace exceeds model range.");
        result.trace.push_back({time, source, tip, v});
        const double target = source * divider;
        const double error = v - target;
        v = target + t.vv * error + t.vd * derivative;
        derivative = t.dv * error + t.dd * derivative;
    }

    // At time i the probe still has the voltage from interval i - 1.
    // Match each crossing up to the next opposite edge. Include ramps and single-step pulses.
    std::optional<std::size_t> pending;
    for (std::size_t i = 1; i < source_v.size(); ++i) {
        const bool was_high = source_v[i - 1] >= threshold_v;
        if (pending && (result.trace[i].indicated_v >= threshold_v) == was_high &&
            (result.trace[i - 1].indicated_v >= threshold_v) != was_high)
            pending.reset();
        if ((source_v[i] >= threshold_v) != was_high) {
            if (pending) result.lost_crossings.push_back(*pending);
            pending = i;
        }
    }
    if (pending) result.lost_crossings.push_back(*pending);

    for (std::size_t i = 1; i < source_v.size(); ++i) {
        if (source_v[i] == source_v[i - 1]) continue;
        bool overshoot = false, ringing = false;
        const double direction = source_v[i] > source_v[i - 1] ? 1 : -1;
        const double tolerance = 1e-9 * std::abs(source_v[i] - source_v[i - 1]);
        for (std::size_t j = i; j < source_v.size() && source_v[j] == source_v[i]; ++j) {
            const double value = result.trace[j].indicated_v;
            const double excess = direction * (value - source_v[i] * divider);
            if (excess > tolerance) overshoot = true;
            if (overshoot && excess < -tolerance) ringing = true;
        }
        if (t.oscillatory && ringing) result.ringing_edges.push_back(i);
    }
    return result;
}

std::string waveform_csv(const Waveform& waveform) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(std::numeric_limits<double>::max_digits10);
    out << "time_s,unloaded_v,loaded_tip_v,indicated_v\n";
    for (const auto& p : waveform.trace)
        out << p.time_s << ',' << p.unloaded_v << ',' << p.loaded_tip_v << ',' << p.indicated_v << '\n';
    return out.str();
}

Capture audit_capture(Fixture fixture, Pulse pulse, std::optional<Timing> timing) {
    check_fixture(fixture);
    require(pulse.width_ps > 0 && std::isfinite(pulse.high_v) && std::isfinite(pulse.low_v) &&
                pulse.low_v < pulse.high_v && std::isfinite(pulse.trigger_v) && std::isfinite(pulse.logic_v),
            "Check the pulse width and voltage limits.");
    if (!timing || timing->dead_ps == -1) return {CaptureStatus::UnknownTiming, {}};
    const auto& t = *timing;
    const auto phase = t.phase.value_or(PhaseWindow{0, t.frame_ps});
    require(t.sample_period_ps > 0 && t.frame_ps > 0 && t.dead_ps >= 0 && t.dead_ps <= t.frame_ps &&
                phase.after_ps >= 0 && phase.after_ps < phase.through_ps && phase.through_ps <= t.frame_ps,
            "Check the sample period, frame, dead time and phase bounds.");
    if (pulse.low_v >= std::min(pulse.trigger_v, pulse.logic_v) ||
        pulse.high_v < std::max(pulse.trigger_v, pulse.logic_v))
        return {CaptureStatus::ThresholdMismatch, {phase}};

    Capture result{CaptureStatus::Guaranteed, {}};
    const auto live = t.frame_ps - t.dead_ps;
    if (!live) return {CaptureStatus::MissedPhases, {phase}};
    const auto period = t.sample_period_ps;
    const auto last = (live - 1) / period * period;
    // For consecutive samples a and b, the pulse misses both exactly on (a, b - width].
    auto gap = [&](std::int64_t a, std::int64_t b) {
        const auto lo = std::max(a, phase.after_ps);
        const auto hi = std::min(b - pulse.width_ps, phase.through_ps);
        if (lo < hi) result.missed.push_back({lo, hi});
    };
    if (pulse.width_ps < period) {
        const auto first = phase.after_ps / period * period;
        const auto end = std::min(last, phase.through_ps);
        require((end - first) / period < 1'000'000, "Reduce the phase range for this report.");
        for (auto a = first; a < end; a += period) gap(a, a + period);
    }
    gap(last, t.frame_ps);
    if (!result.missed.empty()) result.status = CaptureStatus::MissedPhases;
    return result;
}

namespace {

using exact::Point;

bool on_track(const Track& track, Point p) {
    return exact::contact(track.a, track.b, p, 0) == exact::Contact::Tangent;
}

bool connected(const std::vector<Track>& tracks, Point p) {
    return std::any_of(tracks.begin(), tracks.end(), [&](const Track& t) { return on_track(t, p); });
}

// A round pad can connect two turns of a track. Its contact with the tree must be continuous.
// Each shared endpoint inside the contact area joins two contact regions.
bool single_contact(const std::vector<Track>& signal, const LandPair& pad) {
    std::set<Point> ends;
    std::size_t regions = 0;
    for (const auto& t : signal) {
        const auto radius = std::int64_t{pad.radius_nm} + t.radius_nm;
        if (exact::contact(t.a, t.b, pad.signal, radius) == exact::Contact::Apart) continue;
        ++regions;
        for (auto end : {t.a, t.b})
            if (exact::contact(end, end, pad.signal, radius) != exact::Contact::Apart &&
                !ends.insert(end).second)
                --regions;
    }
    return regions == 1;
}

bool clear_of(const std::vector<Track>& tracks, Point p, std::int64_t distance) {
    for (const auto& track : tracks)
        if (exact::contact(track.a, track.b, p, distance + track.radius_nm) == exact::Contact::Inside)
            return false;
    return true;
}

// Trace the unique source-to-sink path. Count all copper outside that path as stub length.
bool trace_path(const Extraction& copper, Point land, Preview& result) {
    if (copper.source == copper.sink) return false;
    std::map<Point, std::vector<Point>> neighbours;
    for (const auto& track : copper.signal) {
        if (track.a == track.b) return false;
        for (const auto& other : copper.signal) {
            if (&other == &track) break;
            const auto cross = exact::crossing(track.a, track.b, other.a, other.b);
            if (cross == exact::Crossing::Apart) continue;
            if (cross != exact::Crossing::Touch ||
                (track.a != other.a && track.a != other.b && track.b != other.a && track.b != other.b))
                return false;
        }
        neighbours[track.a].push_back(track.b);
        neighbours[track.b].push_back(track.a);
    }
    std::map<Point, Point> parent{{copper.source, copper.source}};
    std::deque<Point> pending{copper.source};
    while (!pending.empty()) {
        const auto node = pending.front();
        pending.pop_front();
        for (const auto next : neighbours[node])
            if (parent.emplace(next, node).second) pending.push_back(next);
    }
    if (!parent.contains(copper.sink) || parent.size() != neighbours.size() ||
        parent.size() != copper.signal.size() + 1)
        return false;
    std::set<Point> trunk;
    for (auto node = copper.sink; node != copper.source; node = parent.at(node))
        trunk.insert(node);

    // Subtract before conversion. Adjacent coordinates can round to the same double.
    auto span = [](std::int64_t a, std::int64_t b) {
        const auto [lo, hi] = std::minmax(a, b);
        return static_cast<double>(static_cast<std::uint64_t>(hi) - static_cast<std::uint64_t>(lo));
    };
    bool in_line = false;
    std::vector<double> lengths;
    for (const auto& t : copper.signal) {
        const auto child = parent.at(t.a) == t.b ? t.a : t.b;
        if (trunk.contains(child)) {
            if (on_track(t, land)) in_line = true;
        } else {
            lengths.push_back(std::hypot(span(t.a.x, t.b.x), span(t.a.y, t.b.y)));
        }
    }
    std::sort(lengths.begin(), lengths.end());
    for (double length : lengths) result.stub_mm += length * 1e-6;
    result.zero_stub = in_line && lengths.empty();
    return in_line;
}

}  // namespace

Preview preview_landing(Fixture fixture, const Extraction& copper, LandPair spring, Limits limits,
                        std::optional<LandPair> header) {
    check_fixture(fixture);
    require(limits.clearance_nm > 0 && limits.max_return_pitch_nm > 0 && nonnegative(limits.max_stub_mm) &&
                nonnegative(limits.stub_pf_per_mm) && nonnegative(limits.max_added_pf),
            "Check the clearance, return pitch and signal limits.");
    for (const auto* tracks : {&copper.signal, &copper.ground, &copper.other})
        for (const auto& t : *tracks) require(t.radius_nm > 0, "Supply the copper radii.");

    Preview result;
    result.path_ok = trace_path(copper, spring.signal, result);
    result.clearance_ok = true;
    result.return_ok = true;
    auto check_pair = [&](const LandPair& pair) {
        require(pair.radius_nm > 0 && nonnegative(pair.added_pf), "Check the pad radius and capacitance.");
        const std::int64_t distance = std::int64_t{pair.radius_nm} + limits.clearance_nm;
        if (result.path_ok && !single_contact(copper.signal, pair)) result.path_ok = false;
        if (!connected(copper.ground, pair.ground) ||
            exact::contact(pair.signal, pair.signal, pair.ground, limits.max_return_pitch_nm) ==
                exact::Contact::Apart)
            result.return_ok = false;
        if (exact::contact(pair.signal, pair.signal, pair.ground, distance + pair.radius_nm) ==
                exact::Contact::Inside ||
            !clear_of(copper.signal, pair.ground, distance) || !clear_of(copper.ground, pair.signal, distance) ||
            !clear_of(copper.other, pair.signal, distance) || !clear_of(copper.other, pair.ground, distance))
            result.clearance_ok = false;
        result.added_pf += pair.added_pf;
    };
    check_pair(spring);
    if (header) {
        if (!connected(copper.signal, header->signal)) result.path_ok = false;
        check_pair(*header);
        const auto gap = std::int64_t{spring.radius_nm} + header->radius_nm + limits.clearance_nm;
        for (auto a : {spring.signal, spring.ground})
            for (auto b : {header->signal, header->ground})
                if (exact::contact(a, a, b, gap) == exact::Contact::Inside) result.clearance_ok = false;
    }
    result.zero_stub = result.path_ok && result.zero_stub;
    result.added_pf += result.stub_mm * limits.stub_pf_per_mm;
    result.signal_ok = result.path_ok && (result.zero_stub || limits.max_stub_mm > 0) &&
                       result.stub_mm <= limits.max_stub_mm && result.added_pf <= limits.max_added_pf;
    return result;
}

}  // namespace kr::probe
