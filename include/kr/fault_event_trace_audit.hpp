// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr::fault_trace {

using Ps = std::int64_t;

// Closed bounds in picoseconds. An empty interval means that a bound is missing.
struct Interval {
    Ps lo = 0, hi = -1;
};

struct Key {
    std::string feature, state;
};

enum class Polarity { unknown, positive, negative, bipolar };

struct PulseClass {
    int slew_v_per_us = 0, rise_ps = 0, rate_hz = 0;
    Polarity polarity = Polarity::unknown;
    int temperature_mc = -273151, humidity_permille = -1;
    bool operator==(const PulseClass&) const = default;
};

struct Site {
    Key key;
    std::string id;
    PulseClass pulse;
    Interval test_ps;
};

struct Discharge {
    Key key;
    PulseClass pulse;
    Interval observed_ps;
    int pdiv_mv = 0, pdev_mv = 0;
};

struct Attribution {
    Discharge observation;
    std::vector<std::size_t> candidates;
    std::optional<std::size_t> resolved;
};

struct SiteResult {
    Site site;
    bool resolved = false;
};

struct SiteCoverage {
    std::vector<SiteResult> sites;
    std::vector<Attribution> observations;
    std::size_t resolved_sites = 0;
};

struct Path {
    Ps sent_ps = 0, received_ps = 0;
    Interval copper_ps, egress_ps, ingress_ps;
    // Signed error of each timestamp relative to its local clock.
    Interval tx_error_ps, rx_error_ps;
};

struct Link {
    Key key;
    // Local clock minus reference clock. Both bounds apply to this exchange.
    Interval a_offset_ps, b_offset_ps;
    std::optional<Path> forward, reverse;
    std::optional<Interval> round_trip_ps;
};

enum class LinkStatus { missing_direction, invalid_bounds, inconsistent, bounded };

struct LinkResult {
    Link link;
    LinkStatus status = LinkStatus::missing_direction;
    Interval b_minus_a_ps, forward_ps, reverse_ps;
};

struct Interruption {
    std::string contact;
    Interval open_ps, restore_ps;
};

struct Replay {
    Key key;
    // Any open contact breaks the signal. All contacts use the same clock.
    std::vector<Interruption> contacts;
    Ps glitch_ps = -1, holdover_ps = -1;
    Ps period_ps = 0;
    std::optional<Ps> sample_origin_ps;
    Ps deadline_ps = 0;
};

struct Episode {
    Interval open_ps, restore_ps, duration_ps;
    std::vector<std::string> contacts;
    // Length of the phase interval in each period that misses this interruption.
    Interval blind_phase_span_ps;
    bool possible_upset = false, certain_upset = false;
    bool sampled = false, silent = false, all_phases_sampled = false;
    bool possible_silent = false;
};

enum class ReplayStatus { invalid, uncertain_join, assessed };

struct ReplayResult {
    Replay input;
    ReplayStatus status = ReplayStatus::invalid;
    std::vector<Episode> episodes;
    std::optional<Interval> shortest_silent_ps;
};

struct Evidence {
    std::vector<Site> sites;
    std::vector<Discharge> discharges;
    std::vector<Link> links;
    std::vector<Replay> replays;
};

struct Report {
    SiteCoverage site_coverage;
    std::vector<LinkResult> delays;
    std::vector<ReplayResult> interruptions;
    std::optional<Interval> shortest_silent_ps;
    std::string to_json() const;
};

Report audit(const Evidence& evidence);

} // namespace kr::fault_trace
