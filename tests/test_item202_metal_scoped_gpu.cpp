// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone Item 202 harness. A Metal build fails on any unexpected fallback.
#include "kr/gpu_scoped_metal.hpp"
#include "kr/input_sha256.hpp"
#include "../experiments/gpu_bga/connections.hpp"
#include "route_checks.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;
namespace sm = kr::gpu::scoped_metal;
static_assert(sm::result_class == gpu::ResultClass::Advice);
#ifdef KR_TEST_SCOPED_METAL
constexpr sm::Submit backend = sm::submit_metal;
#else
constexpr sm::Submit backend = nullptr;
#endif

void require(bool condition, const std::string& why) {
    if (!condition) throw std::runtime_error(why);
}

// Length-prefixed little-endian words, independent of ABI and struct padding.
struct Record {
    std::string bytes;
    void word(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            bytes.push_back(static_cast<char>(v & 255));
            v >>= 8;
        }
    }
    void append(const auto& values) {
        word(values.size());
        for (auto v : values) word(v);
    }
};

sm::Answers checked(const sm::Batch& batch, sm::Options opt, Record& record) {
    auto r = sm::evaluate(batch, opt);
    if (opt.submit) {
        require(r.used_metal && r.device.unified && r.device.dispatches && r.device.shared_bytes &&
                r.device.simd_width && r.device.max_threads && !r.device.name.empty() &&
                r.scores_checked == r.answers.scores.size() && !r.score_mismatches && !r.selection_mismatch,
                "live Metal check failed: " + r.fallback_reason + " mismatches=" + std::to_string(r.score_mismatches));
        static bool logged = false;
        if (!std::exchange(logged, true))
            std::cout << "device=" << r.device.name << " unified=" << r.device.unified
                      << " max_threads=" << r.device.max_threads << " simd=" << r.device.simd_width
                      << " shared_alias=1\n";
    } else {
        require(!r.used_metal && r.fallback_reason == "Metal backend unavailable", "unexpected CPU status");
    }
    record.append(r.answers.scores);
    record.append(r.answers.selected_indices);
    return std::move(r.answers);
}

void graph_case(int n, sm::Options opt, Record& record) {
    MisConflictGraph graph;
    std::vector<CandidateMetrics> metrics(n);
    for (int i = 0; i < n; ++i) {
        // Permute the input, retain exact ties and duplicate keys, including negative net IDs.
        const int j = i * 73 % n;
        auto& m = metrics[i];
        m.key = {j / 4 - 1, (j % 4) / 2};
        graph.keys.push_back(m.key);
        const int k = j / 8;
        m.wire_length_nm = (k * 37 % 101) * 1000;
        m.via_count = k % 3;
        m.bend_count = k % 5;
        m.congestion_cost_fp = k % 13;
        m.history_cost_fp = k % 7;
        m.conflict_degree = 6;
        m.priority_bonus_fp = k % 17;
        for (int jump : {1, 17, 89}) graph.edges.emplace_back(i, (i + jump) % n);
    }
    graph.edges.insert(graph.edges.end(), {{0, 0}, {-1, 2}, {1, n}, {1, 0}});
    auto answer = checked(sm::MisBatch{graph, metrics}, opt, record);
    auto cpu = select_conflict_mis(graph, score_candidates_fixed_point(metrics));
    require(answer.selected_indices == cpu.selected_indices && answer.scores == cpu.effective_scores &&
            verify_mis_independent(graph, answer.selected_indices) && verify_mis_maximal(graph, answer.selected_indices),
            "MIS order, scores, independence or maximality");
    std::cout << " mis=" << n << "/" << answer.selected_indices.size();
}

SyntheticCarrierBoard synthetic(int layers, bool dense) {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = dense ? 10 : 2;
    cfg.bga_grid_y = dense ? 10 : 5;
    cfg.bga_rows = dense ? 10 : 12;
    cfg.bga_cols = 10;
    cfg.copper_layers = layers;
    cfg.pitch_nm = layers == 8 ? 1000000 : 800000;
    cfg.target_nets = dense ? 0 : 300;
    auto carrier = make_synthetic_multibga_carrier(cfg);
    if (dense) {
        carrier.bgas = gpu2::carrier_lanes(carrier);
    } else {
        for (std::size_t i = 0; i < carrier.bgas.size(); ++i) {
            auto& array = carrier.bgas[i];
            array.exit_sides = {false, false, i % 2 == 0, i % 2 != 0};
            std::erase_if(array.balls, [](const auto& ball) { return ball.net_index < 0; });
            std::sort(array.balls.begin(), array.balls.end(),
                      [](const auto& a, const auto& b) { return a.net_index < b.net_index; });
        }
    }
    return carrier;
}

void carrier_case(const SyntheticCarrierBoard& carrier, sm::Options opt, Record& record) {
    const auto& board = carrier.board;
    const auto& problem = carrier.layer_problem;
    const auto nets = board.nets.size();
    const bool dense = nets == 5000;
    RouterOptions rules;
    rules.edge_clearance_um = 500;
    rules.hole_clearance_um = rules.hole_to_hole_um = 250;
    auto eo = dense ? gpu2::lane_options() : BgaEscapeOptions{};
    LayerAssignOptions lo;
    eo.threads = lo.threads = opt.threads;
    std::size_t escapes = 0, layers = 0;
    eo.advisory_scorer = [&](const auto& batch, auto& out) {
        out = checked(sm::EscapeBatch{batch, eo.weights}, opt, record).scores;
        escapes += out.size();
    };
    lo.advisory_scorer = [&](const auto& batch, auto& out) {
        out = checked(sm::LayerBatch{batch, problem.weights}, opt, record).scores;
        layers += out.size();
    };
    RouteResult route;
    const auto e = solve_bga_escapes_cpu_authoritative(board, carrier.bgas, rules, eo, route);
    const auto a = solve_layer_assignment_cpu_authoritative(problem, lo);
    require(e.ok && a.ok, e.error + a.error);
    require(!e.advisory_anomalies_rejected && !a.advisory_anomalies_rejected &&
            !e.verify_violations && !e.copper_continuity_failures, "CPU certificate rejected");
    require(escapes == std::size_t(e.candidates_generated) && e.chosen.size() == 2 * nets &&
            a.assigned_layer.size() == nets && (dense ? (escapes >= 38200 && layers >= 320000) : nets == 300),
            "incomplete synthetic batch");
    for (int layer : a.assigned_layer)
        require(layer >= 0 && !problem.layers.at(layer).is_plane, "invalid layer");
    for (const auto& c : e.chosen) {
        record.word(c.bga_idx);
        record.word(c.ball_idx);
        record.word(c.candidate_idx);
    }
    record.append(a.assigned_layer);
    gpu2::join_exits(board, e, route);
    for (std::size_t i = 0; i < nets; ++i)
        require(krtest::copper_connected(board, route, static_cast<int>(i)), "open synthetic net");
    require(verify_routes(board, route, rules).empty(), "synthetic clearance failure");
    record.append(hash_route_result_sha256(route));
    record.append(a.result_sha256);
    std::cout << " nets=" << nets << " scores=" << escapes << "/" << layers << std::flush;
}

std::string sweep(sm::Options opt) {
    Record record;
    std::cout << (opt.submit ? "Metal" : "CPU") << " threads=" << opt.threads << std::flush;
    for (int n : {2560, 4096}) graph_case(n, opt, record);
    for (int layers : {8, 16}) carrier_case(synthetic(layers, false), opt, record);
    carrier_case(synthetic(16, true), opt, record);
    const auto digest = input_sha256(record.bytes);
    std::cout << " score_mismatches=0 conflicts=0 sha256=" << digest << std::endl;
    return digest;
}

void expect_invalid(const sm::Batch& batch) {
    try {
        (void)sm::evaluate(batch, {backend});
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("malformed input accepted");
}

void refusals(const sm::Batch& batch) {
    const auto expected = sm::evaluate(batch).answers;
    auto refused = [&](sm::Options opt, const std::string& why) {
        auto r = sm::evaluate(batch, opt);
        require(r.answers == expected && !r.used_metal && !r.device.dispatches &&
                r.fallback_reason == why, "incorrect fallback for " + why);
    };
    refused({backend, 1, true}, "GPU disabled");
    refused({backend, 1, false, 1}, "device memory limit exceeded");
#ifdef KR_TEST_SCOPED_METAL
    if (std::holds_alternative<sm::MisBatch>(batch)) {
        const auto bytes = sm::evaluate(batch, {backend}).device.shared_bytes;
        refused({backend, 1, false, bytes - 1}, "device memory limit exceeded");
    }
    // Enough room for the output alone, but not the page-rounded shared input.
    refused({backend, 1, false, 8 * expected.scores.size()}, "device memory limit exceeded");
#endif
    refused({[](const sm::Batch&, std::size_t, sm::Answers& out, sm::DeviceInfo&) -> std::string {
        out.scores = {123};
        return "submission failed";
    }}, "submission failed");
}

void edge_cases() {
    Record record;
    constexpr int n = kGpuMisMinBatchGate;
    MisConflictGraph g;
    g.enforce_one_per_net = false;
    std::vector<CandidateMetrics> metrics(n);
    for (int i = 0; i < n; ++i) {
        g.keys.push_back({3, 0});
        metrics[i].key = g.keys.back();
        metrics[i].wire_length_nm = i % 2 ? INT64_MIN : INT64_MAX;
        metrics[i].via_count = i % 3 - 1;
        if (i && i < 100) g.edges.emplace_back(0, i);
    }
    sm::MisBatch mis{g, metrics};
    mis.weights.length_weight = -1;
    mis.weights.via_weight = INT64_MIN;
    const auto cpu = checked(mis, {backend}, record);
    refusals(mis);
    auto corrupt = sm::evaluate(mis, {[](const sm::Batch& b, std::size_t, sm::Answers& out, sm::DeviceInfo&) {
        out = sm::evaluate(b).answers;
        out.scores.front() ^= 1;
        out.scores[n / 2] ^= 1;
        out.scores.pop_back();
        return std::string{};
    }});
    require(!corrupt.used_metal && corrupt.score_mismatches == 3 && !corrupt.selection_mismatch &&
            corrupt.answers == cpu, "partial scores were accepted");
    auto reversed = sm::evaluate(mis, {[](const sm::Batch& b, std::size_t, sm::Answers& out, sm::DeviceInfo&) {
        out = sm::evaluate(b).answers;
        std::reverse(out.selected_indices.begin(), out.selected_indices.end());
        return std::string{};
    }});
    require(!reversed.used_metal && !reversed.score_mismatches && reversed.selection_mismatch &&
            reversed.answers == cpu, "wrong selection order was accepted");
    metrics.pop_back();
    expect_invalid(mis);
    g.keys.pop_back();
    require(sm::evaluate(mis, {backend}).fallback_reason == "below dispatch threshold", "MIS floor");

    BgaCandidateBatch escape;
    LayerAssignBatch layer;
    constexpr std::int64_t distances[] = {0, 499, 500, 501, 499999, 500000, 500001, INT64_MIN, INT64_MAX};
    for (int i = 0; i <= n; ++i) {
        escape.bga_idx.push_back(0);
        escape.length_nm.push_back(distances[i % 9]);
        escape.target_misalign_nm.push_back(distances[(i / 9) % 9]);
        escape.via_count.push_back(i % 3 - 1);
        escape.via_span_layers.push_back(i % 4);
        escape.channel_demand.push_back(i % 11);
        escape.crossing_inversions.push_back(i % 13);
        escape.ring_layer_mismatch.push_back(i % 5);
        escape.non_primary_dogbone.push_back(i % 2);
        layer.net_idx.push_back(i);
        layer.legal.push_back(i >= 64 && i % 3);
        layer.tile_overflow_delta.push_back(i % 5 - 2);
        layer.via_span_cost.push_back(i % 7 - 3);
        layer.non_pref_dir_penalty.push_back(i % 11);
        layer.ref_plane_dist_penalty.push_back(i % 13);
        layer.bus_mismatch_penalty.push_back(i % 17);
    }
    sm::EscapeBatch e{escape};
    sm::LayerBatch l{layer};
    checked(e, {backend}, record);
    e.weights.length_per_um = INT64_MAX;
    e.weights.via_penalty = INT64_MIN;
    l.weights.alpha_overflow = INT64_MIN;
    l.weights.beta_via_span = INT64_MAX;
    checked(e, {backend}, record);
    checked(l, {backend}, record);
    refusals(e);
    refusals(l);
    layer.legal.pop_back();
    escape.channel_demand.clear();
    expect_invalid(e);
    expect_invalid(l);
    std::cout << "refusals, corrupt advice, tails and saturation passed\n";
}
}  // namespace

int main() try {
    edge_cases();
    const auto expected = sweep({nullptr, 1});
    require(expected == "a438596efd2eb2654e7b1c6112130a74f70bb5aec37f25b55b5d881ea8d6ccd2",
            "pinned CPU sweep changed");
    for (int threads : {4, 16}) require(sweep({nullptr, threads}) == expected, "CPU parity");
#ifdef KR_TEST_SCOPED_METAL
    for (int threads : {1, 4, 16, 4, 1}) require(sweep({backend, threads}) == expected, "Metal parity");
    std::cout << "Metal 5/5 identical\n";
#endif
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
