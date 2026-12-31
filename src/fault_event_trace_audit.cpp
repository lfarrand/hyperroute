// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fault_event_trace_audit.hpp"

#include <algorithm>
#include <locale>
#include <map>
#include <sstream>
#include <utility>

namespace kr::fault_trace {
namespace {

// Keep space for signed differences and sums of bounds. Never negate an input
// or subtract two timestamps until both operands pass this check.
constexpr Ps limit = 1'000'000'000'000'000'000;
bool valid(Interval x) { return x.lo >= -limit && x.lo <= x.hi && x.hi <= limit; }
bool valid(Ps x) { return x >= -limit && x <= limit; }
bool valid(const Key& key) { return !key.feature.empty() && !key.state.empty(); }
bool valid(const PulseClass& p) {
    return p.slew_v_per_us > 0 && p.rise_ps > 0 && p.rate_hz > 0 &&
           p.polarity >= Polarity::positive && p.polarity <= Polarity::bipolar &&
           p.temperature_mc >= -273150 && p.humidity_permille >= 0 && p.humidity_permille <= 1000;
}

Interval intersect(Interval a, Interval b) { return {std::max(a.lo, b.lo), std::min(a.hi, b.hi)}; }
Interval add(Interval a, Interval b) { return {a.lo + b.lo, a.hi + b.hi}; }
Interval subtract(Interval a, Interval b) { return {a.lo - b.hi, a.hi - b.lo}; }
bool empty(Interval x) { return x.lo > x.hi; }

SiteCoverage attribute(const Evidence& input) {
    SiteCoverage out;
    for (const auto& site : input.sites) out.sites.push_back({site, false});
    std::map<std::pair<std::string, std::string>, std::vector<std::size_t>> index;
    for (std::size_t i = 0; i < out.sites.size(); ++i) {
        const auto& s = out.sites[i].site;
        if (valid(s.key) && !s.id.empty() && valid(s.pulse) && valid(s.test_ps))
            index[{s.key.feature, s.key.state}].push_back(i);
    }
    for (const auto& d : input.discharges) {
        auto& row = out.observations.emplace_back();
        row.observation = d;
        const auto it = index.find({d.key.feature, d.key.state});
        if (it == index.end() || !valid(d.observed_ps) || d.pdev_mv <= 0 || d.pdiv_mv < d.pdev_mv)
            continue;
        for (const auto i : it->second) {
            const auto& s = out.sites[i].site;
            if (s.pulse == d.pulse && !empty(intersect(s.test_ps, d.observed_ps)))
                row.candidates.push_back(i);
        }
        // An edge overlap alone cannot locate a discharge.
        if (row.candidates.size() == 1) {
            const auto i = row.candidates.front();
            const auto window = out.sites[i].site.test_ps;
            if (window.lo <= d.observed_ps.lo && d.observed_ps.hi <= window.hi) {
                row.resolved = i;
                if (!out.sites[i].resolved) ++out.resolved_sites;
                out.sites[i].resolved = true;
            }
        }
    }
    return out;
}

bool delay(Interval x) { return valid(x) && x.lo >= 0; }
bool valid(const Path& p) {
    return valid(p.sent_ps) && valid(p.received_ps) && delay(p.copper_ps) &&
           delay(p.egress_ps) && delay(p.ingress_ps) && valid(p.tx_error_ps) && valid(p.rx_error_ps);
}

Interval physical(const Path& p) { return add(add(p.copper_ps, p.egress_ps), p.ingress_ps); }
Interval elapsed(const Path& p) {
    const Ps dt = p.received_ps - p.sent_ps;
    return add({dt, dt}, subtract(p.tx_error_ps, p.rx_error_ps));
}

LinkResult bound(const Link& link) {
    LinkResult out;
    out.link = link;
    if (!link.forward || !link.reverse) return out;
    const auto& f = *link.forward;
    const auto& r = *link.reverse;
    out.status = LinkStatus::invalid_bounds;
    if (!valid(link.key) || !valid(f) || !valid(r) || !valid(link.a_offset_ps) ||
        !valid(link.b_offset_ps) || (link.round_trip_ps && !delay(*link.round_trip_ps)))
        return out;

    // One offset must satisfy both paths. Forward elapsed time includes B - A.
    // Reverse elapsed time includes A - B. The round trip is only a cross-check.
    auto offset = subtract(link.b_offset_ps, link.a_offset_ps);
    offset = intersect(offset, subtract(elapsed(f), physical(f)));
    offset = intersect(offset, subtract(physical(r), elapsed(r)));
    out.status = LinkStatus::inconsistent;
    if (empty(offset)) return out;
    const auto forward = intersect(physical(f), subtract(elapsed(f), offset));
    const auto reverse = intersect(physical(r), add(elapsed(r), offset));
    if (link.round_trip_ps && empty(intersect(*link.round_trip_ps, intersect(
            add(forward, reverse), add(elapsed(f), elapsed(r))))))
        return out;
    out.status = LinkStatus::bounded;
    out.b_minus_a_ps = offset;
    out.forward_ps = forward;
    out.reverse_ps = reverse;
    return out;
}

void include_minimum(std::optional<Interval>& minimum, Interval x) {
    if (!minimum) minimum = x;
    minimum->lo = std::min(minimum->lo, x.lo);
    minimum->hi = std::min(minimum->hi, x.hi);
}

// The contact is open on [start, restore). A sample at the deadline is too late.
Ps next_sample(Ps start, const Replay& run) {
    const Ps delta = (*run.sample_origin_ps - start) % run.period_ps;
    return start + (delta < 0 ? delta + run.period_ps : delta);
}

ReplayResult replay(const Replay& run) {
    ReplayResult out;
    out.input = run;
    if (!valid(run.key) || run.contacts.empty() || !run.sample_origin_ps ||
        !valid(*run.sample_origin_ps) ||
        !valid(run.period_ps) || run.period_ps <= 0 || !valid(run.deadline_ps) ||
        run.deadline_ps <= 0 || !valid(run.holdover_ps) || run.holdover_ps < 0 ||
        !valid(run.glitch_ps) || run.glitch_ps < 0)
        return out;
    for (const auto& c : run.contacts) {
        if (c.contact.empty() || !valid(c.open_ps) || !valid(c.restore_ps) ||
            c.open_ps.hi >= c.restore_ps.lo)
            return out;
    }

    auto& contacts = out.input.contacts;
    std::stable_sort(contacts.begin(), contacts.end(), [](const auto& a, const auto& b) {
        return a.open_ps.lo < b.open_ps.lo;
    });
    for (const auto& c : contacts) {
        if (out.episodes.empty() || c.open_ps.lo > out.episodes.back().restore_ps.hi) {
            auto& e = out.episodes.emplace_back();
            e.open_ps = c.open_ps;
            e.restore_ps = c.restore_ps;
        } else {
            auto& e = out.episodes.back();
            if (c.open_ps.hi > e.restore_ps.lo) {
                // A possible gap changes the receiver history. Do not bridge it.
                out.status = ReplayStatus::uncertain_join;
                out.episodes.clear();
                return out;
            }
            e.open_ps.hi = std::min(e.open_ps.hi, c.open_ps.hi);
            e.restore_ps.lo = std::max(e.restore_ps.lo, c.restore_ps.lo);
            e.restore_ps.hi = std::max(e.restore_ps.hi, c.restore_ps.hi);
        }
        out.episodes.back().contacts.push_back(c.contact);
    }
    out.status = ReplayStatus::assessed;
    for (auto& e : out.episodes) {
        e.duration_ps = subtract(e.restore_ps, e.open_ps);
        const auto threshold = std::max(run.glitch_ps, run.holdover_ps);
        e.possible_upset = e.duration_ps.hi > threshold;
        e.certain_upset = e.duration_ps.lo > threshold;
        // A periodic sampler hits every phase exactly when the shortest
        // detection window contains a full period. Check the recorded phase
        // separately against the common window and the full possible window.
        const auto blind = [&](Ps duration) {
            return std::max<Ps>(0, run.period_ps - std::min(duration, run.deadline_ps));
        };
        e.blind_phase_span_ps = {blind(e.duration_ps.hi), blind(e.duration_ps.lo)};
        e.all_phases_sampled = e.blind_phase_span_ps.hi == 0;
        e.sampled = e.all_phases_sampled || next_sample(e.open_ps.hi, run) <
                    std::min(e.restore_ps.lo, e.open_ps.lo + run.deadline_ps);
        e.possible_silent = e.possible_upset && !e.sampled;
        e.silent = e.certain_upset && next_sample(e.open_ps.lo, run) >=
                   std::min(e.restore_ps.hi, e.open_ps.hi + run.deadline_ps);
        if (e.silent) include_minimum(out.shortest_silent_ps, e.duration_ps);
    }
    return out;
}

void quote(std::ostream& out, const std::string& value) {
    constexpr char digits[] = "0123456789abcdef";
    out << '"';
    for (const unsigned char c : value) {
        if (c < 32) {
            out << "\\u00" << digits[c >> 4] << digits[c & 15];
        } else {
            if (c == '"' || c == '\\') out << '\\';
            out << c;
        }
    }
    out << '"';
}

std::ostream& operator<<(std::ostream& out, Interval x) {
    if (empty(x)) return out << "null";
    return out << '[' << x.lo << ',' << x.hi << ']';
}

void key_json(std::ostream& out, const Key& key) {
    out << "{\"feature\":";
    quote(out, key.feature);
    out << ",\"state\":";
    quote(out, key.state);
}

void pulse_json(std::ostream& out, const PulseClass& p) {
    out << ",\"pulse\":{\"slew_v_per_us\":" << p.slew_v_per_us << ",\"rise_ps\":" << p.rise_ps
        << ",\"rate_hz\":" << p.rate_hz << ",\"polarity\":" << static_cast<int>(p.polarity)
        << ",\"temperature_mc\":" << p.temperature_mc << ",\"humidity_permille\":" << p.humidity_permille << '}';
}

template <class T, class Write>
void array(std::ostream& out, const std::vector<T>& rows, Write write) {
    out << '[';
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (i != 0) out << ',';
        write(out, rows[i]);
    }
    out << ']';
}

void link_json(std::ostream& out, const LinkResult& row) {
    key_json(out, row.link.key);
    constexpr const char* states[] = {"missing_direction", "invalid_bounds", "inconsistent", "bounded"};
    out << ",\"status\":\"" << states[static_cast<int>(row.status)] << "\",\"a_offset_ps\":"
        << row.link.a_offset_ps << ",\"b_offset_ps\":" << row.link.b_offset_ps
        << ",\"b_minus_a_ps\":" << row.b_minus_a_ps << ",\"forward_ps\":" << row.forward_ps
        << ",\"reverse_ps\":" << row.reverse_ps << '}';
}

void replay_json(std::ostream& out, const ReplayResult& row) {
    key_json(out, row.input.key);
    constexpr const char* states[] = {"invalid", "uncertain_join", "assessed"};
    out << ",\"status\":\"" << states[static_cast<int>(row.status)] << "\",\"period_ps\":"
        << row.input.period_ps << ",\"sample_origin_ps\":";
    if (row.input.sample_origin_ps) out << *row.input.sample_origin_ps;
    else out << "null";
    out << ",\"deadline_ps\":" << row.input.deadline_ps << ",\"glitch_ps\":" << row.input.glitch_ps
        << ",\"holdover_ps\":" << row.input.holdover_ps << ",\"episodes\":";
    array(out, row.episodes, [](std::ostream& o, const Episode& e) {
        o << "{\"contacts\":";
        array(o, e.contacts, quote);
        o << ",\"open_ps\":" << e.open_ps << ",\"restore_ps\":" << e.restore_ps
          << ",\"duration_ps\":" << e.duration_ps << ",\"blind_phase_span_ps\":" << e.blind_phase_span_ps
          << ",\"possible_upset\":" << e.possible_upset
          << ",\"certain_upset\":" << e.certain_upset << ",\"sampled\":" << e.sampled
          << ",\"all_phases_sampled\":" << e.all_phases_sampled
          << ",\"possible_silent\":" << e.possible_silent << ",\"silent\":" << e.silent << '}';
    });
    out << ",\"shortest_silent_ps\":" << row.shortest_silent_ps.value_or(Interval{}) << '}';
}

} // namespace

Report audit(const Evidence& evidence) {
    Report out;
    out.site_coverage = attribute(evidence);
    for (const auto& link : evidence.links) out.delays.push_back(bound(link));
    for (const auto& run : evidence.replays) {
        const auto& result = out.interruptions.emplace_back(replay(run));
        if (result.shortest_silent_ps) include_minimum(out.shortest_silent_ps, *result.shortest_silent_ps);
    }
    return out;
}

std::string Report::to_json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << "{\"site_coverage\":{\"requested_sites\":" << site_coverage.sites.size()
        << ",\"resolved_sites\":" << site_coverage.resolved_sites << ",\"sites\":";
    array(out, site_coverage.sites, [](std::ostream& o, const SiteResult& row) {
        const auto& s = row.site;
        key_json(o, s.key);
        o << ",\"status\":\"" << (row.resolved ? "resolved" : "unassessed") << '"';
        o << ",\"id\":";
        quote(o, s.id);
        pulse_json(o, s.pulse);
        o << ",\"test_ps\":" << s.test_ps << '}';
    });
    out << ",\"observations\":";
    array(out, site_coverage.observations, [](std::ostream& o, const Attribution& a) {
        const auto& d = a.observation;
        key_json(o, d.key);
        pulse_json(o, d.pulse);
        o << ",\"observed_ps\":" << d.observed_ps << ",\"pdiv_mv\":" << d.pdiv_mv
          << ",\"pdev_mv\":" << d.pdev_mv << ",\"candidates\":";
        array(o, a.candidates, [](std::ostream& os, std::size_t i) { os << i; });
        if (a.resolved) o << ",\"status\":\"resolved\",\"site\":" << *a.resolved;
        else o << ",\"status\":\"unassessed\",\"site\":null";
        o << '}';
    });
    out << "},\"one_way_delays\":";
    array(out, delays, link_json);
    out << ",\"contact_replay\":{\"runs\":";
    array(out, interruptions, replay_json);
    out << ",\"shortest_silent_ps\":" << shortest_silent_ps.value_or(Interval{}) << "}}";
    return out.str();
}

} // namespace kr::fault_trace
