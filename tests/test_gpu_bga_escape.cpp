// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit and stress tests for Plan Item 84 (Step GPU2 Phase 1):
// CPU-authoritative, GPU-advisory batched dense multi-BGA escape (CERT),
// multi-layer assignment (GAP-LA), and synthetic 8-16-layer carrier generator & census.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>
#include <sstream>
#include <vector>

#include "../experiments/gpu_bga/connections.hpp"
#include "kr/gpu_bga_escape.hpp"
#include "kr/bga_cost.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

RouterOptions default_bga_router_opts() {
    RouterOptions opt;
    opt.edge_clearance_um = 500.0;
    opt.hole_clearance_um = 250.0;
    opt.hole_to_hole_um = 250.0;
    opt.clearance_margin_um = 10.0;
    opt.routed_margin_um = 1.0;
    return opt;
}

}  // namespace

TEST_CASE("GPU2: 8x8 BGA on 4 layers achieves 100% escape, 0 DRC, and copper_connected", "[gpu_bga_escape]") {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = 1;
    cfg.bga_grid_y = 1;
    cfg.bga_rows = 8;
    cfg.bga_cols = 8;
    cfg.pitch_nm = 1000000;  // 1.0 mm pitch
    cfg.copper_layers = 4;
    cfg.include_reference_planes = false;  // 4 signal layers for 4 rings
    cfg.add_perimeter_breakout_pads = true;

    const SyntheticCarrierBoard carrier = make_synthetic_multibga_carrier(cfg);
    REQUIRE(carrier.total_balls == 64);
    REQUIRE(carrier.total_nets == 64);
    REQUIRE(carrier.board.layers.size() == 4);

    // Verify auto-detection reproduces the BGA array cleanly and ignores non-BGA footprints.
    const RouterOptions ropt = default_bga_router_opts();
    const std::vector<BgaArraySpec> detected = detect_bga_arrays(carrier.board, ropt, 4, 4);
    REQUIRE(detected.size() == 1);
    CHECK(detected[0].ref == "U1");
    CHECK(detected[0].rows == 8);
    CHECK(detected[0].cols == 8);
    CHECK(detected[0].pitch_nm == 1000000);
    CHECK(detected[0].balls.size() == 64);

    BgaEscapeOptions eopt;
    eopt.threads = 2;
    eopt.exit_margin_um = 600.0;
    RouteResult route;
    const BgaEscapeResult res =
        solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, eopt, route);

    REQUIRE(res.ok);
    CHECK(res.total_balls == 64);
    CHECK(res.escaped_balls == 64);
    CHECK(res.outer_ring_total == 28);
    CHECK(res.outer_ring_escaped == 28);
    CHECK(res.verify_violations == 0);
    CHECK(res.copper_continuity_failures == 0);
    CHECK(res.result_sha256.size() == 64);

    const std::vector<Violation> viols = verify_routes(carrier.board, route, ropt);
    REQUIRE(viols.empty());

    // Genuine 2-pad connectivity (BGA ball on F.Cu -> breakout pad on ring escape layer).
    for (int ni = 0; ni < carrier.total_nets; ++ni) {
        REQUIRE(krtest::copper_connected(carrier.board, route, ni));
    }
    for (const auto& ball : carrier.bgas[0].balls) {
        REQUIRE(verify_escape_pad_connectivity(carrier.board, route, ball.pad_index));
    }
}

TEST_CASE("GPU2: 12x12 BGA on 8 layers (0.8 mm pitch) achieves 100% escape and copper_connected", "[gpu_bga_escape]") {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = 1;
    cfg.bga_grid_y = 1;
    cfg.bga_rows = 12;
    cfg.bga_cols = 12;
    cfg.pitch_nm = 800000;  // 0.8 mm fine pitch
    cfg.copper_layers = 8;
    cfg.include_reference_planes = true;  // 6 signal layers + 2 planes -> 6 rings
    cfg.pad_diameter_um = 350.0;
    cfg.via_diameter_um = 300.0;
    cfg.via_drill_um = 150.0;
    cfg.track_width_um = 100.0;
    cfg.clearance_um = 100.0;
    cfg.add_perimeter_breakout_pads = true;

    const SyntheticCarrierBoard carrier = make_synthetic_multibga_carrier(cfg);
    REQUIRE(carrier.total_balls == 144);
    REQUIRE(carrier.signal_layers == 6);
    REQUIRE(carrier.plane_layers == 2);

    const RouterOptions ropt = default_bga_router_opts();
    BgaEscapeOptions eopt;
    eopt.threads = 4;
    eopt.exit_margin_um = 600.0;
    RouteResult route;
    const BgaEscapeResult res =
        solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, eopt, route);

    REQUIRE(res.ok);
    CHECK(res.total_balls == 144);
    CHECK(res.escaped_balls == 144);
    CHECK(res.outer_ring_total == 44);
    CHECK(res.outer_ring_escaped == 44);
    CHECK(res.verify_violations == 0);
    CHECK(res.copper_continuity_failures == 0);

    const std::vector<Violation> viols = verify_routes(carrier.board, route, ropt);
    REQUIRE(viols.empty());
    for (int ni = 0; ni < carrier.total_nets; ++ni) {
        REQUIRE(krtest::copper_connected(carrier.board, route, ni));
    }
}

TEST_CASE("GPU2: Ordered bus exit minimizes crossing inversions vs unguided escape", "[gpu_bga_escape]") {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = 1;
    cfg.bga_grid_y = 1;
    cfg.bga_rows = 6;
    cfg.bga_cols = 6;
    cfg.pitch_nm = 1000000;
    cfg.copper_layers = 4;
    cfg.include_reference_planes = false;
    cfg.add_perimeter_breakout_pads = false;

    SyntheticCarrierBoard carrier = make_synthetic_multibga_carrier(cfg);
    auto& bga = carrier.bgas[0];
    bga.exit_sides = {false, false, true, false};  // Force ordered East bus exit

    // Keep only the East outer-edge column (col == 5, rows 1..4) as a 4-bit bus whose target
    // centroids have two adjacent swapped pairs: (row 1 <-> row 2) and (row 3 <-> row 4).
    std::vector<BgaBallSpec> bus_balls;
    for (auto& ball : bga.balls) {
        if (ball.col == 5 && ball.row >= 1 && ball.row <= 4) {
            ball.bus_group_id = 7;
            ball.has_target_centroid = true;
            const int partner_row = (ball.row % 2 == 1) ? (ball.row + 1) : (ball.row - 1);
            ball.target_centroid = {bga.bbox_um.x1 + 5000.0,
                                    bga.origin_um.y + static_cast<double>(partner_row) * 1000.0};
            bus_balls.push_back(ball);
        }
    }
    bga.balls = bus_balls;
    REQUIRE(bga.balls.size() == 4);

    const RouterOptions ropt = default_bga_router_opts();

    // Unguided escape: zero crossing penalty and zero target misalignment penalty.
    BgaEscapeOptions unguided_opt;
    unguided_opt.weights.crossing_inversion_penalty = 0;
    unguided_opt.weights.target_misalign_per_mm = 0;
    RouteResult unguided_route;
    const BgaEscapeResult unguided =
        solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, unguided_opt, unguided_route);
    REQUIRE(unguided.ok);
    REQUIRE(unguided.escaped_balls == 4);
    REQUIRE(verify_routes(carrier.board, unguided_route, ropt).empty());
    CHECK(unguided.total_crossing_inversions == 2);

    // Guided escape: strong crossing inversion penalty un-crosses both swapped pairs via multi-layer exits.
    BgaEscapeOptions guided_opt;
    guided_opt.weights.crossing_inversion_penalty = 100000;
    guided_opt.weights.target_misalign_per_mm = 5000;
    RouteResult guided_route;
    const BgaEscapeResult guided =
        solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, guided_opt, guided_route);
    REQUIRE(guided.ok);
    REQUIRE(guided.escaped_balls == 4);
    REQUIRE(verify_routes(carrier.board, guided_route, ropt).empty());
    CHECK(guided.total_crossing_inversions < unguided.total_crossing_inversions);
    CHECK(guided.total_crossing_inversions == 0);

    // The CPU must include the effect of earlier bus exits with correct static scores, too.
    guided_opt.advisory_scorer = [&](BgaCandidateBatch batch, std::vector<std::int64_t>& out) {
        score_bga_escape_batch_cpu(batch, guided_opt.weights);
        out = std::move(batch.scores);
    };
    RouteResult advised_route;
    const auto advised = solve_bga_escapes_cpu_authoritative(
        carrier.board, carrier.bgas, ropt, guided_opt, advised_route);
    REQUIRE(advised.ok);
    CHECK(advised.advisory_anomalies_rejected == 0);
    CHECK(advised.result_sha256 == guided.result_sha256);
    CHECK(advised.total_crossing_inversions == 0);
}

TEST_CASE("GPU2: Multi-BGA 8-layer & 16-layer carrier stress, GAP-LA balance, 1t==4t==8t determinism & census",
          "[gpu_bga_escape]") {
    for (int layers : {8, 16}) {
        CarrierGeneratorConfig cfg;
        cfg.bga_grid_x = 2;
        cfg.bga_grid_y = 2;
        cfg.bga_rows = 12;
        cfg.bga_cols = 12;
        cfg.pitch_nm = 1000000;
        cfg.copper_layers = layers;
        cfg.include_reference_planes = true;
        cfg.bga_spacing_mm = 16.0;
        cfg.bus_width = 16;

        const SyntheticCarrierBoard carrier = make_synthetic_multibga_carrier(cfg);
        REQUIRE(carrier.bgas.size() == 4);
        REQUIRE(carrier.total_balls == 576);  // >= 500 balls stress test
        REQUIRE(carrier.total_nets == 288);
        REQUIRE(static_cast<int>(carrier.board.layers.size()) == layers);

        const RouterOptions ropt = default_bga_router_opts();

        // Exact 1t == 4t == 8t determinism for BGA escape scoring and CPU-authoritative selection.
        std::string sha_1t, sha_4t, sha_8t;
        std::uint64_t hash_1t = 0;
        BgaEscapeResult res_1t;
        for (int t : {1, 4, 8}) {
            BgaEscapeOptions eopt;
            eopt.threads = t;
            RouteResult route;
            const BgaEscapeResult res =
                solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, eopt, route);
            REQUIRE(res.ok);
            CHECK(res.escaped_balls == 576);
            CHECK(res.verify_violations == 0);
            CHECK(res.copper_continuity_failures == 0);
            if (t == 1) {
                sha_1t = res.result_sha256;
                hash_1t = res.result_hash;
                res_1t = res;
                REQUIRE(verify_routes(carrier.board, route, ropt).empty());
            } else if (t == 4) {
                sha_4t = res.result_sha256;
                CHECK(res.result_hash == hash_1t);
            } else {
                sha_8t = res.result_sha256;
                CHECK(res.result_hash == hash_1t);
            }
        }
        CHECK(sha_1t == sha_4t);
        CHECK(sha_1t == sha_8t);

        // Exact 1t == 4t == 8t determinism & congestion balancing for GAP-LA multi-layer assignment.
        std::string la_sha_1t, la_sha_4t, la_sha_8t;
        LayerAssignResult la_1t;
        for (int t : {1, 4, 8}) {
            LayerAssignOptions la_opt;
            la_opt.threads = t;
            la_opt.refinement_passes = 3;
            const LayerAssignResult la_res =
                solve_layer_assignment_cpu_authoritative(carrier.layer_problem, la_opt);
            REQUIRE(la_res.ok);
            REQUIRE(la_res.assigned_layer.size() == static_cast<std::size_t>(carrier.total_nets));
            if (t == 1) {
                la_sha_1t = la_res.result_sha256;
                la_1t = la_res;
            } else if (t == 4) {
                la_sha_4t = la_res.result_sha256;
                CHECK(la_res.assigned_layer == la_1t.assigned_layer);
            } else {
                la_sha_8t = la_res.result_sha256;
                CHECK(la_res.assigned_layer == la_1t.assigned_layer);
            }
        }
        CHECK(la_sha_1t == la_sha_4t);
        CHECK(la_sha_1t == la_sha_8t);

        // Zero nets assigned to plane layers; nets distributed across multiple signal layers.
        int active_signal_layers = 0;
        for (std::size_t li = 0; li < carrier.layer_problem.layers.size(); ++li) {
            if (carrier.layer_problem.layers[li].is_plane) {
                CHECK(la_1t.nets_per_layer[li] == 0);
            } else if (la_1t.nets_per_layer[li] > 0) {
                ++active_signal_layers;
            }
        }
        CHECK(active_signal_layers >= 4);

        // Materialized GPU2 batch sizing census check.
        std::vector<BgaEscapeCandidate> cands;
        BgaCandidateBatch esc_batch;
        enumerate_bga_escape_candidates(carrier.board, carrier.bgas, ropt, BgaEscapeOptions{}, cands, esc_batch);
        LayerAssignBatch la_batch;
        build_layer_assign_batch(carrier.layer_problem, {}, la_batch);
        const Gpu2BatchCensus census = analyze_gpu2_batch_census(esc_batch, la_batch, carrier);
        CHECK(census.bga_count == 4);
        CHECK(census.ball_count == 576);
        CHECK(census.net_count == 288);
        CHECK(census.escape_candidate_count == esc_batch.size());
        CHECK(census.layer_assign_candidate_count == la_batch.size());
        CHECK(census.escape_soa_mib > 0.0);
        CHECK(census.layer_assign_soa_mib > 0.0);
        CHECK(census.escape_tdr_chunks >= 1);
        CHECK(census.layer_assign_tdr_chunks >= 1);
        CHECK(census.crosses_gpu_dispatch_threshold);
    }

    // Scaled 5,000-net 16-layer multi-BGA carrier profile census check.
    CarrierGeneratorConfig scaled_cfg;
    scaled_cfg.bga_grid_x = 3;
    scaled_cfg.bga_grid_y = 3;
    scaled_cfg.bga_rows = 24;
    scaled_cfg.bga_cols = 24;
    scaled_cfg.pitch_nm = 800000;
    scaled_cfg.copper_layers = 16;
    scaled_cfg.include_reference_planes = true;
    scaled_cfg.target_nets = 5000;

    // Each net needs two balls. A target cannot add balls to the carrier.
    const auto small = estimate_gpu2_batch_census(scaled_cfg);
    CHECK(small.net_count == 2592);
    CHECK(small.net_count == make_synthetic_multibga_carrier(scaled_cfg).board.nets.size());

    scaled_cfg.bga_grid_x = 5;
    scaled_cfg.bga_grid_y = 4;
    const Gpu2BatchCensus scaled = estimate_gpu2_batch_census(scaled_cfg);
    CHECK(scaled.bga_count == 20);
    CHECK(scaled.ball_count == 11520);
    CHECK(scaled.net_count == 5000);
    CHECK(scaled.signal_layers == 10);
    CHECK(scaled.escape_candidate_count > 500000);
    CHECK(scaled.layer_assign_candidate_count == 80000);
    CHECK(scaled.escape_tdr_chunks >= 8);
    CHECK(scaled.layer_assign_tdr_chunks == 2);
    CHECK(scaled.total_soa_mib > 10.0);
    CHECK(scaled.escape_crosses_threshold);
    CHECK(scaled.layer_assign_crosses_threshold);
    CHECK(scaled.crosses_gpu_dispatch_threshold);
}

TEST_CASE("GPU2: Advisory corruption resilience for both BGA escape and GAP-LA", "[gpu_bga_escape]") {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = 1;
    cfg.bga_grid_y = 1;
    cfg.bga_rows = 6;
    cfg.bga_cols = 6;
    cfg.pitch_nm = 1000000;
    cfg.copper_layers = 6;
    cfg.include_reference_planes = true;
    cfg.add_perimeter_breakout_pads = false;

    SyntheticCarrierBoard carrier = make_synthetic_multibga_carrier(cfg);
    // Add a keepout blocking the North exit region of the BGA so candidates exiting North are statically illegal.
    Keepout ko;
    ko.kind = Keepout::Kind::All;
    ko.layer = -1;
    ko.shape = Shape::rect(carrier.bgas[0].bbox_um.x0 - 500.0, carrier.bgas[0].bbox_um.y1 + 350.0,
                           carrier.bgas[0].bbox_um.x1 + 500.0, carrier.bgas[0].bbox_um.y1 + 900.0);
    carrier.board.keepouts.push_back(ko);

    const RouterOptions ropt = default_bga_router_opts();

    // Baseline CPU reference.
    RouteResult ref_route;
    const BgaEscapeResult ref_res =
        solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, BgaEscapeOptions{}, ref_route);
    REQUIRE(ref_res.ok);
    REQUIRE(verify_routes(carrier.board, ref_route, ropt).empty());

    // 1. Truncated / wrong-size advisory vector -> CPU falls back cleanly to exact CPU reference.
    {
        BgaEscapeOptions eopt;
        eopt.advisory_scorer = [](const BgaCandidateBatch&, std::vector<std::int64_t>& out) {
            out = {-42, -99};  // wrong size!
        };
        RouteResult r;
        const BgaEscapeResult res =
            solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, eopt, r);
        REQUIRE(res.ok);
        CHECK(res.advisory_anomalies_rejected >= 1);
        CHECK(res.result_sha256 == ref_res.result_sha256);
        CHECK(verify_routes(carrier.board, r, ropt).empty());
    }

    // 2. Hostile advisory scorer: gives North-keepout-violating candidates huge negative score
    //    and injects INT64_MIN / INT64_MAX sentinels -> CPU certifier rejects every illegal move.
    {
        BgaEscapeOptions eopt;
        eopt.advisory_scorer = [](const BgaCandidateBatch& b, std::vector<std::int64_t>& out) {
            out.resize(b.size());
            for (std::size_t i = 0; i < b.size(); ++i) {
                if (i % 17 == 0) {
                    out[i] = std::numeric_limits<std::int64_t>::min();
                } else if (b.exit_side[i] == static_cast<std::uint8_t>(BgaExitSide::North)) {
                    out[i] = -100000000;  // deliberately push illegal North-keepout candidates first
                } else {
                    out[i] = -static_cast<std::int64_t>(b.candidate_idx[i]);  // reverse order to provoke conflicts
                }
            }
        };
        RouteResult r1, r4;
        eopt.threads = 1;
        const BgaEscapeResult res1 =
            solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, eopt, r1);
        eopt.threads = 4;
        const BgaEscapeResult res4 =
            solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, eopt, r4);

        REQUIRE(res1.ok);
        CHECK(res1.advisory_anomalies_rejected > 0);
        CHECK(res1.candidates_rejected_static > 0);
        CHECK(res1.verify_violations == 0);
        CHECK(res1.copper_continuity_failures == 0);
        CHECK(res1.result_sha256 == ref_res.result_sha256);
        CHECK(res1.result_sha256 == res4.result_sha256);
        REQUIRE(verify_routes(carrier.board, r1, ropt).empty());
    }

    // 3. GAP-LA advisory corruption resilience: lock net 0 to layer 0, forbid layer 3 on net 1,
    //    and inject a hostile advisory scorer trying to force every net onto plane layer 1 or forbidden layers.
    {
        LayerAssignProblem prob = carrier.layer_problem;
        REQUIRE(prob.nets.size() >= 4);
        prob.nets[0].fixed_layer = 0;
        prob.nets[1].allowed_layer_mask = ~(std::uint64_t{1} << 3);
        prob.nets[2].preferred_ref_layers = {1};

        LayerAssignOptions bad_size_opt;
        bad_size_opt.advisory_scorer = [](const LayerAssignBatch&, std::vector<std::int64_t>& out) {
            out = {1};
        };
        const LayerAssignResult r_bad_size = solve_layer_assignment_cpu_authoritative(prob, bad_size_opt);
        REQUIRE(r_bad_size.ok);
        CHECK(r_bad_size.advisory_anomalies_rejected >= 1);

        LayerAssignOptions hostile_opt;
        hostile_opt.advisory_scorer = [](const LayerAssignBatch& b, std::vector<std::int64_t>& out) {
            out.resize(b.size());
            for (std::size_t i = 0; i < b.size(); ++i) {
                if (b.legal[i] == 0u) out[i] = -999999999;  // try to force plane/forbidden layers
                else if (i % 13 == 0) out[i] = std::numeric_limits<std::int64_t>::max();
                else out[i] = 1000;
            }
        };
        const LayerAssignResult r_hostile = solve_layer_assignment_cpu_authoritative(prob, hostile_opt);
        REQUIRE(r_hostile.ok);
        CHECK(r_hostile.assigned_layer == r_bad_size.assigned_layer);
        CHECK(r_hostile.advisory_anomalies_rejected > 0);
        CHECK(r_hostile.assigned_layer[0] == 0);
        CHECK(r_hostile.assigned_layer[1] != 3);
        for (std::size_t li = 0; li < prob.layers.size(); ++li) {
            if (prob.layers[li].is_plane) CHECK(r_hostile.nets_per_layer[li] == 0);
        }
    }
}

TEST_CASE("GPU2: Modes (via-in-pad, cardinal dogbone, per-layer rules) and edge-case validation", "[gpu_bga_escape]") {
    const RouterOptions ropt = default_bga_router_opts();

    // 1. Empty board & invalid BGA specs.
    {
        Board empty_board;
        RouteResult r;
        const BgaEscapeResult res =
            solve_bga_escapes_cpu_authoritative(empty_board, {}, ropt, BgaEscapeOptions{}, r);
        CHECK_FALSE(res.ok);
        CHECK_FALSE(res.error.empty());
        CHECK(detect_bga_arrays(empty_board, ropt).empty());
    }
    {
        Board valid_board;
        valid_board.layers.push_back({"F.Cu", false});
        valid_board.layers.push_back({"B.Cu", false});
        RouteResult r;
        const BgaEscapeResult empty_bgas =
            solve_bga_escapes_cpu_authoritative(valid_board, {}, ropt, BgaEscapeOptions{}, r);
        CHECK(empty_bgas.ok);
        CHECK(empty_bgas.total_balls == 0);
        CHECK(empty_bgas.result_sha256.size() == 64);

        BgaArraySpec bad_pitch;
        bad_pitch.rows = 4;
        bad_pitch.cols = 4;
        bad_pitch.pitch_nm = 0;
        const BgaEscapeResult res_pitch =
            solve_bga_escapes_cpu_authoritative(valid_board, {bad_pitch}, ropt, BgaEscapeOptions{}, r);
        CHECK_FALSE(res_pitch.ok);

        BgaArraySpec bad_layer;
        bad_layer.rows = 4;
        bad_layer.cols = 4;
        bad_layer.pitch_nm = 1000000;
        bad_layer.pad_layer = 9;
        const BgaEscapeResult res_layer =
            solve_bga_escapes_cpu_authoritative(valid_board, {bad_layer}, ropt, BgaEscapeOptions{}, r);
        CHECK_FALSE(res_layer.ok);

        CHECK_FALSE(verify_escape_pad_connectivity(valid_board, r, -1));
        CHECK_FALSE(verify_escape_pad_connectivity(valid_board, r, 0));
    }

    // 2. Via-in-pad, cardinal dogbones, per-layer track widths, blocked ball, and chunk-cap clamping.
    {
        CarrierGeneratorConfig cfg;
        cfg.bga_grid_x = 1;
        cfg.bga_grid_y = 1;
        cfg.bga_rows = 4;
        cfg.bga_cols = 4;
        cfg.pitch_nm = 1000000;
        cfg.copper_layers = 4;
        cfg.include_reference_planes = false;
        SyntheticCarrierBoard carrier = make_synthetic_multibga_carrier(cfg);
        carrier.bgas[0].via_in_pad = true;
        carrier.bgas[0].layer_track_width_um = {100.0, 90.0, 90.0, 100.0};
        carrier.bgas[0].layer_clearance_um = {100.0, 90.0, 90.0, 100.0};

        // Place a keepout directly over one outer-ring pad's surroundings to exercise blocked-ball handling.
        Keepout blocker;
        blocker.kind = Keepout::Kind::All;
        blocker.layer = -1;
        const Vec2 b0 = carrier.bgas[0].balls[0].pos;
        blocker.shape = Shape::circle(b0, 450.0);
        carrier.board.keepouts.push_back(blocker);

        BgaEscapeOptions eopt;
        eopt.allow_octilinear_dogbone = false;  // exercise cardinal dogbone enumeration
        eopt.max_candidates_per_chunk = 32;     // force multiple TDR chunks
        RouteResult r;
        const BgaEscapeResult res =
            solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, ropt, eopt, r);
        REQUIRE(res.ok);
        CHECK(res.escaped_balls < res.total_balls);  // blocked ball safely left unescaped
        CHECK(res.escaped_balls >= 10);
        CHECK(res.chunks.size() > 1);
        CHECK(verify_routes(carrier.board, r, ropt).empty());

        // Oversized and zero chunk limits clamp safely to [1, kGpu2MaxCandidatesPerChunk].
        BgaCandidateBatch b;
        std::vector<BgaEscapeCandidate> cands;
        enumerate_bga_escape_candidates(carrier.board, carrier.bgas, ropt, eopt, cands, b);
        const auto chunks_over = score_bga_escape_batch_cpu(b, eopt.weights, 2, 1000000u);
        CHECK(chunks_over.size() == 1);
        const auto chunks_zero = score_bga_escape_batch_cpu(b, eopt.weights, 1, 0u);
        CHECK(chunks_zero.size() == b.size());
    }

    // 3. GAP-LA validation & edge cases.
    {
        LayerAssignProblem p_short;
        p_short.layers.push_back({0, false, true, 8, 1});
        CHECK_FALSE(solve_layer_assignment_cpu_authoritative(p_short, LayerAssignOptions{}).ok);

        LayerAssignProblem p_tiles;
        p_tiles.layers.push_back({0, false, true, 8, 1});
        p_tiles.layers.push_back({1, false, false, 8, 1});
        p_tiles.tile_nx = 0;
        CHECK_FALSE(solve_layer_assignment_cpu_authoritative(p_tiles, LayerAssignOptions{}).ok);

        LayerAssignProblem p_planes_only;
        p_planes_only.layers.push_back({0, true, true, 8, 0});
        p_planes_only.layers.push_back({1, true, false, 8, 0});
        CHECK_FALSE(solve_layer_assignment_cpu_authoritative(p_planes_only, LayerAssignOptions{}).ok);

        LayerAssignProblem p_empty_nets;
        p_empty_nets.layers.push_back({0, false, true, 8, 1});
        p_empty_nets.layers.push_back({1, false, false, 8, 1});
        const LayerAssignResult r_empty = solve_layer_assignment_cpu_authoritative(p_empty_nets, LayerAssignOptions{});
        CHECK(r_empty.ok);
        CHECK(r_empty.result_sha256.size() == 64);

        LayerAssignProblem p_infeasible = p_empty_nets;
        LayerAssignNet n;
        n.net_index = 0;
        n.allowed_layer_mask = 0u;  // no legal layer
        p_infeasible.nets.push_back(n);
        const LayerAssignResult r_inf = solve_layer_assignment_cpu_authoritative(p_infeasible, LayerAssignOptions{});
        CHECK_FALSE(r_inf.ok);
        CHECK(r_inf.assigned_layer[0] == -1);
    }
}

TEST_CASE("GPU2: reject incomplete or incompatible array exits", "[gpu_bga_escape]") {
    Board board;
    board.layers.resize(2);
    board.nets.resize(1);
    board.nets[0].pads = {0, 1};
    RouteResult route;
    route.nets.resize(1);
    BgaEscapeResult result;
    result.chosen.resize(2);
    auto& a = result.chosen[0];
    auto& z = result.chosen[1];
    a.exit_side = BgaExitSide::North;
    z.exit_side = BgaExitSide::South;
    a.net_index = z.net_index = 0;
    a.pad_index = 0;
    z.pad_index = 1;
    a.track_width_um = z.track_width_um = 100;
    z.exit_point = {0, 1000};

    SECTION("vertical connection in reverse order") {
        std::reverse(result.chosen.begin(), result.chosen.end());
        gpu2::join_exits(board, result, route);
        REQUIRE(route.nets[0].wires.size() == 1);
        return;
    }
    SECTION("missing exit") { result.chosen.pop_back(); }
    SECTION("extra exit") { result.chosen.push_back(a); }
    SECTION("duplicate pad") { z.pad_index = 0; }
    SECTION("wrong pad") { z.pad_index = 2; }
    SECTION("different layers") { z.escape_layer = 1; }
    SECTION("plane") { board.layers[0].power = true; }
    SECTION("different widths") { z.track_width_um = 200; }
    SECTION("offset") { z.exit_point.x = 100; }
    SECTION("same side") { z.exit_side = a.exit_side; }
    SECTION("no room for the outside track") {
        board.boundaries.push_back({{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}});
        a.exit_point = {1600, 9000};
        z.exit_point = {1600, 1000};
    }
    REQUIRE_THROWS_AS(gpu2::join_exits(board, result, route), std::runtime_error);
    REQUIRE(route.nets[0].wires.empty());
}

TEST_CASE("GPU2: connect all 5000 nets on the 16-layer carrier", "[gpu_bga_escape]") {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = cfg.bga_grid_y = 10;
    cfg.bga_rows = cfg.bga_cols = 10;
    cfg.pitch_nm = 800000;
    cfg.copper_layers = 16;
    const auto carrier = make_synthetic_multibga_carrier(cfg);
    const auto lanes = gpu2::carrier_lanes(carrier);
    const auto& board = carrier.board;
    const auto rules = default_bga_router_opts();
    REQUIRE(board.nets.size() == 5000);
    // The CPU and HIP screen gave this copper. KiCad checked the exported board.
    constexpr auto expected = "a036243cc49ef3a38f64cd58471e80011ee174c6f1ade8f792e39cc98d306de6";
    for (int threads : {1, 16}) {
        CAPTURE(threads);
        auto options = gpu2::lane_options();
        options.threads = threads;
        RouteResult route;
        auto exits = solve_bga_escapes_cpu_authoritative(board, lanes, rules, options, route);
        INFO(exits.error);
        REQUIRE(exits.ok);
        REQUIRE(exits.chosen.size() == 10000);
        if (threads == 16) std::reverse(exits.chosen.begin(), exits.chosen.end());
        gpu2::join_exits(board, exits, route);
        REQUIRE(verify_routes(board, route, rules).empty());
        int horizontal = 0, vertical = 0, outside = 0;
        for (int i = 0; i < 5000; ++i) {
            CAPTURE(i);
            REQUIRE(krtest::copper_connected(board, route, i));
            REQUIRE_FALSE(route.nets[i].wires.empty());
            const auto& pts = route.nets[i].wires.back().pts;
            if (pts.size() == 6) ++outside;
            else if (pts.size() == 2 && pts.front().y == pts.back().y) ++horizontal;
            else if (pts.size() == 2 && pts.front().x == pts.back().x) ++vertical;
            else FAIL("The connection is not a straight track or an outside path.");
        }
        REQUIRE(horizontal == 4500);
        REQUIRE(vertical == 450);
        REQUIRE(outside == 50);
        REQUIRE(hash_route_result_sha256(route) == expected);
    }
}

TEST_CASE("GPU2: select the discrete gfx1201 by capabilities", "[gpu_bga_escape][gpu_macro]") {
    BgaAdapter igpu{0, "Radeon", "gfx1036", true, 2, 512ULL << 20};
    BgaAdapter rx{1, "RX 9070 XT", "gfx1201:xnack-", false, 64, 16ULL << 30, 3, 0};
    REQUIRE(select_bga_adapter({igpu, rx})->ordinal == 1);
    std::swap(igpu.ordinal, rx.ordinal);
    REQUIRE(select_bga_adapter({rx, igpu})->ordinal == 0);
    REQUIRE_FALSE(select_bga_adapter({igpu}));
    igpu.arch = "gfx1201";
    REQUIRE_FALSE(select_bga_adapter({igpu}));
    igpu.integrated = false;
    igpu.arch = "gfx12010";
    REQUIRE_FALSE(select_bga_adapter({igpu}));
    igpu.arch = "gfx1201";
    REQUIRE(select_bga_adapter({igpu, rx})->ordinal == 0);
    igpu.compute_units = 64;
    REQUIRE(select_bga_adapter({igpu, rx})->ordinal == 0);
    igpu.vram_bytes = rx.vram_bytes;
    REQUIRE(select_bga_adapter({rx, igpu})->pci_bus == 0);
    REQUIRE_FALSE(select_bga_adapter({}));
}

TEST_CASE("GPU2: bound dispatches and saturate fixed-point scores", "[gpu_bga_escape][gpu_macro]") {
    using namespace kr::bga_cost;
    REQUIRE(add(high, 1) == high);
    REQUIRE(add(low, -1) == low);
    REQUIRE(product(low, -1) == high);
    REQUIRE(product(-2, high) == low);
    REQUIRE(product(2, low) == low);
    REQUIRE(product(-2, -3) == 6);
    REQUIRE(rounded(high, 1000) == high / 1000 + 1);
    LayerAssignBatch b;
    const auto n = kGpu2MaxCandidatesPerChunk + 1;
    b.net_idx.resize(n);
    b.legal.resize(n, 1);
    b.tile_overflow_delta.resize(n, 2);
    b.via_span_cost.resize(n, 1);
    b.non_pref_dir_penalty.resize(n);
    b.ref_plane_dist_penalty.resize(n);
    b.bus_mismatch_penalty.resize(n);
    LayerAssignWeights weights;
    weights.alpha_overflow = high;
    const auto chunks = score_layer_assign_batch_cpu(b, weights, 4, n);
    REQUIRE(chunks.size() == 2);
    CHECK(chunks.front().count == kGpu2MaxCandidatesPerChunk);
    CHECK(chunks.back().offset == kGpu2MaxCandidatesPerChunk);
    CHECK(chunks.back().count == 1);
    CHECK(b.scores.back() == high);
}

TEST_CASE("GPU2: certified first-pass guides survive permuted scores", "[gpu_bga_escape][gpu_macro]") {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = 2;
    cfg.bga_grid_y = 1;
    cfg.bga_rows = cfg.bga_cols = 4;
    cfg.pitch_nm = 800000;
    cfg.bga_spacing_mm = 8;
    cfg.board_margin_mm = 2;
    cfg.target_nets = 8;
    for (int layers : {8, 16}) {
        cfg.copper_layers = layers;
        const auto board = make_synthetic_multibga_carrier(cfg).board;
        auto opt = default_bga_router_opts();
        opt.grid_um = 100;
        REQUIRE_FALSE(opt.gpu_escape_macros);
        opt.gpu_escape_macros = true;
        opt.escape_planner = false;
        REQUIRE_FALSE(route_board(board, opt).gpu_escape_macros.enabled);
        opt.escape_planner = true;
        std::string reference;
        for (const auto& [threads, permute] : {std::pair{1, false}, {4, false}, {4, true}, {16, false}, {0, false}}) {
            CAPTURE(layers, threads, permute);
            opt.threads = threads;
            if (permute) {
                opt.bga_escape_scorer = [](auto batch, auto& scores) {
                    score_bga_escape_batch_cpu(batch, {});
                    scores.assign(batch.scores.rbegin(), batch.scores.rend());
                };
                opt.bga_layer_scorer = [](auto batch, auto& scores) {
                    score_layer_assign_batch_cpu(batch, {});
                    scores.assign(batch.scores.rbegin(), batch.scores.rend());
                };
            } else {
                opt.bga_escape_scorer = {};
                opt.bga_layer_scorer = {};
            }
            const auto result = route_board(board, opt);
            const auto& report = result.gpu_escape_macros;
            CAPTURE(report.error, report.fallback, report.arrays, report.escapes, report.assigned_nets,
                    report.escape_chunks, report.layer_chunks, report.rejected_scores);
            REQUIRE(report.enabled);
            REQUIRE(report.error.empty());
            REQUIRE(report.arrays == 2);
            REQUIRE(report.escapes > 0);
            REQUIRE(report.assigned_nets > 0);
            if (permute) {
                REQUIRE(report.rejected_scores > 0);
            } else {
                REQUIRE(report.rejected_scores == 0);
                if (report.selected_device) {
                    REQUIRE(report.fallback.empty());
                    REQUIRE(report.escape_chunks > 0);
                    REQUIRE(report.layer_chunks > 0);
                } else {
                    REQUIRE_FALSE(report.fallback.empty());
                }
            }
            REQUIRE(verify_routes(board, result, opt).empty());
            REQUIRE(board.nets.size() == 8);
            for (int net = 0; net < 8; ++net)
                REQUIRE(krtest::copper_connected(board, result, net));
            std::ostringstream session;
            write_ses(session, board, result, "macro", "macro.dsn");
            if (threads == 1) reference = session.str();
            REQUIRE_FALSE(reference.empty());
            REQUIRE(session.str() == reference);
        }
    }
}
