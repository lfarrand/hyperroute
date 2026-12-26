// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 83. Check the CPU and HIP paths for conflict graphs.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/conflict_sat.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gpu_mis.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "native_checkpoint.hpp"
#include "route_checks.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;

namespace {

RouterOptions test_opts() {
    RouterOptions o;
    o.edge_clearance_um = 300.0;
    return o;
}

Board make_three_net_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.with_via = true;
    // Net 0: horizontal top channel (y = 4000)
    s.comps.push_back({"SMD1", "A1", 3000, 4000});
    s.comps.push_back({"SMD1", "A2", 21000, 4000});
    // Net 1: horizontal middle channel (y = 8000)
    s.comps.push_back({"SMD1", "B1", 3000, 8000});
    s.comps.push_back({"SMD1", "B2", 21000, 8000});
    // Net 2: horizontal bottom channel (y = 12000)
    s.comps.push_back({"SMD1", "C1", 3000, 12000});
    s.comps.push_back({"SMD1", "C2", 21000, 12000});
    s.nets.push_back({"N0", {"A1-1", "A2-1"}});
    s.nets.push_back({"N1", {"B1-1", "B2-1"}});
    s.nets.push_back({"N2", {"C1-1", "C2-1"}});
    return read_dsn(make_dsn(s));
}

NetRoute make_straight_route(int layer, double width, Vec2 p0, Vec2 p1) {
    NetRoute nr;
    nr.connections = 1;
    nr.connections_routed = 1;
    nr.wires.push_back({layer, width, {p0, p1}});
    return nr;
}

NetRoute make_poly_route(int layer, double width, std::vector<Vec2> pts) {
    NetRoute nr;
    nr.connections = 1;
    nr.connections_routed = 1;
    nr.wires.push_back({layer, width, std::move(pts)});
    return nr;
}

MisConflictGraph build_bulk_graph(int num_nets, int cands_per_net, int target_edges, std::uint32_t seed) {
    MisConflictGraph g;
    g.enforce_one_per_net = true;
    const int n = num_nets * cands_per_net;
    g.keys.reserve(static_cast<std::size_t>(n));
    for (int net = 0; net < num_nets; ++net) {
        for (int c = 0; c < cands_per_net; ++c) {
            g.keys.push_back({net, c});
        }
    }
    std::mt19937 rng(seed);
    g.edges.reserve(static_cast<std::size_t>(target_edges));
    // Mix local (intra-chunk) and global (cross-chunk) edges deterministically.
    for (int i = 0; i < target_edges; ++i) {
        const int u = static_cast<int>(rng() % static_cast<std::uint32_t>(n));
        int v = 0;
        if (i % 3 == 0) {
            // Cross-chunk edge
            v = static_cast<int>(rng() % static_cast<std::uint32_t>(n));
        } else {
            // Nearby spatial neighborhood edge
            const int delta = 1 + static_cast<int>(rng() % 64u);
            v = (u + delta) % n;
        }
        if (u != v && g.keys[static_cast<std::size_t>(u)].net_id !=
                          g.keys[static_cast<std::size_t>(v)].net_id) {
            g.edges.emplace_back(u, v);
        }
    }
    return g;
}

}  // namespace

TEST_CASE("gpu_mis: fixed-point integer scoring is exact and overflow-safe", "[gpu_mis]") {
    CandidateMetrics a;
    a.key = {0, 0};
    a.wire_length_nm = 10'000'000;  // 10 mm
    a.via_count = 1;
    a.bend_count = 2;
    a.congestion_cost_fp = 5;
    a.history_cost_fp = 3;
    a.conflict_degree = 4;
    a.priority_bonus_fp = 100;

    CandidateMetrics b = a;
    b.key = {0, 1};
    b.wire_length_nm = 12'000'000;
    b.via_count = 2;

    const auto scores = score_candidates_fixed_point({a, b});
    REQUIRE(scores.size() == 2);
    // Exact manual fixed-point calculation with default weights:
    // -10,000,000 - 100,000 - 20,000 - 5,000 - 6,000 - 20,000 + 100,000 = -10,051,000
    CHECK(scores[0] == -10'051'000);
    CHECK(scores[0] > scores[1]);

    SECTION("saturation prevents signed integer overflow UB") {
        constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
        constexpr auto kMin = std::numeric_limits<std::int64_t>::min();

        CandidateMetrics pos_extreme;
        pos_extreme.wire_length_nm = kMax;
        pos_extreme.priority_bonus_fp = std::numeric_limits<std::int32_t>::max();
        FixedPointWeights w_pos;
        w_pos.length_weight = 4;
        w_pos.priority_weight = kMax;
        CHECK(score_candidate_fixed_point(pos_extreme, w_pos) == kMax);

        CandidateMetrics neg_extreme;
        neg_extreme.wire_length_nm = kMin;
        FixedPointWeights w_flip;
        w_flip.length_weight = -1;
        CHECK(score_candidate_fixed_point(neg_extreme, w_flip) == kMax);

        FixedPointWeights w_neg;
        w_neg.length_weight = 2;
        CHECK(score_candidate_fixed_point(neg_extreme, w_neg) == kMin);

        CandidateMetrics neg_add;
        neg_add.wire_length_nm = kMin;
        neg_add.via_count = 10;
        FixedPointWeights w_sub;
        w_sub.length_weight = 1;
        w_sub.via_weight = -100;
        CHECK(score_candidate_fixed_point(neg_add, w_sub) == kMin);
    }

    SECTION("candidate_metrics_from_route extracts integer nm length, vias, and bends") {
        NetRoute nr = make_poly_route(0, 250.0, {{0, 0}, {1000, 0}, {1000, 500}, {2000, 500}});
        nr.vias.push_back({0, {1000, 0}});
        const auto m = candidate_metrics_from_route(7, 2, nr, 10, 20, 3, 50);
        CHECK(m.key == CandidateKey{7, 2});
        CHECK(m.wire_length_nm == 2'500'000);  // 2500 um = 2,500,000 nm
        CHECK(m.via_count == 1);
        CHECK(m.bend_count == 2);
        CHECK(m.congestion_cost_fp == 10);
        CHECK(m.history_cost_fp == 20);
        CHECK(m.conflict_degree == 3);
        CHECK(m.priority_bonus_fp == 50);

        NetRoute empty_nr;
        const auto em = candidate_metrics_from_route(1, 0, empty_nr);
        CHECK(em.wire_length_nm == 0);
        CHECK(em.bend_count == 0);
        CHECK(em.via_count == 0);

        NetRoute huge_nr = make_straight_route(0, 250.0, {0, 0}, {1.0e17, 0});
        const auto hm = candidate_metrics_from_route(2, 0, huge_nr);
        CHECK(hm.wire_length_nm == std::numeric_limits<std::int64_t>::max());
    }
}

TEST_CASE("gpu_mis: WDDM TDR chunking bounds candidates, edges, and <= 2s guard", "[gpu_mis]") {
    MisConflictGraph empty;
    CHECK(plan_tdr_chunks(empty).empty());

    MisConflictGraph g = build_bulk_graph(120, 2, 500, 12345u);
    TdrChunkConfig cfg;
    cfg.max_chunk_candidates = 40;
    cfg.max_chunk_edges = 200;
    cfg.tdr_limit_ms = 5000;  // intentionally above 2 s -> must clamp to 2000 ms

    const auto chunks = plan_tdr_chunks(g, cfg);
    REQUIRE(chunks.size() >= 6);
    int total_cands = 0;
    for (const auto& ch : chunks) {
        CHECK(static_cast<int>(ch.candidate_indices.size()) <= 40);
        CHECK(ch.incident_edge_count <= 200);
        CHECK(ch.internal_edge_count <= ch.incident_edge_count);
        CHECK(ch.estimated_ms <= kWddmTdrHardLimitMs);
        total_cands += static_cast<int>(ch.candidate_indices.size());
    }
    CHECK(total_cands == static_cast<int>(g.keys.size()));

    SECTION("TDR time budget forces smaller chunks and flags single-vertex overruns") {
        TdrChunkConfig tight;
        tight.max_chunk_candidates = 1000;
        tight.max_chunk_edges = 10000;
        tight.tdr_limit_ms = 0;  // clamps to 1 ms
        tight.estimated_ns_per_candidate = 400'000;  // 0.4 ms/cand -> max 2 cands per 1 ms chunk
        tight.estimated_ns_per_edge = 0;
        const auto tight_chunks = plan_tdr_chunks(g, tight);
        REQUIRE(tight_chunks.size() >= 100);
        for (const auto& ch : tight_chunks) {
            CHECK(ch.estimated_ms <= 1);
        }

        // Single vertex whose estimate exceeds the clamped 1 ms limit flags tdr_guard_satisfied = false.
        MisOptions mo;
        mo.chunking = tight;
        mo.chunking.estimated_ns_per_candidate = 5'000'000;  // 5 ms for 1 candidate > 1 ms
        MisConflictGraph small;
        small.keys = {{0, 0}, {1, 0}};
        const auto res = select_conflict_mis(small, {10, 20}, {}, mo);
        CHECK_FALSE(res.report.tdr_guard_satisfied);
        CHECK(res.report.tdr_limit_ms == 1);
        CHECK(res.report.max_chunk_estimated_ms == 5);
    }

    SECTION("non-chunked dispatch produces a single monolithic chunk") {
        MisOptions mo;
        mo.use_chunked_dispatch = false;
        mo.chunking.tdr_limit_ms = 9999;  // clamps to 2000
        const auto res = select_conflict_mis(g, {}, {}, mo);
        CHECK(res.report.chunk_count == 1);
        CHECK(res.report.tdr_limit_ms == kWddmTdrHardLimitMs);
        CHECK(res.report.independent_verified);
        CHECK(res.report.maximal_verified);
    }
}

TEST_CASE("gpu_mis: adversarial, corrupted, and permuted GPU advisory invariants", "[gpu_mis]") {
    MisConflictGraph g = build_bulk_graph(128, 3, 900, 8301u);
    const int n = static_cast<int>(g.keys.size());
    std::vector<std::int64_t> cpu_scores(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) cpu_scores[static_cast<std::size_t>(i)] = 1000 - (i % 17) * 50;

    SECTION("reversed, shuffled, constant-tie, and INT64_MIN/MAX advisory scores") {
        std::vector<GpuAdvisory> advisories;

        // 1. Constant tie everywhere -> canonical (net_id, cand_id) breaks every tie
        GpuAdvisory constant_tie;
        constant_tie.fixed_scores.assign(static_cast<std::size_t>(n), 42);
        advisories.push_back(constant_tie);

        // 2. Reversed CPU scores
        GpuAdvisory reversed;
        reversed.fixed_scores.assign(cpu_scores.rbegin(), cpu_scores.rend());
        advisories.push_back(reversed);

        // 3. Shuffled scores
        GpuAdvisory shuffled;
        shuffled.fixed_scores = cpu_scores;
        std::mt19937 rng(999u);
        std::shuffle(shuffled.fixed_scores.begin(), shuffled.fixed_scores.end(), rng);
        advisories.push_back(shuffled);

        // 4. Alternating INT64_MIN and INT64_MAX extremes
        GpuAdvisory extremes;
        extremes.fixed_scores.resize(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            extremes.fixed_scores[static_cast<std::size_t>(i)] =
                (i % 2 == 0) ? std::numeric_limits<std::int64_t>::max()
                             : std::numeric_limits<std::int64_t>::min();
        }
        advisories.push_back(extremes);

        // 5. Wrong-length fixed_scores -> fallback to CPU baseline
        GpuAdvisory bad_len;
        bad_len.fixed_scores = {1, 2, 3};
        advisories.push_back(bad_len);

        for (std::size_t case_idx = 0; case_idx < advisories.size(); ++case_idx) {
            MisOptions o1;
            o1.threads = 1;
            MisOptions o16;
            o16.threads = 16;

            const auto r1 = select_conflict_mis(g, cpu_scores, advisories[case_idx], o1);
            const auto r16 = select_conflict_mis(g, cpu_scores, advisories[case_idx], o16);

            std::string why;
            CHECK(verify_mis_independent(g, r1.selected_indices, &why));
            CHECK(verify_mis_maximal(g, r1.selected_indices, &why));
            CHECK(r1.report.independent_verified);
            CHECK(r1.report.maximal_verified);
            CHECK(r1.selected_indices == r16.selected_indices);
            CHECK(r1.selected_keys == r16.selected_keys);
            CHECK(r1.report.selection_hash == r16.report.selection_hash);
            CHECK(r1.report.luby_rounds == r16.report.luby_rounds);
            if (case_idx == 4) {
                CHECK(r1.report.advisory_fallback_used);
            }
        }
    }

    SECTION("raw floating-point advisory scores with NaNs, Infs, -0.0, and overflow") {
        GpuAdvisory adv;
        adv.raw_scores.resize(static_cast<std::size_t>(n), 0.0);
        adv.raw_score_scale = 0.0;  // invalid scale -> defaults cleanly to 1000.0
        for (int i = 0; i < n; ++i) {
            if (i % 10 == 0) {
                adv.raw_scores[static_cast<std::size_t>(i)] = std::numeric_limits<double>::quiet_NaN();
            } else if (i % 10 == 1) {
                adv.raw_scores[static_cast<std::size_t>(i)] = std::numeric_limits<double>::infinity();
            } else if (i % 10 == 2) {
                adv.raw_scores[static_cast<std::size_t>(i)] = -std::numeric_limits<double>::infinity();
            } else if (i % 10 == 3) {
                adv.raw_scores[static_cast<std::size_t>(i)] = -0.0;
            } else if (i % 10 == 4) {
                adv.raw_scores[static_cast<std::size_t>(i)] = 1.0e20;
            } else if (i % 10 == 5) {
                adv.raw_scores[static_cast<std::size_t>(i)] = -1.0e20;
            } else {
                adv.raw_scores[static_cast<std::size_t>(i)] = static_cast<double>(i % 19) - 9.0;
            }
        }
        const auto r1 = select_conflict_mis(g, cpu_scores, adv, MisOptions{{}, 1, true});
        const auto r16 = select_conflict_mis(g, cpu_scores, adv, MisOptions{{}, 16, true});
        CHECK(r1.report.sanitized_non_finite_scores > 0);
        CHECK(r1.report.independent_verified);
        CHECK(r1.report.maximal_verified);
        CHECK(r1.selected_indices == r16.selected_indices);
        CHECK(r1.report.selection_hash == r16.report.selection_hash);

        // Wrong-length raw_scores triggers fallback.
        GpuAdvisory bad_raw;
        bad_raw.raw_scores = {1.0, 2.0};
        const auto rf = select_conflict_mis(g, cpu_scores, bad_raw);
        CHECK(rf.report.advisory_fallback_used);
        CHECK(rf.report.independent_verified);
    }

    SECTION("corrupted GPU proposed_mis with colliding, duplicate, and invalid indices is sanitized") {
        GpuAdvisory adv;
        adv.fixed_scores = cpu_scores;
        // Inject invalid indices, duplicates, same-net collisions, and explicit-edge collisions.
        adv.proposed_mis = {-5, n + 10, 0, 0, 1, 2};
        for (int e = 0; e < std::min<int>(20, static_cast<int>(g.edges.size())); ++e) {
            adv.proposed_mis.push_back(g.edges[static_cast<std::size_t>(e)].first);
            adv.proposed_mis.push_back(g.edges[static_cast<std::size_t>(e)].second);
        }

        const auto res = select_conflict_mis(g, cpu_scores, adv);
        CHECK(res.report.advisory_invalid_indices_rejected >= 3);
        CHECK(res.report.advisory_conflicts_rejected > 0);
        CHECK(verify_mis_independent(g, res.selected_indices));
        CHECK(verify_mis_maximal(g, res.selected_indices));
        CHECK(res.report.independent_verified);
        CHECK(res.report.maximal_verified);
    }

    SECTION("input candidate and edge permutation invariance") {
        std::vector<int> perm(static_cast<std::size_t>(n));
        std::iota(perm.begin(), perm.end(), 0);
        std::mt19937 rng(4242u);
        std::shuffle(perm.begin(), perm.end(), rng);
        std::vector<int> inv(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) inv[static_cast<std::size_t>(perm[static_cast<std::size_t>(i)])] = i;

        MisConflictGraph pg;
        pg.enforce_one_per_net = g.enforce_one_per_net;
        pg.keys.resize(static_cast<std::size_t>(n));
        std::vector<std::int64_t> pscores(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            pg.keys[static_cast<std::size_t>(i)] = g.keys[static_cast<std::size_t>(perm[static_cast<std::size_t>(i)])];
            pscores[static_cast<std::size_t>(i)] = cpu_scores[static_cast<std::size_t>(perm[static_cast<std::size_t>(i)])];
        }
        for (const auto& [u, v] : g.edges) {
            pg.edges.emplace_back(inv[static_cast<std::size_t>(v)], inv[static_cast<std::size_t>(u)]);
        }
        std::shuffle(pg.edges.begin(), pg.edges.end(), rng);

        // Constant ties force canonical (net_id, cand_id) tie-breaking everywhere.
        GpuAdvisory tie;
        tie.fixed_scores.assign(static_cast<std::size_t>(n), 0);
        const auto r_orig = select_conflict_mis(g, cpu_scores, tie);
        const auto r_perm = select_conflict_mis(pg, pscores, tie);
        CHECK(r_orig.selected_keys == r_perm.selected_keys);
        CHECK(r_orig.report.selection_hash == r_perm.report.selection_hash);

        // Scored non-tie run is also permutation-invariant.
        const auto rs_orig = select_conflict_mis(g, cpu_scores);
        const auto rs_perm = select_conflict_mis(pg, pscores);
        CHECK(rs_orig.selected_keys == rs_perm.selected_keys);
        CHECK(rs_orig.report.selection_hash == rs_perm.report.selection_hash);
    }

    SECTION("verify_mis_independent and verify_mis_maximal diagnose every failure mode") {
        MisConflictGraph sg;
        sg.keys = {{0, 0}, {0, 1}, {1, 0}, {2, 0}};
        sg.edges = {{0, 2}};
        sg.enforce_one_per_net = true;

        std::string reason;
        CHECK_FALSE(verify_mis_independent(sg, {-1}, &reason));
        CHECK(reason.find("out of range") != std::string::npos);

        CHECK_FALSE(verify_mis_independent(sg, {0, 0}, &reason));
        CHECK(reason.find("duplicate") != std::string::npos);

        CHECK_FALSE(verify_mis_independent(sg, {0, 1}, &reason));
        CHECK(reason.find("same net") != std::string::npos);

        CHECK_FALSE(verify_mis_independent(sg, {0, 2}, &reason));
        CHECK(reason.find("adjacent") != std::string::npos);

        CHECK(verify_mis_independent(sg, {0}, &reason));
        CHECK_FALSE(verify_mis_maximal(sg, {0}, &reason));  // vertex 3 (net 2) uncovered
        CHECK(reason.find("unselected") != std::string::npos);

        CHECK(verify_mis_maximal(sg, {0, 3}, &reason));
    }
}

TEST_CASE("gpu_mis: CPU-authoritative exact-clearance commit gate rejects DRC-violating GPU priority", "[gpu_mis]") {
    const Board board = make_three_net_board();
    const RouterOptions opt = test_opts();

    RouteResult base;
    base.nets.resize(board.nets.size());
    base.connections = 3;
    for (auto& nr : base.nets) nr.connections = 1;
    REQUIRE(verify_routes(board, base, opt).empty());

    // Build candidate routes:
    // Candidate 0: Net 0 legal straight wire along y = 4000
    MisCandidateRoute n0_legal;
    n0_legal.key = {0, 0};
    n0_legal.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});

    // Candidate 1: Net 1 ILLEGAL DRC-violating route that shorts straight across Net 0's pad A1 (3000, 4000)!
    MisCandidateRoute n1_illegal;
    n1_illegal.key = {1, 0};
    n1_illegal.route = make_poly_route(0, 250.0, {{3000, 8000}, {3000, 4000}, {21000, 4000}, {21000, 8000}});

    // Candidate 2: Net 1 LEGAL route along y = 8000 (higher score)
    MisCandidateRoute n1_legal;
    n1_legal.key = {1, 1};
    n1_legal.route = make_straight_route(0, 250.0, {3000, 8000}, {21000, 8000});

    // Candidate 3: Net 1 LEGAL detour route along y = 9000 (lower score fallback alternative)
    MisCandidateRoute n1_detour;
    n1_detour.key = {1, 2};
    n1_detour.route = make_poly_route(0, 250.0, {{3000, 8000}, {3000, 9000}, {21000, 9000}, {21000, 8000}});

    // Candidate 4: Net 2 LEGAL route along y = 12000
    MisCandidateRoute n2_legal;
    n2_legal.key = {2, 0};
    n2_legal.route = make_straight_route(0, 250.0, {3000, 12000}, {21000, 12000});

    const std::vector<MisCandidateRoute> candidates = {n0_legal, n1_illegal, n1_legal, n1_detour, n2_legal};

    // Build conflict graph from candidate geometry: n1_illegal conflicts with n0_legal!
    const MisConflictGraph cg = build_conflict_graph_from_candidates(board, candidates, opt, true);
    CHECK(cg.keys.size() == 5);
    CHECK_FALSE(cg.edges.empty());

    // Adversarial GPU advisory boosts n1_illegal to INT64_MAX priority!
    GpuAdvisory adversarial;
    adversarial.fixed_scores = {100, std::numeric_limits<std::int64_t>::max(), 60, 40, 200};

    // Simulate a graph where the GPU also omitted the edge against Net 0's static pad
    // (static-pad clearance violations cannot be seen from candidate-vs-candidate edges alone!).
    MisConflictGraph sparse_cg;
    sparse_cg.keys = {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 0}};
    sparse_cg.enforce_one_per_net = true;

    const MisResult mis_1t =
        select_conflict_mis(sparse_cg, {100, 10, 60, 40, 200}, adversarial, MisOptions{{}, 1, true});
    const MisResult mis_16t =
        select_conflict_mis(sparse_cg, {100, 10, 60, 40, 200}, adversarial, MisOptions{{}, 16, true});
    REQUIRE(mis_1t.selected_indices == mis_16t.selected_indices);
    // MIS picked n0_legal (0), n1_illegal (1) due to INT64_MAX GPU priority, and n2_legal (3).
    CHECK(std::find(mis_1t.selected_indices.begin(), mis_1t.selected_indices.end(), 1) !=
          mis_1t.selected_indices.end());

    SECTION("without fallback: illegal candidate is rejected and rolled back, 0 DRC, legal nets copper_connected") {
        const CommitResult commit = commit_advisory_mis(board, opt, base, candidates, mis_1t);
        CHECK(commit.report.final_violations == 0);
        CHECK(verify_routes(board, commit.committed, opt).empty());
        CHECK(commit.report.committed_count == 2);
        CHECK(commit.report.clearance_rejected_count == 1);
        REQUIRE(commit.rejected_candidates.size() == 1);
        CHECK(commit.rejected_candidates[0].candidate_index == 1);
        CHECK(commit.rejected_candidates[0].violation_count > 0);
        CHECK(commit.committed.connections_routed == 2);
        CHECK(commit.committed.nets_complete == 2);
        CHECK(copper_connected(board, commit.committed, 0));
        CHECK_FALSE(copper_connected(board, commit.committed, 1));
        CHECK(copper_connected(board, commit.committed, 2));
    }

    SECTION("with fallback_on_reject: Net 1 recovers legal candidate, 0 DRC, all 3 nets copper_connected") {
        CommitOptions co;
        co.fallback_on_reject = true;
        const CommitResult commit = commit_advisory_mis(board, opt, base, candidates, mis_1t, co);
        CHECK(commit.report.final_violations == 0);
        CHECK(verify_routes(board, commit.committed, opt).empty());
        CHECK(commit.report.committed_count == 3);
        CHECK(commit.report.clearance_rejected_count == 1);
        CHECK(commit.committed.connections_routed == 3);
        CHECK(commit.committed.nets_complete == 3);
        CHECK(copper_connected(board, commit.committed, 0));
        CHECK(copper_connected(board, commit.committed, 1));
        CHECK(copper_connected(board, commit.committed, 2));
    }

    SECTION("malformed candidate payloads and crafted MisResult indices are safely rejected") {
        std::vector<MisCandidateRoute> bad_cands;
        // 0: invalid net_id
        bad_cands.push_back({{99, 0}, n0_legal.route, {}});
        // 1: invalid wire layer
        MisCandidateRoute bad_layer = n0_legal;
        bad_layer.route.wires[0].layer = 9;
        bad_cands.push_back(bad_layer);
        // 2: non-positive width
        MisCandidateRoute bad_width = n0_legal;
        bad_width.route.wires[0].width = 0.0;
        bad_cands.push_back(bad_width);
        // 3: wire with < 2 points
        MisCandidateRoute bad_pts = n0_legal;
        bad_pts.route.wires[0].pts = {{3000, 4000}};
        bad_cands.push_back(bad_pts);
        // 4: NaN coordinate
        MisCandidateRoute bad_nan = n0_legal;
        bad_nan.route.wires[0].pts[1].x = std::numeric_limits<double>::quiet_NaN();
        bad_cands.push_back(bad_nan);
        // 5: invalid via padstack
        MisCandidateRoute bad_via_ps = n0_legal;
        bad_via_ps.route.vias.push_back({99, {5000, 4000}});
        bad_cands.push_back(bad_via_ps);
        // 6: NaN via coordinate
        MisCandidateRoute bad_via_pos = n0_legal;
        bad_via_pos.route.vias.push_back({0, {std::numeric_limits<double>::quiet_NaN(), 4000}});
        bad_cands.push_back(bad_via_pos);
        // 7 & 8: two legal candidates for net 0 -> second rejected as duplicate net in crafted MisResult
        MisCandidateRoute dup_a = n0_legal;
        dup_a.key = {0, 0};
        MisCandidateRoute dup_b = n0_legal;
        dup_b.key = {0, 1};
        bad_cands.push_back(dup_a);
        bad_cands.push_back(dup_b);

        MisResult crafted;
        crafted.selected_indices = {-1, 999, 0, 1, 2, 3, 4, 5, 6, 7, 8};
        const CommitResult cr = commit_advisory_mis(board, opt, base, bad_cands, crafted);
        CHECK(cr.report.final_violations == 0);
        CHECK(cr.report.committed_count == 1);
        CHECK(cr.report.clearance_rejected_count == 10);
        CHECK(verify_routes(board, cr.committed, opt).empty());
        CHECK(copper_connected(board, cr.committed, 0));
    }

    SECTION("geometric conflict graph handles different layers and via hole-to-hole spacing") {
        MisCandidateRoute top_wire;
        top_wire.key = {0, 0};
        top_wire.route = make_straight_route(0, 250.0, {3000, 4000}, {10000, 4000});

        MisCandidateRoute bot_wire;
        bot_wire.key = {1, 0};
        bot_wire.route = make_straight_route(1, 250.0, {3000, 4000}, {10000, 4000});

        MisCandidateRoute via_a;
        via_a.key = {0, 1};
        via_a.route.vias.push_back({0, {6000, 6000}});

        MisCandidateRoute via_b;
        via_b.key = {2, 0};
        via_b.route.vias.push_back({0, {6100, 6000}});  // 100 um apart -> violates via & hole-to-hole

        const MisConflictGraph g2 =
            build_conflict_graph_from_candidates(board, {top_wire, bot_wire, via_a, via_b}, opt);
        // top_wire (0) and bot_wire (1) on different layers do NOT conflict.
        bool has_0_1 = false;
        bool has_2_3 = false;
        for (const auto& [u, v] : g2.edges) {
            if ((u == 0 && v == 1) || (u == 1 && v == 0)) has_0_1 = true;
            if ((u == 2 && v == 3) || (u == 3 && v == 2)) has_2_3 = true;
        }
        CHECK_FALSE(has_0_1);
        CHECK(has_2_3);
    }
}

TEST_CASE("gpu_mis: bulk 4,096-candidate >= 10,000-edge chunked MIS is deterministic (1t == 16t) with telemetry JSON",
          "[gpu_mis][scale]") {
    const MisConflictGraph g = build_bulk_graph(1024, 4, 14000, 20261215u);
    REQUIRE(g.keys.size() == 4096);

    std::vector<CandidateMetrics> metrics;
    metrics.reserve(g.keys.size());
    for (std::size_t i = 0; i < g.keys.size(); ++i) {
        CandidateMetrics m;
        m.key = g.keys[i];
        m.wire_length_nm = 5'000'000 + static_cast<std::int64_t>((i * 7919u) % 4'000'000u);
        m.via_count = static_cast<std::int32_t>(i % 4);
        m.bend_count = static_cast<std::int32_t>((i * 3) % 7);
        m.congestion_cost_fp = static_cast<std::int32_t>(i % 11);
        m.priority_bonus_fp = static_cast<std::int32_t>((i % 32 == 0) ? 500 : 0);
        metrics.push_back(m);
    }
    const auto scores = score_candidates_fixed_point(metrics);

    MisOptions opt_1t;
    opt_1t.threads = 1;
    opt_1t.use_chunked_dispatch = true;
    opt_1t.chunking.max_chunk_candidates = 512;
    opt_1t.chunking.max_chunk_edges = 4096;
    opt_1t.chunking.tdr_limit_ms = 250;

    MisOptions opt_16t = opt_1t;
    opt_16t.threads = 16;

    const MisResult r1 = select_conflict_mis(g, scores, {}, opt_1t);
    const MisResult r16 = select_conflict_mis(g, scores, {}, opt_16t);

    CHECK(r1.report.candidate_count == 4096);
    CHECK(r1.report.edge_count >= 10000);
    CHECK(r1.report.chunk_count >= 8);
    CHECK(r1.report.max_chunk_candidates_observed <= 512);
    CHECK(r1.report.max_chunk_edges_observed <= 4096);
    CHECK(r1.report.max_chunk_estimated_ms <= 250);
    CHECK(r1.report.tdr_guard_satisfied);
    CHECK(r1.report.luby_rounds > 0);
    CHECK(r1.report.selected_count > 0);
    CHECK(r1.report.independent_verified);
    CHECK(r1.report.maximal_verified);
    CHECK(verify_mis_independent(g, r1.selected_indices));
    CHECK(verify_mis_maximal(g, r1.selected_indices));

    // Exact 1t == 16t bit-identity.
    CHECK(r1.selected_indices == r16.selected_indices);
    CHECK(r1.selected_keys == r16.selected_keys);
    CHECK(r1.report.selection_hash == r16.report.selection_hash);
    CHECK(r1.report.luby_rounds == r16.report.luby_rounds);

    // Exact JSON telemetry output.
    const std::string json_1t = r1.report.to_json();
    const std::string json_16t = r16.report.to_json();
    CHECK(json_1t == json_16t);
    CHECK(json_1t.find("\"candidate_count\":4096") != std::string::npos);
    CHECK(json_1t.find("\"edge_cap_exceeded\":false") != std::string::npos);
    CHECK(json_1t.find("\"tdr_guard_satisfied\":true") != std::string::npos);
    CHECK(json_1t.find("\"independent_verified\":true") != std::string::npos);
    CHECK(json_1t.find("\"maximal_verified\":true") != std::string::npos);
    CHECK(json_1t.find("\"selection_hash\":\"0x") != std::string::npos);
}

TEST_CASE("gpu_mis: regression tests for PR #230 review findings 1-6", "[gpu_mis][review]") {
    SECTION("Finding 1: rejects candidates below net mandatory min_width floor") {
        Board board = make_three_net_board();
        const auto warnings = apply_rule_floors(board, {{RuleFloor::Target::Net, "N0", 500.0, 0.0}});
        REQUIRE(warnings.empty());
        REQUIRE(board.nets[0].min_width >= 500.0);

        RouterOptions opt = test_opts();
        RouteResult base;
        base.nets.resize(board.nets.size());
        base.connections = 3;
        for (auto& nr : base.nets) nr.connections = 1;

        MisCandidateRoute too_narrow;
        too_narrow.key = {0, 0};
        too_narrow.route = make_straight_route(0, 100.0, {3000, 4000}, {21000, 4000});

        MisCandidateRoute compliant;
        compliant.key = {0, 1};
        compliant.route = make_straight_route(0, 500.0, {3000, 4000}, {21000, 4000});

        MisResult mis;
        mis.selected_indices = {0};
        const CommitResult cr_narrow =
            commit_advisory_mis(board, opt, base, {too_narrow, compliant}, mis);
        CHECK(cr_narrow.report.committed_count == 0);
        CHECK(cr_narrow.report.clearance_rejected_count == 1);
        REQUIRE(cr_narrow.rejected_candidates.size() == 1);
        CHECK(cr_narrow.rejected_candidates[0].reason.find("min_width") != std::string::npos);

        CommitOptions fb;
        fb.fallback_on_reject = true;
        const CommitResult cr_fb =
            commit_advisory_mis(board, opt, base, {too_narrow, compliant}, mis, fb);
        CHECK(cr_fb.report.committed_count == 1);
        CHECK(cr_fb.report.final_violations == 0);
        CHECK(copper_connected(board, cr_fb.committed, 0));

        // With neckdown disabled, nominal width is enforced even when min_width == 0.
        RouterOptions no_neck = test_opts();
        no_neck.neckdown_um = 0.0;
        Board b2 = make_three_net_board();
        b2.nets[1].width = 400.0;
        MisCandidateRoute narrow_n1;
        narrow_n1.key = {1, 0};
        narrow_n1.route = make_straight_route(0, 250.0, {3000, 8000}, {21000, 8000});
        MisResult mis_n1;
        mis_n1.selected_indices = {0};
        const CommitResult cr_nn = commit_advisory_mis(b2, no_neck, base, {narrow_n1}, mis_n1);
        CHECK(cr_nn.report.committed_count == 0);
        CHECK(cr_nn.report.clearance_rejected_count == 1);
    }

    SECTION("Finding 2: rejects empty or disconnected candidates claiming connections_routed > 0") {
        Board board = make_three_net_board();
        const RouterOptions opt = test_opts();

        RouteResult base;
        base.nets.resize(board.nets.size());
        base.connections = 3;
        for (auto& nr : base.nets) nr.connections = 1;
        // Net 0 starts validly routed in base.
        base.nets[0] = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        base.connections_routed = 1;
        base.nets_complete = 1;
        REQUIRE(copper_connected(board, base, 0));

        // 0: empty candidate falsely claiming complete!
        MisCandidateRoute empty_liar;
        empty_liar.key = {0, 0};
        empty_liar.route.connections = 1;
        empty_liar.route.connections_routed = 1;

        // 1: disconnected stub stopping 1000 um short of pad A2 (21000, 4000)
        MisCandidateRoute disconnected;
        disconnected.key = {0, 1};
        disconnected.route = make_straight_route(0, 250.0, {3000, 4000}, {19000, 4000});

        // 2: invalid claimed counts (routed > connections)
        MisCandidateRoute bad_counts;
        bad_counts.key = {0, 2};
        bad_counts.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        bad_counts.route.connections = 1;
        bad_counts.route.connections_routed = 2;

        // 3: genuinely connected 2-layer route using a via for Net 1
        MisCandidateRoute via_route;
        via_route.key = {1, 0};
        via_route.route.connections = 1;
        via_route.route.connections_routed = 1;
        via_route.route.wires.push_back({0, 250.0, {{3000, 8000}, {12000, 8000}}});
        via_route.route.vias.push_back({0, {12000, 8000}});
        via_route.route.wires.push_back({1, 250.0, {{12000, 8000}, {21000, 8000}}});
        // Add B.Cu pad copper on B2 so bottom-layer wire touches it cleanly.
        board.pads[3].copper.push_back({1, Shape::circle({21000, 8000}, 400.0)});

        // Test rejecting empty liar preserves Net 0's valid base route!
        MisResult m_empty;
        m_empty.selected_indices = {0};
        const CommitResult cr_empty =
            commit_advisory_mis(board, opt, base, {empty_liar, disconnected, bad_counts, via_route}, m_empty);
        CHECK(cr_empty.report.committed_count == 0);
        CHECK(cr_empty.report.clearance_rejected_count == 1);
        CHECK(cr_empty.rejected_candidates[0].reason.find("physical copper") != std::string::npos);
        CHECK(copper_connected(board, cr_empty.committed, 0));
        CHECK(cr_empty.committed.nets[0].wires.size() == 1);

        // Test rejecting disconnected stub & bad counts, while accepting real via-connected route!
        MisResult m_mix;
        m_mix.selected_indices = {1, 2, 3};
        const CommitResult cr_mix =
            commit_advisory_mis(board, opt, base, {empty_liar, disconnected, bad_counts, via_route}, m_mix);
        CHECK(cr_mix.report.committed_count == 1);
        CHECK(cr_mix.report.clearance_rejected_count == 2);
        CHECK(copper_connected(board, cr_mix.committed, 0));
        CHECK(copper_connected(board, cr_mix.committed, 1));
        CHECK(verify_routes(board, cr_mix.committed, opt).empty());

        // Also exercise retained FixedWire + FixedVia incremental connectivity for Net 2.
        board.fixed_wires.push_back({2, 0, 250.0, {{3000, 12000}, {12000, 12000}}});
        board.fixed_vias.push_back({2, 0, {12000, 12000}});
        MisCandidateRoute inc_n2;
        inc_n2.key = {2, 0};
        inc_n2.route = make_straight_route(0, 250.0, {12000, 12000}, {21000, 12000});
        MisResult m_inc;
        m_inc.selected_indices = {0};
        const CommitResult cr_inc = commit_advisory_mis(board, opt, base, {inc_n2}, m_inc);
        CHECK(cr_inc.report.committed_count == 1);
        CHECK(cr_inc.report.final_violations == 0);
        CHECK(copper_connected(board, cr_inc.committed, 2, true));
    }

    SECTION("Finding 3: rejects any violation on touched net and proves equal-count swap & freed-allowance rejection") {
        const Board board = make_three_net_board();
        const RouterOptions opt = test_opts();

        // Base has Net 0 legally routed EXCEPT for 1 edge-clearance via at (6000, 100) (exact count == 1!).
        RouteResult base;
        base.nets.resize(board.nets.size());
        base.connections = 3;
        for (auto& nr : base.nets) nr.connections = 1;
        base.nets[0] = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        base.nets[0].vias.push_back({0, {6000, 100}});
        const auto base_viols = verify_routes(board, base, opt);
        REQUIRE(base_viols.size() == 1);

        // Case A: replacing Net 0 with a DIFFERENT 1-violation route (via moved to (12000, 100),
        // exact same violation count 1 == 1!) must be REJECTED.
        MisCandidateRoute n0_diff_illegal;
        n0_diff_illegal.key = {0, 0};
        n0_diff_illegal.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        n0_diff_illegal.route.vias.push_back({0, {12000, 100}});
        {
            RouteResult probe = base;
            probe.nets[0] = n0_diff_illegal.route;
            REQUIRE(verify_routes(board, probe, opt).size() == base_viols.size());
        }

        MisResult mis_swap;
        mis_swap.selected_indices = {0};
        const CommitResult cr_swap = commit_advisory_mis(board, opt, base, {n0_diff_illegal}, mis_swap);
        CHECK(cr_swap.report.committed_count == 0);
        CHECK(cr_swap.report.clearance_rejected_count == 1);

        // Case B: Net 0 commits a LEGAL route (fixing its 1 violation -> 0 violations), while Net 1
        // proposes a 1-violation route (via at (12000, 15900), exact same count 1 == 1 as original base!).
        // The freed baseline count MUST NOT act as an allowance for Net 1!
        MisCandidateRoute n0_legal;
        n0_legal.key = {0, 0};
        n0_legal.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});

        MisCandidateRoute n1_illegal;
        n1_illegal.key = {1, 0};
        n1_illegal.route = make_straight_route(0, 250.0, {3000, 8000}, {21000, 8000});
        n1_illegal.route.vias.push_back({0, {12000, 15900}});
        {
            RouteResult probe = base;
            probe.nets[0] = n0_legal.route;
            probe.nets[1] = n1_illegal.route;
            REQUIRE(verify_routes(board, probe, opt).size() == base_viols.size());
        }

        MisResult mis_both;
        mis_both.selected_indices = {0, 1};
        const CommitResult cr_both =
            commit_advisory_mis(board, opt, base, {n0_legal, n1_illegal}, mis_both);
        CHECK(cr_both.report.committed_count == 1);
        CHECK(cr_both.report.clearance_rejected_count == 1);
        CHECK(cr_both.report.final_violations == 0);
        CHECK(verify_routes(board, cr_both.committed, opt).empty());
        CHECK(copper_connected(board, cr_both.committed, 0));

        // Case C (Round-2 #3): Net 0's via stays fixed at (10000, 6000) while Net 1 moves its
        // too-close via from (10000, 6200) to (10200, 6000), producing the EXACT same Violation::where
        // (10000, 6000), same (net_a, net_b), and same count (1 == 1) -> must STILL be REJECTED!
        RouteResult base_pair = base;
        base_pair.nets[0] = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        base_pair.nets[0].vias.push_back({0, {10000, 6000}});
        base_pair.nets[1] = make_straight_route(0, 250.0, {3000, 8000}, {21000, 8000});
        base_pair.nets[1].vias.push_back({0, {10000, 6200}});
        const auto pair_base_v = verify_routes(board, base_pair, opt);
        REQUIRE(pair_base_v.size() == 1);

        MisCandidateRoute n1_moved_via;
        n1_moved_via.key = {1, 0};
        n1_moved_via.route = make_straight_route(0, 250.0, {3000, 8000}, {21000, 8000});
        n1_moved_via.route.vias.push_back({0, {10200, 6000}});
        {
            RouteResult probe = base_pair;
            probe.nets[1] = n1_moved_via.route;
            const auto moved_v = verify_routes(board, probe, opt);
            REQUIRE(moved_v.size() == pair_base_v.size());
            REQUIRE(moved_v[0].where.x == pair_base_v[0].where.x);
            REQUIRE(moved_v[0].where.y == pair_base_v[0].where.y);
        }
        MisResult mis_pair;
        mis_pair.selected_indices = {0};
        const CommitResult cr_pair =
            commit_advisory_mis(board, opt, base_pair, {n1_moved_via}, mis_pair);
        CHECK(cr_pair.report.committed_count == 0);
        CHECK(cr_pair.report.clearance_rejected_count == 1);
    }

    SECTION("Finding 4: negative finite raw score overflow (-1e308 * 1000 -> -Inf) saturates to INT64_MIN") {
        MisConflictGraph g;
        g.keys = {{0, 0}, {1, 0}, {2, 0}};
        g.edges = {{0, 1}};  // vertex 0 (-1e308) competes directly with vertex 1 (+1.0)

        GpuAdvisory adv;
        adv.raw_scores = {-1.0e308, 1.0, 1.0e308};
        adv.raw_score_scale = 1000.0;

        const MisResult res = select_conflict_mis(g, {0, 0, 0}, adv);
        REQUIRE(res.effective_scores.size() == 3);
        CHECK(res.effective_scores[0] == std::numeric_limits<std::int64_t>::min());
        CHECK(res.effective_scores[1] == 1000);
        CHECK(res.effective_scores[2] == std::numeric_limits<std::int64_t>::max());
        CHECK(res.report.sanitized_non_finite_scores == 0);
        // Vertex 1 (+1000) MUST beat vertex 0 (INT64_MIN)!
        CHECK(res.selected_indices == std::vector<int>{1, 2});
    }

    SECTION("Finding 5: narrow-phase conflict graph enforces symmetric via-drill-to-copper hole_clearance_um") {
        Board board = make_three_net_board();
        // Configure via padstack 0: 600 um diameter, 300 um drill.
        REQUIRE_FALSE(board.vias.empty());
        board.vias[0].diameter = 600.0;
        board.vias[0].drill = 300.0;

        RouterOptions opt = test_opts();
        opt.clearance_margin_um = 10.0;
        opt.routed_margin_um = 1.0;
        opt.hole_clearance_um = 500.0;

        // 600 um via (300 um drill) at (6000, 6000); 250 um track at y = 6700 (700 um center distance).
        // Copper gap = 700 - 300 - 125 = 275 um >= 201 um (copper OK),
        // but drill-to-copper = 700 - 125 = 575 um < 150 + 500 + 10 = 660 um (hole clearance VIOLATED!).
        MisCandidateRoute via_cand;
        via_cand.key = {0, 0};
        via_cand.route.vias.push_back({0, {6000.0, 6000.0}});

        MisCandidateRoute track_cand;
        track_cand.key = {1, 0};
        track_cand.route = make_straight_route(0, 250.0, {3000.0, 6700.0}, {10000.0, 6700.0});

        const MisConflictGraph g_vt = build_conflict_graph_from_candidates(board, {via_cand, track_cand}, opt);
        CHECK(g_vt.edges.size() == 1);

        // Symmetric order: track first, via second.
        const MisConflictGraph g_tv = build_conflict_graph_from_candidates(board, {track_cand, via_cand}, opt);
        CHECK(g_tv.edges.size() == 1);

        // Relaxing hole_clearance_um to 200 um (need = 150 + 200 + 10 = 360 <= 575) clears the conflict.
        opt.hole_clearance_um = 200.0;
        const MisConflictGraph g_ok = build_conflict_graph_from_candidates(board, {via_cand, track_cand}, opt);
        CHECK(g_ok.edges.empty());
    }

    SECTION("Finding 6: singleton chunk exceeding max_chunk_edges flags edge_cap_exceeded and unsafe TDR guard") {
        // 4-edge star: center vertex 0 connected to leaves 1, 2, 3, 4.
        MisConflictGraph star;
        star.keys = {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}};
        star.edges = {{0, 1}, {0, 2}, {0, 3}, {0, 4}};

        MisOptions mo;
        mo.use_chunked_dispatch = true;
        mo.chunking.max_chunk_candidates = 10;
        mo.chunking.max_chunk_edges = 2;  // center vertex has degree 4 > 2!
        mo.chunking.tdr_limit_ms = 2000;  // time estimate fits easily

        const MisResult res = select_conflict_mis(star, {10, 5, 5, 5, 5}, {}, mo);
        CHECK(res.report.edge_cap_exceeded);
        CHECK_FALSE(res.report.tdr_guard_satisfied);
        CHECK(res.report.max_chunk_edges_observed == 4);
        CHECK(res.report.independent_verified);
        CHECK(res.report.maximal_verified);
        const std::string j = res.report.to_json();
        CHECK(j.find("\"edge_cap_exceeded\":true") != std::string::npos);
        CHECK(j.find("\"tdr_guard_satisfied\":false") != std::string::npos);
    }
}

TEST_CASE("gpu_mis: regression tests for PR #230 Round-2 review findings", "[gpu_mis][review2]") {
    SECTION("Round-2 #1: neckdown width is confined to pad neckdown zones, not whole 18 mm tracks") {
        Board board = make_three_net_board();
        board.nets[0].width = 500.0;  // wide net on 250 um default board
        RouterOptions opt = test_opts();
        opt.neckdown_um = 1000.0;

        RouteResult base;
        base.nets.resize(board.nets.size());
        base.connections = 3;
        for (auto& nr : base.nets) nr.connections = 1;

        // Full 18 mm track at 250 um width extends far outside the 1000 um pad neckdown zones -> REJECTED!
        MisCandidateRoute full_narrow;
        full_narrow.key = {0, 0};
        full_narrow.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr_bad = commit_advisory_mis(board, opt, base, {full_narrow}, m0);
        CHECK(cr_bad.report.committed_count == 0);
        CHECK(cr_bad.report.clearance_rejected_count == 1);
        REQUIRE(cr_bad.rejected_candidates.size() == 1);
        CHECK(cr_bad.rejected_candidates[0].reason.find("neckdown") != std::string::npos);

        // Legal neckdown: 250 um stubs within 1000 um of pads A1 & A2, 500 um trunk across the middle -> ACCEPTED!
        MisCandidateRoute zoned_neck;
        zoned_neck.key = {0, 1};
        zoned_neck.route.connections = 1;
        zoned_neck.route.connections_routed = 1;
        zoned_neck.route.wires.push_back({0, 250.0, {{3000, 4000}, {3600, 4000}}});
        zoned_neck.route.wires.push_back({0, 500.0, {{3600, 4000}, {20400, 4000}}});
        zoned_neck.route.wires.push_back({0, 250.0, {{20400, 4000}, {21000, 4000}}});

        const CommitResult cr_ok = commit_advisory_mis(board, opt, base, {zoned_neck}, m0);
        CHECK(cr_ok.report.committed_count == 1);
        CHECK(cr_ok.report.final_violations == 0);
        CHECK(copper_connected(board, cr_ok.committed, 0));
    }

    SECTION("Round-2 #2 & #5: partial-span blind vias respect effective_via_span in connectivity and conflicts") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.with_via = true;
        s.comps.push_back({"SMD1", "U1", 3000, 4000});
        s.comps.push_back({"SMD1", "U2", 21000, 4000});
        s.comps.push_back({"SMD1", "V1", 3000, 8000});
        s.comps.push_back({"SMD1", "V2", 21000, 8000});
        s.nets.push_back({"N0", {"U1-1", "U2-1"}});
        s.nets.push_back({"N1", {"V1-1", "V2-1"}});
        Board board = read_dsn(make_dsn(s));

        // Add L0-L1 blind via encoded via legacy top/bot fields (top=0, bot=1, layer_from/to=-1).
        ViaPadstack blind_01;
        blind_01.name = "Blind01";
        blind_01.diameter = 500.0;
        blind_01.drill = 200.0;
        blind_01.top = 0;
        blind_01.bot = 1;
        blind_01.kind = ViaKind::Blind;
        const int blind_ps = static_cast<int>(board.vias.size());
        board.vias.push_back(blind_01);

        // Give U2 copper on L3 (B.Cu, layer 3) and L1 (layer 1) for separate tests.
        board.pads[1].copper.clear();
        board.pads[1].copper.push_back({3, Shape::circle({21000, 4000}, 400.0)});

        const RouterOptions opt = test_opts();
        RouteResult base;
        base.nets.resize(board.nets.size());
        base.connections = 2;
        for (auto& nr : base.nets) nr.connections = 1;

        // Round-2 #2a: L0 wire -> L0-L1 blind via -> L3 wire CANNOT bridge L0 to L3!
        MisCandidateRoute false_bridge;
        false_bridge.key = {0, 0};
        false_bridge.route.connections = 1;
        false_bridge.route.connections_routed = 1;
        false_bridge.route.wires.push_back({0, 250.0, {{3000, 4000}, {12000, 4000}}});
        false_bridge.route.vias.push_back({blind_ps, {12000, 4000}});
        false_bridge.route.wires.push_back({3, 250.0, {{12000, 4000}, {21000, 4000}}});

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr_false = commit_advisory_mis(board, opt, base, {false_bridge}, m0);
        CHECK(cr_false.report.committed_count == 0);
        CHECK(cr_false.report.clearance_rejected_count == 1);

        // Round-2 #2b: Retained FixedVia with L0-L1 instance override also cannot bridge to L3.
        Board board_fv = board;
        board_fv.fixed_vias.push_back({0, 0, {12000, 4000}, ViaKind::Blind, 0, 1});
        MisCandidateRoute fv_bridge;
        fv_bridge.key = {0, 1};
        fv_bridge.route.connections = 1;
        fv_bridge.route.connections_routed = 1;
        fv_bridge.route.wires.push_back({0, 250.0, {{3000, 4000}, {12000, 4000}}});
        fv_bridge.route.wires.push_back({3, 250.0, {{12000, 4000}, {21000, 4000}}});
        const CommitResult cr_fv_false = commit_advisory_mis(board_fv, opt, base, {fv_bridge}, m0);
        CHECK(cr_fv_false.report.committed_count == 0);
        CHECK(cr_fv_false.report.clearance_rejected_count == 1);

        // Round-2 #2c: L0 wire -> L0-L1 blind via -> L1 wire DOES legally connect L0 to L1!
        Board board_l1 = board;
        board_l1.pads[1].copper.clear();
        board_l1.pads[1].copper.push_back({1, Shape::circle({21000, 4000}, 400.0)});
        MisCandidateRoute true_bridge;
        true_bridge.key = {0, 2};
        true_bridge.route.connections = 1;
        true_bridge.route.connections_routed = 1;
        true_bridge.route.wires.push_back({0, 250.0, {{3000, 4000}, {12000, 4000}}});
        true_bridge.route.vias.push_back({blind_ps, {12000, 4000}});
        true_bridge.route.wires.push_back({1, 250.0, {{12000, 4000}, {21000, 4000}}});
        const CommitResult cr_true = commit_advisory_mis(board_l1, opt, base, {true_bridge}, m0);
        CHECK(cr_true.report.committed_count == 1);
        CHECK(cr_true.report.final_violations == 0);
        CHECK(copper_connected(board_l1, cr_true.committed, 0));

        // Round-2 #5: L0-L1 blind via on Net 0 directly over Net 1's L3 track has NO conflict edge!
        MisCandidateRoute blind_cand;
        blind_cand.key = {0, 0};
        blind_cand.route.vias.push_back({blind_ps, {10000, 6000}});

        MisCandidateRoute l3_track;
        l3_track.key = {1, 0};
        l3_track.route = make_straight_route(3, 250.0, {3000, 6000}, {18000, 6000});

        MisCandidateRoute l1_track;
        l1_track.key = {1, 1};
        l1_track.route = make_straight_route(1, 250.0, {3000, 6000}, {18000, 6000});

        const MisConflictGraph g_disjoint =
            build_conflict_graph_from_candidates(board, {blind_cand, l3_track}, opt);
        CHECK(g_disjoint.edges.empty());

        const MisConflictGraph g_overlap =
            build_conflict_graph_from_candidates(board, {blind_cand, l1_track}, opt);
        CHECK(g_overlap.edges.size() == 1);
    }

    SECTION("Round-2 #4: three-pad net rejects candidate lowering connections to 1") {
        BoardSpec s;
        s.w = 24000;
        s.h = 12000;
        s.layers = 2;
        s.comps.push_back({"SMD1", "P1", 3000, 6000});
        s.comps.push_back({"SMD1", "P2", 12000, 6000});
        s.comps.push_back({"SMD1", "P3", 21000, 6000});
        s.nets.push_back({"TRI", {"P1-1", "P2-1", "P3-1"}});
        const Board board = read_dsn(make_dsn(s));
        const RouterOptions opt = test_opts();

        RouteResult base;
        base.nets.resize(1);
        base.nets[0].connections = 2;
        base.connections = 2;

        // Candidate joins only P1-P2 and lowers connections from 2 to 1 to appear complete -> REJECTED!
        MisCandidateRoute lowered;
        lowered.key = {0, 0};
        lowered.route = make_straight_route(0, 250.0, {3000, 6000}, {12000, 6000});
        lowered.route.connections = 1;
        lowered.route.connections_routed = 1;

        // Candidate honestly reports connections=2, routed=2 while joining all 3 pads -> ACCEPTED!
        MisCandidateRoute full_tri;
        full_tri.key = {0, 1};
        full_tri.route = make_straight_route(0, 250.0, {3000, 6000}, {21000, 6000});
        full_tri.route.connections = 2;
        full_tri.route.connections_routed = 2;

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr_low = commit_advisory_mis(board, opt, base, {lowered, full_tri}, m0);
        CHECK(cr_low.report.committed_count == 0);
        CHECK(cr_low.report.clearance_rejected_count == 1);
        REQUIRE(cr_low.rejected_candidates.size() == 1);
        CHECK(cr_low.rejected_candidates[0].reason.find("required net connection count") !=
              std::string::npos);

        CommitOptions fb;
        fb.fallback_on_reject = true;
        const CommitResult cr_full =
            commit_advisory_mis(board, opt, base, {lowered, full_tri}, m0, fb);
        CHECK(cr_full.report.committed_count == 1);
        CHECK(cr_full.committed.nets[0].complete());
        CHECK(cr_full.committed.connections_routed == 2);
        CHECK(copper_connected(board, cr_full.committed, 0));
    }

    SECTION("Round-2 #6: conflict graph includes detail::routed_margin two-SES-unit floor") {
        Board board = make_three_net_board();
        // Set resolution to mil 10 (1 unit = 2.54 um -> 2 units = 5.08 um).
        board.resolution_unit = "mil";
        board.resolution_value = 10.0;
        board.default_clearance = 200.0;
        for (auto& n : board.nets) n.clearance = 200.0;

        RouterOptions opt = test_opts();
        opt.routed_margin_um = 1.0;
        opt.clearance_margin_um = 10.0;

        // Two 250 um tracks (radius 125 um each):
        // Center separation 453 um -> copper gap = 203 um < 205.08 um (MUST conflict!).
        MisCandidateRoute t0;
        t0.key = {0, 0};
        t0.route = make_straight_route(0, 250.0, {3000, 5000}, {18000, 5000});

        MisCandidateRoute t1_too_close;
        t1_too_close.key = {1, 0};
        t1_too_close.route = make_straight_route(0, 250.0, {3000, 5453}, {18000, 5453});

        // Center separation 456 um -> copper gap = 206 um >= 205.08 um (legal, NO conflict).
        MisCandidateRoute t1_legal;
        t1_legal.key = {1, 1};
        t1_legal.route = make_straight_route(0, 250.0, {3000, 5456}, {18000, 5456});

        const MisConflictGraph g_close =
            build_conflict_graph_from_candidates(board, {t0, t1_too_close}, opt);
        CHECK(g_close.edges.size() == 1);

        const MisConflictGraph g_ok =
            build_conflict_graph_from_candidates(board, {t0, t1_legal}, opt);
        CHECK(g_ok.edges.empty());
    }

    SECTION("Round-2 #7: single-pad and multi-pad plane fan-out semantics match router") {
        BoardSpec s;
        s.w = 20000;
        s.h = 10000;
        s.layers = 2;
        s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
        s.nets = {{"GND", {"U1-1"}}, {"PWR", {"U2-1"}}};
        s.extra_structure =
            "    (plane GND (polygon B.Cu 0  100 100  19900 100  19900 9900  100 9900)"
            " (window (polygon B.Cu 0  3500 3500  6500 3500  6500 6500  3500 6500)))\n";
        Board board = read_dsn(make_dsn(s));
        const int gnd = board.net_index("GND");
        REQUIRE(gnd >= 0);

        RouterOptions opt = test_opts();
        opt.skip_nets = {"GND"};
        opt.plane_fanout_um = 3000.0;

        RouteResult base;
        base.nets.resize(board.nets.size());

        // 1. Single-pad legal fan-out: F.Cu stub from U1 (5000,5000) to (7000,5000) + via into B.Cu pour.
        MisCandidateRoute gnd_ok;
        gnd_ok.key = {gnd, 0};
        gnd_ok.route.connections = 1;
        gnd_ok.route.connections_routed = 1;
        gnd_ok.route.wires.push_back({0, 250.0, {{5000, 5000}, {7000, 5000}}});
        gnd_ok.route.vias.push_back({0, {7000, 5000}});

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr_gnd_ok = commit_advisory_mis(board, opt, base, {gnd_ok}, m0);
        CHECK(cr_gnd_ok.report.committed_count == 1);
        CHECK(cr_gnd_ok.report.final_violations == 0);
        CHECK(cr_gnd_ok.committed.nets[static_cast<std::size_t>(gnd)].complete());

        // 2. Single-pad illegal fan-out: via placed INSIDE the plane window at (5500, 5000) -> REJECTED!
        MisCandidateRoute gnd_in_window;
        gnd_in_window.key = {gnd, 1};
        gnd_in_window.route.connections = 1;
        gnd_in_window.route.connections_routed = 1;
        gnd_in_window.route.wires.push_back({0, 250.0, {{5000, 5000}, {5500, 5000}}});
        gnd_in_window.route.vias.push_back({0, {5500, 5000}});

        const CommitResult cr_gnd_win = commit_advisory_mis(board, opt, base, {gnd_in_window}, m0);
        CHECK(cr_gnd_win.report.committed_count == 0);
        CHECK(cr_gnd_win.report.clearance_rejected_count == 1);

        // 3. Multi-pad fan-out into a planned power plane zone (independent stubs, pads not joined on F.Cu).
        BoardSpec s2;
        s2.w = 20000;
        s2.h = 10000;
        s2.layers = 2;
        s2.comps = {{"SMD1", "P1", 4000, 5000}, {"SMD1", "P2", 16000, 5000}};
        s2.nets = {{"VCC", {"P1-1", "P2-1"}}};
        const Board b2 = read_dsn(make_dsn(s2));
        RouteResult base_planned;
        base_planned.nets.resize(1);
        PlannedPlaneZone pz;
        pz.net_name = "VCC";
        pz.layer_name = "B.Cu";
        pz.outline_dsn = {{500, 500}, {19500, 500}, {19500, 9500}, {500, 9500}};
        base_planned.power_planes.zones.push_back(pz);

        MisCandidateRoute vcc_fanout;
        vcc_fanout.key = {0, 0};
        vcc_fanout.route.connections = 2;
        vcc_fanout.route.connections_routed = 2;
        vcc_fanout.route.wires.push_back({0, 250.0, {{4000, 5000}, {5500, 5000}}});
        vcc_fanout.route.vias.push_back({0, {5500, 5000}});
        vcc_fanout.route.wires.push_back({0, 250.0, {{16000, 5000}, {14500, 5000}}});
        vcc_fanout.route.vias.push_back({0, {14500, 5000}});

        const CommitResult cr_planned =
            commit_advisory_mis(b2, test_opts(), base_planned, {vcc_fanout}, m0);
        CHECK(cr_planned.report.committed_count == 1);
        CHECK(cr_planned.report.final_violations == 0);
        CHECK(cr_planned.committed.connections == 2);
        CHECK(cr_planned.committed.connections_routed == 2);
        CHECK(cr_planned.committed.nets_to_route == 1);
        CHECK(cr_planned.committed.nets_complete == 1);
        CHECK(cr_planned.committed.nets[0].complete());
    }

    SECTION("Round-2 #8: non-finite wire length saturates to INT64_MAX (worst priority, not 0)") {
        NetRoute nan_route =
            make_straight_route(0, 250.0, {0, 0}, {std::numeric_limits<double>::quiet_NaN(), 0});
        NetRoute inf_route =
            make_straight_route(0, 250.0, {0, 0}, {std::numeric_limits<double>::infinity(), 0});
        NetRoute valid_route = make_straight_route(0, 250.0, {0, 0}, {10000, 0});

        const auto m_nan = candidate_metrics_from_route(0, 0, nan_route);
        const auto m_inf = candidate_metrics_from_route(0, 1, inf_route);
        const auto m_ok = candidate_metrics_from_route(0, 2, valid_route);

        CHECK(m_nan.wire_length_nm == std::numeric_limits<std::int64_t>::max());
        CHECK(m_inf.wire_length_nm == std::numeric_limits<std::int64_t>::max());
        const auto scores = score_candidates_fixed_point({m_nan, m_inf, m_ok});
        CHECK(scores[2] > scores[0]);
        CHECK(scores[2] > scores[1]);
    }

    SECTION("Round-2 #9: chunked MIS matches unchunked global MIS exactly across split edges") {
        // Direct Copilot split-adjacent-pair regression:
        MisConflictGraph pair;
        pair.keys = {{0, 0}, {1, 0}};
        pair.edges = {{0, 1}};
        const std::vector<std::int64_t> pair_scores = {0, 1000};

        MisOptions unchunked;
        unchunked.use_chunked_dispatch = false;
        MisOptions chunked_1;
        chunked_1.use_chunked_dispatch = true;
        chunked_1.chunking.max_chunk_candidates = 1;

        const auto r_global = select_conflict_mis(pair, pair_scores, {}, unchunked);
        const auto r_chunk1 = select_conflict_mis(pair, pair_scores, {}, chunked_1);
        CHECK(r_global.selected_indices == std::vector<int>{1});
        CHECK(r_chunk1.selected_indices == r_global.selected_indices);
        CHECK(r_chunk1.report.selection_hash == r_global.report.selection_hash);

        // General invariance on a larger multi-chunk graph with cross-chunk edges:
        const MisConflictGraph g = build_bulk_graph(64, 3, 500, 99123u);
        std::vector<std::int64_t> sc(g.keys.size());
        for (std::size_t i = 0; i < sc.size(); ++i) {
            sc[i] = static_cast<std::int64_t>((i * 48271u) % 10000u);
        }
        MisOptions chunked_7;
        chunked_7.use_chunked_dispatch = true;
        chunked_7.chunking.max_chunk_candidates = 7;
        chunked_7.threads = 4;

        const auto rg = select_conflict_mis(g, sc, {}, unchunked);
        const auto rc1 = select_conflict_mis(g, sc, {}, chunked_1);
        const auto rc7 = select_conflict_mis(g, sc, {}, chunked_7);
        CHECK(rc1.selected_indices == rg.selected_indices);
        CHECK(rc7.selected_indices == rg.selected_indices);
        CHECK(rc1.report.selection_hash == rg.report.selection_hash);
        CHECK(rc7.report.selection_hash == rg.report.selection_hash);
        CHECK(rc7.report.luby_rounds == rg.report.luby_rounds);
    }
}

namespace {
struct GroupingFacet : std::numpunct<char> {
    char do_thousands_sep() const override { return ','; }
    std::string do_grouping() const override { return "\3"; }
};

struct GlobalLocaleGuard {
    std::locale prev;
    explicit GlobalLocaleGuard(const std::locale& next) : prev(std::locale::global(next)) {}
    ~GlobalLocaleGuard() { std::locale::global(prev); }
};
}  // namespace

TEST_CASE("gpu_mis: regression tests for PR #230 Round-3 review findings", "[gpu_mis][review3]") {
    SECTION("Round-3 #1: unwritable 1-point fixed wire cannot bridge pads") {
        Board board = make_three_net_board();
        // Huge 1-point fixed wire dot centered between A1 (3000,4000) and A2 (21000,4000)
        // that would geometrically touch both pads if treated as a capsule, but write_ses drops pts.size() < 2.
        board.fixed_wires.push_back({0, 0, 20000.0, {{12000, 4000}}});

        RouteResult base;
        base.nets.resize(board.nets.size());
        MisCandidateRoute empty_claim;
        empty_claim.key = {0, 0};
        empty_claim.route.connections = 1;
        empty_claim.route.connections_routed = 1;

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, test_opts(), base, {empty_claim}, m0);
        CHECK(cr.report.committed_count == 0);
        CHECK(cr.report.clearance_rejected_count == 1);
        REQUIRE(cr.rejected_candidates.size() == 1);
        CHECK(cr.rejected_candidates[0].reason.find("physical copper") != std::string::npos);
    }

    SECTION("Round-3 #2: validates SES-quantized geometry before connectivity, width, and commit") {
        Board board = make_three_net_board();
        // Default resolution is um 10 (10 ticks/um = 0.1 um resolution).
        REQUIRE(board.units_per_um() == 10.0);
        // Pad A1 at (3000, 4000) with circular copper of radius 400 um.
        board.pads[0].copper = {{0, Shape::circle({3000.0, 4000.0}, 400.0)}};

        RouteResult base;
        base.nets.resize(board.nets.size());
        MisResult m0;
        m0.selected_indices = {0};

        // 2a: Contact gap after SES rounding: width 250.102 um -> 250.1 um (r=125.05 um),
        // start 3525.051 um -> 3525.1 um (offset 525.1 um -> gap 0.05 um > kZeroGap -> REJECTED!).
        MisCandidateRoute pre_ses_touch;
        pre_ses_touch.key = {0, 0};
        pre_ses_touch.route =
            make_straight_route(0, 250.102, {3525.051, 4000.0}, {21000.0, 4000.0});
        const CommitResult cr_gap =
            commit_advisory_mis(board, test_opts(), base, {pre_ses_touch}, m0);
        CHECK(cr_gap.report.committed_count == 0);
        CHECK(cr_gap.report.clearance_rejected_count == 1);

        // 2b: Width floor after SES rounding: floor 250.04 um, candidate width 250.04 um ->
        // rounds to 250.0 um < 250.04 um -> REJECTED!
        Board board_wf = board;
        board_wf.nets[0].min_width = 250.04;
        MisCandidateRoute pre_ses_width;
        pre_ses_width.key = {0, 1};
        pre_ses_width.route = make_straight_route(0, 250.04, {3000.0, 4000.0}, {21000.0, 4000.0});
        const CommitResult cr_wf =
            commit_advisory_mis(board_wf, test_opts(), base, {pre_ses_width}, m0);
        CHECK(cr_wf.report.committed_count == 0);
        CHECK(cr_wf.report.clearance_rejected_count == 1);
        REQUIRE(cr_wf.rejected_candidates.size() == 1);
        CHECK(cr_wf.rejected_candidates[0].reason.find("min_width") != std::string::npos);

        // 2c: Valid candidate commits the SES-quantized width/coordinates.
        MisCandidateRoute ok_round;
        ok_round.key = {0, 2};
        ok_round.route = make_straight_route(0, 250.102, {3000.04, 4000.0}, {21000.0, 4000.0});
        const CommitResult cr_ok = commit_advisory_mis(board, test_opts(), base, {ok_round}, m0);
        CHECK(cr_ok.report.committed_count == 1);
        REQUIRE(cr_ok.committed.nets[0].wires.size() == 1);
        CHECK(cr_ok.committed.nets[0].wires[0].width == 250.1);
        CHECK(cr_ok.committed.nets[0].wires[0].pts[0].x == 3000.0);
    }

    SECTION("Round-3 #3: rejects vias on nets with Net::via == -1") {
        Board board = make_three_net_board();
        REQUIRE_FALSE(board.vias.empty());
        board.nets[0].via = -1;  // DSN restricts Net 0 from using vias

        RouteResult base;
        base.nets.resize(board.nets.size());
        MisCandidateRoute illegal_via;
        illegal_via.key = {0, 0};
        illegal_via.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        illegal_via.route.vias.push_back({0, {12000, 4000}});

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, test_opts(), base, {illegal_via}, m0);
        CHECK(cr.report.committed_count == 0);
        CHECK(cr.report.clearance_rejected_count == 1);
        REQUIRE(cr.rejected_candidates.size() == 1);
        CHECK(cr.rejected_candidates[0].reason.find("Net::via == -1") != std::string::npos);
    }

    SECTION("Round-3 #5: backdrilled through via uses raw span for conflict graph and effective span for connectivity") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.with_via = true;
        s.comps.push_back({"SMD1", "U1", 3000, 4000});
        s.comps.push_back({"SMD1", "U2", 21000, 4000});
        s.comps.push_back({"SMD1", "V1", 3000, 8000});
        s.comps.push_back({"SMD1", "V2", 21000, 8000});
        s.nets.push_back({"N0", {"U1-1", "U2-1"}});
        s.nets.push_back({"N1", {"V1-1", "V2-1"}});
        Board board = read_dsn(make_dsn(s));

        // Backdrilled through via: raw span L0-L3, backdrilled L2-L3 -> effective copper span L0-L1.
        ViaPadstack bd;
        bd.name = "ThroughBackdrill";
        bd.diameter = 500.0;
        bd.drill = 200.0;
        bd.top = 0;
        bd.bot = 3;
        bd.kind = ViaKind::Through;
        bd.backdrill_from = 2;
        bd.backdrill_to = 3;
        const int bd_ps = static_cast<int>(board.vias.size());
        board.vias.push_back(bd);

        // Conflict graph MUST emit an edge against Net 1's L3 track (matching verify_routes raw span!).
        MisCandidateRoute bd_cand;
        bd_cand.key = {0, 0};
        bd_cand.route.vias.push_back({bd_ps, {12000, 6000}});
        MisCandidateRoute l3_track;
        l3_track.key = {1, 0};
        l3_track.route = make_straight_route(3, 250.0, {3000, 6000}, {21000, 6000});

        const MisConflictGraph g =
            build_conflict_graph_from_candidates(board, {bd_cand, l3_track}, test_opts());
        CHECK(g.edges.size() == 1);

        // Connectivity MUST still use effective span (L0-L1) and reject L0 -> backdrilled via -> L3!
        board.pads[1].copper = {{3, Shape::circle({21000, 4000}, 400.0)}};
        MisCandidateRoute bd_bridge;
        bd_bridge.key = {0, 0};
        bd_bridge.route.connections = 1;
        bd_bridge.route.connections_routed = 1;
        bd_bridge.route.wires.push_back({0, 250.0, {{3000, 4000}, {12000, 4000}}});
        bd_bridge.route.vias.push_back({bd_ps, {12000, 4000}});
        bd_bridge.route.wires.push_back({3, 250.0, {{12000, 4000}, {21000, 4000}}});
        RouteResult base;
        base.nets.resize(board.nets.size());
        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, test_opts(), base, {bd_bridge}, m0);
        CHECK(cr.report.committed_count == 0);
        CHECK(cr.report.clearance_rejected_count == 1);
    }

    SECTION("Round-3 #6: plane-fanout net with all pads already on plane requires 0 connections") {
        BoardSpec s;
        s.w = 20000;
        s.h = 10000;
        s.layers = 2;
        s.comps = {{"SMD1", "U1", 5000, 5000}, {"SMD1", "U2", 15000, 5000}};
        s.nets = {{"GND", {"U1-1", "U2-1"}}};
        s.extra_structure =
            "    (plane GND (polygon F.Cu 0  100 100  19900 100  19900 9900  100 9900))\n";
        Board board = read_dsn(make_dsn(s));
        RouterOptions opt = test_opts();
        opt.skip_nets = {"GND"};

        RouteResult base;
        base.nets.resize(1);
        MisCandidateRoute zero_needed;
        zero_needed.key = {0, 0};
        zero_needed.route.connections = 0;
        zero_needed.route.connections_routed = 0;

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, opt, base, {zero_needed}, m0);
        CHECK(cr.report.committed_count == 1);
        CHECK(cr.committed.connections == 0);
        CHECK(cr.committed.connections_routed == 0);
        CHECK(cr.committed.nets_to_route == 0);
    }

    SECTION("Round-3 #7: F.Cu fanout from SMD pad to through-hole pad touching B.Cu plane validates with zero new vias") {
        BoardSpec s;
        s.w = 20000;
        s.h = 10000;
        s.layers = 2;
        // U1 is SMD on F.Cu; J1 is through-hole (copper on all layers) touching the B.Cu plane.
        s.comps = {{"SMD1", "U1", 5000, 5000}, {"TP1", "J1", 9000, 5000}};
        s.nets = {{"GND", {"U1-1", "J1-1"}}};
        s.extra_structure =
            "    (plane GND (polygon B.Cu 0  100 100  19900 100  19900 9900  100 9900))\n";
        Board board = read_dsn(make_dsn(s));
        RouterOptions opt = test_opts();
        opt.skip_nets = {"GND"};

        RouteResult base;
        base.nets.resize(1);
        MisCandidateRoute no_via_fanout;
        no_via_fanout.key = {0, 0};
        no_via_fanout.route.connections = 1;
        no_via_fanout.route.connections_routed = 1;
        no_via_fanout.route.wires.push_back({0, 250.0, {{5000, 5000}, {9000, 5000}}});
        REQUIRE(no_via_fanout.route.vias.empty());

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, opt, base, {no_via_fanout}, m0);
        CHECK(cr.report.committed_count == 1);
        CHECK(cr.report.final_violations == 0);
        CHECK(cr.committed.connections == 1);
        CHECK(cr.committed.connections_routed == 1);
        CHECK(cr.committed.nets[0].complete());
    }

    SECTION("Round-3 #8: wire crossing a plane polygon with both endpoints outside is recognized as connected") {
        BoardSpec s;
        s.w = 20000;
        s.h = 10000;
        s.layers = 2;
        s.comps = {{"SMD1", "U1", 3000, 5000}};
        s.nets = {{"GND", {"U1-1"}}};
        // Narrow B.Cu plane strip at x in [8000, 12000].
        s.extra_structure =
            "    (plane GND (polygon B.Cu 0  8000 1000  12000 1000  12000 9000  8000 9000))\n";
        Board board = read_dsn(make_dsn(s));
        RouterOptions opt = test_opts();
        opt.skip_nets = {"GND"};

        RouteResult base;
        base.nets.resize(1);
        // Via outside the strip at x=6000; B.Cu wire goes from x=6000 to x=15000 (BOTH endpoints outside strip!),
        // crossing straight across [8000, 12000].
        MisCandidateRoute cross_plane;
        cross_plane.key = {0, 0};
        cross_plane.route.connections = 1;
        cross_plane.route.connections_routed = 1;
        cross_plane.route.wires.push_back({0, 250.0, {{3000, 5000}, {6000, 5000}}});
        cross_plane.route.vias.push_back({0, {6000, 5000}});
        cross_plane.route.wires.push_back({1, 250.0, {{6000, 5000}, {15000, 5000}}});

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, opt, base, {cross_plane}, m0);
        CHECK(cr.report.committed_count == 1);
        CHECK(cr.report.final_violations == 0);
        CHECK(cr.committed.connections == 1);
        CHECK(cr.committed.connections_routed == 1);
    }

    SECTION("Round-3 #9: rejects candidate inflating connections (e.g. 1000 on a 2-pad net)") {
        const Board board = make_three_net_board();
        RouteResult base;
        base.nets.resize(board.nets.size());

        MisCandidateRoute inflated;
        inflated.key = {0, 0};
        inflated.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        inflated.route.connections = 1000;
        inflated.route.connections_routed = 1;

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, test_opts(), base, {inflated}, m0);
        CHECK(cr.report.committed_count == 0);
        CHECK(cr.report.clearance_rejected_count == 1);
        REQUIRE(cr.rejected_candidates.size() == 1);
        CHECK(cr.rejected_candidates[0].reason.find("does not match required net connection count") !=
              std::string::npos);
    }

    SECTION("Round-3 #10: GpuMisReport::to_json is immune to custom global C++ locales") {
        const std::locale grouping_loc(std::locale::classic(), new GroupingFacet());
        GlobalLocaleGuard guard(grouping_loc);

        GpuMisReport rep;
        rep.candidate_count = 4096;
        rep.edge_count = 12345;
        rep.tdr_guard_satisfied = true;
        rep.independent_verified = true;
        rep.selection_hash = 0x123456789abcdef0ULL;

        const std::string j = rep.to_json();
        CHECK(j.find("\"candidate_count\":4096,") != std::string::npos);
        CHECK(j.find("\"edge_count\":12345,") != std::string::npos);
        CHECK(j.find("4,096") == std::string::npos);
        CHECK(j.find("\"tdr_guard_satisfied\":true") != std::string::npos);
    }

    SECTION("Round-3 #11: enforce_one_per_net=false still catches same-net via conflicts while permitting wire contact") {
        const Board board = make_three_net_board();
        const RouterOptions opt = test_opts();

        // Two same-net candidates with overlapping vias on Net 0 -> MUST conflict!
        MisCandidateRoute v_a;
        v_a.key = {0, 0};
        v_a.route.vias.push_back({0, {10000, 6000}});
        MisCandidateRoute v_b;
        v_b.key = {0, 1};
        v_b.route.vias.push_back({0, {10100, 6000}});

        // Two same-net candidates with crossing wires only -> legal, NO conflict!
        MisCandidateRoute w_a;
        w_a.key = {0, 2};
        w_a.route = make_straight_route(0, 250.0, {3000, 4000}, {12000, 4000});
        MisCandidateRoute w_b;
        w_b.key = {0, 3};
        w_b.route = make_straight_route(0, 250.0, {12000, 4000}, {21000, 4000});

        const MisConflictGraph g_vias = build_conflict_graph_from_candidates(
            board, {v_a, v_b}, opt, /*enforce_one_per_net=*/false);
        CHECK(g_vias.edges.size() == 1);

        const MisConflictGraph g_wires = build_conflict_graph_from_candidates(
            board, {w_a, w_b}, opt, /*enforce_one_per_net=*/false);
        CHECK(g_wires.edges.empty());
    }

    SECTION("Round-3 #12: commit_advisory_mis rebuilds all aggregate RouteResult totals cleanly") {
        Board board = make_three_net_board();
        // Add an existing fixed wire that already connects Net 2 (C1 -> C2),
        // and place an extra off-board pad on Net 1 so off-board count is exercised.
        board.fixed_wires.push_back({2, 0, 250.0, {{3000, 12000}, {21000, 12000}}});
        Pad off_pad;
        off_pad.ref = "OFF1";
        off_pad.pin = "1";
        off_pad.net = 1;
        off_pad.pos = {-5000, 8000};
        off_pad.copper.push_back({0, Shape::circle({-5000, 8000}, 400.0)});
        const int off_idx = static_cast<int>(board.pads.size());
        board.pads.push_back(off_pad);
        board.nets[1].pads.push_back(off_idx);

        // Intentionally pass stale zeroed aggregate counters in base!
        RouteResult base;
        base.nets.resize(board.nets.size());
        base.connections = 0;
        base.nets_to_route = 0;

        MisCandidateRoute n0_ok;
        n0_ok.key = {0, 0};
        n0_ok.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        MisCandidateRoute n2_existing;
        n2_existing.key = {2, 0};
        n2_existing.route.connections = 1;
        n2_existing.route.connections_routed = 1;

        MisResult mis;
        mis.selected_indices = {0, 1};
        const CommitResult cr =
            commit_advisory_mis(board, test_opts(), base, {n0_ok, n2_existing}, mis);
        CHECK(cr.report.committed_count == 2);
        CHECK(cr.committed.connections == 3);
        CHECK(cr.committed.connections_routed == 2);
        CHECK(cr.committed.connections_existing == 1);
        CHECK(cr.committed.connections_off_board == 1);
        CHECK(cr.committed.nets_to_route == 3);
        CHECK(cr.committed.nets_complete == 2);
    }
}

TEST_CASE("gpu_mis: ODR guard coexists cleanly with conflict_sat types in one TU",
          "[gpu_mis][conflict_sat][odr]") {
    static_assert(!std::is_same_v<MisCandidateRoute, CandidateRoute>,
                  "gpu_mis::MisCandidateRoute must remain distinct from conflict_sat::CandidateRoute");
    static_assert(!std::is_same_v<MisConflictGraph, ConflictGraph>,
                  "gpu_mis::MisConflictGraph must remain distinct from conflict_sat::ConflictGraph");

    const Board board = make_three_net_board();
    const RouterOptions opt = test_opts();

    // Instantiate and exercise gpu_mis types alongside conflict_sat types in the same TU.
    MisCandidateRoute mis_cand;
    mis_cand.key = {0, 0};
    mis_cand.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
    const MisConflictGraph mis_graph = build_conflict_graph_from_candidates(board, {mis_cand}, opt);
    CHECK(mis_graph.keys.size() == 1);
    CHECK(mis_graph.edges.empty());

    CandidateRoute sat_cand;
    sat_cand.candidate_id = 0;
    sat_cand.wires.push_back({0, 250.0, {{3000, 4000}, {21000, 4000}}});
    ConflictZone zone;
    zone.nets.push_back({0, {sat_cand}, 1});
    const ConflictGraph sat_graph = build_conflict_graph(board, opt, zone);
    CHECK(sat_graph.total_vars == 1);
    CHECK(sat_graph.conflict_edges == 0);
}

TEST_CASE("gpu_mis: regression tests for PR #230 Round-4 review findings", "[gpu_mis][review4]") {
    SECTION("Round-4 #2: SES-quantized geometry applies to via diameters and retained fixed copper") {
        Board board = make_three_net_board();
        REQUIRE(board.units_per_um() == 10.0);
        // Add B.Cu pad on A2 (21000, 4000) so a 2-layer route via a via reaches A2.
        board.pads[1].copper.push_back({1, Shape::circle({21000.0, 4000.0}, 400.0)});
        // Via padstack with unrounded 600.04 um diameter -> rounds to 600.0 um (r = 300.0 um) in SES.
        ViaPadstack vp_unrounded = board.vias[0];
        vp_unrounded.name = "Via600_04";
        vp_unrounded.diameter = 600.04;
        const int v_unrounded_idx = static_cast<int>(board.vias.size());
        board.vias.push_back(vp_unrounded);
        board.nets[0].via = v_unrounded_idx;

        RouteResult base;
        base.nets.resize(board.nets.size());
        MisResult m0;
        m0.selected_indices = {0};

        // 2a: Candidate via (600.04 -> 600.0 um) at (10000, 4000) and F.Cu wire ending at
        // (10355.0, 4233.7): exact distance = hypot(355.0, 233.7) = 425.018458 um.
        // Pre-rounding: 300.02 + 125.0 = 425.02 um (touching);
        // Post-rounding: 300.0 + 125.0 = 425.0 um -> 18.5 nm gap > kZeroGap -> REJECTED!
        MisCandidateRoute via_dia_gap;
        via_dia_gap.key = {0, 0};
        via_dia_gap.route.connections = 1;
        via_dia_gap.route.connections_routed = 1;
        via_dia_gap.route.wires.push_back({0, 250.0, {{3000.0, 4000.0}, {10000.0, 4000.0}}});
        via_dia_gap.route.vias.push_back({v_unrounded_idx, {10000.0, 4000.0}});
        via_dia_gap.route.wires.push_back({1, 250.0, {{10355.0, 4233.7}, {21000.0, 4000.0}}});
        const CommitResult cr_vd =
            commit_advisory_mis(board, test_opts(), base, {via_dia_gap}, m0);
        CHECK(cr_vd.report.committed_count == 0);
        CHECK(cr_vd.report.clearance_rejected_count == 1);

        // 2b: Retained fixed wire relying on unrounded width/coord to touch pad A1 (r=400 at 3000,4000).
        Board board_fw = make_three_net_board();
        board_fw.pads[0].copper = {{0, Shape::circle({3000.0, 4000.0}, 400.0)}};
        board_fw.fixed_wires.push_back({0, 0, 250.102, {{3525.051, 4000.0}, {21000.0, 4000.0}}});
        MisCandidateRoute rely_fw;
        rely_fw.key = {0, 0};
        rely_fw.route.connections = 1;
        rely_fw.route.connections_routed = 1;
        const CommitResult cr_fw =
            commit_advisory_mis(board_fw, test_opts(), base, {rely_fw}, m0);
        CHECK(cr_fw.report.committed_count == 0);
        CHECK(cr_fw.report.clearance_rejected_count == 1);

        // 2c: Retained fixed via relying on unrounded position/diameter to touch pad A1.
        Board board_fv = make_three_net_board();
        board_fv.pads[0].copper = {{0, Shape::circle({3000.0, 4000.0}, 400.0)}};
        ViaPadstack fv_ps = board_fv.vias[0];
        fv_ps.name = "Via600_14";
        fv_ps.diameter = 600.14;  // pre-round r=300.07; SES 600.1 -> r=300.05
        const int fv_ps_idx = static_cast<int>(board_fv.vias.size());
        board_fv.vias.push_back(fv_ps);
        // Pos (3700.06, 4000.0): pre-round dist=700.06 <= 700.07; SES pos (3700.1, 4000.0) -> gap=0.05 um!
        board_fv.fixed_vias.push_back({0, fv_ps_idx, {3700.06, 4000.0}});
        board_fv.fixed_wires.push_back({0, 0, 250.0, {{3700.1, 4000.0}, {21000.0, 4000.0}}});
        const CommitResult cr_fv =
            commit_advisory_mis(board_fv, test_opts(), base, {rely_fw}, m0);
        CHECK(cr_fv.report.committed_count == 0);
        CHECK(cr_fv.report.clearance_rejected_count == 1);
    }

    SECTION("Round-4 #3: respects only_nets, only_parts, and reroute_nets selection predicate") {
        BoardSpec s;
        s.w = 20000;
        s.h = 10000;
        s.layers = 2;
        s.comps = {{"TP1", "T1", 3000, 3000},
                   {"TP1", "T2", 15000, 3000},
                   {"TP1", "T3", 3000, 7000},
                   {"TP1", "T4", 15000, 7000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}};
        const Board b = read_dsn(make_dsn(s));
        const int a = b.net_index("A");
        const int bn = b.net_index("B");
        REQUIRE(a >= 0);
        REQUIRE(bn >= 0);

        // 3a: Empty MIS commit with only_nets={"A"} preserves connections=1, nets_to_route=1, nets_not_selected=1.
        RouterOptions opt_a = test_opts();
        opt_a.only_nets = {"A"};
        const RouteResult base_a = route_board(b, opt_a);
        REQUIRE(base_a.connections == 1);
        REQUIRE(base_a.nets_to_route == 1);
        REQUIRE(base_a.nets_not_selected == 1);

        const CommitResult cr_empty = commit_advisory_mis(b, opt_a, base_a, {}, MisResult{});
        CHECK(cr_empty.committed.connections == 1);
        CHECK(cr_empty.committed.nets_to_route == 1);
        CHECK(cr_empty.committed.nets_not_selected == 1);
        CHECK(cr_empty.committed.nets[static_cast<std::size_t>(bn)].connections == 0);

        // 3b: Candidate targeting unselected net B is rejected.
        MisCandidateRoute cand_b;
        cand_b.key = {bn, 0};
        cand_b.route = make_straight_route(0, 250.0, {3000, 7000}, {15000, 7000});
        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr_rej = commit_advisory_mis(b, opt_a, base_a, {cand_b}, m0);
        CHECK(cr_rej.report.committed_count == 0);
        CHECK(cr_rej.report.clearance_rejected_count == 1);
        REQUIRE(cr_rej.rejected_candidates.size() == 1);
        CHECK(cr_rej.rejected_candidates[0].reason.find("only_nets/only_parts") != std::string::npos);

        // 3c: only_parts={"T4"} selects B only; reroute_nets={"B"} overrides only_nets={"A"} to select both.
        RouterOptions opt_part = test_opts();
        opt_part.only_parts = {"T4"};
        RouteResult blank;
        blank.nets.resize(b.nets.size());
        const CommitResult cr_part = commit_advisory_mis(b, opt_part, blank, {cand_b}, m0);
        CHECK(cr_part.report.committed_count == 1);
        CHECK(cr_part.committed.connections == 1);
        CHECK(cr_part.committed.nets_to_route == 1);
        CHECK(cr_part.committed.nets_not_selected == 1);

        RouterOptions opt_reroute = opt_a;
        opt_reroute.reroute_nets = {"B"};
        const CommitResult cr_rr = commit_advisory_mis(b, opt_reroute, blank, {cand_b}, m0);
        CHECK(cr_rr.report.committed_count == 1);
        CHECK(cr_rr.committed.connections == 2);
        CHECK(cr_rr.committed.nets_to_route == 2);
        CHECK(cr_rr.committed.nets_not_selected == 0);
    }

    SECTION("Round-4 #4: DSN plane on-plane status checks physical pad-copper overlap including windows") {
        BoardSpec s;
        s.w = 20000;
        s.h = 10000;
        s.layers = 2;
        s.comps = {{"SMD1", "U1", 5000, 5000}};
        s.nets = {{"GND", {"U1-1"}}};
        // F.Cu plane with a cutout window around U1 (5000, 5000): pad is on F.Cu, yet INSIDE the window!
        s.extra_structure =
            "    (plane GND (polygon F.Cu 0  100 100  19900 100  19900 9900  100 9900)"
            " (window (polygon F.Cu 0  3500 3500  6500 3500  6500 6500  3500 6500)))\n";
        const Board board = read_dsn(make_dsn(s));
        RouterOptions opt = test_opts();
        opt.skip_nets = {"GND"};
        opt.plane_fanout_um = 3000.0;

        RouteResult base;
        base.nets.resize(1);
        MisResult m0;
        m0.selected_indices = {0};

        // Empty candidate claiming 0 required connections MUST be rejected!
        MisCandidateRoute empty_zero;
        empty_zero.key = {0, 0};
        empty_zero.route.connections = 0;
        empty_zero.route.connections_routed = 0;
        const CommitResult cr_empty = commit_advisory_mis(board, opt, base, {empty_zero}, m0);
        CHECK(cr_empty.report.committed_count == 0);
        CHECK(cr_empty.report.clearance_rejected_count == 1);
        CHECK(cr_empty.committed.connections == 1);

        // F.Cu bridge from pad (5000, 5000) across the window edge into F.Cu pour at (7000, 5000) commits!
        MisCandidateRoute bridge_ok;
        bridge_ok.key = {0, 1};
        bridge_ok.route.connections = 1;
        bridge_ok.route.connections_routed = 1;
        bridge_ok.route.wires.push_back({0, 250.0, {{5000, 5000}, {7000, 5000}}});
        const CommitResult cr_ok = commit_advisory_mis(board, opt, base, {bridge_ok}, m0);
        CHECK(cr_ok.report.committed_count == 1);
        CHECK(cr_ok.committed.connections == 1);
        CHECK(cr_ok.committed.connections_routed == 1);
        CHECK(cr_ok.committed.nets[0].complete());
    }

    SECTION("Round-4 #5: rejects candidate under-reporting connections_routed below physical connectivity") {
        const Board board = make_three_net_board();
        RouteResult base;
        base.nets.resize(board.nets.size());

        MisCandidateRoute under_report;
        under_report.key = {0, 0};
        under_report.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        under_report.route.connections = 1;
        under_report.route.connections_routed = 0;  // physically connected, falsely reports 0!

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, test_opts(), base, {under_report}, m0);
        CHECK(cr.report.committed_count == 0);
        CHECK(cr.report.clearance_rejected_count == 1);
        REQUIRE(cr.rejected_candidates.size() == 1);
        CHECK(cr.rejected_candidates[0].reason.find("under-reports physical copper") !=
              std::string::npos);
    }

    SECTION("Round-4 #8: enforce_one_per_net=false applies adjacent-microvia stack/stagger rules") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.with_via = true;
        s.comps = {{"SMD1", "U1", 3000, 4000}, {"SMD1", "U2", 21000, 4000}};
        s.nets = {{"N0", {"U1-1", "U2-1"}}};
        Board board = read_dsn(make_dsn(s));

        ViaPadstack m01;
        m01.name = "Micro01";
        m01.diameter = 250.0;
        m01.drill = 100.0;
        m01.top = 0;
        m01.bot = 1;
        m01.kind = ViaKind::Micro;
        ViaPadstack m12 = m01;
        m12.name = "Micro12";
        m12.top = 1;
        m12.bot = 2;
        const int ps01 = static_cast<int>(board.vias.size());
        board.vias.push_back(m01);
        const int ps12 = static_cast<int>(board.vias.size());
        board.vias.push_back(m12);

        MisCandidateRoute c01;
        c01.key = {0, 0};
        c01.route.vias.push_back({ps01, {10000.0, 6000.0}});
        MisCandidateRoute c12_aligned;
        c12_aligned.key = {0, 1};
        c12_aligned.route.vias.push_back({ps12, {10000.0, 6000.0}});

        // Stacking permitted: aligned adjacent L0-L1 + L1-L2 microvias MUST NOT conflict.
        board.via_span_rules.allow_stacked_microvias = true;
        board.via_span_rules.max_stacked_microvias = 2;
        const MisConflictGraph g_stack_ok =
            build_conflict_graph_from_candidates(board, {c01, c12_aligned}, test_opts(), false);
        CHECK(g_stack_ok.edges.empty());

        // Stacking forbidden: aligned adjacent microvias MUST conflict.
        board.via_span_rules.allow_stacked_microvias = false;
        const MisConflictGraph g_stack_ban =
            build_conflict_graph_from_candidates(board, {c01, c12_aligned}, test_opts(), false);
        CHECK(g_stack_ban.edges.size() == 1);

        // Configured stagger distance (800 um > ordinary hole spacing): 600 um conflicts, 850 um passes.
        board.via_span_rules.min_stagger_um = 800.0;
        MisCandidateRoute c12_close;
        c12_close.key = {0, 2};
        c12_close.route.vias.push_back({ps12, {10600.0, 6000.0}});
        MisCandidateRoute c12_far;
        c12_far.key = {0, 3};
        c12_far.route.vias.push_back({ps12, {10850.0, 6000.0}});
        CHECK(build_conflict_graph_from_candidates(board, {c01, c12_close}, test_opts(), false)
                  .edges.size() == 1);
        CHECK(build_conflict_graph_from_candidates(board, {c01, c12_far}, test_opts(), false)
                  .edges.empty());
    }

    SECTION("Round-4 #9: RAII worker pool keeps multi-threaded MIS identical to single-threaded") {
        const MisConflictGraph g = build_bulk_graph(128, 2, 600, 424242u);
        std::vector<std::int64_t> sc(g.keys.size());
        for (std::size_t i = 0; i < sc.size(); ++i) sc[i] = static_cast<std::int64_t>(i * 17u % 997u);
        MisOptions o1;
        o1.threads = 1;
        MisOptions o8;
        o8.threads = 8;
        const MisResult r1 = select_conflict_mis(g, sc, {}, o1);
        const MisResult r8 = select_conflict_mis(g, sc, {}, o8);
        CHECK(r1.selected_indices == r8.selected_indices);
        CHECK(r1.report.selection_hash == r8.report.selection_hash);
    }

    SECTION("Round-4 #10: conflict graph uses SES-quantized routes matching commit_advisory_mis") {
        const Board board = make_three_net_board();
        REQUIRE(board.units_per_um() == 10.0);
        const RouterOptions opt = test_opts();  // default_clearance=200 + routed_margin=1.0 -> 201.0 um
        // Pre-rounding: width=250.051, dy=451.098 -> gap=201.047 um (>= 201.0 um).
        // Post-SES rounding: width=250.1, y=5000.1 & 5451.1 (dy=451.0) -> gap=200.9 um (< 201.0 um)!
        MisCandidateRoute c0;
        c0.key = {0, 0};
        c0.route = make_straight_route(0, 250.051, {3000.0, 5000.051}, {21000.0, 5000.051});
        MisCandidateRoute c1;
        c1.key = {1, 0};
        c1.route = make_straight_route(0, 250.051, {3000.0, 5451.149}, {21000.0, 5451.149});

        const MisConflictGraph g = build_conflict_graph_from_candidates(board, {c0, c1}, opt);
        CHECK(g.edges.size() == 1);
    }

    SECTION("Round-4 #11: conflict graph catches layer-aware shared claimable solder-mask apertures") {
        Board board = make_three_net_board();
        const RouterOptions opt = test_opts();
        // Wide claimable F.Cu solder-mask aperture spanning y in [3800, 8200], x in [9000, 13000].
        // Net 0 at y=4000 and Net 1 at y=8000 are 4000 um apart (far beyond copper clearance!).
        Keepout mask_ko;
        mask_ko.kind = Keepout::Kind::Mask;
        mask_ko.layer = 0;  // F.Cu only
        mask_ko.shape = Shape::rect(9000.0, 3800.0, 13000.0, 8200.0);
        mask_ko.clearance = 50.0;
        mask_ko.via_clearance = 100.0;
        mask_ko.claimable = true;
        mask_ko.name = "claimable_aperture";
        board.keepouts.push_back(mask_ko);

        MisCandidateRoute n0_fcu;
        n0_fcu.key = {0, 0};
        n0_fcu.route = make_straight_route(0, 250.0, {3000.0, 4000.0}, {21000.0, 4000.0});
        MisCandidateRoute n1_fcu;
        n1_fcu.key = {1, 0};
        n1_fcu.route = make_straight_route(0, 250.0, {3000.0, 8000.0}, {21000.0, 8000.0});
        MisCandidateRoute n1_bcu;
        n1_bcu.key = {1, 1};
        n1_bcu.route = make_straight_route(1, 250.0, {3000.0, 8000.0}, {21000.0, 8000.0});
        MisCandidateRoute n1_detour;
        n1_detour.key = {1, 2};
        n1_detour.route.connections = 1;
        n1_detour.route.connections_routed = 1;
        n1_detour.route.wires.push_back({0,
                                         250.0,
                                         {{3000.0, 8000.0},
                                          {7000.0, 8000.0},
                                          {7000.0, 11000.0},
                                          {15000.0, 11000.0},
                                          {15000.0, 8000.0},
                                          {21000.0, 8000.0}}});

        // Both F.Cu tracks claim the same mask aperture -> conflict edge despite 4000 um separation!
        CHECK(build_conflict_graph_from_candidates(board, {n0_fcu, n1_fcu}, opt).edges.size() == 1);
        // Opposite layer (B.Cu) and F.Cu detour do NOT share the F.Cu aperture -> no conflict!
        CHECK(build_conflict_graph_from_candidates(board, {n0_fcu, n1_bcu}, opt).edges.empty());
        CHECK(build_conflict_graph_from_candidates(board, {n0_fcu, n1_detour}, opt).edges.empty());
    }

    SECTION("Round-4 #12: derives and normalizes NetRoute::fanout and fanout_pads from CPU analysis") {
        BoardSpec s;
        s.w = 20000;
        s.h = 10000;
        s.layers = 2;
        s.comps = {{"SMD1", "U1", 5000, 5000}};
        s.nets = {{"GND", {"U1-1"}}};
        s.extra_structure =
            "    (plane GND (polygon B.Cu 0  100 100  19900 100  19900 9900  100 9900))\n";
        const Board board = read_dsn(make_dsn(s));
        RouterOptions opt = test_opts();
        opt.skip_nets = {"GND"};
        opt.plane_fanout_um = 3000.0;

        RouteResult base;
        base.nets.resize(1);
        // Incomplete single-pad plane candidate with default fanout=false and empty fanout_pads.
        MisCandidateRoute inc;
        inc.key = {0, 0};
        inc.route.connections = 1;
        inc.route.connections_routed = 0;
        inc.route.fanout = false;
        inc.route.fanout_pads.clear();

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, opt, base, {inc}, m0);
        CHECK(cr.report.committed_count == 1);
        CHECK(cr.committed.nets[0].fanout);
        CHECK(cr.committed.nets[0].fanout_pads == std::vector<std::uint8_t>{1});

        // Ordinary non-plane net candidate falsely setting fanout=true gets normalized to false/empty.
        const Board b3 = make_three_net_board();
        RouteResult base3;
        base3.nets.resize(b3.nets.size());
        MisCandidateRoute bogus_fanout;
        bogus_fanout.key = {0, 0};
        bogus_fanout.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        bogus_fanout.route.fanout = true;
        bogus_fanout.route.fanout_pads = {1, 1};
        const CommitResult cr3 = commit_advisory_mis(b3, test_opts(), base3, {bogus_fanout}, m0);
        CHECK(cr3.report.committed_count == 1);
        CHECK_FALSE(cr3.committed.nets[0].fanout);
        CHECK(cr3.committed.nets[0].fanout_pads.empty());
    }

    SECTION("Round-4 #13: transactional batch staging commits shift-into-freed-space and mutual swaps") {
        const Board board = make_three_net_board();
        const RouterOptions opt = test_opts();

        // 13a: Base has Net 1 routed on an obsolete detour occupying y=4000 (Net 0's straight path!).
        // Selected MIS batch moves Net 0 -> y=4000 AND Net 1 -> y=8000.
        RouteResult base_shift;
        base_shift.nets.resize(board.nets.size());
        base_shift.nets[1].connections = 1;
        base_shift.nets[1].connections_routed = 1;
        base_shift.nets[1].wires.push_back(
            {0, 250.0, {{3000, 8000}, {6000, 8000}, {6000, 4000}, {18000, 4000}, {18000, 8000}, {21000, 8000}}});
        REQUIRE(verify_routes(board, base_shift, opt).empty());

        MisCandidateRoute n0_straight;
        n0_straight.key = {0, 0};
        n0_straight.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        MisCandidateRoute n1_straight;
        n1_straight.key = {1, 0};
        n1_straight.route = make_straight_route(0, 250.0, {3000, 8000}, {21000, 8000});

        MisResult mis_pair;
        mis_pair.selected_indices = {0, 1};
        CommitOptions no_fb;
        no_fb.fallback_on_reject = false;
        const CommitResult cr_shift =
            commit_advisory_mis(board, opt, base_shift, {n0_straight, n1_straight}, mis_pair, no_fb);
        CHECK(cr_shift.report.committed_count == 2);
        CHECK(cr_shift.report.clearance_rejected_count == 0);
        CHECK(cr_shift.report.final_violations == 0);
        CHECK(copper_connected(board, cr_shift.committed, 0));
        CHECK(copper_connected(board, cr_shift.committed, 1));

        // 13b: Mutual 2-net swap cycle (Net 0 and Net 1 swap via sites (12000,6000) <-> (14000,6000))
        // combined with an illegal Net 2 route (touches board edge at y=15950).
        // Transactional clean-subset peel rejects bad Net 2 and commits the {Net 0, Net 1} swap atomically!
        Board b_swap = make_three_net_board();
        b_swap.pads[1].copper.push_back({1, Shape::circle({21000.0, 4000.0}, 400.0)});
        b_swap.pads[3].copper.push_back({1, Shape::circle({21000.0, 8000.0}, 400.0)});
        RouteResult base_cycle;
        base_cycle.nets.resize(b_swap.nets.size());
        // Base Net 0: F.Cu (3000,4000)->(12000,4000)->(12000,6000) + via(12000,6000) + B.Cu (12000,6000)->(12000,4000)->(21000,4000)
        base_cycle.nets[0].connections = 1;
        base_cycle.nets[0].connections_routed = 1;
        base_cycle.nets[0].wires.push_back({0, 250.0, {{3000, 4000}, {12000, 4000}, {12000, 6000}}});
        base_cycle.nets[0].vias.push_back({0, {12000, 6000}});
        base_cycle.nets[0].wires.push_back({1, 250.0, {{12000, 6000}, {12000, 4000}, {21000, 4000}}});
        // Base Net 1: F.Cu (3000,8000)->(14000,8000)->(14000,6000) + via(14000,6000) + B.Cu (14000,6000)->(14000,8000)->(21000,8000)
        base_cycle.nets[1].connections = 1;
        base_cycle.nets[1].connections_routed = 1;
        base_cycle.nets[1].wires.push_back({0, 250.0, {{3000, 8000}, {14000, 8000}, {14000, 6000}}});
        base_cycle.nets[1].vias.push_back({0, {14000, 6000}});
        base_cycle.nets[1].wires.push_back({1, 250.0, {{14000, 6000}, {14000, 8000}, {21000, 8000}}});
        REQUIRE(verify_routes(b_swap, base_cycle, opt).empty());

        // New Net 0 takes (14000, 6000) [blocked by Base Net 1!], New Net 1 takes (12000, 6000) [blocked by Base Net 0!].
        MisCandidateRoute swap_n0;
        swap_n0.key = {0, 0};
        swap_n0.route.connections = 1;
        swap_n0.route.connections_routed = 1;
        swap_n0.route.wires.push_back({0, 250.0, {{3000, 4000}, {14000, 4000}, {14000, 6000}}});
        swap_n0.route.vias.push_back({0, {14000, 6000}});
        swap_n0.route.wires.push_back({1, 250.0, {{14000, 6000}, {14000, 4000}, {21000, 4000}}});

        MisCandidateRoute swap_n1;
        swap_n1.key = {1, 0};
        swap_n1.route.connections = 1;
        swap_n1.route.connections_routed = 1;
        swap_n1.route.wires.push_back({0, 250.0, {{3000, 8000}, {12000, 8000}, {12000, 6000}}});
        swap_n1.route.vias.push_back({0, {12000, 6000}});
        swap_n1.route.wires.push_back({1, 250.0, {{12000, 6000}, {12000, 8000}, {21000, 8000}}});

        // Net 2 has a real board-edge DRC violation -> fails whole-batch verification!
        MisCandidateRoute bad_n2;
        bad_n2.key = {2, 0};
        bad_n2.route.connections = 1;
        bad_n2.route.connections_routed = 1;
        bad_n2.route.wires.push_back(
            {0, 250.0, {{3000, 12000}, {3000, 15950}, {21000, 15950}, {21000, 12000}}});

        MisResult mis_triple;
        mis_triple.selected_indices = {0, 1, 2};
        const CommitResult cr_cycle = commit_advisory_mis(
            b_swap, opt, base_cycle, {swap_n0, swap_n1, bad_n2}, mis_triple, no_fb);
        CHECK(cr_cycle.report.committed_count == 2);
        CHECK(cr_cycle.report.clearance_rejected_count == 1);
        CHECK(cr_cycle.report.final_violations == 0);
        CHECK(copper_connected(b_swap, cr_cycle.committed, 0));
        CHECK(copper_connected(b_swap, cr_cycle.committed, 1));

        // Clean 2-net swap without bad_n2 commits atomically in one verification pass.
        MisResult mis_swap_only;
        mis_swap_only.selected_indices = {0, 1};
        const CommitResult cr_swap_clean =
            commit_advisory_mis(b_swap, opt, base_cycle, {swap_n0, swap_n1}, mis_swap_only, no_fb);
        CHECK(cr_swap_clean.report.committed_count == 2);
        CHECK(cr_swap_clean.report.clearance_rejected_count == 0);
        CHECK(cr_swap_clean.report.final_violations == 0);
        CHECK(copper_connected(b_swap, cr_swap_clean.committed, 0));
        CHECK(copper_connected(b_swap, cr_swap_clean.committed, 1));

        // Shift + bad Net 2: clean-subset peel commits {n0_straight, n1_straight}, rejects bad_n2!
        const CommitResult cr_shift_bad = commit_advisory_mis(
            board, opt, base_shift, {n0_straight, n1_straight, bad_n2}, mis_triple, no_fb);
        CHECK(cr_shift_bad.report.committed_count == 2);
        CHECK(cr_shift_bad.report.clearance_rejected_count == 1);
        CHECK(cr_shift_bad.report.final_violations == 0);
        CHECK(copper_connected(board, cr_shift_bad.committed, 0));
        CHECK(copper_connected(board, cr_shift_bad.committed, 1));
    }
}

TEST_CASE("gpu_mis: regression tests for PR #230 Round-5 review findings", "[gpu_mis][review5]") {
    SECTION("Round-5 #3: rejects wires with no non-zero-length segment after SES quantization") {
        BoardSpec s;
        s.w = 12000;
        s.h = 8000;
        s.layers = 2;
        s.comps = {{"SMD1", "U1", 5000, 4000}, {"SMD1", "U2", 6000, 4000}};
        s.nets = {{"N0", {"U1-1", "U2-1"}}};
        Board board = read_dsn(make_dsn(s));
        REQUIRE(board.units_per_um() == 10.0);
        // Two 400 um-radius pads 1,000 um apart (200 um gap centered at x=5500):
        // a 250 um-wide point capsule at (5500, 4000) would geometrically touch both pads!
        board.pads[0].copper = {{0, Shape::circle({5000.0, 4000.0}, 400.0)}};
        board.pads[1].copper = {{0, Shape::circle({6000.0, 4000.0}, 400.0)}};

        RouteResult base;
        base.nets.resize(1);
        MisResult m0;
        m0.selected_indices = {0};

        // 3a: Identical duplicate endpoints -> REJECTED!
        MisCandidateRoute dup_pts;
        dup_pts.key = {0, 0};
        dup_pts.route.connections = 1;
        dup_pts.route.connections_routed = 1;
        dup_pts.route.wires.push_back({0, 250.0, {{5500.0, 4000.0}, {5500.0, 4000.0}}});
        const CommitResult cr_dup = commit_advisory_mis(board, test_opts(), base, {dup_pts}, m0);
        CHECK(cr_dup.report.committed_count == 0);
        CHECK(cr_dup.report.clearance_rejected_count == 1);
        REQUIRE(cr_dup.rejected_candidates.size() == 1);
        CHECK(cr_dup.rejected_candidates[0].reason.find("non-zero-length") != std::string::npos);

        // 3b: Distinct raw points collapsing to the same SES tick under 10 ticks/um -> REJECTED!
        MisCandidateRoute collapsed;
        collapsed.key = {0, 1};
        collapsed.route.connections = 1;
        collapsed.route.connections_routed = 1;
        collapsed.route.wires.push_back({0, 250.0, {{5500.01, 4000.0}, {5500.04, 4000.0}}});
        const CommitResult cr_col = commit_advisory_mis(board, test_opts(), base, {collapsed}, m0);
        CHECK(cr_col.report.committed_count == 0);
        CHECK(cr_col.report.clearance_rejected_count == 1);
        REQUIRE(cr_col.rejected_candidates.size() == 1);
        CHECK(cr_col.rejected_candidates[0].reason.find("non-zero-length") != std::string::npos);
    }

    SECTION("Round-5 #4: validates class-specific through-via selection without blocking micro/blind vias") {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.with_via = true;
        s.comps = {{"SMD1", "U1", 3000, 4000}, {"SMD1", "U2", 21000, 4000}};
        s.nets = {{"PWR", {"U1-1", "U2-1"}}};
        Board board = read_dsn(make_dsn(s));
        board.pads[1].copper.push_back({1, Shape::circle({21000.0, 4000.0}, 400.0)});
        board.pads[1].copper.push_back({3, Shape::circle({21000.0, 4000.0}, 400.0)});

        // Padstack 0 is small signal through via; padstack 1 is PWR class's larger through via;
        // padstack 2 is a supported L0-L1 microvia.
        ViaPadstack pwr_via = board.vias[0];
        pwr_via.name = "ViaPower";
        pwr_via.diameter = 800.0;
        pwr_via.drill = 400.0;
        pwr_via.top = 0;
        pwr_via.bot = 3;
        pwr_via.kind = ViaKind::Through;
        const int pwr_ps = static_cast<int>(board.vias.size());
        board.vias.push_back(pwr_via);

        ViaPadstack micro_01;
        micro_01.name = "Micro01";
        micro_01.diameter = 300.0;
        micro_01.drill = 120.0;
        micro_01.top = 0;
        micro_01.bot = 1;
        micro_01.kind = ViaKind::Micro;
        const int micro_ps = static_cast<int>(board.vias.size());
        board.vias.push_back(micro_01);

        board.nets[0].via = pwr_ps;

        RouteResult base;
        base.nets.resize(1);
        MisResult m0;
        m0.selected_indices = {0};

        // Wrong through-via class (stealing padstack 0 instead of assigned pwr_ps) -> REJECTED!
        MisCandidateRoute wrong_class;
        wrong_class.key = {0, 0};
        wrong_class.route.connections = 1;
        wrong_class.route.connections_routed = 1;
        wrong_class.route.wires.push_back({0, 250.0, {{3000, 4000}, {12000, 4000}}});
        wrong_class.route.vias.push_back({0, {12000, 4000}});
        wrong_class.route.wires.push_back({3, 250.0, {{12000, 4000}, {21000, 4000}}});
        const CommitResult cr_wrong =
            commit_advisory_mis(board, test_opts(), base, {wrong_class}, m0);
        CHECK(cr_wrong.report.committed_count == 0);
        CHECK(cr_wrong.report.clearance_rejected_count == 1);
        REQUIRE(cr_wrong.rejected_candidates.size() == 1);
        CHECK(cr_wrong.rejected_candidates[0].reason.find("assigned via class") != std::string::npos);

        // Assigned through-via class (pwr_ps) -> ACCEPTED!
        MisCandidateRoute right_class = wrong_class;
        right_class.key = {0, 1};
        right_class.route.vias[0].padstack = pwr_ps;
        const CommitResult cr_right =
            commit_advisory_mis(board, test_opts(), base, {right_class}, m0);
        CHECK(cr_right.report.committed_count == 1);
        CHECK(cr_right.report.final_violations == 0);

        // Supported L0-L1 microvia alternative -> NOT blocked by through-via class check!
        MisCandidateRoute micro_alt;
        micro_alt.key = {0, 2};
        micro_alt.route.connections = 1;
        micro_alt.route.connections_routed = 1;
        micro_alt.route.wires.push_back({0, 250.0, {{3000, 4000}, {12000, 4000}}});
        micro_alt.route.vias.push_back({micro_ps, {12000, 4000}});
        micro_alt.route.wires.push_back({1, 250.0, {{12000, 4000}, {21000, 4000}}});
        const CommitResult cr_micro =
            commit_advisory_mis(board, test_opts(), base, {micro_alt}, m0);
        CHECK(cr_micro.report.committed_count == 1);
        CHECK(cr_micro.report.final_violations == 0);
    }

    SECTION("Round-5 #5: rejects replacement reducing physical routed connectivity below base route") {
        const Board board = make_three_net_board();
        const RouterOptions opt = test_opts();

        RouteResult base;
        base.nets.resize(board.nets.size());
        base.nets[0] = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        REQUIRE(copper_connected(board, base, 0));

        // Truthful empty candidate (connections=1, connections_routed=0) must NOT erase Net 0!
        MisCandidateRoute erase_net0;
        erase_net0.key = {0, 0};
        erase_net0.route.connections = 1;
        erase_net0.route.connections_routed = 0;

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr = commit_advisory_mis(board, opt, base, {erase_net0}, m0);
        CHECK(cr.report.committed_count == 0);
        CHECK(cr.report.clearance_rejected_count == 1);
        REQUIRE(cr.rejected_candidates.size() == 1);
        CHECK(cr.rejected_candidates[0].reason.find("reduces physical routed connectivity") !=
              std::string::npos);
        CHECK(copper_connected(board, cr.committed, 0));
        CHECK(cr.committed.nets[0].wires.size() == 1);
        CHECK(cr.committed.connections_routed == 1);
    }

    SECTION("Round-5 #6: allows bounded CPU-router neckdown boundary exit while rejecting long trunks") {
        Board board = make_three_net_board();
        board.nets[0].width = 500.0;
        board.nets[0].min_width = 250.0;
        RouterOptions opt = test_opts();
        opt.neckdown_um = 800.0;
        opt.grid_um = 150.0;  // diagonal exit step ~= 212 um

        RouteResult base;
        base.nets.resize(board.nets.size());
        MisResult m0;
        m0.selected_indices = {0};

        // Pad A1 at (3000,4000), r=400 -> neck zone reaches x=4200.
        // Boundary exit segment from (3000,4000) to (4320,4000) ends 120 um outside zone (< 212 um exit step),
        // then transitions to nominal 500 um trunk up to pad A2's neck zone -> ACCEPTED!
        MisCandidateRoute boundary_exit;
        boundary_exit.key = {0, 0};
        boundary_exit.route.connections = 1;
        boundary_exit.route.connections_routed = 1;
        boundary_exit.route.wires.push_back({0, 250.0, {{3000, 4000}, {4320, 4000}}});
        boundary_exit.route.wires.push_back({0, 500.0, {{4320, 4000}, {19680, 4000}}});
        boundary_exit.route.wires.push_back({0, 250.0, {{19680, 4000}, {21000, 4000}}});

        const CommitResult cr_ok = commit_advisory_mis(board, opt, base, {boundary_exit}, m0);
        CHECK(cr_ok.report.committed_count == 1);
        CHECK(cr_ok.report.final_violations == 0);

        // Long narrow trunk extending 1,000 um past the neck zone boundary (to x=5200) -> STILL REJECTED!
        MisCandidateRoute long_exit = boundary_exit;
        long_exit.key = {0, 1};
        long_exit.route.wires[0].pts[1].x = 5200.0;
        long_exit.route.wires[1].pts[0].x = 5200.0;
        const CommitResult cr_bad = commit_advisory_mis(board, opt, base, {long_exit}, m0);
        CHECK(cr_bad.report.committed_count == 0);
        CHECK(cr_bad.report.clearance_rejected_count == 1);
    }

    SECTION("Round-5 #7: bend_count counts direction changes only, invariant to collinear subdivision") {
        NetRoute straight_2pt;
        straight_2pt.wires.push_back({0, 250.0, {{0, 0}, {10000, 0}}});

        NetRoute straight_subdiv;
        straight_subdiv.wires.push_back(
            {0, 250.0, {{0, 0}, {3000, 0}, {3000, 0}, {7000, 0}, {10000, 0}}});

        const auto m_2pt = candidate_metrics_from_route(0, 0, straight_2pt);
        const auto m_sub = candidate_metrics_from_route(0, 1, straight_subdiv);
        CHECK(m_2pt.bend_count == 0);
        CHECK(m_sub.bend_count == 0);
        CHECK(m_2pt.wire_length_nm == m_sub.wire_length_nm);
        CHECK(score_candidate_fixed_point(m_2pt) == score_candidate_fixed_point(m_sub));

        NetRoute l_simple;
        l_simple.wires.push_back({0, 250.0, {{0, 0}, {5000, 0}, {5000, 5000}}});
        NetRoute l_subdiv;
        l_subdiv.wires.push_back(
            {0, 250.0, {{0, 0}, {2500, 0}, {5000, 0}, {5000, 0}, {5000, 2500}, {5000, 5000}}});

        const auto m_l1 = candidate_metrics_from_route(0, 2, l_simple);
        const auto m_l2 = candidate_metrics_from_route(0, 3, l_subdiv);
        CHECK(m_l1.bend_count == 1);
        CHECK(m_l2.bend_count == 1);
        CHECK(score_candidate_fixed_point(m_l1) == score_candidate_fixed_point(m_l2));
    }

    SECTION("Round-5 #8: rejects serialized via diameter falling below drill-pair min_diameter_um") {
        Board board = make_three_net_board();
        REQUIRE(board.units_per_um() == 10.0);
        board.pads[1].copper.push_back({1, Shape::circle({21000.0, 4000.0}, 400.0)});
        // 600.04 um padstack passes unrounded 600.04 um drill-pair floor,
        // yet SES writes 600.0 um (< 600.04 um) -> MUST be rejected!
        board.vias[0].diameter = 600.04;
        DrillPairRule dp;
        dp.kind = ViaKind::Through;
        dp.layer_from = 0;
        dp.layer_to = 1;
        dp.min_diameter_um = 600.04;
        board.via_span_rules.drill_pairs.push_back(dp);

        RouteResult base;
        base.nets.resize(board.nets.size());
        MisCandidateRoute via_floor_fail;
        via_floor_fail.key = {0, 0};
        via_floor_fail.route.connections = 1;
        via_floor_fail.route.connections_routed = 1;
        via_floor_fail.route.wires.push_back({0, 250.0, {{3000, 4000}, {12000, 4000}}});
        via_floor_fail.route.vias.push_back({0, {12000, 4000}});
        via_floor_fail.route.wires.push_back({1, 250.0, {{12000, 4000}, {21000, 4000}}});

        MisResult m0;
        m0.selected_indices = {0};
        const CommitResult cr =
            commit_advisory_mis(board, test_opts(), base, {via_floor_fail}, m0);
        CHECK(cr.report.committed_count == 0);
        CHECK(cr.report.clearance_rejected_count == 1);
        REQUIRE(cr.rejected_candidates.size() == 1);
        CHECK(cr.rejected_candidates[0].reason.find("drill-pair minimum") != std::string::npos);

        // Rounding up to 600.1 um satisfies the 600.04 um drill-pair minimum -> ACCEPTED!
        board.vias[0].diameter = 600.06;  // SES rounds to 600.1 >= 600.04
        const CommitResult cr_ok =
            commit_advisory_mis(board, test_opts(), base, {via_floor_fail}, m0);
        CHECK(cr_ok.report.committed_count == 1);
        CHECK(cr_ok.report.final_violations == 0);
    }

    SECTION("Round-5 #9: O(V+E) incremental frontier handles 4,096-vertex equal-score path cleanly") {
        constexpr int kN = 4096;
        MisConflictGraph path;
        path.keys.reserve(kN);
        path.edges.reserve(kN - 1);
        for (int i = 0; i < kN; ++i) {
            path.keys.push_back({i, 0});
            if (i + 1 < kN) path.edges.emplace_back(i, i + 1);
        }
        const std::vector<std::int64_t> eq_scores(kN, 42);

        MisOptions opt_1t;
        opt_1t.threads = 1;
        opt_1t.use_chunked_dispatch = false;
        MisOptions opt_8t_chunked;
        opt_8t_chunked.threads = 8;
        opt_8t_chunked.use_chunked_dispatch = true;
        opt_8t_chunked.chunking.max_chunk_candidates = 512;

        const MisResult r1 = select_conflict_mis(path, eq_scores, {}, opt_1t);
        const MisResult r8 = select_conflict_mis(path, eq_scores, {}, opt_8t_chunked);

        REQUIRE(r1.selected_indices.size() == kN / 2);
        CHECK(r1.selected_indices == r8.selected_indices);
        CHECK(r1.report.selection_hash == r8.report.selection_hash);
        CHECK(r1.report.luby_rounds == kN / 2);
        CHECK(r8.report.luby_rounds == kN / 2);
        CHECK(r1.report.independent_verified);
        CHECK(r1.report.maximal_verified);
        for (int k = 0; k < kN / 2; ++k) {
            CHECK(r1.selected_indices[static_cast<std::size_t>(k)] == 2 * k);
        }
    }
}

namespace {

Board make_crossing_six_net_board() {
    BoardSpec s;
    s.w = 26000;
    s.h = 22000;
    s.layers = 2;
    s.with_via = true;
    // Three horizontal nets cross three vertical nets.
    s.comps.push_back({"SMD1", "H0A", 3000, 6000});
    s.comps.push_back({"SMD1", "H0B", 23000, 6000});
    s.comps.push_back({"SMD1", "H1A", 3000, 11000});
    s.comps.push_back({"SMD1", "H1B", 23000, 11000});
    s.comps.push_back({"SMD1", "H2A", 3000, 16000});
    s.comps.push_back({"SMD1", "H2B", 23000, 16000});

    s.comps.push_back({"SMD1", "V0A", 8000, 3000});
    s.comps.push_back({"SMD1", "V0B", 8000, 19000});
    s.comps.push_back({"SMD1", "V1A", 13000, 3000});
    s.comps.push_back({"SMD1", "V1B", 13000, 19000});
    s.comps.push_back({"SMD1", "V2A", 18000, 3000});
    s.comps.push_back({"SMD1", "V2B", 18000, 19000});

    s.nets.push_back({"NH0", {"H0A-1", "H0B-1"}});
    s.nets.push_back({"NH1", {"H1A-1", "H1B-1"}});
    s.nets.push_back({"NH2", {"H2A-1", "H2B-1"}});
    s.nets.push_back({"NV0", {"V0A-1", "V0B-1"}});
    s.nets.push_back({"NV1", {"V1A-1", "V1B-1"}});
    s.nets.push_back({"NV2", {"V2A-1", "V2B-1"}});
    return read_dsn(make_dsn(s));
}

GpuAdapterInfo make_ryzen_igpu(int ordinal) {
    GpuAdapterInfo info;
    info.ordinal = ordinal;
    info.name = "AMD Radeon(TM) Graphics";
    info.arch = "gfx1036";
    info.compute_units = 2;
    info.vram_bytes = 512ULL << 20;
    info.integrated = true;
    info.pci_bus_id = 12;
    info.pci_device_id = 0;
    info.supports_int64_atomics = true;
    return info;
}

GpuAdapterInfo make_rx9070xt(int ordinal) {
    GpuAdapterInfo info;
    info.ordinal = ordinal;
    info.name = "AMD Radeon RX 9070 XT";
    info.arch = "gfx1201:sramecc-:xnack-";
    info.compute_units = 64;
    info.vram_bytes = 16ULL << 30;
    info.integrated = false;
    info.pci_bus_id = 3;
    info.pci_device_id = 0;
    info.supports_int64_atomics = true;
    return info;
}

std::string ses_string(const Board& board, const RouteResult& res) {
    std::ostringstream os;
    write_ses(os, board, res, "test.ses", "test.dsn");
    return os.str();
}

}  // namespace

TEST_CASE("gpu_mis: capability-based discrete gfx1201 adapter selection never assumes ordinal 0",
          "[gpu_mis][phase2]") {
    SECTION("Two-adapter host with iGPU at ordinal 0 and RX 9070 XT at ordinal 1") {
        const std::vector<GpuAdapterInfo> adapters = {make_ryzen_igpu(0), make_rx9070xt(1)};
        const GpuAdapterSelection sel = select_gpu_mis_adapter(adapters);
        CHECK(sel.gpu_selected);
        CHECK_FALSE(sel.cpu_fallback);
        CHECK(sel.ordinal == 1);
        CHECK(sel.name == "AMD Radeon RX 9070 XT");
        CHECK(sel.arch == "gfx1201:sramecc-:xnack-");
        CHECK(sel.compute_units == 64);
        CHECK(sel.vram_bytes == (16ULL << 30));
        CHECK_FALSE(sel.integrated);
        CHECK(sel.selection_reason == "discrete_preferred_arch");
        CHECK(sel.adapters_probed == 2);
    }

    SECTION("Reversed ordinals (RX 9070 XT at 0, iGPU at 1) and permuted enumeration order") {
        const std::vector<GpuAdapterInfo> rev = {make_rx9070xt(0), make_ryzen_igpu(1)};
        const GpuAdapterSelection sel_rev = select_gpu_mis_adapter(rev);
        CHECK(sel_rev.gpu_selected);
        CHECK(sel_rev.ordinal == 0);
        CHECK(sel_rev.name == "AMD Radeon RX 9070 XT");
        CHECK(sel_rev.selection_reason == "discrete_preferred_arch");

        const std::vector<GpuAdapterInfo> perm = {make_rx9070xt(1), make_ryzen_igpu(0)};
        const GpuAdapterSelection sel_perm = select_gpu_mis_adapter(perm);
        CHECK(sel_perm.gpu_selected);
        CHECK(sel_perm.ordinal == 1);
        CHECK(sel_perm.selection_reason == "discrete_preferred_arch");
    }

    SECTION("Multi-discrete capability ranking and deterministic tie-breaking") {
        GpuAdapterInfo other_dgpu;
        other_dgpu.ordinal = 0;
        other_dgpu.name = "AMD Radeon RX 7900 XTX";
        other_dgpu.arch = "gfx1100";
        other_dgpu.compute_units = 96;
        other_dgpu.vram_bytes = 24ULL << 30;
        other_dgpu.integrated = false;
        other_dgpu.pci_bus_id = 1;

        // Preferred gfx1201 beats non-preferred arch even with higher CU/VRAM.
        const GpuAdapterSelection pref = select_gpu_mis_adapter({other_dgpu, make_rx9070xt(2)});
        CHECK(pref.gpu_selected);
        CHECK(pref.ordinal == 2);
        CHECK(pref.selection_reason == "discrete_preferred_arch");

        // Non-preferred discrete adapters rank by CU -> VRAM -> PCIe -> lower ordinal.
        GpuAdapterInfo smaller = other_dgpu;
        smaller.ordinal = 1;
        smaller.compute_units = 60;
        const GpuAdapterSelection by_cu = select_gpu_mis_adapter({smaller, other_dgpu});
        CHECK(by_cu.ordinal == 0);
        CHECK(by_cu.selection_reason == "discrete_capability_rank");

        GpuAdapterInfo less_vram = other_dgpu;
        less_vram.ordinal = 3;
        less_vram.vram_bytes = 12ULL << 30;
        const GpuAdapterSelection by_vram = select_gpu_mis_adapter({less_vram, other_dgpu});
        CHECK(by_vram.ordinal == 0);

        GpuAdapterInfo no_pcie = other_dgpu;
        no_pcie.ordinal = 4;
        no_pcie.pci_bus_id = -1;
        const GpuAdapterSelection by_pcie = select_gpu_mis_adapter({no_pcie, other_dgpu});
        CHECK(by_pcie.ordinal == 0);

        GpuAdapterInfo twin_a = other_dgpu;
        twin_a.ordinal = 2;
        GpuAdapterInfo twin_b = other_dgpu;
        twin_b.ordinal = 5;
        CHECK(select_gpu_mis_adapter({twin_b, twin_a}).ordinal == 2);
        CHECK(select_gpu_mis_adapter({twin_a, twin_b}).ordinal == 2);
    }

    SECTION("Integrated opt-in and CPU fallback cases") {
        // No adapters at all.
        const GpuAdapterSelection empty_sel = select_gpu_mis_adapter({});
        CHECK_FALSE(empty_sel.gpu_selected);
        CHECK(empty_sel.cpu_fallback);
        CHECK(empty_sel.ordinal == -1);
        CHECK(empty_sel.selection_reason == "cpu_fallback:no_adapters");

        // Only invalid negative ordinal.
        GpuAdapterInfo invalid = make_rx9070xt(-1);
        const GpuAdapterSelection inv_sel = select_gpu_mis_adapter({invalid});
        CHECK(inv_sel.cpu_fallback);
        CHECK(inv_sel.selection_reason == "cpu_fallback:no_valid_adapter");

        // Integrated-only host with require_discrete = true -> CPU fallback.
        const GpuAdapterSelection igpu_only = select_gpu_mis_adapter({make_ryzen_igpu(0)});
        CHECK_FALSE(igpu_only.gpu_selected);
        CHECK(igpu_only.cpu_fallback);
        CHECK(igpu_only.selection_reason == "cpu_fallback:no_discrete_adapter");

        // Discrete adapter below VRAM / CU / atomics thresholds -> CPU fallback.
        GpuAdapterInfo weak = make_rx9070xt(1);
        weak.compute_units = 4;
        CHECK(select_gpu_mis_adapter({weak}).selection_reason ==
              "cpu_fallback:below_capability_threshold");

        GpuAdapterInfo low_vram = make_rx9070xt(1);
        low_vram.vram_bytes = 256ULL << 20;
        CHECK(select_gpu_mis_adapter({low_vram}).selection_reason ==
              "cpu_fallback:below_capability_threshold");

        GpuAdapterInfo no_atomics = make_rx9070xt(1);
        no_atomics.supports_int64_atomics = false;
        CHECK(select_gpu_mis_adapter({no_atomics}).selection_reason ==
              "cpu_fallback:below_capability_threshold");

        // When integrated is explicitly allowed, discrete still outranks integrated.
        AdapterSelectorOptions allow_igpu;
        allow_igpu.require_discrete = false;
        allow_igpu.min_compute_units = 1;
        allow_igpu.min_vram_bytes = 256ULL << 20;
        GpuAdapterInfo igpu_pref = make_ryzen_igpu(0);
        igpu_pref.arch = "gfx1201";
        const GpuAdapterSelection igpu_sel = select_gpu_mis_adapter({igpu_pref}, allow_igpu);
        CHECK(igpu_sel.gpu_selected);
        CHECK(igpu_sel.selection_reason == "integrated_preferred_arch");
        const GpuAdapterSelection igpu_rank =
            select_gpu_mis_adapter({make_ryzen_igpu(0)}, allow_igpu);
        CHECK(igpu_rank.gpu_selected);
        CHECK(igpu_rank.selection_reason == "integrated_capability_rank");
        const GpuAdapterSelection dgpu_beats_igpu =
            select_gpu_mis_adapter({igpu_pref, make_rx9070xt(1)}, allow_igpu);
        CHECK(dgpu_beats_igpu.ordinal == 1);
        CHECK(dgpu_beats_igpu.selection_reason == "discrete_preferred_arch");
    }

    SECTION("GpuMisReport::to_json escapes selected_device metadata cleanly") {
        GpuMisReport rep;
        rep.selected_device.gpu_selected = true;
        rep.selected_device.cpu_fallback = false;
        rep.selected_device.ordinal = 1;
        rep.selected_device.name = "RX \"9070\" \\ XT\n\t\r\b\f\x01";
        rep.selected_device.arch = "gfx1201";
        rep.selected_device.compute_units = 64;
        rep.selected_device.vram_bytes = 16ULL << 30;
        rep.selected_device.selection_reason = "discrete_preferred_arch";
        rep.selected_device.adapters_probed = 2;

        const std::string j = rep.to_json();
        CHECK(j.find("\"selected_device\":{") != std::string::npos);
        CHECK(j.find("\"ordinal\":1") != std::string::npos);
        CHECK(j.find("\"arch\":\"gfx1201\"") != std::string::npos);
        CHECK(j.find("\"selection_reason\":\"discrete_preferred_arch\"") != std::string::npos);
        CHECK(j.find("RX \\\"9070\\\" \\\\ XT\\n\\t\\r\\b\\f\\u0001") != std::string::npos);
    }
}

TEST_CASE("GPU advice preserves the CPU order for conflicts and alternatives", "[gpu_mis][phase2]") {
    MisConflictGraph graph;
    graph.keys = {{0, 0}, {0, 1}, {1, 0}, {2, 0}};
    graph.edges = {{0, 2}, {2, 3}};
    const std::vector<std::int64_t> scores = {10, 10, 8, 7};
    MisOptions opt;
    opt.require_cpu_priority = true;
    GpuAdvisory advice;
    advice.fixed_scores = {0, 20, 30, 40};
    advice.proposed_mis = {2, 1};
    const auto result = select_conflict_mis(graph, scores, advice, opt);
    CHECK(result.report.advisory_fallback_used);
    CHECK(result.report.advisory_conflicts_rejected == 2);
    CHECK(result.effective_scores == scores);
    CHECK(result.selected_indices == std::vector<int>{0, 3});

    advice.fixed_scores = scores;
    advice.proposed_mis = {3, 0};
    const auto valid = select_conflict_mis(graph, scores, advice, opt);
    CHECK_FALSE(valid.report.advisory_fallback_used);
    CHECK(valid.report.advisory_conflicts_rejected == 0);
    CHECK(valid.selected_indices == result.selected_indices);

    const std::vector<GpuAdapterInfo> adapters = {make_rx9070xt(1)};
    opt.chunking.max_chunk_edges = 1;
    const auto blocked = dispatch_gpu_mis_advisory(graph, {}, {}, opt, {}, &adapters);
    CHECK_FALSE(blocked.hip_dispatched);
    CHECK_FALSE(blocked.tdr_guard_satisfied);
    CHECK(blocked.device.cpu_fallback);
    CHECK(blocked.fallback_reason == "cpu_fallback:chunk_limit");

    auto other = adapters;
    other.front().arch = "gfx12010";
    const auto incompatible = dispatch_gpu_mis_advisory(graph, {}, {}, opt, {}, &other);
    CHECK_FALSE(incompatible.hip_dispatched);
    CHECK(incompatible.device.cpu_fallback);
    CHECK(incompatible.fallback_reason == "cpu_fallback:unsupported_arch");
}

TEST_CASE("The checkpoint records the MIS threshold only when MIS is on", "[gpu_mis][phase2]") {
    RouterOptions opt;
    const NativeCheckpointOptionContext ctx;
    const auto original = build_native_checkpoint_options_json(opt, ctx);
    CHECK(original.find("gpu_mis") == std::string::npos);
    opt.gpu_mis_advisory = true;
    const auto enabled = build_native_checkpoint_options_json(opt, ctx);
    CHECK(enabled != original);
    opt.gpu_mis_min_candidates = 2;
    CHECK(build_native_checkpoint_options_json(opt, ctx) != enabled);
    opt.gpu_mis_advisory = false;
    CHECK(build_native_checkpoint_options_json(opt, ctx) == original);
}

TEST_CASE("gpu_mis: backend dispatch and WDDM TDR chunk splitting propagate device telemetry",
          "[gpu_mis][phase2]") {
    const MisConflictGraph g = build_bulk_graph(640, 4, 4096, 0x51a7u);
    std::vector<CandidateMetrics> metrics;
    metrics.reserve(g.keys.size());
    for (std::size_t i = 0; i < g.keys.size(); ++i) {
        CandidateMetrics cm;
        cm.key = g.keys[i];
        cm.wire_length_nm = 5'000'000 + static_cast<std::int64_t>((i * 7919u) % 200'000u);
        cm.via_count = static_cast<std::int32_t>(i % 3u);
        cm.bend_count = static_cast<std::int32_t>(i % 5u);
        cm.priority_bonus_fp = static_cast<std::int32_t>(100 - static_cast<int>(i % 17u));
        metrics.push_back(cm);
    }

    MisOptions mo_1t;
    mo_1t.threads = 1;
    mo_1t.use_chunked_dispatch = true;
    mo_1t.chunking.max_chunk_candidates = 512;
    mo_1t.chunking.max_chunk_edges = 65536;
    mo_1t.chunking.tdr_limit_ms = 500;

    MisOptions mo_16t = mo_1t;
    mo_16t.threads = 16;

    const std::vector<GpuAdapterInfo> two_adapters = {make_ryzen_igpu(0), make_rx9070xt(1)};
    const MisResult r1 =
        select_conflict_mis_with_backend(g, metrics, FixedPointWeights{}, mo_1t, {}, &two_adapters);
    const MisResult r16 = select_conflict_mis_with_backend(g, metrics, FixedPointWeights{}, mo_16t,
                                                           {}, &two_adapters);

    CHECK(r1.report.candidate_count == 2560);
    CHECK(r1.report.chunk_count >= 5);
    CHECK(r1.report.max_chunk_candidates_observed <= 512);
    CHECK(r1.report.tdr_guard_satisfied);
    CHECK(r1.report.independent_verified);
    CHECK(r1.report.maximal_verified);
    CHECK(r1.report.selected_device.gpu_selected);
    CHECK(r1.report.selected_device.ordinal == 1);
    CHECK(r1.report.selected_device.arch == "gfx1201:sramecc-:xnack-");
    CHECK(r1.report.selected_device.selection_reason == "discrete_preferred_arch");
    CHECK(r1.selected_indices == r16.selected_indices);
    CHECK(r1.report.selection_hash == r16.report.selection_hash);

    // Fallback with iGPU-only host.
    const std::vector<GpuAdapterInfo> igpu_only = {make_ryzen_igpu(0)};
    const GpuBackendDispatchResult fb =
        dispatch_gpu_mis_advisory(g, metrics, FixedPointWeights{}, mo_1t, {}, &igpu_only);
    CHECK_FALSE(fb.hip_dispatched);
    CHECK(fb.device.cpu_fallback);
    CHECK(fb.fallback_reason == "cpu_fallback:no_discrete_adapter");

    // Default live probe path matches CPU reference invariants regardless of HIP build mode.
    const MisResult live = select_conflict_mis_with_backend(g, metrics, FixedPointWeights{}, mo_1t);
    CHECK(live.selected_indices == r1.selected_indices);
    CHECK(live.report.selection_hash == r1.report.selection_hash);
    CHECK(live.report.independent_verified);
    CHECK(live.report.maximal_verified);
    if (live.report.selected_device.gpu_selected) {
        INFO(live.report.to_json());
        CHECK(live.report.hip_dispatched);
        CHECK(live.report.hip_chunks_dispatched >= live.report.chunk_count);
        CHECK_FALSE(live.report.advisory_fallback_used);
    }
    if (!gpu_mis_hip_compiled()) {
        CHECK(probe_gpu_mis_adapters().empty());
        CHECK_FALSE(live.report.hip_dispatched);
        CHECK(live.report.selected_device.cpu_fallback);
    }
}

TEST_CASE("gpu_mis: wide-batch negotiation advisory hook enforces clearance, connectivity, and 1t==4t==16t determinism",
          "[gpu_mis][phase2][negotiate]") {
    const Board board = make_crossing_six_net_board();
    const std::vector<GpuAdapterInfo> two_adapters = {make_ryzen_igpu(0), make_rx9070xt(1)};

    // Default routing leaves gpu_mis disabled and deterministic.
    RouterOptions base_opt = test_opts();
    base_opt.wide_batch = true;
    base_opt.threads = 1;
    const RouteResult base_1t = route_board(board, base_opt);
    CHECK_FALSE(base_1t.gpu_mis.enabled);
    CHECK(verify_routes(board, base_1t, base_opt).empty());

    SECTION("High threshold bypasses MIS waves while still recording selected_device telemetry") {
        RouterOptions opt = base_opt;
        opt.gpu_mis_advisory = true;
        opt.gpu_mis_min_candidates = kGpuMisMinBatchGate;  // 2048 > 6 nets
        opt.gpu_mis_adapters_override = &two_adapters;
        const RouteResult r = route_board(board, opt);
        CHECK(r.gpu_mis.enabled);
        CHECK(r.gpu_mis.waves_evaluated == 0);
        CHECK(r.gpu_mis.waves_below_threshold > 0);
        CHECK(r.gpu_mis.selected_device.gpu_selected);
        CHECK(r.gpu_mis.selected_device.ordinal == 1);
        CHECK(r.gpu_mis.selected_device.selection_reason == "discrete_preferred_arch");
        CHECK(ses_string(board, r) == ses_string(board, base_1t));
    }

    SECTION("Active negotiation hook with two-adapter selector is clean and 1t == 4t == 16t") {
        auto run_at = [&](int threads) {
            RouterOptions opt = base_opt;
            opt.threads = threads;
            opt.gpu_mis_advisory = true;
            opt.gpu_mis_min_candidates = 2;
            opt.gpu_mis_adapters_override = &two_adapters;
            return route_board(board, opt);
        };
        const RouteResult r1 = run_at(1);
        const RouteResult r4 = run_at(4);
        const RouteResult r16 = run_at(16);

        CHECK(r1.gpu_mis.enabled);
        CHECK(r1.gpu_mis.waves_evaluated > 0);
        CHECK(r1.gpu_mis.candidates_evaluated >= 6);
        CHECK(r1.gpu_mis.chunks_planned >= r1.gpu_mis.waves_evaluated);
        CHECK(r1.gpu_mis.tdr_guard_satisfied);
        CHECK(r1.gpu_mis.selected_device.gpu_selected);
        CHECK(r1.gpu_mis.selected_device.ordinal == 1);
        CHECK(r1.gpu_mis.selected_device.arch == "gfx1201:sramecc-:xnack-");
        CHECK(r1.connections_routed == r1.connections);
        CHECK(verify_routes(board, r1, base_opt).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
            CHECK(copper_connected(board, r1, ni));
        }

        const std::string ses1 = ses_string(board, r1);
        CHECK(ses1 == ses_string(board, r4));
        CHECK(ses1 == ses_string(board, r16));
        CHECK(r1.expansions == r4.expansions);
        CHECK(r1.expansions == r16.expansions);
        CHECK(r1.gpu_mis.selected_candidates == r16.gpu_mis.selected_candidates);
    }

    SECTION("The live backend and the CPU select the same routes") {
        RouterOptions opt = base_opt;
        opt.gpu_mis_advisory = true;
        opt.gpu_mis_min_candidates = 2;
        const auto live = route_board(board, opt);
        const std::vector<GpuAdapterInfo> none;
        opt.gpu_mis_adapters_override = &none;
        const auto cpu = route_board(board, opt);
        REQUIRE(cpu.gpu_mis.waves_evaluated > 0);
        CHECK(cpu.gpu_mis.advisory_fallbacks == cpu.gpu_mis.waves_evaluated);
        CHECK_FALSE(cpu.gpu_mis.hip_dispatched);
        CHECK(ses_string(board, live) == ses_string(board, cpu));
        CHECK(live.expansions == cpu.expansions);
        CHECK(live.gpu_mis.selected_candidates == cpu.gpu_mis.selected_candidates);
        if (live.gpu_mis.selected_device.gpu_selected) {
            INFO(live.gpu_mis.selected_device.selection_reason);
            CHECK(live.gpu_mis.hip_dispatched);
            CHECK(live.gpu_mis.hip_chunks_dispatched > 0);
        }
    }

    SECTION("Adversarial non-finite scores and colliding proposed_mis cannot break DRC, connectivity, or determinism") {
        auto run_adversarial = [&](int threads) {
            RouterOptions opt = base_opt;
            opt.threads = threads;
            opt.gpu_mis_advisory = true;
            opt.gpu_mis_min_candidates = 2;
            opt.gpu_mis_adapters_override = &two_adapters;
            opt.gpu_mis_advisory_hook = [](const MisConflictGraph& graph, GpuAdvisory& adv) {
                const int n = static_cast<int>(graph.keys.size());
                adv.fixed_scores.clear();
                adv.raw_scores.resize(static_cast<std::size_t>(n));
                for (int i = 0; i < n; ++i) {
                    if (i % 3 == 0) {
                        adv.raw_scores[static_cast<std::size_t>(i)] =
                            std::numeric_limits<double>::quiet_NaN();
                    } else if (i % 3 == 1) {
                        adv.raw_scores[static_cast<std::size_t>(i)] =
                            std::numeric_limits<double>::infinity();
                    } else {
                        adv.raw_scores[static_cast<std::size_t>(i)] = -1000.0 * static_cast<double>(i);
                    }
                }
                // Include invalid indices, duplicates, and conflicts.
                adv.proposed_mis = {-7, 999999, 0, 0};
                for (int i = 0; i < n; ++i) adv.proposed_mis.push_back(i);
            };
            return route_board(board, opt);
        };

        const RouteResult a1 = run_adversarial(1);
        const RouteResult a4 = run_adversarial(4);
        const RouteResult a16 = run_adversarial(16);

        CHECK(a1.gpu_mis.waves_evaluated > 0);
        CHECK(a1.gpu_mis.sanitized_non_finite_scores > 0);
        CHECK(a1.gpu_mis.advisory_invalid_indices_rejected > 0);
        CHECK(a1.connections_routed == a1.connections);
        CHECK(verify_routes(board, a1, base_opt).empty());
        for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
            CHECK(copper_connected(board, a1, ni));
        }

        const std::string ses1 = ses_string(board, a1);
        CHECK(ses1 == ses_string(board, a4));
        CHECK(ses1 == ses_string(board, a16));
        CHECK(a1.expansions == a4.expansions);
        CHECK(a1.expansions == a16.expansions);
    }

    SECTION("Permuted extreme int64 scores and mismatched advisory vectors stay clean and deterministic") {
        auto run_extreme = [&](int threads, bool mismatch) {
            RouterOptions opt = base_opt;
            opt.threads = threads;
            opt.gpu_mis_advisory = true;
            opt.gpu_mis_min_candidates = 2;
            opt.gpu_mis_adapters_override = &two_adapters;
            opt.gpu_mis_advisory_hook = [mismatch](const MisConflictGraph& graph, GpuAdvisory& adv) {
                const std::size_t n = graph.keys.size();
                if (mismatch) {
                    adv.fixed_scores = {1};  // The CPU rejects a vector of the incorrect size.
                    return;
                }
                adv.fixed_scores.resize(n);
                for (std::size_t i = 0; i < n; ++i) {
                    adv.fixed_scores[i] = (i % 2 == 0) ? std::numeric_limits<std::int64_t>::min()
                                                       : std::numeric_limits<std::int64_t>::max();
                }
            };
            return route_board(board, opt);
        };

        const RouteResult e1 = run_extreme(1, false);
        const RouteResult e16 = run_extreme(16, false);
        CHECK(e1.connections_routed == e1.connections);
        CHECK(verify_routes(board, e1, base_opt).empty());
        CHECK(ses_string(board, e1) == ses_string(board, e16));
        CHECK(e1.expansions == e16.expansions);

        const RouteResult m1 = run_extreme(1, true);
        CHECK(m1.gpu_mis.advisory_fallbacks > 0);
        CHECK(m1.connections_routed == m1.connections);
        CHECK(verify_routes(board, m1, base_opt).empty());
    }

    SECTION("Multi-pass wide-batch board (>= 16 nets) exercises cand_id=1 prior-route retention and 1t==16t") {
        BoardSpec s;
        s.w = 40000;
        s.h = 40000;
        s.layers = 2;
        s.with_via = true;
        for (int i = 0; i < 9; ++i) {
            const double y = 4000.0 + i * 4000.0;
            const std::string a = "MH" + std::to_string(i) + "A";
            const std::string b = "MH" + std::to_string(i) + "B";
            s.comps.push_back({"SMD1", a, 3000.0, y});
            s.comps.push_back({"SMD1", b, 37000.0, y});
            s.nets.push_back({"MHN" + std::to_string(i), {a + "-1", b + "-1"}});
        }
        for (int i = 0; i < 9; ++i) {
            const double x = 4000.0 + i * 4000.0;
            const std::string a = "MV" + std::to_string(i) + "A";
            const std::string b = "MV" + std::to_string(i) + "B";
            s.comps.push_back({"SMD1", a, x, 3000.0});
            s.comps.push_back({"SMD1", b, x, 37000.0});
            s.nets.push_back({"MVN" + std::to_string(i), {a + "-1", b + "-1"}});
        }
        const Board big_board = read_dsn(make_dsn(s));

        auto run_big = [&](int threads) {
            RouterOptions opt = base_opt;
            opt.threads = threads;
            opt.gpu_mis_advisory = true;
            opt.gpu_mis_min_candidates = 2;
            opt.gpu_mis_adapters_override = &two_adapters;
            // Give the old routes of even nets a higher score than the CPU gives them.
            opt.gpu_mis_advisory_hook = [](const MisConflictGraph& graph, GpuAdvisory& adv) {
                adv.fixed_scores.resize(graph.keys.size(), 0);
                for (std::size_t i = 0; i < graph.keys.size(); ++i) {
                    const auto& k = graph.keys[i];
                    adv.fixed_scores[i] =
                        (k.cand_id == 1 && (k.net_id % 2 == 0)) ? 1'000'000'000LL : 100LL;
                }
            };
            return route_board(big_board, opt);
        };

        const RouteResult b1 = run_big(1);
        const RouteResult b16 = run_big(16);
        CHECK(b1.gpu_mis.waves_evaluated >= 2);
        CHECK(b1.gpu_mis.edges_evaluated > 0);
        CHECK(b1.gpu_mis.advisory_fallbacks == b1.gpu_mis.waves_evaluated);
        CHECK(verify_routes(big_board, b1, base_opt).empty());
        for (int ni = 0; ni < static_cast<int>(big_board.nets.size()); ++ni) {
            if (b1.nets[static_cast<std::size_t>(ni)].complete()) {
                CHECK(copper_connected(big_board, b1, ni));
            }
        }
        CHECK(ses_string(big_board, b1) == ses_string(big_board, b16));
        CHECK(b1.expansions == b16.expansions);
    }
}

TEST_CASE("gpu_mis: CLI --gpu-mis emits gpu_mis report JSON with selected_device metadata",
          "[gpu_mis][phase2][cli]") {
    namespace fs = std::filesystem;
    BoardSpec s;
    const auto suffix = std::to_string(reinterpret_cast<std::uintptr_t>(&s));
    const fs::path tmp = fs::temp_directory_path() / ("kr_test_gpu_mis_cli_" + suffix);
    REQUIRE(fs::create_directory(tmp));
    const fs::path dsn_path = tmp / "board.dsn";
    const fs::path ses_path = tmp / "board.ses";
    const fs::path rep_gpu_path = tmp / "report_gpu.json";
    const fs::path rep_def_path = tmp / "report_def.json";

    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.with_via = true;
    s.comps.push_back({"SMD1", "A1", 3000, 4000});
    s.comps.push_back({"SMD1", "A2", 21000, 4000});
    s.comps.push_back({"SMD1", "B1", 3000, 12000});
    s.comps.push_back({"SMD1", "B2", 21000, 12000});
    s.nets.push_back({"N0", {"A1-1", "A2-1"}});
    s.nets.push_back({"N1", {"B1-1", "B2-1"}});
    {
        std::ofstream os(dsn_path);
        os << make_dsn(s);
    }

    auto read_all = [](const fs::path& p) {
        std::ifstream is(p);
        std::ostringstream ss;
        ss << is.rdbuf();
        return ss.str();
    };

    std::ostringstream out_gpu, err_gpu;
    const int rc_gpu =
        run_cli({"--input", dsn_path.string(), "--output", ses_path.string(), "--gpu-mis",
                 "--report", rep_gpu_path.string(), "--threads", "2"},
                out_gpu, err_gpu);
    INFO(err_gpu.str());
    REQUIRE(rc_gpu == 0);
    const std::string rep_gpu = read_all(rep_gpu_path);
    CHECK(rep_gpu.find("\"gpu_mis\":") != std::string::npos);
    CHECK(rep_gpu.find("\"selected_device\":") != std::string::npos);
    CHECK(rep_gpu.find("\"selection_reason\":") != std::string::npos);
    CHECK(rep_gpu.find("\"tdr_guard_satisfied\": true") != std::string::npos);

    std::ostringstream out_def, err_def;
    const int rc_def =
        run_cli({"--input", dsn_path.string(), "--output", ses_path.string(),
                 "--report", rep_def_path.string(), "--threads", "2"},
                out_def, err_def);
    INFO(err_def.str());
    REQUIRE(rc_def == 0);
    const std::string rep_def = read_all(rep_def_path);
    CHECK(rep_def.find("\"gpu_mis\":") == std::string::npos);

    fs::remove_all(tmp);
}
