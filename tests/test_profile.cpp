// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The per-phase profile, the search profile and the work counters (plan item 3).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {
RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

// Twelve independent short nets plus one long one: batches of several nets really form.
Board grid_board() {
    BoardSpec s;
    int k = 0;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            std::string a = "A" + std::to_string(k), b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 1500.0 + col * 4500, 1500.0 + row * 3000});
            s.comps.push_back({"TP1", b, 3500.0 + col * 4500, 2500.0 + row * 3000});
            s.nets.push_back({"N" + std::to_string(k), {a + "-1", b + "-1"}});
            ++k;
        }
    s.nets.push_back({"LONG", {"A0-1", "B11-1"}});
    return read_dsn(make_dsn(s));
}

std::vector<std::string> names(const RouteResult& r) {
    std::vector<std::string> v;
    for (const auto& p : r.phases) v.push_back(p.name);
    return v;
}

bool has_phase(const RouteResult& r, const std::string& name) {
    const auto v = names(r);
    return std::find(v.begin(), v.end(), name) != v.end();
}

const PhaseProfile* find_phase(const RouteResult& r, const std::string& name) {
    for (const auto& p : r.phases)
        if (p.name == name) return &p;
    return nullptr;
}

// The phases partition the run: their work adds up to the totals.
void check_sums(const RouteResult& r) {
    long long e = 0, s = 0, c = 0;
    double secs = 0;
    for (const auto& p : r.phases) {
        e += p.expansions;
        s += p.searches;
        c += p.coarse_expansions;
        secs += p.seconds;
        CHECK(p.seconds >= 0);
        CHECK(p.coarse_expansions <= p.expansions);
        CHECK(p.parallel_expansions <= p.expansions);
        CHECK(p.batched_nets >= p.batches);
        CHECK(p.solo_reroutes <= p.batched_nets);
    }
    CHECK(e == r.expansions);
    CHECK(s == r.searches);
    CHECK(c <= r.expansions);
    CHECK(secs <= r.seconds + 1e-3);
}

// Everything in the profile but wall time.
void check_same_counts(const RouteResult& a, const RouteResult& b) {
    REQUIRE(names(a) == names(b));
    for (std::size_t i = 0; i < a.phases.size(); ++i) {
        INFO(a.phases[i].name);
        CHECK(a.phases[i].expansions == b.phases[i].expansions);
        CHECK(a.phases[i].searches == b.phases[i].searches);
        CHECK(a.phases[i].coarse_expansions == b.phases[i].coarse_expansions);
        CHECK(a.phases[i].batches == b.phases[i].batches);
        CHECK(a.phases[i].batched_nets == b.phases[i].batched_nets);
        CHECK(a.phases[i].solo_reroutes == b.phases[i].solo_reroutes);
        CHECK(a.phases[i].parallel_expansions == b.phases[i].parallel_expansions);
    }
    CHECK(a.work.stamps == b.work.stamps);
    CHECK(a.work.conflict_checks == b.work.conflict_checks);
    CHECK(a.work.exact_edge_checks == b.work.exact_edge_checks);
    CHECK(a.work.edge_cache_lookups == b.work.edge_cache_lookups);
    CHECK(a.work.edge_cache_misses > 0);  // may differ between thread counts (a shared cache)
    CHECK(b.work.edge_cache_misses > 0);
    CHECK(a.work.via_checks == b.work.via_checks);
    REQUIRE(a.top_searches.size() == b.top_searches.size());
    for (std::size_t i = 0; i < a.top_searches.size(); ++i) {
        const auto &x = a.top_searches[i], &y = b.top_searches[i];
        CHECK(x.net == y.net);
        CHECK(x.phase == y.phase);
        CHECK(x.expansions == y.expansions);
        CHECK(x.window_cells == y.window_cells);
        CHECK(x.path_cells == y.path_cells);
        CHECK(x.found == y.found);
        CHECK(x.corridor == y.corridor);
    }
}
}  // namespace

TEST_CASE("profile: phases run in order and add up to the totals", "[profile]") {
    Board b = grid_board();
    RouteResult r = route_board(b, opts());
    check_sums(r);
    const auto v = names(r);
    REQUIRE(v.size() >= 8);
    CHECK(v.front() == "setup");
    CHECK(v[1] == "static build");  // no escape planning unless asked for
    CHECK(v[2] == "negotiate 1");
    CHECK(v.back() == "verify");
    // One phase per negotiation pass, numbered from 1.
    int passes = 0;
    for (const auto& n : v)
        if (n.rfind("negotiate ", 0) == 0) CHECK(n == "negotiate " + std::to_string(++passes));
    CHECK(passes == r.iterations);
    for (const char* n : {"endgame", "second chance", "repair", "cleanup", "cleanup second chance", "export", "smoothing"})
        CHECK(has_phase(r, n));
    CHECK_FALSE(has_phase(r, "escape planning"));
    CHECK_FALSE(has_phase(r, "finish escapes"));
    // Routing work happens in negotiation; setup does none.
    CHECK(find_phase(r, "setup")->expansions == 0);
    CHECK(find_phase(r, "negotiate 1")->expansions > 0);
    // The work outside A* is counted too.
    CHECK(r.work.stamps > 0);
    CHECK(r.work.conflict_checks > 0);
    CHECK(r.work.stamp_seconds >= 0);
    CHECK(r.work.conflict_seconds >= 0);
    CHECK(r.work.exact_edge_checks > 0);  // pad terminals are always checked exactly
    // Near obstacles default-class edges go through the shared cache; each miss runs an exact
    // query of its own, counted apart (review: they were missing from the profile).
    CHECK(r.work.edge_cache_lookups > 0);
    CHECK(r.work.edge_cache_misses > 0);
    CHECK(r.work.edge_cache_misses <= r.work.edge_cache_lookups);
    // Off by default: no search list.
    CHECK(r.top_searches.empty());
}

TEST_CASE("profile: phases that don't run are left out", "[profile]") {
    Board b = grid_board();
    RouterOptions o = opts();
    o.cleanup = false;
    o.repair_rounds = 0;
    RouteResult r = route_board(b, o);
    check_sums(r);
    for (const char* n : {"repair", "cleanup", "cleanup second chance", "smoothing"}) CHECK_FALSE(has_phase(r, n));
    CHECK(has_phase(r, "endgame"));
    CHECK(has_phase(r, "second chance"));

    // A board with nothing to route stops after setup, and its profile still adds up.
    Board empty;
    RouteResult e = route_board(empty, opts());
    REQUIRE(e.phases.size() == 1);
    CHECK(e.phases[0].name == "setup");
    check_sums(e);
}

TEST_CASE("profile: counts are the same for 1 and N threads", "[profile]") {
    Board b = grid_board();
    RouterOptions o = opts();
    o.profile_searches = 8;
    o.threads = 1;
    RouteResult one = route_board(b, o);
    o.threads = 4;
    RouteResult four = route_board(b, o);
    check_sums(one);
    check_sums(four);
    check_same_counts(one, four);
    // And for a second run with the same thread count.
    check_same_counts(four, route_board(b, o));
}

TEST_CASE("profile: negotiation passes account for their batches", "[profile]") {
    Board b = grid_board();
    RouterOptions o = opts();
    RouteResult r = route_board(b, o);
    const PhaseProfile* p1 = find_phase(r, "negotiate 1");
    REQUIRE(p1);
    // The first pass routes every routable net, in batches.
    CHECK(p1->batched_nets == r.nets_to_route);
    CHECK(p1->batches > 0);
    CHECK(p1->batches < p1->batched_nets);  // independent nets share batches
    CHECK(p1->parallel_expansions > 0);
    // Batches belong to negotiation only.
    for (const auto& p : r.phases)
        if (p.name.rfind("negotiate ", 0) != 0) {
            INFO(p.name);
            CHECK(p.batches == 0);
            CHECK(p.parallel_expansions == 0);
        }

    // Batches of one: nothing can run in parallel.
    o.batch_size = 1;
    RouteResult seq = route_board(b, o);
    check_sums(seq);
    for (const auto& p : seq.phases) {
        CHECK(p.batches == p.batched_nets);
        CHECK(p.parallel_expansions == 0);
        CHECK(p.solo_reroutes == 0);
    }
    CHECK(find_phase(seq, "negotiate 1")->batched_nets == seq.nets_to_route);
}

TEST_CASE("profile: a net deferred from its batch is counted as rerouted alone", "[profile]") {
    // As in "a batched net that must leave its window is rerouted alone" (test_router.cpp).
    BoardSpec s;
    s.w = 60000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 2000}, {"TP1", "B", 15000, 2000}, {"TP1", "C", 40000, 2000}, {"TP1", "D", 50000, 2000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 -100 10500 -100 10500 16000 9500 16000))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.threads = 2;
    RouteResult r = route_board(b, o);
    check_sums(r);
    const PhaseProfile* p1 = find_phase(r, "negotiate 1");
    REQUIRE(p1);
    CHECK(p1->batches == 1);
    CHECK(p1->batched_nets == 2);
    CHECK(p1->solo_reroutes == 1);
    // The solo reroute runs alone, outside the parallel share.
    CHECK(p1->parallel_expansions < p1->expansions);
}

TEST_CASE("profile: the most expensive searches, costliest first", "[profile]") {
    // A wall on every layer forces a long detour through coarse corridors (see "big grids
    // search inside coarse corridors" in test_router.cpp).
    BoardSpec s;
    s.w = 40000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 3000}, {"TP1", "B", 35000, 3000}, {"TP1", "C", 5000, 17000}, {"TP1", "D", 9000, 17000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  19500 -100 20500 -100 20500 15000 19500 15000))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.grid_um = 20;
    o.profile_searches = 2;
    RouteResult r = route_board(b, o);
    check_sums(r);
    long long coarse = 0;
    for (const auto& p : r.phases) coarse += p.coarse_expansions;
    CHECK(coarse > 0);  // the corridors' coarse searches are profiled per phase too
    REQUIRE(r.top_searches.size() == 2);  // the cap holds
    for (std::size_t i = 0; i + 1 < r.top_searches.size(); ++i)
        CHECK(r.top_searches[i].expansions >= r.top_searches[i + 1].expansions);
    CHECK(r.top_searches[0].expansions > 0);
    for (const auto& t : r.top_searches) {
        CHECK((t.net == "AB" || t.net == "CD"));
        CHECK(has_phase(r, t.phase));
        CHECK(t.window_cells > 0);
        CHECK(t.window_cells <= static_cast<long long>(r.grid_nx) * r.grid_ny);
        CHECK((t.found ? t.path_cells > 0 : t.path_cells == 0));
        CHECK(t.expansions <= r.expansions);
    }
    // The long detour is the costliest search, and ran in a corridor.
    CHECK(r.top_searches[0].net == "AB");
    CHECK(r.top_searches[0].found);
    o.profile_searches = 1000;  // more than ran: every search is listed
    RouteResult all = route_board(b, o);
    long long fine = 0;
    for (const auto& p : all.phases) fine += p.searches;
    CHECK(static_cast<long long>(all.top_searches.size()) <= fine);
    CHECK(all.top_searches.size() > 2);
    bool corridor = false;
    for (const auto& t : all.top_searches) corridor = corridor || t.corridor;
    CHECK(corridor);
    // The listed searches are exactly the ones counted: their expansions add up to the fine
    // expansions of the run.
    long long listed = 0;
    for (const auto& t : all.top_searches) listed += t.expansions;
    long long fine_exp = 0;
    for (const auto& p : all.phases) fine_exp += p.expansions - p.coarse_expansions;
    CHECK(listed == fine_exp);
}

TEST_CASE("profile: a run cut short still adds up", "[profile]") {
    Board b = grid_board();
    RouterOptions o = opts();
    o.time_limit_s = 1e-6;
    RouteResult r = route_board(b, o);
    CHECK(r.stopped_early);
    check_sums(r);
    CHECK(names(r).back() == "verify");
}
