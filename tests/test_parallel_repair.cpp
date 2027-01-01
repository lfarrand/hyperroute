// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 64 (Step S6): parallel rip-up repair under --wide-batch.
// Verifies exact determinism across thread counts and pool shuffle, exact budget accounting,
// zero clearance/self-check/connectivity defects, and clean cancellation.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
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

RouterOptions base_opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.self_check = true;
    o.wide_batch = true;
    o.profile_searches = 10;
    return o;
}

std::string to_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "par_repair", "par_repair.dsn");
    return os.str();
}

const PhaseProfile& find_phase(const RouteResult& r, std::string_view name) {
    for (const auto& p : r.phases)
        if (p.name == name) return p;
    FAIL("missing phase: " << name);
    return r.phases.front();
}

// Crowded boards exercise successful and failed repair attempts, blocker reroutes
// and the waits between repair rounds.
Board crowded_board(int seed, bool classes = false, int layers = 0, bool planes = false) {
    std::mt19937 rng(static_cast<unsigned>(seed + 6400));
    BoardSpec s;
    s.w = 16000;
    s.h = 11000;
    s.layers = layers > 0 ? layers : (1 + seed % 2);
    const int nnets = 22 + 8 * (s.layers - 1) + static_cast<int>(rng() % 5);
    int k = 0;
    for (int n = 0; n < nnets; ++n) {
        const int np = 2 + static_cast<int>(rng() % 3);
        krtest::NetDef nd{"N" + std::to_string(n), {}};
        for (int p = 0; p < np; ++p) {
            const std::string ref = "P" + std::to_string(k++);
            const double x = 1500 + static_cast<double>(rng() % 27) * 500;
            const double y = 1500 + static_cast<double>(rng() % 17) * 500;
            s.comps.push_back({"SMD1", ref, x, y});
            nd.pins.push_back(ref + "-1");
        }
        s.nets.push_back(nd);
    }
    if (classes) {
        std::string c = "    (class wide";
        for (int n = 0; n < nnets; n += 3) c += " N" + std::to_string(n);
        s.classes = c + " (rule (width 300) (clearance 320)))\n";
    }
    if (!planes) return read_dsn(make_dsn(s));

    // Two through-hole nets must cross the barrier on different power layers.
    s.h = 18000;
    s.comps.insert(s.comps.end(), {{"TP1", "G1", 2000, 13000}, {"TP1", "G2", 14000, 13000},
                                   {"TP1", "D1", 2000, 16000}, {"TP1", "D2", 14000, 16000}});
    s.nets.push_back({"GND", {"G1-1", "G2-1"}});
    s.nets.push_back({"DATA", {"D1-1", "D2-1"}});
    s.extra_structure = "    (keepout wall (rect signal 7000 11000 9000 18000))\n"
                        "    (plane GND (polygon In1.Cu 0 1000 12000 15000 12000 15000 14000 1000 14000))\n";
    auto dsn = make_dsn(s);
    for (const auto* layer : {"In1.Cu", "In2.Cu"}) {
        const auto pos = dsn.find(std::string("(layer ") + layer);
        constexpr std::string_view type = "(type signal)";
        dsn.replace(dsn.find(type, pos), type.size(), "(type power)");
    }
    return read_dsn(dsn);
}

void check_sound(const Board& b, const RouteResult& r, RouterOptions v = {}) {
    v.edge_clearance_um = 300;
    CHECK(verify_routes(b, r, v).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(r.work.self_check.failures() == 0);
    for (std::size_t n = 0; n < r.nets.size(); ++n)
        if (r.nets[n].complete() && r.nets[n].connections > 0)
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
}

void check_identical(const Board& b, const RouteResult& want, const RouteResult& r) {
    CHECK(to_ses(b, r) == to_ses(b, want));
    CHECK(r.expansions == want.expansions);
    CHECK(r.searches == want.searches);
    CHECK(r.connections_routed == want.connections_routed);
    CHECK(r.nets_complete == want.nets_complete);
    CHECK(r.notes == want.notes);
    CHECK(r.stopped_early == want.stopped_early);
    REQUIRE(r.phases.size() == want.phases.size());
    for (std::size_t i = 0; i < r.phases.size(); ++i) {
        INFO("phase " << r.phases[i].name);
        CHECK(r.phases[i].name == want.phases[i].name);
        CHECK(r.phases[i].expansions == want.phases[i].expansions);
        CHECK(r.phases[i].connection_attempts == want.phases[i].connection_attempts);
        CHECK(r.phases[i].searches == want.phases[i].searches);
        CHECK(r.phases[i].coarse_expansions == want.phases[i].coarse_expansions);
        CHECK(r.phases[i].batches == want.phases[i].batches);
        CHECK(r.phases[i].batched_nets == want.phases[i].batched_nets);
        CHECK(r.phases[i].parallel_expansions == want.phases[i].parallel_expansions);
        CHECK(r.phases[i].repeats == want.phases[i].repeats);
        CHECK(r.phases[i].budget_units == want.phases[i].budget_units);
    }
    CHECK(r.work.stamps == want.work.stamps);
    CHECK(r.work.conflict_checks == want.work.conflict_checks);
    CHECK(r.work.exact_edge_checks == want.work.exact_edge_checks);
    CHECK(r.work.edge_cache_lookups == want.work.edge_cache_lookups);
    CHECK(r.work.via_checks == want.work.via_checks);
    CHECK(r.work.class_disk_lookups == want.work.class_disk_lookups);
    CHECK(r.work.class_occupancy_lookups == want.work.class_occupancy_lookups);
    // Per-worker occ_memo cache misses (like edge_cache_misses, class_edge_misses and
    // class_disk_misses) depend on which worker routed a net before a same-epoch re-search
    // (e.g. a deferred solo reroute on ctx_[0]) and are not thread-count invariant; lookups,
    // routes, expansions and self-check are exact.
    CHECK(r.work.class_occupancy_misses <= r.work.class_occupancy_lookups);
    CHECK(r.work.search_table_inserts == want.work.search_table_inserts);
    REQUIRE(r.top_searches.size() == want.top_searches.size());
    for (std::size_t i = 0; i < r.top_searches.size(); ++i) {
        CHECK(r.top_searches[i].net == want.top_searches[i].net);
        CHECK(r.top_searches[i].phase == want.top_searches[i].phase);
        CHECK(r.top_searches[i].expansions == want.top_searches[i].expansions);
        CHECK(r.top_searches[i].found == want.top_searches[i].found);
    }
}

RouteResult run_with_budget(const Board& b, const RouterOptions& raw, long long budget) {
    const RouterOptions o = detail::with_margin(raw);
    grid_router::GridRouter gr(b, o, raw);
    return gr.run(budget);
}

}  // namespace

TEST_CASE("Negotiation, endgame and repair keep signal tracks off power layers", "[power_guard]") {
    for (int layers : {4, 6}) {
        CAPTURE(layers);
        const auto b = crowded_board(3, true, layers, true);
        REQUIRE(b.layers[1].power);
        REQUIRE(b.layers[2].power);
        auto o = base_opts();
        o.power_layer_allowlist = {"DATA:In2.Cu"};
        o.net_layer_restrictions = {{NetLayerRestriction::Target::Net, "GND", {"In1.Cu"}},
                                    {NetLayerRestriction::Target::Net, "DATA", {"In2.Cu"}}};
        o.max_iterations = 1;
        o.parallel_endgame = true;
        o.threads = 1;
        const auto first = route_board(b, o);
        check_sound(b, first, o);
        CHECK(find_phase(first, "negotiate 1").batches > 0);
        CHECK(find_phase(first, "endgame").expansions > 0);
        CHECK(find_phase(first, "repair").expansions > 0);
        for (std::size_t i = 0; i < first.nets.size(); ++i) {
            const auto& net = first.nets[i];
            const auto& name = b.nets[i].name;
            const int plane = name == "GND" ? 1 : (name == "DATA" ? 2 : -1);
            if (plane >= 0) {
                REQUIRE(net.complete());
                REQUIRE_FALSE(net.wires.empty());
            }
            for (const auto& w : net.wires) {
                if (plane >= 0) CHECK(w.layer == plane);
                else CHECK_FALSE(b.layers.at(w.layer).power);
            }
            for (const auto& a : net.arcs) CHECK_FALSE(b.layers.at(a.layer).power);
        }
        o.threads = 4;
        const auto other = route_board(b, o);
        check_sound(b, other, o);
        check_identical(b, first, other);
    }
}

TEST_CASE("parallel repair: byte-identical sessions, work and self-check across thread counts and shuffle",
          "[router][parallel_repair]") {
    bool saw_repair_work = false;
    bool saw_repair_win = false;
    bool saw_parallel_attempts = false;
    for (int seed = 0; seed < 4; ++seed) {
        const bool classes = (seed % 2) == 1;
        const Board b = crowded_board(seed, classes);
        RouterOptions o = base_opts();
        o.threads = 1;
        const RouteResult r1 = route_board(b, o);
        check_sound(b, r1);
        const PhaseProfile& rep1 = find_phase(r1, "repair");
        if (rep1.expansions > 0) {
            saw_repair_work = true;
            CHECK(rep1.batches > 0);
            CHECK(rep1.batched_nets >= rep1.batches);
            CHECK(rep1.parallel_expansions <= rep1.expansions);
        }
        // Each net of a parallel batch makes at least one attempt, and its count must come back from the worker.
        if (rep1.parallel_expansions > 0) {
            saw_parallel_attempts = true;
            REQUIRE(rep1.connection_attempts.has_value());
            std::size_t tries = 0;
            for (const auto& [n, connections] : *rep1.connection_attempts) tries += n * connections;
            CHECK(tries >= static_cast<std::size_t>(rep1.batched_nets));
        }
        for (const auto& note : r1.notes)
            if (note.find("completed further by ripping up") != std::string::npos) saw_repair_win = true;

        for (int threads : {2, 4, 8}) {
            o.threads = threads;
            o.pool_shuffle = 0;
            const RouteResult rt = route_board(b, o);
            check_sound(b, rt);
            check_identical(b, r1, rt);
        }
        o.threads = 4;
        o.pool_shuffle = 0x51a7c0deULL + static_cast<std::uint64_t>(seed);
        const RouteResult rs = route_board(b, o);
        check_sound(b, rs);
        check_identical(b, r1, rs);
    }
    CHECK(saw_repair_work);
    CHECK(saw_repair_win);
    CHECK(saw_parallel_attempts);
}

TEST_CASE("parallel repair: exact overlay paths with bar_locked, heuristics, soft-margin and target failures",
          "[router][parallel_repair]") {
    const Board b = crowded_board(3, /*classes=*/true, /*layers=*/2);
    for (int variant = 0; variant < 3; ++variant) {
        RouterOptions o = base_opts();
        if (variant == 0) {
            o.repair_bar_locked = true;
            o.count_target_failures = true;
        } else if (variant == 1) {
            // Trigger both B=4 coarse and fine backward heuristics inside repair overlays.
            o.heuristic_trigger = 0;
            o.heuristic_stage2_trigger = 1;
        } else {
            o.convergence.soft_margin = true;
            o.repair_bar_locked = true;
        }
        o.threads = 1;
        const RouteResult r1 = route_board(b, o);
        check_sound(b, r1);
        CHECK(find_phase(r1, "repair").expansions > 0);

        o.threads = 4;
        const RouteResult r4 = route_board(b, o);
        check_sound(b, r4);
        check_identical(b, r1, r4);
    }
}

TEST_CASE("parallel repair: exact budget accounting across pre-exhausted and mid-wave budget boundaries",
          "[router][parallel_repair][budget]") {
    RouterOptions o = base_opts();
    o.profile_budget = true;
    o.threads = 1;
    Board b;
    RouteResult full;
    long long cut = -1;
    for (int seed = 0; seed < 8 && cut < 0; ++seed) {
        Board cand = crowded_board(seed, /*classes=*/(seed % 2) == 1, /*layers=*/1 + (seed % 2));
        RouteResult r = run_with_budget(cand, o, -1);
        const PhaseProfile& rp = find_phase(r, "repair");
        int seen_nonzero = 0;
        for (const auto& u : rp.budget_units) {
            if (u.state == PhaseProfile::BudgetUnit::admitted && u.spent > 10) {
                ++seen_nonzero;
                if (seen_nonzero >= 2) {
                    b = std::move(cand);
                    full = std::move(r);
                    cut = u.used_before + u.spent / 2;
                    break;
                }
            }
        }
    }
    REQUIRE(cut > 0);
    check_sound(b, full);
    const PhaseProfile& rep_full = find_phase(full, "repair");
    REQUIRE(rep_full.expansions > 0);
    REQUIRE(rep_full.budget_units.size() >= 2);

    // 1) Budget already exhausted when repair starts: every remaining eligible net is denied/unvisited.
    {
        const long long at_start = rep_full.budget_used_before;
        o.threads = 1;
        const RouteResult s1 = run_with_budget(b, o, at_start);
        o.threads = 4;
        const RouteResult s4 = run_with_budget(b, o, at_start);
        check_sound(b, s1);
        check_sound(b, s4);
        check_identical(b, s1, s4);
        const PhaseProfile& rp = find_phase(s4, "repair");
        CHECK(rp.searches == 0);
        CHECK(std::any_of(rp.budget_units.begin(), rp.budget_units.end(),
                          [](const auto& u) { return u.state == PhaseProfile::BudgetUnit::denied; }));
    }

    // 2) Mid-wave budget boundary: cut budget inside the 2nd non-zero repair unit so a
    //    parallel worker sees budget_rem from wave start while commit hits the exact boundary.
    o.threads = 1;
    const RouteResult b1 = run_with_budget(b, o, cut);
    check_sound(b, b1);
    for (int threads : {4, 8}) {
        o.threads = threads;
        const RouteResult bt = run_with_budget(b, o, cut);
        check_sound(b, bt);
        check_identical(b, b1, bt);
    }
}

TEST_CASE("parallel repair: default routing remains unchanged and deterministic",
          "[router][parallel_repair]") {
    const Board b = crowded_board(1, /*classes=*/true, /*layers=*/2);
    RouterOptions o = base_opts();
    o.wide_batch = false;
    o.threads = 1;
    const RouteResult d1 = route_board(b, o);
    check_sound(b, d1);
    CHECK(find_phase(d1, "repair").batches == 0);
    CHECK(find_phase(d1, "repair").parallel_expansions == 0);

    o.threads = 4;
    const RouteResult d4 = route_board(b, o);
    check_sound(b, d4);
    check_identical(b, d1, d4);
    o.pool_shuffle = 0x51a7c0deULL;
    const RouteResult ds = route_board(b, o);
    check_sound(b, ds);
    check_identical(b, d1, ds);
}

TEST_CASE("parallel repair: cancel stops cleanly with verified copper",
          "[router][parallel_repair]") {
    const Board b = crowded_board(2, /*classes=*/false, /*layers=*/2);
    RouterOptions o = base_opts();
    o.threads = 4;
    std::atomic<bool> stop{false};
    o.progress = [&](const Progress& p) {
        if (p.phase == "repair") stop.store(true, std::memory_order_relaxed);
    };
    o.cancel = [&] { return stop.load(std::memory_order_relaxed); };
    o.cancel_poll_ms = 0;
    const RouteResult r = route_board(b, o);
    CHECK(r.stopped_early);
    check_sound(b, r);
}
