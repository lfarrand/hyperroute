// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 13: units of the second chance and of repair run ahead on replicas
// (src/router_speculate.cpp). The routes, the work counted and the budget must be those of a run
// that starts nothing ahead, for any width and any thread count.
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.self_check = true;
    o.speculate_after = 0;  // a crew from the first unit, however little the phases cost
    return o;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "spec", "spec.dsn");
    return os.str();
}

// Crowded boards: more nets than the layers hold, so nets are left incomplete and the second
// chance and repair have units to run.
Board crowded_board(int seed, bool classes = false) {
    std::mt19937 rng(static_cast<unsigned>(seed + 1300));
    BoardSpec s;
    s.w = 16000;
    s.h = 11000;
    s.layers = 1 + seed % 2;
    const int nnets = 20 + 8 * (seed % 2) + static_cast<int>(rng() % 5);
    int k = 0;
    for (int n = 0; n < nnets; ++n) {
        const int np = 2 + static_cast<int>(rng() % 3);
        krtest::NetDef nd{"N" + std::to_string(n), {}};
        for (int p = 0; p < np; ++p) {
            const std::string ref = "P" + std::to_string(k++);
            const double x = 1500 + static_cast<double>(rng() % 27) * 500, y = 1500 + static_cast<double>(rng() % 17) * 500;
            s.comps.push_back({"SMD1", ref, x, y});
            nd.pins.push_back(ref + "-1");
        }
        s.nets.push_back(nd);
    }
    // Every third net in a wide class with more clearance: the remembered class tests run.
    if (classes) {
        std::string c = "    (class wide";
        for (int n = 0; n < nnets; n += 3) c += " N" + std::to_string(n);
        s.classes = c + " (rule (width 300) (clearance 320)))\n";
    }
    return read_dsn(make_dsn(s));
}

struct Spec {
    long long units = 0, used = 0, used_expansions = 0, wasted = 0, mismatches = 0;
};

Spec spec_totals(const RouteResult& r) {
    Spec t;
    for (const auto& p : r.phases) {
        t.units += p.spec_units;
        t.used += p.spec_used;
        t.used_expansions += p.spec_used_expansions;
        t.wasted += p.spec_wasted_expansions;
        t.mismatches += p.spec_mismatches;
        // Only these phases have units, and what came from logs is part of the phase's work.
        if (p.spec_units > 0) CHECK((p.name == "second chance" || p.name == "repair" || p.name == "cleanup second chance"));
        // What the crew wasted is counted in the phase that started the units, never in a later one.
        if (p.spec_wasted_expansions > 0)
            CHECK((p.name == "second chance" || p.name == "repair" || p.name == "cleanup second chance"));
        CHECK(p.spec_used <= p.spec_units);
        CHECK(p.spec_used_expansions <= p.expansions);
        CHECK(p.spec_wasted_expansions >= 0);
    }
    return t;
}

// Everything a run reports that must not depend on what was started ahead.
void check_same(const Board& b, const RouteResult& want, const RouteResult& r) {
    CHECK(session(b, r) == session(b, want));
    CHECK(r.expansions == want.expansions);
    CHECK(r.searches == want.searches);
    CHECK(r.connections_routed == want.connections_routed);
    CHECK(r.nets_complete == want.nets_complete);
    CHECK(r.notes == want.notes);
    CHECK(r.stopped_early == want.stopped_early);
    REQUIRE(r.phases.size() == want.phases.size());
    for (std::size_t p = 0; p < r.phases.size(); ++p) {
        INFO("phase " << r.phases[p].name);
        CHECK(r.phases[p].name == want.phases[p].name);
        CHECK(r.phases[p].expansions == want.phases[p].expansions);
        CHECK(r.phases[p].searches == want.phases[p].searches);
        CHECK(r.phases[p].coarse_expansions == want.phases[p].coarse_expansions);
        CHECK(r.phases[p].repeats == want.phases[p].repeats);
    }
    // The work outside A* that is counted the same on any thread (the cache misses are not).
    CHECK(r.work.stamps == want.work.stamps);
    CHECK(r.work.conflict_checks == want.work.conflict_checks);
    CHECK(r.work.exact_edge_checks == want.work.exact_edge_checks);
    CHECK(r.work.edge_cache_lookups == want.work.edge_cache_lookups);
    CHECK(r.work.via_checks == want.work.via_checks);
    CHECK(r.work.class_disk_lookups == want.work.class_disk_lookups);
    CHECK(r.work.class_occupancy_lookups == want.work.class_occupancy_lookups);
    CHECK(r.work.class_occupancy_misses == want.work.class_occupancy_misses);
    CHECK(r.work.search_table_inserts == want.work.search_table_inserts);
    CHECK(r.work.self_check.failures() == 0);
    REQUIRE(r.top_searches.size() == want.top_searches.size());
    for (std::size_t i = 0; i < r.top_searches.size(); ++i) {
        CHECK(r.top_searches[i].net == want.top_searches[i].net);
        CHECK(r.top_searches[i].phase == want.top_searches[i].phase);
        CHECK(r.top_searches[i].expansions == want.top_searches[i].expansions);
        CHECK(r.top_searches[i].found == want.top_searches[i].found);
    }
}

void check_sound(const Board& b, const RouteResult& r) {
    RouterOptions v;
    v.edge_clearance_um = 300;
    CHECK(verify_routes(b, r, v).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t n = 0; n < r.nets.size(); ++n)
        if (r.nets[n].complete() && r.nets[n].connections > 0) CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
}
}  // namespace

TEST_CASE("speculation: the same routes, work and reports for any width and thread count", "[router][speculate]") {
    long long units = 0, used = 0, incomplete = 0, wasted_runs = 0;
    for (int seed = 0; seed < 4; ++seed) {
        const Board b = crowded_board(seed);
        RouterOptions o = opts();
        o.profile_searches = 5;
        o.threads = 1;
        o.speculate = 1;
        const RouteResult want = route_board(b, o);
        check_sound(b, want);
        CHECK(spec_totals(want).units == 0);
        CHECK(want.work.spec_replicas == 0);
        incomplete += want.connections - want.connections_routed;
        // One thread with a crew of several, and several threads: the width never follows the
        // thread count when it is given.
        for (const auto& [threads, width] : {std::pair{1, 3}, std::pair{2, 2}, std::pair{4, 5}}) {
            {
                o.threads = threads;
                o.speculate = width;
                const RouteResult r = route_board(b, o);
                INFO("seed " << seed << " threads " << threads << " width " << width);
                check_same(b, want, r);
                const Spec t = spec_totals(r);
                CHECK(t.mismatches == 0);
                CHECK(r.work.spec_replicas <= width - 1);
                if (t.units > 0) CHECK(r.work.spec_replicas >= 1);
                units += t.units;
                used += t.used;
                wasted_runs += t.wasted > 0 ? 1 : 0;
            }
        }
    }
    // The boards do leave nets incomplete, units were started ahead, and results were taken.
    CHECK(incomplete > 0);
    CHECK(units > 0);
    CHECK(used > 0);
    (void)wasted_runs;
}

TEST_CASE("speculation: which units are started and used does not depend on timing", "[router][speculate]") {
    const Board b = crowded_board(1);
    RouterOptions o = opts();
    o.threads = 2;
    o.speculate = 3;
    const RouteResult a = route_board(b, o);
    for (int again = 0; again < 2; ++again) {
        const RouteResult r = route_board(b, o);
        REQUIRE(r.phases.size() == a.phases.size());
        for (std::size_t p = 0; p < r.phases.size(); ++p) {
            CHECK(r.phases[p].spec_units == a.phases[p].spec_units);
            CHECK(r.phases[p].spec_used == a.phases[p].spec_used);
            CHECK(r.phases[p].spec_used_expansions == a.phases[p].spec_used_expansions);
        }
    }
}

TEST_CASE("speculation: off unless asked for", "[router][speculate]") {
    // Opt-in (Lee, 2026-11-23): with the options as they come, no unit is started ahead and no
    // replica is built, whatever the thread count.
    CHECK((RouterOptions{}.speculate == 1));
    const Board b = crowded_board(1);
    RouterOptions o = opts();
    o.speculate = RouterOptions{}.speculate;
    o.threads = 3;
    const RouteResult r = route_board(b, o);
    CHECK(spec_totals(r).units == 0);
    CHECK(r.work.spec_replicas == 0);
}

TEST_CASE("speculation: the automatic width follows the threads, the memory and the warm-up", "[router][speculate]") {
    const Board b = crowded_board(1);
    RouterOptions o = opts();
    o.speculate = 1;
    o.threads = 1;
    const RouteResult want = route_board(b, o);
    o.speculate = 0;
    // One thread: nothing is started ahead.
    CHECK(spec_totals(route_board(b, o)).units == 0);
    // Several threads: the width is the thread count, and the routes are the same.
    o.threads = 3;
    const RouteResult r = route_board(b, o);
    check_same(b, want, r);
    CHECK(spec_totals(r).units > 0);
    CHECK(r.work.spec_replicas >= 1);
    CHECK(r.work.spec_replicas <= 2);
    CHECK(r.work.spec_replica_seconds > 0);
    // No memory for a replica: none is made.
    o.speculate_mb = 0;
    const RouteResult none = route_board(b, o);
    check_same(b, want, none);
    CHECK(spec_totals(none).units == 0);
    CHECK(none.work.spec_replicas == 0);
    // Phases that cost less than the warm-up never get a crew.
    o.speculate_mb = 8192;
    o.speculate_after = 1'000'000'000'000;
    const RouteResult cold = route_board(b, o);
    check_same(b, want, cold);
    CHECK(spec_totals(cold).units == 0);
    CHECK(cold.work.spec_replicas == 0);
    // A warm-up some way in: the first units run alone, the rest as above.
    long long later = 0;
    for (const auto& p : want.phases)
        if (p.name == "second chance" || p.name == "repair") later += p.expansions;
    o.speculate_after = std::max(1LL, later / 4);
    check_same(b, want, route_board(b, o));
}

TEST_CASE("speculation: a crew that cannot build or copy a replica leaves the routing thread to do it all",
          "[router][speculate]") {
    const Board b = crowded_board(0);
    RouterOptions o = opts();
    o.threads = 1;
    o.speculate = 1;
    const RouteResult want = route_board(b, o);
    for (int broken : {1, 2}) {
        for (int width : {2, 4}) {
            o.threads = 2;
            o.speculate = width;
            o.speculate_break = broken;
            const RouteResult r = route_board(b, o);
            INFO("broken " << broken << " width " << width);
            check_same(b, want, r);
            const Spec t = spec_totals(r);
            CHECK(t.used == 0);
            CHECK(t.mismatches == 0);
            if (broken == 1) CHECK(r.work.spec_replicas == 0);
        }
    }
}

TEST_CASE("speculation: with repair off, the escape planner, classes, or existing copper", "[router][speculate]") {
    for (int variant = 0; variant < 4; ++variant) {
        Board b = crowded_board(2 + variant);
        RouterOptions o = opts();
        if (variant == 0) o.repair_rounds = 0;
        if (variant == 1) o.escape_planner = true;
        if (variant == 2) o.min_clearance_um = 260;
        if (variant == 3) o.cleanup = false;
        o.threads = 1;
        o.speculate = 1;
        const RouteResult want = route_board(b, o);
        o.threads = 2;
        o.speculate = 3;
        INFO("variant " << variant);
        const RouteResult r = route_board(b, o);
        check_same(b, want, r);
        CHECK(spec_totals(r).mismatches == 0);
    }
}

TEST_CASE("speculation: a cancel or a time limit stops the crew with the router", "[router][speculate]") {
    const Board b = crowded_board(1);
    // Cancel once the later phases are under way: the run ends, flagged, with a sound result.
    for (int after : {1, 40, 400}) {
        RouterOptions o = opts();
        o.threads = 2;
        o.speculate = 3;
        o.cancel_poll_ms = 0;
        std::atomic<int> asked{0};
        std::atomic<bool> late{false};
        o.progress = [&](const Progress& p) {
            if (p.phase == "endgame") late = true;
        };
        o.cancel = [&] { return late.load() && asked.fetch_add(1) >= after; };
        const RouteResult r = route_board(b, o);
        INFO("after " << after);
        CHECK(r.stopped_early);
        check_sound(b, r);
        CHECK(r.work.self_check.failures() == 0);
    }
    RouterOptions o = opts();
    o.threads = 2;
    o.speculate = 3;
    o.time_limit_s = 0.05;
    const RouteResult r = route_board(b, o);
    check_sound(b, r);
}

TEST_CASE("speculation: the self-check's class comparisons are reported once, with or without a crew",
          "[router][speculate]") {
    // Review of pull request #73: the routing thread's own counts must reach the report (no crew,
    // and with one), and a unit taken from a log must not be counted on the replica as well.
    int exact = 0, with_units = 0;
    for (int seed = 0; seed < 6; ++seed) {
        const Board b = crowded_board(seed, /*classes=*/true);
        RouterOptions o = opts();
        o.threads = 1;
        o.speculate = 1;
        const RouteResult want = route_board(b, o);
        INFO("seed " << seed);
        CHECK(want.work.self_check.class_compared > 0);  // no crew: the routing thread's counts
        CHECK(want.work.self_check.class_tests == 0);
        for (int width : {2, 3}) {
            o.speculate = width;
            const RouteResult r = route_board(b, o);
            INFO("width " << width);
            check_same(b, want, r);
            const Spec t = spec_totals(r);
            CHECK(r.work.self_check.class_tests == 0);
            // Everything the sequential run compared is compared here (by the routing thread or
            // in a unit it took); a unit not taken can only add to it.
            CHECK(r.work.self_check.class_compared >= want.work.self_check.class_compared);
            if (t.used > 0) ++with_units;
            if (t.used > 0 && t.wasted == 0) {
                // Nothing wasted: nothing but the sequential run's comparisons, each once.
                CHECK(r.work.self_check.class_compared == want.work.self_check.class_compared);
                ++exact;
            }
        }
    }
    CHECK(with_units > 0);
    CHECK(exact > 0);
}
