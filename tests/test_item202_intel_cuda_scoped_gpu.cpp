// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone class C checks. A live run fails on any unexpected CPU fallback.
#include "kr/gpu_scoped_intel_cuda.hpp"
#include "kr/input_sha256.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
namespace sg = kr::scoped_gpu;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void check(const sg::Report& r, const sg::Options& opt, std::size_t n) {
    require(r.used == opt.backend && r.refusal.empty(), "wrong backend " + r.refusal);
    if (opt.backend == sg::Backend::cpu) return;
    require(r.checked == n && r.mismatches == 0, "incomplete score certification");
    static bool logged = false;
    if (!logged) {
        std::cout << "deviceName=" << r.device_name << " driverVersion=" << r.driver_version
                  << " defaultSubgroupSize=" << r.default_width << " subgroupSize=" << r.width << '\n';
        logged = true;
    }
}

void append(std::string& bytes, std::int64_t x) {
    for (int i = 0; i < 64; i += 8)
        bytes.push_back(char(std::uint64_t(x) >> i));
}
template <class T> void collect(std::string& bytes, const std::vector<T>& values) {
    append(bytes, values.size());
    for (auto value : values)
        append(bytes, value);
}

struct Graph {
    MisConflictGraph graph;
    std::vector<CandidateMetrics> metrics;
};
Graph fixture(int n, int radius) {
    Graph f;
    for (int i = 0; i < n; ++i) {
        int key = (i * 37) % n;
        CandidateMetrics m;
        m.key = {key / 2, key % 2};
        m.wire_length_nm = i % 29 * 1000;
        m.via_count = i % 3;
        m.bend_count = i % 5;
        m.congestion_cost_fp = i % 17;
        m.history_cost_fp = i % 11;
        m.conflict_degree = 2 * radius;
        m.priority_bonus_fp = i % 7;
        f.graph.keys.push_back(m.key);
        f.metrics.push_back(m);
        for (int j = 1; j <= radius; ++j)
            f.graph.edges.emplace_back(i, (i + j) % n);
    }
    return f;
}

void mis(std::string& bytes, const Graph& f, const sg::Options& opt) {
    auto out = sg::select(f.graph, f.metrics, {}, opt);
    check(out.report, opt, f.metrics.size());
    auto& result = out.result;
    require(result.report.independent_verified && result.report.maximal_verified &&
                verify_mis_independent(f.graph, result.selected_indices) &&
                verify_mis_maximal(f.graph, result.selected_indices),
            "invalid MIS");
    collect(bytes, result.effective_scores);
    collect(bytes, result.selected_indices);
    std::cout << " MIS=" << f.metrics.size() << '/' << result.selected_indices.size();
}

void boundaries(const sg::Options& opt) {
    sg::Report r;
    require(!sg::detail::certify(r, {1, 2, 3}, {4, 2, 5}) && r.checked == 3 && r.mismatches == 2,
            "corrupt scores accepted");
    require(!sg::detail::certify(r, {1, 2}, {1}), "truncated advice accepted");
    MisConflictGraph g{{{1, 0}, {2, 0}, {3, 0}}, {{0, 1}}, true};
    require(!sg::detail::certify_selection(r, g, {0, 2}, {2, 0}) &&
                !sg::detail::certify_selection(r, g, {0, 1}, {0, 1}),
            "bad order or conflict accepted");
    auto f = fixture(2049, 0);
    f.graph.enforce_one_per_net = false;
    f.graph.edges = {{0, 1}, {1, 0}, {-1, 0}, {0, 0}, {0, 5000}, {1, 2}};
    for (auto& m : f.metrics)
        m = CandidateMetrics{m.key};
    f.metrics[3].wire_length_nm = INT64_MIN;
    f.metrics[3].via_count = 1;
    f.metrics[4].wire_length_nm = INT64_MAX;
    f.metrics[4].via_count = 1;
    auto result = sg::select(f.graph, f.metrics, {}, opt);
    check(result.report, opt, f.metrics.size());
    require(result.result.effective_scores[3] == INT64_MAX - 100000 &&
                result.result.effective_scores[4] == INT64_MIN && result.result.selected_indices.front() == 0,
            "saturation or tie");
    sg::Options limited = opt;
    limited.backend = sg::Backend::intel_vulkan;
    limited.memory_limit = 1;
    auto fallback = sg::select(f.graph, f.metrics, {}, limited);
    require(fallback.report.refusal == "cpu_fallback:memory_limit" &&
                fallback.result.selected_indices == result.result.selected_indices,
            "MIS memory refusal");
    // An accepted edge cap is per chunk. A single row over the cap must refuse.
    auto overloaded = f;
    overloaded.graph.edges.assign(kDefaultMaxChunkEdges + 1, {0, 1});
    limited.memory_limit = 1 << 24;
    require(sg::select(overloaded.graph, overloaded.metrics, {}, limited).report.refusal ==
                "cpu_fallback:chunk_limit",
            "oversized CSR row accepted");
    limited.device_name = "nonexistent adapter";
    auto missing = sg::select(f.graph, f.metrics, {}, limited);
#ifdef KR_SCOPED_VULKAN
    require(missing.report.refusal == "cpu_fallback:no_valid_adapter", "Intel adapter refusal");
#else
    require(missing.report.refusal == "cpu_fallback:vulkan_not_built", "portable Intel refusal");
#endif
    limited.backend = sg::Backend::cuda;
    auto cuda = sg::select(f.graph, f.metrics, {}, limited);
    require(cuda.report.used == sg::Backend::cpu && !cuda.report.refusal.empty() &&
                cuda.result.effective_scores == result.result.effective_scores,
            "CUDA refusal");
    require(sg::select({}, {}, {}, limited).report.refusal == "cpu_fallback:below_batch_gate",
            "tiny batch accepted");
    constexpr int n = 2051;
    BgaCandidateBatch b;
    b.bga_idx.resize(n);
    b.length_nm.resize(n);
    b.target_misalign_nm.resize(n);
    b.via_count.resize(n, 1);
    b.via_span_layers.resize(n);
    b.channel_demand.resize(n);
    b.crossing_inversions.resize(n);
    b.ring_layer_mismatch.resize(n);
    b.non_primary_dogbone.resize(n);
    b.length_nm[0] = 499;
    b.length_nm[1] = 500;
    b.target_misalign_nm[2] = 500000;
    b.length_nm.back() = INT64_MAX;
    BgaScoringWeights weights;
    weights.length_per_um = INT64_MAX;
    weights.via_penalty = -7;
    auto rounded = sg::score(b, weights, opt);
    check(rounded.report, opt, n);
    require(rounded.values[0] == -7 && rounded.values[1] == INT64_MAX - 7 && rounded.values[2] == 993 &&
                rounded.values.back() == INT64_MAX - 7,
            "BGA rounding");
    limited.memory_limit = 1;
    auto low = sg::score(b, weights, limited);
    require(low.report.refusal == "cpu_fallback:memory_limit" && low.values == rounded.values,
            "escape memory refusal");
    LayerAssignBatch invalid;
    invalid.net_idx.push_back(0);
    try {
        sg::score(invalid, {}, opt);
        throw std::runtime_error("short column accepted");
    } catch (const std::invalid_argument&) {
    }
}

std::string exercise(const Graph& sparse, const Graph& dense, const SyntheticCarrierBoard& carrier,
                     const LayerAssignProblem& problem, const sg::Options& opt) {
    std::string bytes;
    std::cout << "threads=" << opt.threads;
    mis(bytes, sparse, opt);
    mis(bytes, dense, opt);
    BgaEscapeOptions escape;
    escape.threads = opt.threads;
    std::size_t exits = 0, layers = 0;
    escape.advisory_scorer = [&](const BgaCandidateBatch& batch, auto& advice) {
        auto out = sg::score(batch, escape.weights, opt);
        check(out.report, opt, batch.size());
        exits += batch.size();
        advice = std::move(out.values);
        collect(bytes, advice);
    };
    RouterOptions router;
    router.edge_clearance_um = 500;
    router.hole_clearance_um = router.hole_to_hole_um = 250;
    router.clearance_margin_um = 10;
    router.routed_margin_um = 1;
    RouteResult route;
    auto solved = solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, router, escape, route);
    require(solved.ok && solved.escaped_balls == 600 && !solved.verify_violations &&
                !solved.copper_continuity_failures && !solved.advisory_anomalies_rejected && exits >= 38200,
            "BGA assignment " + solved.error);
    for (const auto& c : solved.chosen) {
        append(bytes, c.bga_idx);
        append(bytes, c.ball_idx);
        append(bytes, c.candidate_idx);
        append(bytes, c.escape_layer);
    }
    bytes += solved.result_sha256;
    LayerAssignOptions la;
    la.threads = opt.threads;
    la.advisory_scorer = [&](const LayerAssignBatch& batch, auto& advice) {
        auto out = sg::score(batch, problem.weights, opt);
        check(out.report, opt, batch.size());
        layers += batch.size();
        advice = std::move(out.values);
        collect(bytes, advice);
    };
    auto assigned = solve_layer_assignment_cpu_authoritative(problem, la);
    require(assigned.ok && !assigned.advisory_anomalies_rejected && layers >= 320000,
            "layer assignment " + assigned.error);
    collect(bytes, assigned.assigned_layer);
    bytes += assigned.result_sha256;
    std::cout << " escape=" << exits << " layer=" << layers << " mismatches=0 sha256=" << input_sha256(bytes)
              << '\n';
    return bytes;
}
} // namespace

int main(int argc, char** argv) try {
    std::cout << std::unitbuf;
    sg::Options opt;
    std::string mode = argc > 1 ? argv[1] : "--cpu";
    // Run in a separate process with VK_DRIVER_FILES pointing to an absent ICD.
    if (mode == "--no-vulkan") {
        opt.backend = sg::Backend::intel_vulkan;
        auto graph = fixture(2048, 2);
        auto result = sg::select(graph.graph, graph.metrics, {}, opt);
        require(result.report.used == sg::Backend::cpu &&
                    result.report.refusal.starts_with("cpu_fallback:dispatch_failed:") &&
                    result.result.selected_indices ==
                        sg::select(graph.graph, graph.metrics, {}, {}).result.selected_indices,
                "Vulkan loader failure did not preserve CPU selection");
        return 0;
    }
    if (mode == "--intel")
        opt.backend = sg::Backend::intel_vulkan;
    else if (mode == "--cuda")
        opt.backend = sg::Backend::cuda;
    else
        require(mode == "--cpu", "expected --cpu, --intel or --cuda");
    boundaries(opt);
    auto sparse = fixture(2560, 3);
    auto dense = fixture(4096, 128);
    CarrierGeneratorConfig cfg;
    cfg.copper_layers = 16;
    cfg.bga_cols = 13;
    cfg.target_nets = 300;
    auto carrier = make_synthetic_multibga_carrier(cfg);
    cfg.bga_cols = cfg.bga_rows = 50;
    cfg.bga_spacing_mm = 60;
    cfg.target_nets = 5000;
    auto problem = make_synthetic_multibga_carrier(cfg).layer_problem;
    auto run = [&](const sg::Options& o) { return exercise(sparse, dense, carrier, problem, o); };
    auto baseline = run({});
    for (int threads : {4, 16}) {
        sg::Options cpu;
        cpu.threads = threads;
        require(run(cpu) == baseline, "CPU thread divergence");
    }
    if (opt.backend != sg::Backend::cpu) {
        for (int threads : {1, 4, 16, 1, 16}) {
            opt.threads = threads;
            require(run(opt) == baseline, "GPU divergence");
        }
        std::cout << "GPU 5/5 identical, zero fallback\n";
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAILED " << e.what() << '\n';
    return 1;
}
