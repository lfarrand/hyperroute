// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The per-phase profile, the search profile and the work counters (plan item 3).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "../src/corridor_profile.hpp"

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
    Board b = read_dsn(make_dsn(s));
    // Clear import facts: keep the legacy overlapping-net fixture for pinned counts and phases.
    b.input.reset();
    return b;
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
    REQUIRE(v.size() >= 10);
    CHECK(v.front() == "setup");
    CHECK(v[1] == "escape planning");  // Step C9: escape planner is on by default
    CHECK(v[2] == "static build");
    CHECK(v[3] == "negotiate 1");
    CHECK(v.back() == "verify");
    // One phase per negotiation pass, numbered from 1.
    int passes = 0;
    for (const auto& n : v)
        if (n.rfind("negotiate ", 0) == 0) CHECK(n == "negotiate " + std::to_string(++passes));
    CHECK(passes == r.iterations);
    for (const char* n : {"escape planning", "endgame", "second chance", "repair", "cleanup", "cleanup second chance",
                          "via pair removal", "layer-change reroute", "finish escapes", "export", "smoothing"})
        CHECK(has_phase(r, n));
    // Routing work happens in negotiation; setup does none.
    CHECK(find_phase(r, "setup")->expansions == 0);
    CHECK(find_phase(r, "negotiate 1")->expansions > 0);
    const auto& memory = find_phase(r, "negotiate 1")->memory;
    REQUIRE(memory.grid_bytes > 0);
    CHECK(memory.scratch_bytes > 0);
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
    REQUIRE(memory.peak_working_set_bytes.has_value());
    CHECK(*memory.peak_working_set_bytes >= memory.grid_bytes);
#endif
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
    o.escape_planner = false;
    o.cleanup = false;
    o.repair_rounds = 0;
    RouteResult r = route_board(b, o);
    check_sums(r);
    for (const char* n : {"escape planning", "repair", "cleanup", "cleanup second chance", "via pair removal",
                          "layer-change reroute", "finish escapes", "smoothing"})
        CHECK_FALSE(has_phase(r, n));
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
    o.wide_batch = false;
    o.max_iterations = 40;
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

namespace {
Board crossing_board() {
    // 18 crossing nets on a >= 250k-cell grid with a central keepout wall: pass 1 routes all 18
    // nets in one wide-batch wave, pass 2 conflicts on >= 16 nets to exercise multi-wave K=4
    // wide-batch merging, and later passes settle through smaller tails.
    BoardSpec s;
    s.w = 40000;
    s.h = 20000;
    for (int i = 0; i < 18; ++i) {
        const double y_left = 2000.0 + i * 900.0;
        const double y_right = 2000.0 + (17 - i) * 900.0;
        const std::string lref = "L" + std::to_string(i);
        const std::string rref = "R" + std::to_string(i);
        const std::string nname = "N" + std::to_string(i);
        s.comps.push_back({"TP1", lref, 3000.0, y_left});
        s.comps.push_back({"TP1", rref, 37000.0, y_right});
        s.nets.push_back({nname, {lref + "-1", rref + "-1"}});
    }
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  19600 0 20400 0 20400 14000 19600 14000))\n";
    return read_dsn(make_dsn(s));
}

Board clipped_board() {
    BoardSpec s;
    s.w = 60000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 2000}, {"TP1", "B", 15000, 2000}, {"TP1", "C", 40000, 2000}, {"TP1", "D", 50000, 2000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 -100 10500 -100 10500 16000 9500 16000))\n";
    return read_dsn(make_dsn(s));
}
}  // namespace

TEST_CASE("profile: a net deferred from its batch is counted as rerouted alone", "[profile]") {
    // As in "a batched net that must leave its window is rerouted alone" (test_router.cpp).
    Board b = clipped_board();
    RouterOptions o = opts();
    o.wide_batch = false;
    o.max_iterations = 40;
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

namespace {
// grid_board() with a wide, high-clearance class on four nets: its tracks take the disk
// loops and, near pads, the exact checks, which a default-class net never does.
Board wide_board() {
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
    s.classes = "    (class wide N1 N6 N10 LONG (rule (width 500) (clearance 300)))\n";
    Board b = read_dsn(make_dsn(s));
    // Clear import facts: keep the legacy overlapping-net fixture for pinned legality counts.
    b.input.reset();
    return b;
}

std::string session_of(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "profile", "profile.dsn");
    return os.str();
}

long long tests_of(const LegalityCounts& g) { return g.cell + g.disk + g.exact + g.edge; }
}  // namespace

TEST_CASE("Occupancy tables follow the frozen map through a solo retry", "[profile][table_bounds]") {
    Board b = clipped_board();
    b.nets[0].width = 450;
    auto o = opts();
    o.wide_batch = false;
    o.threads = 2;
    SECTION("ordinary batches") { o.first_pass_at_once = false; }
    SECTION("free pass") { o.first_pass_at_once = true; }
    const auto base = route_board(b, o);
    o.wave_occupancy_bound = true;
    const auto result = route_board(b, o);
    const auto* first = find_phase(result, "negotiate 1");
    REQUIRE(first);
    REQUIRE(first->solo_reroutes == 1);
    CHECK(first->bounds.wave_tables == 2);
    CHECK(session_of(b, result) == session_of(b, base));
    CHECK(result.expansions == base.expansions);
    CHECK(verify_routes(b, result, o).empty());
    for (int i : {0, 1}) CHECK(krtest::copper_connected(b, result, i));
}

TEST_CASE("wave census: pool dispatches and serial retries agree at 1, 4 and 16 threads", "[wave_census][profile]") {
    Board board = grid_board();
    RouterOptions o = opts();
    o.threads = 1;
    SECTION("wide first wave and four waves on the second pass") {
        board = crossing_board();
        o.wide_batch = true;
        o.max_iterations = 2;
        o.grid_um = 40;
    }
    SECTION("one net per dispatch") {
        o.wide_batch = false;
        o.batch_size = 1;
    }
    SECTION("a clipped net retries outside its wave") {
        board = clipped_board();
        o.wide_batch = false;
        SECTION("ordinary batches") { o.first_pass_at_once = false; }
        SECTION("free pass") { o.first_pass_at_once = true; }
    }
    const auto off = route_board(board, o);
    for (const auto& p : off.phases) CHECK(p.waves.empty());
    o.profile_nets = true;
    o.profile_searches = 10000;  // independent per-net oracle on these small boards
    const auto one = route_board(board, o);
    REQUIRE(one.top_searches.size() < static_cast<std::size_t>(o.profile_searches));
    CHECK(session_of(board, one) == session_of(board, off));
    CHECK(one.expansions == off.expansions);
    CHECK(one.searches == off.searches);
    const auto* first = find_phase(one, "negotiate 1");
    REQUIRE(first);
    REQUIRE_FALSE(first->waves.empty());
    if (o.wide_batch || o.first_pass_at_once) CHECK(first->waves.size() == 1);
    if (o.wide_batch) {
        REQUIRE(first->waves.front().size() == 18);
        CHECK(first->coarse_expansions > 0);
        const auto* second = find_phase(one, "negotiate 2");
        REQUIRE(second);
        CHECK(second->waves.size() == 4);
    }
    if (o.batch_size == 1) CHECK(first->waves.size() == static_cast<std::size_t>(one.nets_to_route));
    if (board.nets.size() == 2) {
        REQUIRE(first->waves.front().size() == 2);
        CHECK(first->solo_reroutes == 1);
        for (const auto& task : first->waves.front()) {
            const bool retry = task.net == 0;
            CHECK((task.solo_searches > 0) == retry);
            CHECK((task.solo_expansions > 0) == retry);
        }
    }
    for (const auto& p : one.phases) {
        if (p.name.rfind("negotiate ", 0) != 0) {
            CHECK(p.waves.empty());
            continue;
        }
        INFO(p.name);
        int nets = 0;
        long long searches = 0, expansions = 0;
        std::vector<bool> seen(board.nets.size());
        for (const auto& wave : p.waves) {
            REQUIRE_FALSE(wave.empty());
            for (const auto& task : wave) {
                const auto net = static_cast<std::size_t>(task.net);
                REQUIRE(net < board.nets.size());
                CHECK_FALSE(seen[net]);
                seen[net] = true;
                ++nets;
                searches += task.searches + task.solo_searches;
                expansions += task.expansions + task.solo_expansions;
                long long count = 0, fine = 0;
                for (const auto& search : one.top_searches)
                    if (search.phase == p.name && search.net == board.nets[net].name) {
                        ++count;
                        fine += search.expansions;
                    }
                if (p.coarse_expansions == 0) {
                    CHECK(task.searches + task.solo_searches == count);
                    CHECK(task.expansions + task.solo_expansions == fine);
                }
            }
        }
        CHECK(nets == p.batched_nets);
        CHECK(searches == p.searches);
        CHECK(expansions == p.expansions);
    }
    for (int threads : {4, 16}) {
        CAPTURE(threads);
        o.threads = threads;
        const auto many = route_board(board, o);
        if (o.wide_batch) CHECK(many.workers == threads);
        CHECK(session_of(board, many) == session_of(board, off));
        check_same_counts(one, many);
        for (std::size_t i = 0; i < one.phases.size(); ++i) {
            const auto& a = one.phases[i].waves;
            const auto& b = many.phases[i].waves;
            REQUIRE(a.size() == b.size());
            for (std::size_t w = 0; w < a.size(); ++w) {
                REQUIRE(a[w].size() == b[w].size());
                for (std::size_t k = 0; k < a[w].size(); ++k) {
                    const auto& x = a[w][k];
                    const auto& y = b[w][k];
                    CHECK(x.net == y.net);
                    CHECK(x.searches == y.searches);
                    CHECK(x.expansions == y.expansions);
                    CHECK(x.solo_searches == y.solo_searches);
                    CHECK(x.solo_expansions == y.solo_expansions);
                }
            }
        }
    }
}

TEST_CASE("profile: --count-cost-first counts tests a cost test would skip, and routes the same", "[profile][legality]") {
    for (const bool wide : {false, true}) {
        CAPTURE(wide);
        Board b = wide ? wide_board() : grid_board();
        RouterOptions o = opts();
        RouteResult off = route_board(b, o);
        // Off by default: nothing is counted.
        CHECK(tests_of(off.work.legality) == 0);
        CHECK(off.work.legality.skippable_relaxed == 0);

        o.count_cost_first = true;
        RouteResult on = route_board(b, o);
        const LegalityCounts& g = on.work.legality;
        // Counting audits all legality checks (without skipping); normal routing skips every
        // skippable track legality check while keeping the session and expansions identical.
        CHECK(session_of(b, on) == session_of(b, off));
        CHECK(on.expansions == off.expansions);
        CHECK(off.work.exact_edge_checks == on.work.exact_edge_checks - g.exact_skippable);
        CHECK(off.work.edge_cache_lookups == on.work.edge_cache_lookups - g.edge_skippable);
        // Every kind is a subset of what ran, and some neighbours really are skippable.
        CHECK(g.cell_skippable <= g.cell);
        CHECK(g.disk_skippable <= g.disk);
        CHECK(g.exact_skippable <= g.exact);
        CHECK(g.edge_skippable <= g.edge);
        CHECK(g.cell > 0);
        CHECK(g.cell_skippable > 0);
        CHECK(g.exact > 0);  // pad terminals are always checked exactly
        // Each cached edge lookup of the loop is one counted edge test.
        CHECK(g.edge == on.work.edge_cache_lookups);
        // Each kind's skippable count moves: one that was never incremented stays at zero.
        CHECK(g.exact_skippable > 0);
        CHECK(g.edge_skippable > 0);
        if (wide) {
            CHECK(g.disk > 0);
            CHECK(g.disk_skippable > 0);
        } else {
            CHECK(g.disk == 0);  // default-class nets never take the disk loops
        }
        // The rule is exact: no neighbour the cost test would reject was then accepted.
        CHECK(g.skippable_relaxed == 0);
    }
}

// Pinned counts for two small boards. They are recorded from a run, not derived by hand: what
// they catch is a counting site that moves, is dropped or counts twice, which the inequalities
// above would let through. A change that alters routes or the search's order moves them, and
// then they are recorded again; a change that should not alter either must leave them alone.
TEST_CASE("profile: the legality counts of two small boards are pinned", "[profile][legality]") {
    struct Pin { bool wide; LegalityCounts want; };
    auto counts = [](long long c, long long cs, long long d, long long ds, long long x, long long xs, long long e, long long es) {
        LegalityCounts g;
        g.cell = c, g.cell_skippable = cs, g.disk = d, g.disk_skippable = ds;
        g.exact = x, g.exact_skippable = xs, g.edge = e, g.edge_skippable = es;
        return g;
    };
    // The wide board's exact count fell from 96697 at plan item 10: a move whose padded disks
    // are entirely free at both ends no longer asks for the exact check. Its skippable count
    // did not move: a neighbour tested only to be counted takes the exact check as before.
    // Its disk and exact counts about halved at plan item 40, when the margin map lost its 2m
    // padding: the wide board's routes and search order changed with it.
    for (const Pin& pin : {Pin{false, counts(56860, 37448, 0, 0, 6900, 6120, 20036, 14526)}, Pin{true, counts(7847, 5586, 14506, 10664, 50605, 34160, 7301, 5362)}}) {
        CAPTURE(pin.wide);
        Board b = pin.wide ? wide_board() : grid_board();
        RouterOptions o = opts();
        o.count_cost_first = true;
        o.threads = 1;
        const LegalityCounts g = route_board(b, o).work.legality;
        CHECK(g.cell == pin.want.cell);
        CHECK(g.cell_skippable == pin.want.cell_skippable);
        CHECK(g.disk == pin.want.disk);
        CHECK(g.disk_skippable == pin.want.disk_skippable);
        CHECK(g.exact == pin.want.exact);
        CHECK(g.exact_skippable == pin.want.exact_skippable);
        CHECK(g.edge == pin.want.edge);
        CHECK(g.edge_skippable == pin.want.edge_skippable);
        CHECK(g.skippable_relaxed == 0);
    }
}

TEST_CASE("profile: the legality counts are the same for 1 and N threads", "[profile][legality]") {
    Board b = wide_board();
    RouterOptions o = opts();
    o.count_cost_first = true;
    o.threads = 1;
    RouteResult one = route_board(b, o);
    o.threads = 4;
    RouteResult four = route_board(b, o);
    const LegalityCounts &x = one.work.legality, &y = four.work.legality;
    CHECK(x.cell == y.cell);
    CHECK(x.cell_skippable == y.cell_skippable);
    CHECK(x.disk == y.disk);
    CHECK(x.disk_skippable == y.disk_skippable);
    CHECK(x.exact == y.exact);
    CHECK(x.exact_skippable == y.exact_skippable);
    CHECK(x.edge == y.edge);
    CHECK(x.edge_skippable == y.edge_skippable);
    CHECK(x.skippable_relaxed == 0);
    CHECK(y.skippable_relaxed == 0);
    CHECK(session_of(b, one) == session_of(b, four));
}

TEST_CASE("profile: LegalityCounts adds field by field", "[profile][legality]") {
    LegalityCounts a, b;
    a.cell = 1, a.cell_skippable = 2, a.disk = 3, a.disk_skippable = 4;
    a.exact = 5, a.exact_skippable = 6, a.edge = 7, a.edge_skippable = 8, a.skippable_relaxed = 9;
    b = a;
    b += a;
    CHECK(b.cell == 2);
    CHECK(b.cell_skippable == 4);
    CHECK(b.disk == 6);
    CHECK(b.disk_skippable == 8);
    CHECK(b.exact == 10);
    CHECK(b.exact_skippable == 12);
    CHECK(b.edge == 14);
    CHECK(b.edge_skippable == 16);
    CHECK(b.skippable_relaxed == 18);
}

TEST_CASE("profile: TargetFailureCounts adds field by field", "[profile][target_failures]") {
    TargetFailureCounts a, b;
    a.failed_searches = 1, a.failed_expansions = 2;
    a.under_1k = 3, a.under_1k_expansions = 4;
    a.under_10k = 5, a.under_10k_expansions = 6;
    a.under_100k = 7, a.under_100k_expansions = 8;
    a.over_100k = 9, a.over_100k_expansions = 10;
    b = a;
    b += a;
    CHECK(b.failed_searches == 2);
    CHECK(b.failed_expansions == 4);
    CHECK(b.under_1k == 6);
    CHECK(b.under_1k_expansions == 8);
    CHECK(b.under_10k == 10);
    CHECK(b.under_10k_expansions == 12);
    CHECK(b.under_100k == 14);
    CHECK(b.under_100k_expansions == 16);
    CHECK(b.over_100k == 18);
    CHECK(b.over_100k_expansions == 20);
    CHECK(b == b);
    CHECK_FALSE(a == b);
}

TEST_CASE("profile: --count-target-failures counts boxed-in failures without changing routes", "[profile][target_failures]") {
    // Two independent nets separated by full-height walls on both layers (one default class, one
    // wide class with vias), plus a third routable net. The target pads sit inside small sealed
    // rooms, so the reverse flood from the target terminates well within 1,000 cells.
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.comps = {
        {"TP1", "A1", 3000, 3500},  {"TP1", "B1", 19500, 3500},
        {"TP1", "A2", 3000, 8000},  {"TP1", "B2", 19500, 8000},
        {"TP1", "A3", 3000, 12500}, {"TP1", "B3", 9000, 12500},
    };
    s.nets = {{"N1", {"A1-1", "B1-1"}}, {"N2", {"A2-1", "B2-1"}}, {"N3", {"A3-1", "B3-1"}}};
    s.classes = "    (class wide N2 (rule (width 500) (clearance 300)))\n";
    // Sealed keepout rings on both layers, each by name (on "signal" they would be cut-outs of
    // the board, and A1, which touches its ring, off the board: plan item 36), around the target pads A1 (tight box: <= 1,000 reachable
    // cells) and A2 (larger room: > 1,000 and <= 10,000 reachable cells). On a 2-pad net, forward
    // search runs from B -> A, so A is the target in marked_goals.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  1700 2200 4300 2200 4300 2700 1700 2700))\n"
        "    (keepout \"\" (polygon B.Cu 0  1700 2200 4300 2200 4300 2700 1700 2700))\n"
        "    (keepout \"\" (polygon F.Cu 0  1700 4300 4300 4300 4300 4800 1700 4800))\n"
        "    (keepout \"\" (polygon B.Cu 0  1700 4300 4300 4300 4300 4800 1700 4800))\n"
        "    (keepout \"\" (polygon F.Cu 0  1700 2200 2200 2200 2200 4800 1700 4800))\n"
        "    (keepout \"\" (polygon B.Cu 0  1700 2200 2200 2200 2200 4800 1700 4800))\n"
        "    (keepout \"\" (polygon F.Cu 0  3800 2200 4300 2200 4300 4800 3800 4800))\n"
        "    (keepout \"\" (polygon B.Cu 0  3800 2200 4300 2200 4300 4800 3800 4800))\n"
        "    (keepout \"\" (polygon F.Cu 0  1200 5800 11000 5800 11000 6300 1200 6300))\n"
        "    (keepout \"\" (polygon B.Cu 0  1200 5800 11000 5800 11000 6300 1200 6300))\n"
        "    (keepout \"\" (polygon F.Cu 0  1200 9700 11000 9700 11000 10200 1200 10200))\n"
        "    (keepout \"\" (polygon B.Cu 0  1200 9700 11000 9700 11000 10200 1200 10200))\n"
        "    (keepout \"\" (polygon F.Cu 0  1200 5800 1700 5800 1700 10200 1200 10200))\n"
        "    (keepout \"\" (polygon B.Cu 0  1200 5800 1700 5800 1700 10200 1200 10200))\n"
        "    (keepout \"\" (polygon F.Cu 0  10500 5800 11000 5800 11000 10200 10500 10200))\n"
        "    (keepout \"\" (polygon B.Cu 0  10500 5800 11000 5800 11000 10200 10500 10200))\n";
    Board b = read_dsn(make_dsn(s));

    RouterOptions o = opts();
    o.threads = 1;
    RouteResult off = route_board(b, o);
    CHECK(off.work.target_failures == TargetFailureCounts{});

    o.count_target_failures = true;
    RouteResult on1 = route_board(b, o);
    CHECK(session_of(b, on1) == session_of(b, off));
    CHECK(on1.expansions == off.expansions);
    CHECK(on1.work.exact_edge_checks == off.work.exact_edge_checks);
    CHECK(on1.work.edge_cache_lookups == off.work.edge_cache_lookups);
    CHECK(on1.work.via_checks == off.work.via_checks);

    const TargetFailureCounts& tf = on1.work.target_failures;
    CHECK(tf.failed_searches > 0);
    CHECK(tf.failed_expansions > 0);
    CHECK(tf.under_1k > 0);
    CHECK(tf.under_10k > tf.under_1k);  // A1 lands in <=1k; A2's larger room lands in (1k, 10k]
    CHECK(tf.under_10k <= tf.under_100k);
    CHECK(tf.under_100k + tf.over_100k == tf.failed_searches);
    CHECK(tf.under_1k_expansions <= tf.under_10k_expansions);
    CHECK(tf.under_10k_expansions <= tf.under_100k_expansions);
    CHECK(tf.under_100k_expansions + tf.over_100k_expansions == tf.failed_expansions);
    CHECK(tf.failed_expansions <= on1.expansions);

    // Equal at 1 and 4 threads, with identical sessions.
    o.threads = 4;
    RouteResult on4 = route_board(b, o);
    CHECK(on4.work.target_failures == on1.work.target_failures);
    CHECK(session_of(b, on4) == session_of(b, on1));

    // Cap branch (>100k reachable cells from the target): a fine grid split by a single full-height
    // wall so the target half alone exceeds 100,000 cells.
    BoardSpec big;
    big.w = 24000;
    big.h = 16000;
    big.layers = 2;
    big.comps = {{"TP1", "A", 4000, 8000}, {"TP1", "B", 22000, 8000}};
    big.nets = {{"SPLIT", {"A-1", "B-1"}}};
    big.extra_structure = "    (keepout \"\" (polygon signal 0  19000 -100 19800 -100 19800 16100 19000 16100))\n";
    Board b_big = read_dsn(make_dsn(big));
    RouterOptions ob = opts();
    ob.grid_um = 50;  // 19000/50 * 16000/50 * 2 layers ~= 240k cells in A's half
    ob.threads = 1;
    ob.count_target_failures = true;
    RouteResult r_big = route_board(b_big, ob);
    CHECK(r_big.work.target_failures.over_100k > 0);
    CHECK(r_big.work.target_failures.over_100k_expansions > 0);
    CHECK(r_big.work.target_failures.under_100k + r_big.work.target_failures.over_100k ==
          r_big.work.target_failures.failed_searches);
}

TEST_CASE("profile: --pin-order routes cleanly and deterministically for prim, farthest and dsn", "[profile][pin_order]") {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.comps = {
        {"TP1", "P1", 2000, 3000},  {"TP1", "P2", 20000, 13000}, {"TP1", "P3", 12000, 3000},
        {"TP1", "P4", 20000, 3000}, {"TP1", "P5", 2000, 13000},
        {"TP1", "Q1", 4000, 10000}, {"TP1", "Q2", 18000, 6000},
    };
    // Non-monotonic pad list around a central keepout so prim, farthest and dsn produce distinct trees.
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 6500 14500 6500 14500 9500 9500 9500))\n";
    s.nets = {{"BUS", {"P1-1", "P2-1", "P3-1", "P4-1", "P5-1"}}, {"CROSS", {"Q1-1", "Q2-1"}}};
    Board b = read_dsn(make_dsn(s));

    std::vector<std::string> sessions;
    for (const PinOrder ord : {PinOrder::Prim, PinOrder::Farthest, PinOrder::Dsn}) {
        CAPTURE(static_cast<int>(ord));
        RouterOptions o = opts();
        o.pin_order = ord;
        o.threads = 1;
        RouteResult r1 = route_board(b, o);
        CHECK(r1.nets_complete == r1.nets_to_route);
        CHECK(verify_routes(b, r1, o).empty());
        for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) CHECK(krtest::copper_connected(b, r1, ni));

        o.threads = 4;
        RouteResult r4 = route_board(b, o);
        const std::string s1 = session_of(b, r1);
        CHECK(session_of(b, r4) == s1);
        CHECK(r4.expansions == r1.expansions);
        sessions.push_back(s1);
    }
    REQUIRE(sessions.size() == 3);
    CHECK(sessions[0] != sessions[1]);  // prim != farthest
    CHECK(sessions[0] != sessions[2]);  // prim != dsn
    CHECK(sessions[1] != sessions[2]);  // farthest != dsn
}

TEST_CASE("profile: --count-target-failures respects same-path via spacing (review)", "[profile][target_failures]") {
    // Target pad A (SMD on F.Cu) sits inside a tight F.Cu keepout box; B.Cu is open only inside a
    // slightly larger surrounding ring. Escaping to open F.Cu needs two vias closer than
    // p.via_spacing (hole_to_hole_um = 6000 -> via_spacing = 6300 um). Without same-path via
    // spacing in the reverse flood, the flood escapes onto the open 30 mm x 20 mm F.Cu plane
    // (> 10,000 cells); with it, every failed search stays inside the small island (<= 1,000 cells).
    BoardSpec s;
    s.w = 30000;
    s.h = 20000;
    s.comps = {{"SMD1", "A", 4000, 6000}, {"SMD1", "B", 24000, 6000}};
    s.nets = {{"N1", {"A-1", "B-1"}}};
    s.extra_structure =
        // F.Cu keepout ring around A (inner open box: 3200..4800 x 5200..6800).
        "    (keepout \"\" (polygon F.Cu 0  2900 4900 5100 4900 5100 5200 2900 5200))\n"
        "    (keepout \"\" (polygon F.Cu 0  2900 6800 5100 6800 5100 7100 2900 7100))\n"
        "    (keepout \"\" (polygon F.Cu 0  2900 4900 3200 4900 3200 7100 2900 7100))\n"
        "    (keepout \"\" (polygon F.Cu 0  4800 4900 5100 4900 5100 7100 4800 7100))\n"
        // B.Cu keepout slabs sealing everything outside 1800..6400 x 3800..8200.
        "    (keepout \"\" (polygon B.Cu 0  0 0 1800 0 1800 20000 0 20000))\n"
        "    (keepout \"\" (polygon B.Cu 0  6400 0 30000 0 30000 20000 6400 20000))\n"
        "    (keepout \"\" (polygon B.Cu 0  0 0 30000 0 30000 3800 0 3800))\n"
        "    (keepout \"\" (polygon B.Cu 0  0 8200 30000 8200 30000 20000 0 20000))\n";
    Board b = read_dsn(make_dsn(s));

    RouterOptions o = opts();
    o.grid_um = 200;
    o.hole_to_hole_um = 6000;
    o.threads = 1;
    o.count_target_failures = true;
    RouteResult r = route_board(b, o);
    CHECK(r.connections_routed == 0);
    const TargetFailureCounts& tf = r.work.target_failures;
    CHECK(tf.failed_searches > 0);
    CHECK(tf.under_1k == tf.failed_searches);
    CHECK(tf.over_100k == 0);
}

TEST_CASE("profile: bound the corridor dependency cache before multiplication", "[profile][corridors]") {
    using detail::corridor_cache_bytes;
    CHECK(corridor_cache_bytes(0, 0) == 0);
    CHECK(corridor_cache_bytes(1, 1) == 0);
    CHECK(corridor_cache_bytes(2, 0) == 0);
    CHECK(corridor_cache_bytes(2, 1) == 1);
    CHECK(corridor_cache_bytes(4, 1) == 1);  // Six pairs fit in one byte.
    CHECK(corridor_cache_bytes(5, 1) == 0);
    CHECK(corridor_cache_bytes(5, 2) == 2);
    CHECK(corridor_cache_bytes(4096, detail::kCorridorCacheBytes) == 1048320);
    CHECK(corridor_cache_bytes(4097, detail::kCorridorCacheBytes) == 0);
    CHECK(corridor_cache_bytes(4097, std::numeric_limits<std::size_t>::max()) == 0);
    CHECK(corridor_cache_bytes(std::numeric_limits<std::size_t>::max(), detail::kCorridorCacheBytes) == 0);
}

TEST_CASE("profile: both corridor schedules keep all dependencies with a small cache", "[profile][corridors]") {
    // Each search uses one cell. Equal cell numbers or equal pass orders give an edge.
    // These are the exact counts from the successor lists at 45cd6f56.
    struct Search {
        int order, cell, work;
    };
    auto check = [](const std::vector<Search>& input, long long dag, long long dag_work,
                    long long batch, long long batch_work) {
        std::vector<detail::CorridorSearchRec> recs;
        for (auto [order, cell, work] : input) {
            auto& r = recs.emplace_back();
            r.pass_order = order;
            r.seq = static_cast<int>(recs.size());
            r.expansions = work;
            r.domain_fp = detail::make_box_footprint(16, 1, cell, 0, cell, 0, {0});
        }
        const auto pass = detail::analyse_corridor_pass(16, 1, recs);
        const auto& d = pass.confined_domain;
        CHECK(d.fixed_order_dag_span_8 == dag);
        CHECK(d.fixed_order_dag_concurrent_expansions == dag_work);
        CHECK(d.fixed_order_batch_span_8 == batch);
        CHECK(d.fixed_order_batch_concurrent_expansions == batch_work);
        for (std::size_t bytes : {0, 1, 2}) {
            CAPTURE(bytes);
            const auto limited = detail::analyse_corridor_domain(
                16, 1, recs, pass.expansions, pass.max_search_expansions, pass.max_net_expansions,
                [](const auto& r) -> const auto& { return r.domain_fp; },
                [](const auto& r) { return r.domain_confined; }, bytes);
            CHECK(limited == d);
        }
        std::reverse(recs.begin(), recs.end());
        CHECK(detail::analyse_corridor_pass(16, 1, recs) == pass);
    };

    SECTION("nine disjoint searches with equal finish times") {
        check({{0, 0, 2}, {1, 1, 2}, {2, 2, 2}, {3, 3, 2}, {4, 4, 2},
               {5, 5, 2}, {6, 6, 2}, {7, 7, 2}, {8, 8, 2}}, 4, 16, 4, 16);
    }
    SECTION("all overlap across a byte boundary") {
        check({{0, 1, 1}, {1, 1, 2}, {2, 1, 3}, {3, 1, 4}, {4, 1, 5}}, 15, 0, 15, 0);
    }
    SECTION("one net with disjoint cells and a zero-work search") {
        check({{0, 0, 2}, {0, 1, 3}, {0, 2, 0}, {0, 3, 1}, {0, 4, 4}}, 10, 0, 10, 0);
    }
    SECTION("two predecessors finish together while another search continues") {
        check({{0, 0, 2}, {1, 1, 5}, {2, 2, 2}, {2, 0, 3}, {3, 0, 1}}, 6, 12, 9, 6);
    }
}

TEST_CASE("profile: zero-work searches do not displace cached corridor pairs", "[profile][corridors]") {
    std::vector<detail::CorridorSearchRec> recs;
    for (int i = 0; i < 7; ++i) {
        auto& r = recs.emplace_back();
        r.pass_order = i;
        r.expansions = (i == 1 || i == 5) ? 0 : 1;
        r.domain_fp = detail::make_full_footprint(1, 1);
    }

    // The schedules give the same result in both modes. Count footprint reads to
    // detect when they check the pairs again instead of using the saved bits.
    auto reads = [&](std::size_t budget) {
        std::size_t count = 0;
        const auto d = detail::analyse_corridor_domain(
            1, 1, recs, 5, 1, 1,
            [&](const auto& r) -> const auto& {
                ++count;
                return r.domain_fp;
            },
            [](const auto& r) { return r.domain_confined; }, budget);
        CHECK(d.fixed_order_dag_span_8 == 5);
        CHECK(d.fixed_order_batch_span_8 == 5);
        return count;
    };

    // Five positive searches need ten bits. All seven would need 21 bits.
    const auto uncached = reads(0);
    const auto too_small = reads(1);
    const auto cached = reads(2);
    const auto spare = reads(3);
    CHECK(cached < uncached);
    CHECK(too_small == uncached);
    CHECK(spare == cached);
}

TEST_CASE("profile: empty and large corridor pass counts", "[profile][corridors]") {
    std::vector<detail::CorridorSearchRec> recs;
    const auto empty = detail::analyse_corridor_pass(1, 1, recs);
    CHECK(empty.active);
    CHECK(empty.searches == 0);
    CHECK(empty.confined_domain == CorridorDomainProfile{});

    recs.resize(1);
    recs[0].expansions = std::numeric_limits<long long>::max();
    recs[0].domain_fp = detail::make_full_footprint(1, 1);
    const auto pass = detail::analyse_corridor_pass(1, 1, recs);
    CHECK(pass.confined_domain.oracle_search_span_8 == recs[0].expansions);
    recs.emplace_back().expansions = 1;
    CHECK_THROWS_AS(detail::analyse_corridor_pass(1, 1, recs), std::overflow_error);
}

TEST_CASE("profile: clearance disk fits each axis before integer conversion", "[profile][corridors]") {
    CHECK(detail::disk_half_widths(2147483, 10, 4, 2) == std::vector<int>{3, 3});
    CHECK(detail::disk_half_widths(2147483, 0.0001, 1, 3) == std::vector<int>{0, 0, 0});
}

TEST_CASE("profile: corridor_profile separates diagonal tubes with overlapping boxes and obeys span bounds",
          "[profile][corridors]") {
    const int nx = 100, ny = 100;
    const auto hw = detail::disk_half_widths(250.0, 100.0, nx, ny);  // 2-cell Euclidean disk
    REQUIRE(hw == std::vector<int>{2, 2, 1});

    // Eight parallel diagonal tubes y = x + 12*(k - 4) whose bounding boxes all overlap heavily,
    // yet whose 2-cell dilated corridors are pairwise disjoint on the 2D grid.
    std::vector<detail::CorridorSearchRec> recs;
    for (int k = 0; k < 8; ++k) {
        std::vector<detail::RowSpan> raw;
        const int shift = (k - 4) * 12;
        for (int t = 20; t <= 60; ++t) {
            const int x = t + shift;
            const int y = t;
            if (x >= 5 && x < nx - 5) raw.push_back({y, x, x});
        }
        detail::CorridorSearchRec r;
        r.pass_order = k;
        r.net = k;
        r.expansions = 100;
        r.kind = 0;
        r.strict_confined = r.domain_confined = r.expanded_confined = r.path_confined = true;
        r.strict_fp = detail::make_padded_footprint(nx, ny, raw, hw);
        r.domain_fp = r.strict_fp;
        r.expanded_fp = r.strict_fp;
        r.path_fp = r.strict_fp;
        recs.push_back(std::move(r));
    }
    // Check that two adjacent diagonal corridors have overlapping bounding boxes yet disjoint footprints.
    CHECK(recs[3].strict_fp.bx1 >= recs[4].strict_fp.bx0);
    CHECK(recs[3].strict_fp.by1 >= recs[4].strict_fp.by0);
    CHECK_FALSE(detail::footprints_overlap(recs[3].strict_fp, recs[4].strict_fp, (nx + 7) >> 3));

    CorridorPassProfile p = detail::analyse_corridor_pass(nx, ny, recs);
    CHECK(p.active);
    CHECK(p.searches == 8);
    CHECK(p.expansions == 800);
    CHECK(p.corridor_searches == 8);
    CHECK(p.corridor_expansions == 800);
    // All 8 disjoint diagonal searches run side by side on 8 workers: span = 100 (8.0x), all 800 concurrent.
    const CorridorDomainProfile& d = p.strict_corridor;
    CHECK(d.confined_searches == 8);
    CHECK(d.confined_expansions == 800);
    CHECK(d.max_cell_expansions == 100);
    CHECK(d.oracle_search_span_8 == 100);
    CHECK(d.oracle_net_span_8 == 100);
    CHECK(d.unordered_span_8 == 100);
    CHECK(d.unordered_concurrent_expansions == 800);
    CHECK(d.net_ordered_span_8 == 100);
    CHECK(d.net_ordered_concurrent_expansions == 800);
    CHECK(d.fixed_order_dag_span_8 == 100);
    CHECK(d.fixed_order_dag_concurrent_expansions == 800);
    CHECK(d.fixed_order_batch_span_8 == 100);
    CHECK(d.fixed_order_batch_concurrent_expansions == 800);

    // Add a full-board search of 300 expansions and a 0-expansion search: nothing can run concurrently with the barrier.
    detail::CorridorSearchRec full;
    full.pass_order = 8;
    full.net = 8;
    full.expansions = 300;
    full.kind = 2;
    full.strict_fp = detail::make_full_footprint(nx, ny);
    full.domain_fp = full.strict_fp;
    full.expanded_fp = full.strict_fp;
    full.path_fp = full.strict_fp;
    recs.push_back(full);
    detail::CorridorSearchRec zero;
    zero.pass_order = 9;
    zero.net = 9;
    zero.expansions = 0;
    zero.kind = 1;
    recs.push_back(zero);

    CorridorPassProfile p2 = detail::analyse_corridor_pass(nx, ny, recs);
    CHECK(p2.expansions == 1100);
    CHECK(p2.strict_corridor.max_cell_expansions == 400);
    CHECK(p2.strict_corridor.oracle_search_span_8 == 400);
    CHECK(p2.strict_corridor.unordered_span_8 == 400);
    CHECK(p2.strict_corridor.unordered_concurrent_expansions == 800);
    CHECK(p2.strict_corridor.fixed_order_dag_span_8 == 400);
    CHECK(p2.strict_corridor.fixed_order_batch_span_8 == 400);
}

TEST_CASE("profile: --profile-corridors leaves routes identical, partitions negotiation expansions, and matches across threads",
          "[profile][corridors]") {
    // Large grid (>= 250k cells/layer) with an obstacle wall and deferred batch net so explicit
    // coarse corridors, sub-board windows, full-board fallbacks and solo reroutes all occur.
    BoardSpec s;
    s.w = 40000;
    s.h = 20000;
    s.comps = {
        {"TP1", "A", 4000, 3000},   {"TP1", "B", 36000, 3000},
        {"TP1", "C", 4000, 17000},  {"TP1", "D", 9000, 17000},
        {"TP1", "E", 25000, 16000}, {"TP1", "F", 35000, 16000},
        {"TP1", "G", 6000, 9000},   {"TP1", "H", 34000, 9000},
    };
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}, {"EF", {"E-1", "F-1"}}, {"GH", {"G-1", "H-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  19500 -100 20500 -100 20500 14000 19500 14000))\n";
    Board b = read_dsn(make_dsn(s));

    RouterOptions base = opts();
    base.wide_batch = false;
    base.max_iterations = 40;
    base.grid_um = 40;  // ~1000 x 500 = 500k cells/layer -> coarse corridors active
    base.threads = 1;
    RouteResult r_off = route_board(b, base);
    CHECK(verify_routes(b, r_off, base).empty());
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) CHECK(krtest::copper_connected(b, r_off, ni));
    for (const auto& p : r_off.phases) CHECK_FALSE(p.corridors.active);

    RouterOptions o1 = base;
    o1.profile_corridors = true;
    o1.threads = 1;
    RouteResult r1 = route_board(b, o1);

    RouterOptions o2 = o1;
    o2.threads = 2;
    RouteResult r2 = route_board(b, o2);

    RouterOptions o8 = o1;
    o8.threads = 8;
    o8.first_pass_at_once = true;
    RouteResult r8 = route_board(b, o8);

    const std::string ses_off = session_of(b, r_off);
    CHECK(session_of(b, r1) == ses_off);
    CHECK(session_of(b, r2) == ses_off);
    CHECK(session_of(b, r8) == ses_off);
    CHECK(r1.expansions == r_off.expansions);
    CHECK(r2.expansions == r_off.expansions);
    CHECK(r8.expansions == r_off.expansions);

    int neg_passes = 0;
    for (std::size_t i = 0; i < r1.phases.size(); ++i) {
        const PhaseProfile& p = r1.phases[i];
        INFO(p.name);
        if (p.name.rfind("negotiate ", 0) == 0) {
            ++neg_passes;
            CHECK(p.corridors.active);
            CHECK(p.corridors.expansions == p.expansions);
            CHECK(p.corridors.corridor_expansions + p.corridors.window_expansions + p.corridors.full_board_expansions ==
                  p.expansions);
            for (const CorridorDomainProfile* d : {&p.corridors.strict_corridor, &p.corridors.confined_domain,
                                                   &p.corridors.expanded_footprint, &p.corridors.path_footprint}) {
                CHECK(d->oracle_search_span_8 <= d->oracle_net_span_8);
                CHECK(d->oracle_search_span_8 <= d->unordered_span_8);
                CHECK(d->oracle_net_span_8 <= d->net_ordered_span_8);
                CHECK(d->oracle_net_span_8 <= d->fixed_order_dag_span_8);
                CHECK(d->fixed_order_dag_span_8 <= d->fixed_order_batch_span_8);
                CHECK(d->unordered_concurrent_expansions <= p.expansions);
                CHECK(d->fixed_order_dag_concurrent_expansions <= p.expansions);
            }
            CHECK(r2.phases[i].corridors == p.corridors);
            CHECK(r8.phases[i].corridors == p.corridors);
        } else {
            CHECK_FALSE(p.corridors.active);
        }
    }
    CHECK(neg_passes == r1.iterations);
    CHECK(find_phase(r1, "negotiate 1")->corridors.corridor_searches > 0);

    // Also cover clipped solo reroutes and a failed coarse corridor search (a full-height F.Cu/B.Cu
    // keepout wall blocks AB's clipped coarse corridor in batch 1, forcing a solo reroute around the
    // top of the wall, while BLOCKED is sealed on both layers so make_corridor fails unclipped too).
    BoardSpec s2;
    s2.w = 60000;
    s2.h = 20000;
    s2.comps = {
        {"TP1", "A", 5000, 2000},   {"TP1", "B", 15000, 2000},
        {"TP1", "C", 40000, 2000},  {"TP1", "D", 50000, 2000},
        {"TP1", "P", 40000, 16000}, {"TP1", "Q", 55000, 16000},
    };
    s2.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}, {"BLOCKED", {"P-1", "Q-1"}}};
    s2.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  9500 0 10500 0 10500 16000 9500 16000))\n"
        "    (keepout \"\" (polygon B.Cu 0  9500 0 10500 0 10500 16000 9500 16000))\n"
        "    (keepout \"\" (polygon F.Cu 0  46500 12000 48500 12000 48500 20000 46500 20000))\n"
        "    (keepout \"\" (polygon B.Cu 0  46500 12000 48500 12000 48500 20000 46500 20000))\n"
        "    (keepout \"\" (polygon F.Cu 0  46500 12000 60000 12000 60000 13500 46500 13500))\n"
        "    (keepout \"\" (polygon B.Cu 0  46500 12000 60000 12000 60000 13500 46500 13500))\n";
    Board b2 = read_dsn(make_dsn(s2));

    RouterOptions so_off = opts();
    so_off.wide_batch = false;
    so_off.max_iterations = 40;
    so_off.grid_um = 40;
    so_off.threads = 2;
    RouteResult rs_off = route_board(b2, so_off);
    CHECK(verify_routes(b2, rs_off, so_off).empty());
    CHECK(krtest::copper_connected(b2, rs_off, 0));
    CHECK(krtest::copper_connected(b2, rs_off, 1));

    RouterOptions so_on = so_off;
    so_on.profile_corridors = true;
    RouteResult rs_on = route_board(b2, so_on);

    RouterOptions so_p1 = so_on;
    so_p1.first_pass_at_once = true;
    RouteResult rs_p1 = route_board(b2, so_p1);

    CHECK(session_of(b2, rs_on) == session_of(b2, rs_off));
    CHECK(session_of(b2, rs_p1) == session_of(b2, rs_off));
    const PhaseProfile* sp1 = find_phase(rs_on, "negotiate 1");
    REQUIRE(sp1);
    CHECK(sp1->solo_reroutes >= 1);
    CHECK(sp1->corridors.active);
    CHECK(sp1->corridors.expansions == sp1->expansions);
    CHECK(sp1->corridors.full_board_searches >= 1);
    CHECK(find_phase(rs_p1, "negotiate 1")->corridors == sp1->corridors);
}

TEST_CASE("profile: --profile-corridors records wide-batch passes identically across runs and thread counts",
          "[profile][corridors][wide_batch]") {
    Board b = crossing_board();
    RouterOptions base = opts();
    base.wide_batch = true;
    base.max_iterations = 20;
    base.grid_um = 40;  // 1000 x 500 = 500k cells/layer -> coarse corridors active
    base.threads = 1;
    RouteResult r_off = route_board(b, base);
    CHECK(verify_routes(b, r_off, base).empty());
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni)
        if (r_off.nets[static_cast<std::size_t>(ni)].complete()) CHECK(krtest::copper_connected(b, r_off, ni));
    for (const auto& p : r_off.phases) CHECK_FALSE(p.corridors.active);
    CHECK(r_off.iterations >= 2);

    RouterOptions o1 = base;
    o1.profile_corridors = true;
    o1.threads = 1;
    RouteResult r1a = route_board(b, o1);
    RouteResult r1b = route_board(b, o1);

    RouterOptions o4 = o1;
    o4.threads = 4;
    RouteResult r4 = route_board(b, o4);

    RouterOptions o8 = o1;
    o8.threads = 8;
    RouteResult r8 = route_board(b, o8);

    const std::string ses_off = session_of(b, r_off);
    CHECK(session_of(b, r1a) == ses_off);
    CHECK(session_of(b, r1b) == ses_off);
    CHECK(session_of(b, r4) == ses_off);
    CHECK(session_of(b, r8) == ses_off);
    CHECK(r1a.expansions == r_off.expansions);
    CHECK(r1b.expansions == r_off.expansions);
    CHECK(r4.expansions == r_off.expansions);
    CHECK(r8.expansions == r_off.expansions);

    int neg_passes = 0;
    int multi_wave_passes = 0;
    for (std::size_t i = 0; i < r1a.phases.size(); ++i) {
        const PhaseProfile& p = r1a.phases[i];
        INFO(p.name);
        if (p.name.rfind("negotiate ", 0) == 0) {
            ++neg_passes;
            if (p.batches >= 2 && p.batched_nets >= 16) ++multi_wave_passes;
            CHECK(p.corridors.active);
            CHECK(p.corridors.searches > 0);
            CHECK(p.corridors.expansions == p.expansions);
            CHECK(p.corridors.corridor_expansions + p.corridors.window_expansions + p.corridors.full_board_expansions ==
                  p.expansions);
            for (const CorridorDomainProfile* d : {&p.corridors.strict_corridor, &p.corridors.confined_domain,
                                                   &p.corridors.expanded_footprint, &p.corridors.path_footprint}) {
                CHECK(d->oracle_search_span_8 <= d->oracle_net_span_8);
                CHECK(d->oracle_search_span_8 <= d->unordered_span_8);
                CHECK(d->oracle_net_span_8 <= d->net_ordered_span_8);
                CHECK(d->oracle_net_span_8 <= d->fixed_order_dag_span_8);
                CHECK(d->fixed_order_dag_span_8 <= d->fixed_order_batch_span_8);
                CHECK(d->unordered_concurrent_expansions <= p.expansions);
                CHECK(d->fixed_order_dag_concurrent_expansions <= p.expansions);
            }
            CHECK(r1b.phases[i].corridors == p.corridors);
            CHECK(r4.phases[i].corridors == p.corridors);
            CHECK(r8.phases[i].corridors == p.corridors);
        } else {
            CHECK_FALSE(p.corridors.active);
        }
    }
    CHECK(neg_passes == r1a.iterations);
    CHECK(multi_wave_passes >= 1);
    CHECK(find_phase(r1a, "negotiate 1")->corridors.corridor_searches > 0);

    // Partial negotiation in wide-batch (route_net_from) keeps on == off and 1t == 4t exact.
    RouterOptions po_off = base;
    po_off.partial_negotiation = true;
    po_off.threads = 4;
    RouteResult rp_off = route_board(b, po_off);
    CHECK(verify_routes(b, rp_off, po_off).empty());

    RouterOptions po_1 = po_off;
    po_1.profile_corridors = true;
    po_1.threads = 1;
    RouteResult rp_1 = route_board(b, po_1);

    RouterOptions po_4 = po_1;
    po_4.threads = 4;
    RouteResult rp_4 = route_board(b, po_4);

    CHECK(session_of(b, rp_1) == session_of(b, rp_off));
    CHECK(session_of(b, rp_4) == session_of(b, rp_off));
    CHECK(rp_1.expansions == rp_off.expansions);
    CHECK(rp_4.expansions == rp_off.expansions);
    for (std::size_t i = 0; i < rp_1.phases.size(); ++i) {
        const PhaseProfile& p = rp_1.phases[i];
        if (p.name.rfind("negotiate ", 0) == 0) {
            CHECK(p.corridors.active);
            CHECK(p.corridors.expansions == p.expansions);
            CHECK(rp_4.phases[i].corridors == p.corridors);
        }
    }
}

TEST_CASE("profile: --explain-unrouted runs after pull-tight on post-smoothing copper", "[profile][explain]") {
    // 1. Single-layer crossing: during negotiation both nets bend around each other, endgame drops
    // one, and pull-tight straightens the kept net back across the cleared middle. Running
    // --explain-unrouted after pull-tight must check the post-smoothing copper, leave default
    // output byte-identical, and pass self_check with zero disagreements.
    {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 1;
        // Enclosed single-layer room with four corner pads touching the keepout walls: by the
        // Jordan curve theorem A and U must cross and no track can sneak behind any of the four
        // pads. During negotiation both bend away from the centre, endgame drops one, and
        // pull-tight straightens the survivor back across the centre.
        s.comps = {
            {"TP1", "A1", 2600, 2600},   {"TP1", "A2", 17400, 13400},
            {"TP1", "U1", 2600, 13400},  {"TP1", "U2", 17400, 2600},
            {"TP1", "S1", 21000, 2500},  {"TP1", "S2", 21000, 5500},  // untouched straight net
        };
        s.nets = {{"A", {"A1-1", "A2-1"}}, {"U", {"U1-1", "U2-1"}}, {"S", {"S1-1", "S2-1"}}};
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  0 0 1700 0 1700 16000 0 16000))\n"
            "    (keepout \"\" (polygon F.Cu 0  18300 0 19300 0 19300 16000 18300 16000))\n"
            "    (keepout \"\" (polygon F.Cu 0  0 0 19300 0 19300 1700 0 1700))\n"
            "    (keepout \"\" (polygon F.Cu 0  0 14300 19300 14300 19300 16000 0 16000))\n";
        Board b = read_dsn(make_dsn(s));

        RouterOptions base = opts();
        base.threads = 1;
        RouteResult plain = route_board(b, base);
        CHECK_FALSE(has_phase(plain, "explain"));
        CHECK(verify_routes(b, plain, base).empty());

        RouterOptions o_exp = base;
        o_exp.explain_unrouted = true;
        o_exp.self_check = true;
        RouteResult explained = route_board(b, o_exp);
        check_sums(explained);
        CHECK(verify_routes(b, explained, o_exp).empty());
        CHECK(explained.work.self_check.runs > 0);
        CHECK(explained.work.self_check.failures() == 0);
        CHECK(explained.work.self_check.forward_reverse == 0);

        // Default routing output and non-explain expansions are byte-identical.
        CHECK(session_of(b, explained) == session_of(b, plain));
        const PhaseProfile* ph_exp = find_phase(explained, "explain");
        REQUIRE(ph_exp != nullptr);
        CHECK(ph_exp->expansions > 0);
        CHECK(explained.expansions - ph_exp->expansions == plain.expansions);

        // Phase order: export -> smoothing -> explain -> verify.
        const auto ph_names = names(explained);
        auto pos = [&](const char* name) {
            return std::find(ph_names.begin(), ph_names.end(), name) - ph_names.begin();
        };
        CHECK(pos("export") < pos("smoothing"));
        CHECK(pos("smoothing") < pos("explain"));
        CHECK(pos("explain") < pos("verify"));
        CHECK(ph_names.back() == "verify");

        // Compare against cleanup=false (no pull-tight) to confirm pull-tight really moved the
        // blocking wire and that explain_unrouted hit the post-pull-tight geometry.
        RouterOptions o_nosmooth = o_exp;
        o_nosmooth.cleanup = false;
        RouteResult pre = route_board(b, o_nosmooth);
        CHECK(pre.work.self_check.failures() == 0);

        int kept = -1, dropped = -1;
        for (int ni = 0; ni < 2; ++ni) {
            if (explained.nets[ni].complete()) kept = ni;
            else dropped = ni;
        }
        REQUIRE(kept >= 0);
        REQUIRE(dropped >= 0);
        CHECK(krtest::copper_connected(b, explained, kept));
        CHECK(krtest::copper_connected(b, explained, 2));

        auto min_dist_to_net = [](const NetRoute& nr, Vec2 pt) {
            double best = 1e18;
            for (const auto& w : nr.wires)
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                    best = std::min(best, dist_shape_shape(Shape::circle(pt, 0.0),
                                                           Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2)));
            return best;
        };
        auto same_wires = [](const NetRoute& x, const NetRoute& y) {
            if (x.wires.size() != y.wires.size()) return false;
            for (std::size_t i = 0; i < x.wires.size(); ++i) {
                if (x.wires[i].pts.size() != y.wires[i].pts.size()) return false;
                for (std::size_t j = 0; j < x.wires[i].pts.size(); ++j)
                    if (x.wires[i].pts[j].x != y.wires[i].pts[j].x || x.wires[i].pts[j].y != y.wires[i].pts[j].y)
                        return false;
            }
            return true;
        };
        REQUIRE_FALSE(same_wires(explained.nets[kept], pre.nets[kept]));
        REQUIRE(explained.nets[dropped].explain.size() == 1);
        const UnroutedExplain& ex = explained.nets[dropped].explain[0];
        CHECK(ex.kind == "blocked by other nets");
        CHECK(ex.conflict_cells > 0);
        CHECK_FALSE((ex.conflict_cells == 0 && ex.reverse_cells > 0));
        REQUIRE_FALSE(ex.blockers.empty());
        CHECK(ex.blockers[0].net == b.nets[kept].name);
        // The reported conflict location sits within clearance + track radius of the post-pull-tight
        // wire (not stranded on pre-pull-tight copper that no longer exists).
        CHECK(min_dist_to_net(explained.nets[kept], ex.where) <= 500.0);
    }

    // 2. Complete board with --explain-unrouted takes the empty-todo fast path (0 explain expansions)
    // and keeps default output identical.
    {
        Board b = grid_board();
        RouterOptions base = opts();
        base.threads = 1;
        RouteResult plain = route_board(b, base);
        RouterOptions o_exp = base;
        o_exp.explain_unrouted = true;
        o_exp.self_check = true;
        RouteResult explained = route_board(b, o_exp);
        check_sums(explained);
        CHECK(verify_routes(b, explained, o_exp).empty());
        for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni)
            if (explained.nets[ni].connections > 0 && explained.nets[ni].complete())
                CHECK(krtest::copper_connected(b, explained, ni));
        CHECK(session_of(b, explained) == session_of(b, plain));
        CHECK(explained.expansions == plain.expansions);
        const PhaseProfile* ph_exp = find_phase(explained, "explain");
        REQUIRE(ph_exp != nullptr);
        CHECK(ph_exp->expansions == 0);
        CHECK(explained.work.self_check.runs > 0);
        CHECK(explained.work.self_check.failures() == 0);
    }

    // 3. Multi-layer board with vias, smoothed wires and a 3-pad partially routed net: covers via
    // preservation in post-smoothing sync, post-smoothing tree walk (including mark_own_vias), and
    // self_check map agreement after sync_smoothed_copper().
    {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        // Full-height F.Cu keepout bar at x=6500..7500 forces SMD1 net PARTIAL (P1-P2) to drop
        // vias onto B.Cu to cross it. On the right (x>=13500, y>=7000), B.Cu is sealed and F.Cu
        // forms a walled room with a single bottom doorway (x=15200..17000). VNET connects V3
        // (flush against the solid left wall) to V2 (flush against the solid right wall), dividing
        // the room horizontally so PARTIAL cannot reach P3 without crossing VNET.
        s.comps = {
            {"SMD1", "P1", 2600, 2600},   {"SMD1", "P2", 11000, 5200},  {"SMD1", "P3", 16000, 13600},
            {"SMD1", "V3", 14500, 8800},  {"SMD1", "V4", 17000, 11400}, {"SMD1", "V5", 19300, 11200},
            {"SMD1", "V2", 21600, 11500},
        };
        s.nets = {
            {"PARTIAL", {"P1-1", "P2-1", "P3-1"}},
            {"VNET", {"V3-1", "V4-1", "V5-1", "V2-1"}},
        };
        s.extra_structure =
            // Full-height F.Cu bar forcing vias on PARTIAL (P1-P2).
            "    (keepout \"\" (polygon F.Cu 0  6500 0 7500 0 7500 16000 6500 16000))\n"
            // Seal B.Cu over the right room except an isolated island (x=16000..20200, y=9800..12200)
            // bridging an F.Cu bar inside VNET's path so VNET uses vias too while B.Cu still
            // cannot bypass VNET vertically.
            "    (keepout \"\" (polygon B.Cu 0  13500 7000 24000 7000 24000 9800 13500 9800))\n"
            "    (keepout \"\" (polygon B.Cu 0  13500 12200 24000 12200 24000 16000 13500 16000))\n"
            "    (keepout \"\" (polygon B.Cu 0  13500 9800 16000 9800 16000 12200 13500 12200))\n"
            "    (keepout \"\" (polygon B.Cu 0  20200 9800 24000 9800 24000 12200 20200 12200))\n"
            // F.Cu bar across the right room between V4 and V5 forcing VNET to hop across the
            // isolated B.Cu island via 2 vias (exercising via preservation in sync_smoothed_copper).
            "    (keepout \"\" (polygon F.Cu 0  17800 7900 18200 7900 18200 14400 17800 14400))\n"
            // Right-room F.Cu walls: top, right, solid left, bottom (doorway x=15200..17000).
            "    (keepout \"\" (polygon F.Cu 0  13500 14400 24000 14400 24000 16000 13500 16000))\n"
            "    (keepout \"\" (polygon F.Cu 0  22200 7000 24000 7000 24000 16000 22200 16000))\n"
            "    (keepout \"\" (polygon F.Cu 0  13500 7000 14000 7000 14000 16000 13500 16000))\n"
            "    (keepout \"\" (polygon F.Cu 0  13500 7000 15200 7000 15200 7900 13500 7900))\n"
            "    (keepout \"\" (polygon F.Cu 0  17000 7000 24000 7000 24000 7900 17000 7900))\n";
        Board b = read_dsn(make_dsn(s));

        RouterOptions base = opts();
        base.threads = 1;
        RouteResult plain = route_board(b, base);

        RouterOptions o_exp = base;
        o_exp.explain_unrouted = true;
        o_exp.self_check = true;
        RouteResult explained = route_board(b, o_exp);
        check_sums(explained);
        CHECK(verify_routes(b, explained, o_exp).empty());
        CHECK(session_of(b, explained) == session_of(b, plain));
        CHECK(explained.work.self_check.runs > 0);
        CHECK(explained.work.self_check.failures() == 0);
        CHECK(explained.work.self_check.forward_reverse == 0);
        for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni)
            if (explained.nets[ni].connections > 0 && explained.nets[ni].complete())
                CHECK(krtest::copper_connected(b, explained, ni));
        // PARTIAL routed P1-P2 with vias and left P3 blocked by VNET (exercising the post-smoothing
        // connected-component tree walk and mark_own_vias inside explain_net).
        REQUIRE(explained.nets[0].connections == 2);
        REQUIRE(explained.nets[0].connections_routed == 1);
        CHECK_FALSE(explained.nets[0].vias.empty());
        REQUIRE(explained.nets[0].explain.size() == 1);
        CHECK(explained.nets[1].complete());
        CHECK_FALSE(explained.nets[1].vias.empty());
        const PhaseProfile* ph_exp = find_phase(explained, "explain");
        REQUIRE(ph_exp != nullptr);
        CHECK(ph_exp->expansions > 0);
        CHECK(explained.expansions - ph_exp->expansions == plain.expansions);
        bool saw_blocked = false;
        for (const auto& nr : explained.nets)
            for (const auto& ex : nr.explain) {
                CHECK_FALSE((ex.conflict_cells == 0 && ex.reverse_cells > 0));
                if (ex.kind == "blocked by other nets" && ex.conflict_cells > 0) saw_blocked = true;
            }
        CHECK(saw_blocked);
    }
}
