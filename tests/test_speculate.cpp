// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 13: units of the second chance and of repair run ahead on replicas
// (src/router_speculate.cpp). The routes, the work counted and the budget must be those of a run
// that starts nothing ahead, for any width and any thread count.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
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
#include "router_internal.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.wide_batch = false;
    o.max_iterations = 40;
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
BoardSpec crowded_spec(int seed, bool classes = false) {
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
    return s;
}

Board crowded_board(int seed, bool classes = false) { return read_dsn(make_dsn(crowded_spec(seed, classes))); }

// The index in s.comps of the part holding net n's first pin.
int first_comp_of_net(const BoardSpec& s, int n) {
    const std::string pin = s.nets[static_cast<std::size_t>(n)].pins.front();
    const std::string ref = pin.substr(0, pin.rfind('-'));
    for (std::size_t i = 0; i < s.comps.size(); ++i)
        if (s.comps[i].ref == ref) return static_cast<int>(i);
    return -1;
}

// A 16-pin quad part at 0.5 mm pitch (pads 0.3 x 1.2 mm: gaps too narrow for a track), each pin
// wired to a test point of its own, with a field of other nets around it on one more layer than
// they need less: the planner gives the part's pins escapes, and nets are left over for the
// second chance and repair.
BoardSpec escaped_part_spec() {
    BoardSpec s;
    s.w = 30000;
    s.h = 30000;
    s.width = 150;
    s.clearance = 150;
    s.extra_library =
        "    (padstack Rect[T]Pad_350x1200_um (shape (rect F.Cu -175 -600 175 600)) (attach off))\n"
        "    (padstack Rect[T]Pad_1200x350_um (shape (rect F.Cu -600 -175 600 175)) (attach off))\n";
    std::ostringstream img;
    img << "    (image QUAD16";
    const double off[4] = {-750, -250, 250, 750};
    const double cx = 15000, cy = 15000, out = 6000;
    int pin = 1;
    for (int side = 0; side < 4; ++side)
        for (double o : off) {
            const bool vert = side < 2;
            const double x = vert ? o : (side == 2 ? -2500 : 2500), y = vert ? (side == 0 ? 2500 : -2500) : o;
            img << " (pin " << (vert ? "Rect[T]Pad_350x1200_um " : "Rect[T]Pad_1200x350_um ") << pin++ << " " << x << " " << y << ")";
        }
    img << ")\n";
    s.extra_library += img.str();
    s.comps.push_back({"QUAD16", "U1", cx, cy});
    pin = 1;
    for (int side = 0; side < 4; ++side)
        for (double o : off) {
            const bool vert = side < 2;
            const double x = cx + (vert ? o * 3 : (side == 2 ? -2500 - out : 2500 + out));
            const double y = cy + (vert ? (side == 0 ? 2500 + out : -2500 - out) : o * 3);
            const std::string tp = "T" + std::to_string(pin);
            s.comps.push_back({"SMD1", tp, x, y});
            s.nets.push_back({"Q" + std::to_string(pin), {"U1-" + std::to_string(pin), tp + "-1"}});
            ++pin;
        }
    // The field: long nets across the board, more than two layers hold cleanly.
    std::mt19937 rng(1377);
    int k = 0;
    for (int n = 0; n < 44; ++n) {
        krtest::NetDef nd{"F" + std::to_string(n), {}};
        for (int p = 0; p < 2 + static_cast<int>(rng() % 2); ++p) {
            const std::string ref = "P" + std::to_string(k++);
            double x = 1500 + static_cast<double>(rng() % 55) * 500, y = 1500 + static_cast<double>(rng() % 55) * 500;
            // Keep clear of the part and its test points' rows and columns.
            if (std::abs(x - cx) < 10500 && std::abs(y - cy) < 10500) x = x < cx ? 1500 + static_cast<double>(rng() % 5) * 500 : 26500 + static_cast<double>(rng() % 5) * 500;
            s.comps.push_back({"SMD1", ref, x, y});
            nd.pins.push_back(ref + "-1");
        }
        s.nets.push_back(nd);
    }
    return s;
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
        CHECK(r.phases[p].connection_attempts == want.phases[p].connection_attempts);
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

TEST_CASE("the budget profile charges each admitted unit once on the routing thread", "[router][speculate][budget]") {
    const Board b = crowded_board(0);
    RouterOptions o = opts();
    o.threads = 1;
    const RouteResult plain = route_board(b, o);
    o.profile_budget = true;
    const RouteResult serial = route_board(b, o);
    o.threads = 4;
    o.speculate = 3;
    const RouteResult parallel = route_board(b, o);
    check_sound(b, serial);
    check_same(b, plain, serial);
    check_same(b, serial, parallel);
    REQUIRE(serial.phases.size() == parallel.phases.size());
    long long used = 0;
    int phases = 0;
    for (std::size_t i = 0; i < serial.phases.size(); ++i) {
        const auto& p = serial.phases[i];
        CHECK(plain.phases[i].budget_limit == -1);
        CHECK(plain.phases[i].budget_units.empty());
        CHECK(p.budget_units == parallel.phases[i].budget_units);
        if (p.name != "second chance" && p.name != "repair" && p.name != "cleanup second chance") {
            CHECK(p.budget_limit == -1);
            continue;
        }
        ++phases;
        CHECK(p.budget_limit == 65'000'000);
        CHECK(p.budget_used_before == used);
        for (const auto& u : p.budget_units) {
            CHECK(u.state == PhaseProfile::BudgetUnit::admitted);
            CHECK(u.used_before == used);
            CHECK(u.spent >= 0);
            used += u.spent;
        }
        CHECK(p.budget_used_after == used);
        const auto charged = used - p.budget_used_before;
        CHECK(charged <= p.expansions);
        if (p.name != "second chance") CHECK(charged >= p.expansions - p.coarse_expansions);
    }
    CHECK(phases == 3);
    CHECK(used > 0);
}

TEST_CASE("a small shared budget denies net passes and stops work inside repair", "[router][speculate][budget]") {
    using Unit = PhaseProfile::BudgetUnit;
    const Board b = crowded_board(0);
    RouterOptions o = opts();
    o.threads = 1;
    o.profile_budget = true;
    auto run = [&](long long limit) {
        grid_router::GridRouter router(b, detail::with_margin(o), o);
        return router.run(limit);
    };
    auto phase = [](const RouteResult& r, const std::string& name) -> const PhaseProfile& {
        const auto it = std::find_if(r.phases.begin(), r.phases.end(), [&](const PhaseProfile& p) { return p.name == name; });
        REQUIRE(it != r.phases.end());
        return *it;
    };
    const auto stopped = run(0);
    const auto& second = phase(stopped, "second chance");
    REQUIRE_FALSE(second.budget_units.empty());
    for (const auto& u : second.budget_units) {
        CHECK(u.state == Unit::denied);
        CHECK(u.spent == 0);
    }
    const auto& repair = phase(stopped, "repair");
    CHECK(repair.searches == 0);
    REQUIRE(std::any_of(repair.budget_units.begin(), repair.budget_units.end(),
                        [](const auto& u) { return u.state == Unit::unvisited; }));
    for (const auto& u : repair.budget_units) {
        CHECK(u.state != Unit::admitted);
        CHECK(u.inner_denials == 0);
    }
    const auto& final = phase(stopped, "cleanup second chance");
    REQUIRE_FALSE(final.budget_units.empty());
    CHECK(final.searches == 0);
    for (const auto& u : final.budget_units) CHECK(u.state == Unit::denied);

    // Let a real repair start with one expansion available. Prefer expensive units,
    // which tend to have blockers to place. A unit which returns before a nested
    // budget check cannot witness an inner denial.
    const auto unrestricted = route_board(b, o);
    auto candidates = phase(unrestricted, "repair").budget_units;
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) { return a.spent > b.spent; });
    for (const auto& candidate : candidates) {
        if (candidate.spent <= 1) break;
        const auto limit = candidate.used_before + 1;
        const auto serial = run(limit);
        const auto& r = phase(serial, "repair");
        const auto witness = std::find_if(r.budget_units.begin(), r.budget_units.end(),
                                          [](const auto& u) { return u.inner_denials > 0; });
        if (witness == r.budget_units.end()) continue;
        REQUIRE(witness->net == candidate.net);
        CHECK(witness->pass == candidate.pass);
        CHECK(witness->state == Unit::admitted);
        CHECK(witness->used_before == candidate.used_before);
        CHECK(witness->used_before + witness->spent == r.budget_used_after);
        CHECK(r.budget_used_after >= limit);
        CHECK(std::find(serial.notes.begin(), serial.notes.end(), "rip-up repair stopped at its work budget") != serial.notes.end());
        o.threads = 4;
        o.speculate = 3;
        const auto parallel = run(limit);
        check_same(b, serial, parallel);
        check_sound(b, parallel);
        CHECK(parallel.work.spec_replicas > 0);
        for (const auto* name : {"second chance", "repair", "cleanup second chance"}) {
            const auto& p = phase(parallel, name);
            CHECK(p.budget_limit == limit);
            CHECK(p.budget_used_before == phase(serial, name).budget_used_before);
            CHECK(p.budget_used_after == phase(serial, name).budget_used_after);
            CHECK(p.budget_units == phase(serial, name).budget_units);
        }
        return;
    }
    FAIL("the crowded fixture did not reach an inner repair denial");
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
    CHECK_FALSE(r.work.crew_profile.has_value());
    o.profile_residual = true;
    o.large_pages = true;
    const auto profiled = route_board(b, o);
    check_same(b, want, profiled);
    REQUIRE(profiled.work.crew_profile.has_value());
    const auto& crew = *profiled.work.crew_profile;
    REQUIRE(crew.pages_tracked);
    int prepared = 0;
    for (const auto& replica : crew.replicas) {
        if (!replica.prepared) continue;
        ++prepared;
        REQUIRE_FALSE(replica.peak_by_array.empty());
        CHECK(replica.peak_page_bytes > 0);
        for (const auto& entry : replica.peak_by_array) CHECK(entry.second <= replica.peak_page_bytes);
    }
    CHECK(prepared == profiled.work.spec_replicas);
    CHECK(crew.preparing_at_final_wait >= 0);
    CHECK(crew.cancel_to_done_ns >= 0);
    if (crew.cancelled_active == 0) CHECK(crew.cancel_to_done_ns == 0);
    o.profile_residual = false;
    o.large_pages = false;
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
    // 1: no replica can be built. 2: none can be brought to the router's state. 4: a unit fails
    // as it runs on a replica (out of memory, in life). 3: only the first crew thread starts.
    for (int broken : {1, 2, 3, 4}) {
        for (int width : {2, 4}) {
            o.threads = 2;
            o.speculate = width;
            o.speculate_break = broken;
            o.profile_residual = true;
            o.large_pages = true;
            const RouteResult r = route_board(b, o);
            INFO("broken " << broken << " width " << width);
            check_same(b, want, r);
            const Spec t = spec_totals(r);
            CHECK(t.mismatches == 0);
            if (broken == 3) {
                // One thread, one replica, whatever the width asked for; its units are used.
                CHECK(r.work.spec_replicas == 1);
                CHECK(t.used > 0);
            } else {
                CHECK(t.used == 0);
            }
            REQUIRE(r.work.crew_profile.has_value());
            for (const auto& slot : r.work.crew_profile->replicas) {
                if (broken == 1) {
                    CHECK_FALSE(slot.prepared);
                    CHECK(slot.peak_page_bytes == 0);
                } else if (slot.prepared) {
                    CHECK(slot.peak_page_bytes > 0);
                }
            }
            if (broken == 1) CHECK(r.work.spec_replicas == 0);
        }
    }
}

TEST_CASE("speculation: with repair off, the escape planner, wider clearance, no clean-up, or the global route",
          "[router][speculate]") {
    for (int variant = 0; variant < 5; ++variant) {
        Board b = crowded_board(2 + variant);
        RouterOptions o = opts();
        if (variant == 0) o.repair_rounds = 0;
        if (variant == 1) o.escape_planner = false;
        if (variant == 2) o.min_clearance_um = 260;
        if (variant == 3) o.cleanup = false;
        // A replica keeps the option (it sets the coarse grid) and skips the global graph. The
        // threshold is lowered so that this small board has a coarse grid and a global graph.
        if (variant == 4) {
            o.global_route = true;
            o.global_min_cells = 100;
        }
        o.threads = 1;
        o.speculate = 1;
        const RouteResult want = route_board(b, o);
        o.threads = 2;
        o.speculate = 3;
        INFO("variant " << variant);
        const RouteResult r = route_board(b, o);
        check_same(b, want, r);
        CHECK(spec_totals(r).mismatches == 0);
        if (variant == 4) {
            CHECK(want.work.global_nodes > 0);
            CHECK(r.work.global_nodes == want.work.global_nodes);
            CHECK(r.work.spec_replicas >= 1);
            CHECK(spec_totals(r).used > 0);
        }
    }
}

TEST_CASE("speculation: with copper kept from the board, and with a part the planner gave escapes", "[router][speculate]") {
    // Copper already on the board: two nets start with a wire from their first pad, which a
    // replica must take into its nets' state and its maps as the router did.
    {
        const BoardSpec plain = crowded_spec(3);
        BoardSpec s = plain;
        std::ostringstream wiring;
        for (int n : {0, 4}) {
            // From the net's first pad to its second, along x and then y: a connection made.
            const auto& first = s.comps[static_cast<std::size_t>(first_comp_of_net(plain, n))];
            const std::string pin2 = plain.nets[static_cast<std::size_t>(n)].pins[1];
            const std::string ref2 = pin2.substr(0, pin2.rfind('-'));
            const auto second = std::find_if(s.comps.begin(), s.comps.end(), [&](const krtest::Comp& c) { return c.ref == ref2; });
            REQUIRE(second != s.comps.end());
            wiring << "    (wire (path F.Cu 250 " << first.x << " " << first.y << " " << second->x << " " << first.y << " "
                   << second->x << " " << second->y << ") (net N" << n << "))\n";
        }
        s.wiring = wiring.str();
        const Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.threads = 1;
        o.speculate = 1;
        const RouteResult want = route_board(b, o);
        CHECK(want.connections_existing >= 1);  // the copper was kept, not replaced
        o.threads = 2;
        o.speculate = 3;
        const RouteResult r = route_board(b, o);
        check_same(b, want, r);
        CHECK(r.connections_existing == want.connections_existing);
        const Spec t = spec_totals(r);
        CHECK(t.mismatches == 0);
        CHECK(t.used > 0);
    }
    // A fine-pitch part whose pins the planner gives a stub and a via, on a board crowded
    // enough that nets are left for the second chance: the replica plans the same escapes.
    {
        const Board b = read_dsn(make_dsn(escaped_part_spec()));
        RouterOptions o = opts();
        o.escape_planner = true;
        o.threads = 1;
        o.speculate = 1;
        const RouteResult want = route_board(b, o);
        bool planned = false;
        for (const auto& n : want.notes) planned = planned || n.find("fine-pitch pins given an escape via") != std::string::npos;
        CHECK(planned);
        o.threads = 2;
        o.speculate = 3;
        const RouteResult r = route_board(b, o);
        check_same(b, want, r);
        check_sound(b, r);
        const Spec t = spec_totals(r);
        CHECK(t.mismatches == 0);
        CHECK(t.used > 0);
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
