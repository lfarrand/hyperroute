// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fault_event_trace_audit.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <limits>

namespace {
using namespace kr::fault_trace;

const PulseClass pulse{3200, 15000, 20000, Polarity::positive, 25000, 500};
const Key drive{"drive", "run"};

void check(Interval x, Ps lo, Ps hi) {
    CHECK(x.lo == lo);
    CHECK(x.hi == hi);
}

Evidence coupons() {
    Evidence data;
    data.sites = {{drive, "slot", pulse, {0, 99}}, {drive, "via", pulse, {100, 199}},
                  {drive, "pad", pulse, {200, 299}}, {drive, "edge", pulse, {290, 399}}};
    // Synthetic positive coupons. The observations do not contain the site labels.
    data.discharges = {{drive, pulse, {156, 160}, 1300000, 950000},
                       {drive, pulse, {291, 295}, 1200000, 800000},
                       {drive, pulse, {45, 52}, 1230000, 900000},
                       {drive, pulse, {215, 218}, 1250000, 850000}};
    return data;
}

TEST_CASE("Positive coupons resolve only at one tested site", "[fault_event_trace_audit]") {
    auto data = coupons();
    const auto result = audit(data).site_coverage;
    const std::vector<std::string> held_out{"via", "edge", "slot", "pad"};
    REQUIRE(result.observations.size() == held_out.size());
    REQUIRE(result.sites.size() == 4);
    std::size_t correct = 0;
    for (std::size_t i = 0; i < held_out.size(); ++i) {
        const auto& row = result.observations[i];
        if (row.resolved) {
            REQUIRE(result.sites.at(*row.resolved).site.id == held_out[i]);
            ++correct;
        }
    }
    CHECK(4 * correct >= 3 * held_out.size());
    CHECK(result.resolved_sites == 3);
    CHECK_FALSE(result.sites[3].resolved);
    CHECK(result.observations[1].candidates.size() == 2);
    CHECK_FALSE(result.observations[1].resolved);
    data.discharges.push_back(data.discharges.front());
    CHECK(audit(data).site_coverage.resolved_sites == 3);
}

TEST_CASE("Missing or different pulse conditions give no clearance", "[fault_event_trace_audit]") {
    auto data = coupons();
    const auto original = data.discharges.front();
    data.discharges.clear();
    auto change = [&](auto edit) {
        auto d = original;
        edit(d);
        data.discharges.push_back(d);
    };
    change([](auto& d) { ++d.pulse.slew_v_per_us; });
    change([](auto& d) { ++d.pulse.rise_ps; });
    change([](auto& d) { ++d.pulse.rate_hz; });
    change([](auto& d) { d.pulse.polarity = Polarity::negative; });
    change([](auto& d) { ++d.pulse.temperature_mc; });
    change([](auto& d) { ++d.pulse.humidity_permille; });
    change([](auto& d) { d.key.feature = "other"; });
    change([](auto& d) { d.key.state = "idle"; });
    change([](auto& d) { d.observed_ps = {398, 401}; });
    change([](auto& d) { d.observed_ps = {99, 98}; });
    change([](auto& d) { d.pdiv_mv = d.pdev_mv - 1; });
    change([](auto& d) { d.pdev_mv = 0; });
    data.sites.push_back({drive, "untested", {}, {}});
    const auto report = audit(data);
    CHECK(report.site_coverage.resolved_sites == 0);
    for (const auto& a : report.site_coverage.observations) CHECK_FALSE(a.resolved);
    CHECK(report.to_json().find("safe") == std::string::npos);
    CHECK(report.to_json().find("unassessed") != std::string::npos);
}

// The unknown reference offset B - A is in [5,9]. Each TSU can err by 1 ps.
Link link_case(int i, bool hot, Ps origin) {
    const Ps copper = 60 + 25 * i;
    const Ps reset = hot ? 16 : 0;
    const Interval quant{-1, 1};
    Link link;
    link.key = {"eth" + std::to_string(i), hot ? "hot" : "cold"};
    link.a_offset_ps = {-3, -1};
    link.b_offset_ps = {4, 6};
    link.forward = Path{origin, origin + copper + 57 + reset, {copper, copper + 5},
                        {20 + reset, 25 + reset}, {20, 30}, quant, quant};
    link.reverse = Path{origin + 500, origin + 500 + copper + 108 - reset, {copper, copper + 5},
                        {50, 60}, {50 - reset, 65 - reset}, quant, quant};
    return link;
}

TEST_CASE("Three links retain both delay bounds after an origin shift", "[fault_event_trace_audit]") {
    Evidence data;
    for (int i = 0; i < 3; ++i) {
        for (bool hot : {false, true}) {
            const Ps extra = 25 * i;
            const Ps reset = hot ? 16 : 0;
            data.links.push_back(link_case(i, hot, -100));
            const auto row = audit(data).delays.back();
            REQUIRE(row.status == LinkStatus::bounded);
            check(row.b_minus_a_ps, 5, 9);
            check(row.forward_ps, 106 + extra + reset, 114 + extra + reset);
            check(row.reverse_ps, 171 + extra - reset, 179 + extra - reset);
        }
    }
    const auto original = audit(data).to_json();
    for (auto& link : data.links) {
        for (auto* path : {&*link.forward, &*link.reverse}) {
            path->sent_ps += 90000000000000000;
            path->received_ps += 90000000000000000;
        }
    }
    CHECK(audit(data).to_json() == original);
}

TEST_CASE("The two PHY paths must agree on the reference offset", "[fault_event_trace_audit]") {
    Evidence data;
    auto link = link_case(0, false, 0);
    auto& r = *link.reverse;
    r.copper_ps = {60, 60};
    r.ingress_ps = {60, 60};
    r.egress_ps = {55, 55};
    r.tx_error_ps = {1, 1};
    r.rx_error_ps = {0, 0};
    // The reverse path needs 175 ps. Its corrected elapsed time is 169 ps.
    data.links = {link};
    auto row = audit(data).delays.front();
    REQUIRE(row.status == LinkStatus::bounded);
    check(row.b_minus_a_ps, 6, 6);
    check(row.forward_ps, 109, 113);
    check(row.reverse_ps, 175, 175);
    // The forward path now needs an offset of at least 8 ps.
    link.forward->copper_ps = {60, 60};
    link.forward->egress_ps = {20, 20};
    link.forward->ingress_ps = {27, 27};
    data.links = {link};
    CHECK(audit(data).delays.front().status == LinkStatus::inconsistent);
}

TEST_CASE("A round trip cannot replace direction or clock evidence", "[fault_event_trace_audit]") {
    Evidence data;
    auto add = [&](auto edit) {
        auto l = link_case(0, false, 0);
        l.round_trip_ps = {285, 285};
        edit(l);
        data.links.push_back(l);
    };
    add([](auto& l) { l.forward.reset(); l.reverse.reset(); });
    add([](auto& l) { l.reverse.reset(); });
    add([](auto& l) { l.a_offset_ps = {}; });
    add([](auto& l) { l.b_offset_ps = {}; });
    add([](auto& l) { l.forward->tx_error_ps = {}; });
    add([](auto& l) { l.reverse->ingress_ps = {-1, 2}; });
    add([](auto& l) { l.reverse->sent_ps = std::numeric_limits<Ps>::min(); });
    add([](auto& l) { l.forward->received_ps += 100; });
    add([](auto& l) { l.round_trip_ps = {277, 278}; });
    add([](auto& l) { l.round_trip_ps = {281, 289}; });
    const auto rows = audit(data).delays;
    REQUIRE(rows.size() == 10);
    for (std::size_t i = 0; i < 9; ++i) {
        CHECK(rows[i].status == (i < 2 ? LinkStatus::missing_direction :
                                i < 7 ? LinkStatus::invalid_bounds : LinkStatus::inconsistent));
        CHECK(rows[i].forward_ps.lo > rows[i].forward_ps.hi);
        CHECK(rows[i].reverse_ps.lo > rows[i].reverse_ps.hi);
    }
    CHECK(rows.back().status == LinkStatus::bounded);
}

Replay capture() {
    // Contacts A and B break one signal. Neither pulse alone exceeds holdover.
    return {{"J1", "boot"}, {{"B", {14, 14}, {17, 17}}, {"A", {12, 12}, {15, 15}},
            {"A", {21, 21}, {25, 25}}, {"C", {28, 28}, {36, 36}},
            {"D", {41, 41}, {49, 49}}}, 2, 4, 10, 0, 12};
}

TEST_CASE("The receiver loses a correlated signal between samples", "[fault_event_trace_audit]") {
    Evidence data;
    data.replays.push_back(capture());
    const auto report = audit(data);
    const auto& row = report.interruptions.at(0);
    REQUIRE(row.status == ReplayStatus::assessed);
    REQUIRE(row.episodes.size() == 4);
    const auto& loss = row.episodes.front();
    CHECK(loss.contacts == std::vector<std::string>{"A", "B"});
    CHECK(loss.certain_upset);
    CHECK(loss.silent);
    check(loss.blind_phase_span_ps, 5, 5);
    CHECK_FALSE(loss.all_phases_sampled);
    CHECK_FALSE(row.episodes[1].possible_upset);
    CHECK(row.episodes[2].sampled);
    CHECK_FALSE(row.episodes[2].all_phases_sampled);
    CHECK(row.episodes[3].silent);
    REQUIRE(report.shortest_silent_ps);
    check(*report.shortest_silent_ps, 5, 5);
}

TEST_CASE("All monitor phases agree with a direct sample sweep", "[fault_event_trace_audit]") {
    Evidence data;
    for (Ps width : {4, 5, 9, 10, 11, 21}) {
        for (Ps deadline : {3, 10, 12}) {
            bool all = true;
            for (Ps phase = 0; phase < 10; ++phase) {
                auto run = capture();
                run.contacts = {{"A", {-7, -7}, {width - 7, width - 7}}};
                run.sample_origin_ps = phase;
                run.deadline_ps = deadline;
                data.replays = {run};
                const auto e = audit(data).interruptions.front().episodes.front();
                bool sampled = false;
                for (Ps t = phase - 10; t < width - 7 && t < deadline - 7; t += 10)
                    if (t >= -7) sampled = true;
                CHECK(e.sampled == sampled);
                CHECK(e.silent == (width > 4 && !sampled));
                all = all && sampled;
            }
            CHECK(audit(data).interruptions.front().episodes.front().all_phases_sampled == all);
        }
    }
}

TEST_CASE("Uncertain edges bound the shortest confirmed upset", "[fault_event_trace_audit]") {
    Evidence data;
    auto run = capture();
    run.contacts = {{"A", {11, 12}, {17, 19}}, {"B", {21, 21}, {27, 28}},
                    {"C", {32, 32}, {35, 38}}, {"D", {41, 42}, {49, 51}}};
    data.replays = {run};
    auto result = audit(data);
    REQUIRE(result.shortest_silent_ps);
    check(*result.shortest_silent_ps, 5, 7);
    const auto& episodes = result.interruptions.front().episodes;
    check(episodes[0].blind_phase_span_ps, 2, 5);
    CHECK(episodes[2].possible_silent);
    CHECK_FALSE(episodes[2].silent);
    CHECK(episodes[3].possible_silent);
    CHECK_FALSE(episodes[3].silent);
    run.glitch_ps = 10;
    data.replays = {run};
    CHECK_FALSE(audit(data).shortest_silent_ps);
    run = capture();
    run.contacts[0].open_ps = {14, 16};
    data.replays = {run};
    run.period_ps = 0;
    data.replays.push_back(run);
    run = capture();
    run.contacts[0].restore_ps = {14, 14};
    data.replays.push_back(run);
    run = capture();
    run.sample_origin_ps.reset();
    data.replays.push_back(run);
    run = capture();
    run.glitch_ps = -1;
    data.replays.push_back(run);
    result = audit(data);
    CHECK(result.interruptions[0].status == ReplayStatus::uncertain_join);
    CHECK(result.interruptions[0].episodes.empty());
    CHECK(result.interruptions[1].status == ReplayStatus::invalid);
    CHECK(result.interruptions[2].status == ReplayStatus::invalid);
    CHECK(result.interruptions[3].status == ReplayStatus::invalid);
    CHECK(result.interruptions[4].status == ReplayStatus::invalid);
    CHECK_FALSE(result.shortest_silent_ps);
}

TEST_CASE("The three results have separate stable JSON fields", "[fault_event_trace_audit]") {
    auto data = coupons();
    data.links = {link_case(1, true, 5), Link{}};
    data.replays = {capture(), Replay{}};
    data.replays[0].key.feature = "J\"1\\\n";
    const auto json = audit(data).to_json();
    CHECK(audit(data).to_json() == json);
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    REQUIRE(root.obj_val.size() == 3);
    CHECK(root.obj_val.at("site_coverage").obj_val.at("resolved_sites").int_val == 3);
    const auto& delays = root.obj_val.at("one_way_delays").arr_val;
    CHECK(delays.at(0).obj_val.at("forward_ps").arr_val.at(0).int_val == 147);
    CHECK(delays.at(0).obj_val.at("reverse_ps").arr_val.at(1).int_val == 188);
    CHECK(delays.at(1).obj_val.at("forward_ps").kind == kr::detail::JsonValue::Kind::Null);
    const auto& contacts = root.obj_val.at("contact_replay").obj_val;
    CHECK(contacts.at("shortest_silent_ps").arr_val.at(0).int_val == 5);
    CHECK(contacts.at("runs").arr_val.at(0).obj_val.at("feature").str_val == data.replays[0].key.feature);
}
} // namespace
