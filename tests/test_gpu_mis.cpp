// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Step GPU1 (plan item 83, Phase 1): Unit tests for CPU-authoritative /
// GPU-advisory bulk conflict-graph MIS, fixed-point integer scoring, WDDM TDR
// chunking, adversarial advisory invariance, and exact-clearance commit gating.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gpu_mis.hpp"
#include "kr/router.hpp"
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

ConflictGraph build_bulk_graph(int num_nets, int cands_per_net, int target_edges, std::uint32_t seed) {
    ConflictGraph g;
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
    ConflictGraph empty;
    CHECK(plan_tdr_chunks(empty).empty());

    ConflictGraph g = build_bulk_graph(120, 2, 500, 12345u);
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
        ConflictGraph small;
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
    ConflictGraph g = build_bulk_graph(128, 3, 900, 8301u);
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

        ConflictGraph pg;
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
        ConflictGraph sg;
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
    CandidateRoute n0_legal;
    n0_legal.key = {0, 0};
    n0_legal.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});

    // Candidate 1: Net 1 ILLEGAL DRC-violating route that shorts straight across Net 0's pad A1 (3000, 4000)!
    CandidateRoute n1_illegal;
    n1_illegal.key = {1, 0};
    n1_illegal.route = make_poly_route(0, 250.0, {{3000, 8000}, {3000, 4000}, {21000, 4000}, {21000, 8000}});

    // Candidate 2: Net 1 LEGAL route along y = 8000 (higher score)
    CandidateRoute n1_legal;
    n1_legal.key = {1, 1};
    n1_legal.route = make_straight_route(0, 250.0, {3000, 8000}, {21000, 8000});

    // Candidate 3: Net 1 LEGAL detour route along y = 9000 (lower score fallback alternative)
    CandidateRoute n1_detour;
    n1_detour.key = {1, 2};
    n1_detour.route = make_poly_route(0, 250.0, {{3000, 8000}, {3000, 9000}, {21000, 9000}, {21000, 8000}});

    // Candidate 4: Net 2 LEGAL route along y = 12000
    CandidateRoute n2_legal;
    n2_legal.key = {2, 0};
    n2_legal.route = make_straight_route(0, 250.0, {3000, 12000}, {21000, 12000});

    const std::vector<CandidateRoute> candidates = {n0_legal, n1_illegal, n1_legal, n1_detour, n2_legal};

    // Build conflict graph from candidate geometry: n1_illegal conflicts with n0_legal!
    const ConflictGraph cg = build_conflict_graph_from_candidates(board, candidates, opt, true);
    CHECK(cg.keys.size() == 5);
    CHECK_FALSE(cg.edges.empty());

    // Adversarial GPU advisory boosts n1_illegal to INT64_MAX priority!
    GpuAdvisory adversarial;
    adversarial.fixed_scores = {100, std::numeric_limits<std::int64_t>::max(), 60, 40, 200};

    // Simulate a graph where the GPU also omitted the edge against Net 0's static pad
    // (static-pad clearance violations cannot be seen from candidate-vs-candidate edges alone!).
    ConflictGraph sparse_cg;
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
        std::vector<CandidateRoute> bad_cands;
        // 0: invalid net_id
        bad_cands.push_back({{99, 0}, n0_legal.route, {}});
        // 1: invalid wire layer
        CandidateRoute bad_layer = n0_legal;
        bad_layer.route.wires[0].layer = 9;
        bad_cands.push_back(bad_layer);
        // 2: non-positive width
        CandidateRoute bad_width = n0_legal;
        bad_width.route.wires[0].width = 0.0;
        bad_cands.push_back(bad_width);
        // 3: wire with < 2 points
        CandidateRoute bad_pts = n0_legal;
        bad_pts.route.wires[0].pts = {{3000, 4000}};
        bad_cands.push_back(bad_pts);
        // 4: NaN coordinate
        CandidateRoute bad_nan = n0_legal;
        bad_nan.route.wires[0].pts[1].x = std::numeric_limits<double>::quiet_NaN();
        bad_cands.push_back(bad_nan);
        // 5: invalid via padstack
        CandidateRoute bad_via_ps = n0_legal;
        bad_via_ps.route.vias.push_back({99, {5000, 4000}});
        bad_cands.push_back(bad_via_ps);
        // 6: NaN via coordinate
        CandidateRoute bad_via_pos = n0_legal;
        bad_via_pos.route.vias.push_back({0, {std::numeric_limits<double>::quiet_NaN(), 4000}});
        bad_cands.push_back(bad_via_pos);
        // 7 & 8: two legal candidates for net 0 -> second rejected as duplicate net in crafted MisResult
        CandidateRoute dup_a = n0_legal;
        dup_a.key = {0, 0};
        CandidateRoute dup_b = n0_legal;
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
        CandidateRoute top_wire;
        top_wire.key = {0, 0};
        top_wire.route = make_straight_route(0, 250.0, {3000, 4000}, {10000, 4000});

        CandidateRoute bot_wire;
        bot_wire.key = {1, 0};
        bot_wire.route = make_straight_route(1, 250.0, {3000, 4000}, {10000, 4000});

        CandidateRoute via_a;
        via_a.key = {0, 1};
        via_a.route.vias.push_back({0, {6000, 6000}});

        CandidateRoute via_b;
        via_b.key = {2, 0};
        via_b.route.vias.push_back({0, {6100, 6000}});  // 100 um apart -> violates via & hole-to-hole

        const ConflictGraph g2 =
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
    const ConflictGraph g = build_bulk_graph(1024, 4, 14000, 20261215u);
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

        CandidateRoute too_narrow;
        too_narrow.key = {0, 0};
        too_narrow.route = make_straight_route(0, 100.0, {3000, 4000}, {21000, 4000});

        CandidateRoute compliant;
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
        CandidateRoute narrow_n1;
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
        CandidateRoute empty_liar;
        empty_liar.key = {0, 0};
        empty_liar.route.connections = 1;
        empty_liar.route.connections_routed = 1;

        // 1: disconnected stub stopping 1000 um short of pad A2 (21000, 4000)
        CandidateRoute disconnected;
        disconnected.key = {0, 1};
        disconnected.route = make_straight_route(0, 250.0, {3000, 4000}, {19000, 4000});

        // 2: invalid claimed counts (routed > connections)
        CandidateRoute bad_counts;
        bad_counts.key = {0, 2};
        bad_counts.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});
        bad_counts.route.connections = 1;
        bad_counts.route.connections_routed = 2;

        // 3: genuinely connected 2-layer route using a via for Net 1
        CandidateRoute via_route;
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
        CandidateRoute inc_n2;
        inc_n2.key = {2, 0};
        inc_n2.route = make_straight_route(0, 250.0, {12000, 12000}, {21000, 12000});
        MisResult m_inc;
        m_inc.selected_indices = {0};
        const CommitResult cr_inc = commit_advisory_mis(board, opt, base, {inc_n2}, m_inc);
        CHECK(cr_inc.report.committed_count == 1);
        CHECK(cr_inc.report.final_violations == 0);
        CHECK(copper_connected(board, cr_inc.committed, 2, true));
    }

    SECTION("Finding 3: compares exact violation identities against current state (no reusable allowance)") {
        const Board board = make_three_net_board();
        const RouterOptions opt = test_opts();

        // Base has 1 pre-existing edge-clearance violation on Net 0 (routed along bottom edge y = 100).
        RouteResult base;
        base.nets.resize(board.nets.size());
        base.connections = 3;
        for (auto& nr : base.nets) nr.connections = 1;
        base.nets[0] = make_poly_route(0, 250.0, {{3000, 4000}, {3000, 100}, {21000, 100}, {21000, 4000}});
        const auto base_viols = verify_routes(board, base, opt);
        REQUIRE_FALSE(base_viols.empty());

        // Case A: replacing Net 0 with a DIFFERENT illegal route (top edge y = 15900, same violation count!)
        // must be REJECTED because the violation identity is new!
        CandidateRoute n0_diff_illegal;
        n0_diff_illegal.key = {0, 0};
        n0_diff_illegal.route =
            make_poly_route(0, 250.0, {{3000, 4000}, {3000, 15900}, {21000, 15900}, {21000, 4000}});

        MisResult mis_swap;
        mis_swap.selected_indices = {0};
        const CommitResult cr_swap = commit_advisory_mis(board, opt, base, {n0_diff_illegal}, mis_swap);
        CHECK(cr_swap.report.committed_count == 0);
        CHECK(cr_swap.report.clearance_rejected_count == 1);

        // Case B: Net 0 commits a LEGAL route (eliminating the baseline violation -> 0 violations),
        // then Net 1 proposes an ILLEGAL route introducing 1 violation. The freed baseline count MUST NOT
        // act as an allowance for Net 1!
        CandidateRoute n0_legal;
        n0_legal.key = {0, 0};
        n0_legal.route = make_straight_route(0, 250.0, {3000, 4000}, {21000, 4000});

        CandidateRoute n1_illegal;
        n1_illegal.key = {1, 0};
        n1_illegal.route =
            make_poly_route(0, 250.0, {{3000, 8000}, {3000, 15900}, {21000, 15900}, {21000, 8000}});

        MisResult mis_both;
        mis_both.selected_indices = {0, 1};
        const CommitResult cr_both =
            commit_advisory_mis(board, opt, base, {n0_legal, n1_illegal}, mis_both);
        CHECK(cr_both.report.committed_count == 1);
        CHECK(cr_both.report.clearance_rejected_count == 1);
        CHECK(cr_both.report.final_violations == 0);
        CHECK(verify_routes(board, cr_both.committed, opt).empty());
        CHECK(copper_connected(board, cr_both.committed, 0));
    }

    SECTION("Finding 4: negative finite raw score overflow (-1e308 * 1000 -> -Inf) saturates to INT64_MIN") {
        ConflictGraph g;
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
        CandidateRoute via_cand;
        via_cand.key = {0, 0};
        via_cand.route.vias.push_back({0, {6000.0, 6000.0}});

        CandidateRoute track_cand;
        track_cand.key = {1, 0};
        track_cand.route = make_straight_route(0, 250.0, {3000.0, 6700.0}, {10000.0, 6700.0});

        const ConflictGraph g_vt = build_conflict_graph_from_candidates(board, {via_cand, track_cand}, opt);
        CHECK(g_vt.edges.size() == 1);

        // Symmetric order: track first, via second.
        const ConflictGraph g_tv = build_conflict_graph_from_candidates(board, {track_cand, via_cand}, opt);
        CHECK(g_tv.edges.size() == 1);

        // Relaxing hole_clearance_um to 200 um (need = 150 + 200 + 10 = 360 <= 575) clears the conflict.
        opt.hole_clearance_um = 200.0;
        const ConflictGraph g_ok = build_conflict_graph_from_candidates(board, {via_cand, track_cand}, opt);
        CHECK(g_ok.edges.empty());
    }

    SECTION("Finding 6: singleton chunk exceeding max_chunk_edges flags edge_cap_exceeded and unsafe TDR guard") {
        // 4-edge star: center vertex 0 connected to leaves 1, 2, 3, 4.
        ConflictGraph star;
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
