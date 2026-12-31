// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <barrier>
#include <bit>
#include <cstring>
#include <numeric>
#include <sstream>
#include <thread>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/large_board_scaling.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"
#include "reverse_bar.hpp"

namespace {
using namespace kr;
using namespace kr::detail;

void build_dense(CoarseHeuristic& dense, const CoarseGrid& g, long long cap = 0) {
    dense.init(g.layers, g.nx, g.ny, 2);
    auto decode = [&](int n, int& l, int& x, int& y) {
        l = n / g.nx / g.ny;
        x = n % g.nx;
        y = n / g.nx % g.ny;
    };
    auto price = [&](auto field) {
        return [&, field](int l, int x, int y, int, int, int, int) {
            auto c = g.costs[(l * dense.sy() + y) * dense.sx() + x].*field;
            return c ? static_cast<float>(c) : kHeurInf;
        };
    };
    long long expanded = 0;
    REQUIRE(dense.build({g.goals.begin(), g.goals.end()}, {g.sources.begin(), g.sources.end()},
                        0, 0, g.nx - 1, g.ny - 1, g.no_track_layers, true, 0, 0, decode,
                        price(&CoarseGrid::Cost::step), price(&CoarseGrid::Cost::via), expanded, nullptr, cap));
}

TEST_CASE("Item 95: all corner bands converge to the dense B=4 field", "[item95]") {
    constexpr int nx = 139, ny = 113, layers = 4;
    std::vector<CoarseGrid::Cost> costs(layers * 35 * 29);
    for (std::size_t i = 0; i < costs.size(); ++i) {
        costs[i].step = static_cast<std::uint16_t>((i * 13 % 19) < 4 ? 0 : 1 + i % 7);
        costs[i].via = i % 11 == 0 ? 13 : 0;
    }
    const std::array goals{0, nx * ny * 2 - 1, 0};
    const std::array sources{nx * ny * 3 - 9, 0};
    const CoarseGrid grid{layers, nx, ny, costs, goals, sources, 8};
    CoarseHeuristic dense;
    build_dense(dense, grid);
    const SharedCoarseHeuristicTable reference(dense, layers, nx, ny);
    REQUIRE(std::count(reference.distances().begin(), reference.distances().end(), kHeurInf) > 0);
    for (int q = 1; q <= 8; ++q) {
        CAPTURE(q);
        const auto t = build_coarse_heuristic_sharded(grid, q);
        REQUIRE(t.distances().size() == reference.distances().size());
        REQUIRE(std::memcmp(t.distances().data(), reference.distances().data(), t.distances().size_bytes()) == 0);
    }
    CoarseHeuristic capped;
    build_dense(capped, grid, 29);
    REQUIRE_FALSE(capped.exhausted());
    const SharedCoarseHeuristicTable partial(capped, layers, nx, ny);
    CoarseHeuristicView view(partial);
    std::size_t differences = 0;
    for (int l = 0; l < layers; ++l)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x)
                differences += std::bit_cast<unsigned>(view.lookup(l, x, y)) !=
                               std::bit_cast<unsigned>(capped.lookup(l, x, y));
    REQUIRE(differences == 0);
    REQUIRE_THROWS_AS(view.lookup(layers, 0, 0), std::out_of_range);
    REQUIRE_THROWS_AS(view.lookup(0, -1, 0), std::out_of_range);
    REQUIRE_THROWS_AS(view.lookup(0, 0, ny), std::out_of_range);
    REQUIRE_THROWS_AS(SharedCoarseHeuristicTable(capped, 4, 1, 1), std::invalid_argument);
    REQUIRE_THROWS_AS(build_coarse_heuristic_sharded(grid, 0), std::invalid_argument);
    REQUIRE_THROWS_AS(build_coarse_heuristic_sharded(grid, 9), std::invalid_argument);
    auto bad = grid;
    bad.layers = 0;
    REQUIRE_THROWS_AS(build_coarse_heuristic_sharded(bad, 2), std::invalid_argument);
    bad = grid;
    const std::array invalid{-1};
    bad.sources = invalid;
    REQUIRE_THROWS_AS(build_coarse_heuristic_sharded(bad, 1), std::out_of_range);
}

TEST_CASE("Item 95: sixteen readers cover every fine cell on both tiled video grid sizes", "[item95]") {
    // Measured S14 dimensions. Synthetic costs exercise partial tiles, cache
    // collisions and all four layers without requiring a board file.
    for (const auto& [nx, ny] : {std::pair{6114, 2107}, std::pair{6528, 2256}}) {
        CAPTURE(nx, ny);
        const int sx = (nx + 3) / 4, sy = (ny + 3) / 4;
        std::vector<CoarseGrid::Cost> costs(4 * sx * sy);
        for (std::size_t i = 0; i < costs.size(); ++i) {
            costs[i].via = i % 61 == 0 ? 9 : 0;
            if (i % 37 == 0) costs[i].step = 0;
        }
        const std::array goals{0, nx * ny / 2};
        const std::array sources{4 * nx * ny - 1};
        const CoarseGrid grid{4, nx, ny, costs, goals, sources};
        CoarseHeuristic dense;
        build_dense(dense, grid);
        const auto shared = build_coarse_heuristic_sharded(grid, 8);
        const auto bytes = shared.memory();
        CAPTURE(bytes.shared_bytes, bytes.per_worker_bytes, bytes.total_16_worker_bytes);
        REQUIRE(bytes.shared_bytes >= shared.distances().size_bytes());
        REQUIRE(bytes.per_worker_bytes == sizeof(CoarseHeuristicView));
        REQUIRE(bytes.total_16_worker_bytes == bytes.shared_bytes + 16 * bytes.per_worker_bytes);
        REQUIRE(bytes.per_worker_bytes < 1024 * 1024);
        REQUIRE(bytes.total_16_worker_bytes < (2ULL << 30));
        REQUIRE(10 * bytes.total_16_worker_bytes <= 16 * dense.table_bytes());

        // Dense lookup writes a generation cache. Materialise the oracle
        // separately so no worker ever touches another's mutable scratch.
        std::vector<unsigned> oracle;
        oracle.reserve(costs.size());
        for (int l = 0; l < 4; ++l)
            for (int y = 0; y < ny; y += 4)
                for (int x = 0; x < nx; x += 4) oracle.push_back(std::bit_cast<unsigned>(dense.lookup(l, x, y)));
        std::array<std::size_t, 16> mismatches{}, visits{};
        std::barrier start(16);
        std::vector<std::jthread> readers;
        for (int t = 0; t < 16; ++t) {
            readers.emplace_back([&, t] {
                CoarseHeuristicView view(shared);
                start.arrive_and_wait();
                for (int l = 0; l < 4; ++l) {
                    for (int y = t; y < ny; y += 16) {
                        for (int x = 0; x < nx; ++x) {
                            const auto ref = oracle[(l * sy + y / 4) * sx + x / 4];
                            mismatches[t] += ref != std::bit_cast<unsigned>(view.lookup(l, x, y));
                            ++visits[t];
                        }
                    }
                }
            });
        }
        readers.clear();
        REQUIRE(std::accumulate(visits.begin(), visits.end(), 0ULL) == static_cast<unsigned>(nx * ny * 4));
        REQUIRE(std::accumulate(mismatches.begin(), mismatches.end(), 0ULL) == 0);
    }
}

Board tiny_board() {
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "P1", 3000, 2000}, {"SMD1", "P2", 17000, 8000}};
    spec.nets = {{"A", {"P1-1", "P2-1"}}};
    return read_dsn(krtest::make_dsn(spec));
}

TEST_CASE("Item 95: freed workers route independent straggler units in canonical order", "[item95]") {
    const auto board = tiny_board();
    const std::array<std::size_t, 4> widths{1, 2, 3, 73};
    std::array<std::string, 4> baseline;
    std::array<long long, 4> expansions{};
    for (int w : {1, 4, 8, 16, 32}) {
        CAPTURE(w);
        std::array<PortfolioAttemptReport, 4> reports{};
        std::array<std::vector<RouteResult>, 4> results;
        std::array<std::vector<std::thread::id>, 4> ids;
        std::array<std::string, 4> bytes;
        std::array<unsigned, 4> rounds{};
        for (std::size_t i = 0; i < widths.size(); ++i) {
            results[i].resize(widths[i]);
            ids[i].resize(widths[i]);
        }
        auto options = [](std::size_t a, std::size_t u) {
            RouterOptions o;
            o.threads = 1;
            o.grid_um = 250;
            o.via_cost = 10 + static_cast<double>(a + u);
            o.max_expansions = 100000;
            return o;
        };
        const auto outcome = PortfolioThreadPoolRebalancer::run(w, widths, reports,
            [&](std::size_t a, std::size_t u) {
                for (std::size_t i = 0; i < (u * 31 + a * 7) % 23; ++i) std::this_thread::yield();
                ids[a][u] = std::this_thread::get_id();
                results[a][u] = route_board(board, options(a, u));
            },
            [&](std::size_t a, PortfolioAttemptReport& report) -> std::size_t {
                std::ostringstream os;
                for (std::size_t u = 0; u < results[a].size(); ++u) {
                    const auto& r = results[a][u];
                    REQUIRE(verify_routes(board, r, options(a, u)).empty());
                    REQUIRE(krtest::copper_connected(board, r, 0));
                    REQUIRE(r.connections_routed == 1);
                    write_ses(os, board, r, "out.ses", "in.dsn");
                    report.expansions += r.expansions;
                    // Every unit routes the same connection. Rank by its
                    // final result, so a tie must resolve to attempt zero.
                    report.routed = r.connections_routed;
                    report.vias = r.audit.vias;
                    report.track_mm = r.audit.track_mm;
                }
                bytes[a] += os.str();
                return ++rounds[a] == 1 && a == 3 ? widths[a] : 0;
            });
        REQUIRE(outcome.winner == 0);
        if (w == 1) {
            baseline = bytes;
            for (std::size_t i = 0; i < 4; ++i) expansions[i] = reports[i].expansions;
            REQUIRE(outcome.reassigned_work_units == 0);
        } else {
            REQUIRE(outcome.reassigned_work_units > 0);
            REQUIRE(std::find(ids[3].begin(), ids[3].end(), ids[0][0]) != ids[3].end());
            REQUIRE(bytes == baseline);
            for (std::size_t i = 0; i < 4; ++i) REQUIRE(expansions[i] == reports[i].expansions);
        }
    }
}

TEST_CASE("Item 95: seed, budget and visit order survive changing frontier widths", "[item95]") {
    // The serial oracle is independent of the scheduler. A unit's value
    // depends on the preceding frontier's entire ordered reduction.
    struct Attempt {
        std::uint32_t seed;
        std::size_t left;
        std::vector<std::uint32_t> visits;
        std::array<std::uint32_t, 19> pending{};
        std::size_t width() const { return std::min<std::size_t>(1 + seed % pending.size(), left); }
        std::uint32_t value(std::size_t u) const { return seed * 1664525u + static_cast<unsigned>(u); }
        void visit(std::uint32_t v) {
            visits.push_back(v);
            seed = seed * 33u + v;
            --left;
        }
    };
    std::vector<Attempt> initial;
    std::vector<std::size_t> widths;
    for (unsigned a = 0; a < 7; ++a) {
        initial.push_back({a * 113 + 2, 3u + a * a * 17u, {}});
        widths.push_back(initial.back().width());
    }
    auto expected = initial;
    for (auto& a : expected) {
        while (a.left) {
            const auto before = a;
            for (std::size_t i = 0; i < before.width(); ++i) a.visit(before.value(i));
        }
    }
    for (int workers : {1, 4, 8, 16}) {
        auto attempts = initial;
        std::vector<PortfolioAttemptReport> reports(initial.size());
        const auto result = PortfolioThreadPoolRebalancer::run(workers, widths, reports,
            [&](std::size_t i, std::size_t u) {
                auto& a = attempts[i];
                if ((a.seed + u) % 3 == 0) std::this_thread::yield();
                a.pending[u] = a.value(u);
            },
            [&](std::size_t i, PortfolioAttemptReport& report) {
                auto& a = attempts[i];
                const auto n = a.width();
                for (std::size_t u = 0; u < n; ++u) a.visit(a.pending[u]);
                report = {};
                report.violations = i < 2 ? 1 : 0;
                report.routed = i == 4 || i == 5 ? 2 : 1;
                report.track_mm = i == 4 ? 12.0004 : 12.0;
                return a.width();
            });
        REQUIRE(result.winner == 4);
        for (std::size_t i = 0; i < initial.size(); ++i) {
            REQUIRE(attempts[i].visits == expected[i].visits);
            REQUIRE(attempts[i].seed == expected[i].seed);
            REQUIRE(attempts[i].left == 0);
        }
    }
}

TEST_CASE("Item 95: portfolio validates input and joins after worker or commit failure", "[item95]") {
    using Pool = PortfolioThreadPoolRebalancer;
    std::array<PortfolioAttemptReport, 2> reports{};
    std::array<std::size_t, 2> widths{1, 2};
    auto work = [](auto, auto) {};
    auto done = [](auto, auto&) { return 0u; };
    for (int w : {0, 33}) REQUIRE_THROWS_AS(Pool::run(w, widths, reports, work, done), std::invalid_argument);
    REQUIRE_THROWS_AS(Pool::run(4, widths, reports, [](auto a, auto) {
        if (a) throw std::runtime_error("worker failure");
    }, done), std::runtime_error);
    REQUIRE_THROWS_AS(Pool::run(4, widths, reports, work, [](auto, auto&) -> std::size_t {
        throw std::runtime_error("commit failure");
    }), std::runtime_error);
    widths[1] = 0;
    REQUIRE_THROWS_AS(Pool::run(2, widths, reports, work, done), std::invalid_argument);
}
}  // namespace

namespace kr::grid_router {

// Use the existing repair test friendship to exercise the actual private
// worker context, search, stamp, budget and cleanup operations.
struct CoreGrowTest {
    using R = GridRouter;
    static void cleanup(R::Ctx& cx, R::RepairOverlay& ov) noexcept {
        R::clear_flag(cx, cx.marked_terms, R::kFlagTerm);
        R::clear_flag(cx, cx.marked_necks, R::kFlagNeck);
        R::clear_flag(cx, cx.marked_goals, R::kFlagGoal);
        R::clear_flag(cx, cx.marked_targets, R::kFlagTarget);
        R::clear_own_sites(cx);
        R::ov_clear(cx, ov);
        R::maybe_recycle_scratch(cx);
    }
    using Session = detail::RepairOverlaySession<R::Ctx, R::kSpecCountN, decltype(&cleanup)>;

    static void exercise(bool penalised, bool paged) {
        const auto board = tiny_board();
        RouterOptions o;
        o.grid_um = 250;
        o.threads = 1;
        o.force_paged_scratch = paged;
        R router(board, detail::with_margin(o), o);
        RouteResult result;
        REQUIRE(router.prepare_for_test(result));
        auto& cx = router.ctx_.front();
        const auto original = router.states_;
        const auto count = router.count_;
        const auto sites = router.site_occ_;
        const auto blocks = static_cast<std::size_t>(router.blk_nx_) * router.blk_ny_;
        detail::RepairOverlayConfig cfg{original.size(), blocks, penalised, R::kPenalisedPres, 100000};
        cx.expansions = 17;
        cx.spec_attempts.add(2, 7);
        cx.clipped = true;
        cx.route_pad = 8;
        Session::Delta delta;
        NetState candidate;
        {
            Session session(cx, R::kSpecCounts, cfg, cleanup);
            REQUIRE(cx.ov->hard == !penalised);
            REQUIRE(cx.ov->pres == (penalised ? R::kPenalisedPres : 0.0f));
            REQUIRE(cx.spec_attempts.counts.empty());
            REQUIRE(cx.expansions == 0);
            REQUIRE_FALSE(cx.clipped);
            REQUIRE_THROWS_AS(Session(cx, R::kSpecCounts, cfg, cleanup), std::logic_error);
            router.ov_stamp_net(cx, 0, -1);
            router.route_net(cx, 0);
            candidate = router.state_of(cx, 0);
            REQUIRE(candidate.routed == 1);
            router.ov_stamp_net(cx, 0, 1);
            REQUIRE_FALSE(cx.ov->touched_nodes.empty());
            REQUIRE(router.states_ == original);
            cx.spec_attempts.add(0, 1);
            cx.spec_seen.emplace_back();
            cx.spec_seen.back().forbid_on = true;
            cx.spec_seen.back().forbid_seq = 1;
            cx.ov->forbid_seq = 1;
            cx.spec_top.emplace_back();
            delta = session.record_stats_delta();
            REQUIRE_THROWS_AS(session.record_stats_delta(), std::logic_error);
        }
        REQUIRE(cx.ov == nullptr);
        REQUIRE(cx.expansions == 17);
        REQUIRE(cx.clipped);
        REQUIRE(cx.route_pad == 8);
        REQUIRE(cx.spec_attempts.counts.at({2, 7}) == 1);
        REQUIRE(router.states_ == original);
        REQUIRE(router.count_ == count);
        REQUIRE(router.site_occ_ == sites);
        REQUIRE(cx.repair_ov->nets.empty());
        REQUIRE(cx.repair_ov->touched_nodes.empty());
        REQUIRE(cx.repair_ov->touched_sites.empty());
        REQUIRE(cx.repair_ov->touched_blks.empty());
        REQUIRE(cx.repair_ov->slot[0] == -1);

        std::uint32_t base = 41, last_gen = 0;
        long long stamps = 0, conflicts = 0;
        std::size_t tops = 0;
        auto replay = [&](Session::Delta& d, bool consume) {
            return Session::replay_or_rollback(cx, R::kSpecCounts, d, consume, base, stamps, conflicts,
                [&](const auto&, std::uint32_t gen) { last_gen = gen; }, [&](const auto&) { ++tops; });
        };
        auto stale = delta;
        REQUIRE(replay(stale, false) == 0);
        REQUIRE(replay(stale, true) == 0);
        REQUIRE(cx.expansions == 17);
        REQUIRE(base == 41);
        REQUIRE(replay(delta, true) == delta.counts[0] + delta.counts[4]);
        REQUIRE(replay(delta, true) == 0);
        REQUIRE(cx.expansions == 17 + delta.counts[0]);
        REQUIRE(cx.attempts.counts.at({0, 1}) >= 1);
        REQUIRE(base == 42);
        REQUIRE(last_gen == 42);
        REQUIRE(tops == delta.top.size());
        REQUIRE(stamps == 1);
        REQUIRE(conflicts == delta.conflict_calls);

        // Roll back changes in both packed and spilled occupancy storage,
        // including an exceptional exit before any result is recorded.
        const auto node = cx.nodes.get_idx(1);
        const auto site = cx.sites.get_idx(1);
        REQUIRE_THROWS_AS([&] {
            Session session(cx, R::kSpecCounts, cfg, cleanup);
            R::ov_add_node_delta(cx, *cx.ov, 1, 7, 7);
            R::ov_add_node_delta(cx, *cx.ov, 1, 1, 1);
            R::ov_touch_site_blk(cx, *cx.ov, 1, 0);
            REQUIRE_FALSE(cx.ov->spill.empty());
            throw std::runtime_error("reject candidate");
        }(), std::runtime_error);
        REQUIRE(std::memcmp(&node, &cx.nodes.get_idx(1), sizeof(node)) == 0);
        REQUIRE(std::memcmp(&site, &cx.sites.get_idx(1), sizeof(site)) == 0);
        REQUIRE(cx.repair_ov->spill.empty());
        REQUIRE(cx.repair_ov->blk_dirty[0] == 0);
        REQUIRE(cx.ov == nullptr);

        cfg.budget = 5;
        {
            Session session(cx, R::kSpecCounts, cfg, cleanup);
            cx.expansions = 4;
            cx.heur_expansions = 2;
            cx.known_fail_expansions = 2;
            REQUIRE(router.repair_extra_left(cx));
            ++cx.expansions;
            REQUIRE_FALSE(router.repair_extra_left(cx));
            REQUIRE(cx.ov->inner_denials == 1);
            int called = 0;
            const auto denied = session.retry_reverse_clearance(true, [&] { ++called; return true; },
                                                                  [] { return 1; }, [] {});
            REQUIRE(denied.searches == 0);
            REQUIRE(called == 0);
        }
        {
            Session session(cx, R::kSpecCounts, cfg, cleanup);
            const auto limited = session.retry_reverse_clearance(true, [&] {
                cx.expansions += 5;
                return true;
            }, [] { return 1; }, [] {});
            REQUIRE(limited.searches == 1);
            REQUIRE(limited.retries == 0);
            REQUIRE(cx.ov->starved);
            REQUIRE(cx.ov->inner_denials == 1);
        }
        std::atomic<std::size_t> cancel{0};
        cfg.rank = 1;
        cfg.cancel_at = &cancel;
        {
            Session session(cx, R::kSpecCounts, cfg, cleanup);
            session.retry_reverse_clearance(true, [] { return true; }, [] { return 1; }, [] {});
            REQUIRE(cx.ov->aborted);
            REQUIRE_FALSE(session.record_stats_delta().completed);
        }
        REQUIRE(cx.repair_ov->cancel_at == nullptr);
        cfg.cancel_at = nullptr;
        cfg.budget = 100000;
        {
            Session session(cx, R::kSpecCounts, cfg, cleanup);
            router.begin_forbid(cx);
            const auto& nodes = candidate.conns.front().nodes;
            const int mid = nodes[nodes.size() / 2];
            std::vector<detail::ReverseHit> hits{{mid, 0, false}};
            int resets = 0;
            const auto run = session.retry_reverse_clearance(true, [&] {
                router.route_net(cx, 0);
                return router.state_of(cx, 0).routed > 0;
            }, [&] {
                const int barred = detail::bar_near_hits(router.nx_, router.ny_, router.state_of(cx, 0).conns,
                                                        {}, hits, cx.forbid, cx.forbid_gen);
                if (barred) cx.forbid_any = true;
                return barred;
            }, [&] {
                ++resets;
                router.state_mut(cx, 0) = original[0];
            });
            REQUIRE(run.searches == 2);
            REQUIRE(run.retries == 1);
            REQUIRE_FALSE(run.exhausted);
            REQUIRE(resets == 1);
            REQUIRE(router.state_of(cx, 0).routed == 1);
            for (const auto& c : router.state_of(cx, 0).conns)
                REQUIRE(std::find(c.nodes.begin(), c.nodes.end(), mid) == c.nodes.end());
        }
        REQUIRE_FALSE(cx.forbid_on);
        REQUIRE(router.states_ == original);
        REQUIRE(router.count_ == count);

        // A direct search under the same endgame policy must produce the
        // identical full candidate, including all path and via metadata.
        cx.clipped = false;
        cx.route_pad = -1;
        router.hard_ = !penalised;
        router.penalised_ = penalised;
        router.pres_ = penalised ? R::kPenalisedPres : 0;
        router.route_net(cx, 0);
        REQUIRE(router.state_of(cx, 0) == candidate);
    }
};
}  // namespace kr::grid_router

TEST_CASE("Item 95: real conflict and second-chance overlays restore flat and paged state", "[item95]") {
    for (bool penalised : {false, true})
        for (bool paged : {false, true}) {
            CAPTURE(penalised, paged);
            kr::grid_router::CoreGrowTest::exercise(penalised, paged);
        }
}

TEST_CASE("Item 95: optional reverse-clearance retry follows the router limit", "[item95]") {
    for (bool enabled : {false, true}) {
        int searches = 0, bars = 0, resets = 0;
        const auto r = kr::detail::run_overlay_retries(enabled, [&] { ++searches; return true; },
                                                       [&] { return ++bars; }, [&] { ++resets; });
        REQUIRE(r.exhausted == enabled);
        REQUIRE(r.searches == searches);
        REQUIRE(resets == r.retries);
        REQUIRE(r.retries == (enabled ? kr::detail::kForbidRounds - 1 : 0));
        REQUIRE(bars == (enabled ? searches : 0));
    }
}
