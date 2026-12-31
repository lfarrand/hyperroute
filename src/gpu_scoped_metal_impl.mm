// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include "kr/gpu_scoped_metal.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <optional>
#include <type_traits>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>

namespace kr::gpu::scoped_metal {
namespace {

// One score per input row. Saturation is not associative, so keep the CPU term order.
// In a graph round each SIMD group owns one vertex. Separate dispatches make the
// snapshot of active vertices immutable until all local maxima have been found.
constexpr auto source = R"metal(
#include <metal_stdlib>
using namespace metal;
struct Row { long v[8]; long score; };
struct Vertex { uint first, end, netFirst, netEnd, original; };
constant long high = 0x7fffffffffffffffL;
constant long low = -0x7fffffffffffffffL - 1L;

long plus_sat(long a, long b) {
    if (b > 0 && a > high - b) return high;
    if (b < 0 && a < low - b) return low;
    return a + b;
}
long times_sat(long a, long b) {
    if (a > 0) {
        if (b > high / a) return high;
        if (b < low / a) return low;
    } else if (a < 0) {
        if (b > 0 && a < low / b) return low;
        if (b < 0 && a < high / b) return high;
    }
    return a * b;
}
long rounded(long nm, long unit) {
    return nm / unit + long(nm % unit >= unit / 2);
}

kernel void score(device Row* rows [[buffer(0)]], constant long* w [[buffer(1)]],
                  constant uint& kind [[buffer(2)]], uint i [[thread_position_in_grid]]) {
    device Row& row = rows[i];
    uint terms = 7;
    if (kind == 1) {
        // Skip the last penalty for a whole group of primary dogbones.
        terms += simd_max(uint(row.v[7] != 0));
    } else if (kind == 2) {
        // A group with no bus mismatch can omit the last multiplication.
        terms = 4 + uint(simd_sum(uint(row.v[4] != 0)) != 0);
        if (row.v[5] == 0) {
            row.score = high / 4;
            return;
        }
    }
    long s = 0;
    for (uint j = 0; j < terms; ++j) {
        long a = row.v[j];
        if (kind == 1 && j == 0) a = rounded(a, 1000);
        if (kind == 1 && j == 5) a = rounded(a, 1000000);
        s = plus_sat(s, times_sat(a, w[j]));
    }
    row.score = s;
}

// state: 0 active, 1 selected, 2 excluded. The two phases only read the
// neighbours' state in phase zero and only read their picks in phase one.
kernel void round_mis(device const Row* rows [[buffer(0)]], device const Vertex* vertices [[buffer(1)]],
                      device const uint* edges [[buffer(2)]], device uint* state [[buffer(3)]],
                      device uint* pick [[buffer(4)]], constant uint& retire [[buffer(5)]],
                      uint u [[threadgroup_position_in_grid]], uint lane [[thread_index_in_simdgroup]],
                      uint width [[threads_per_simdgroup]]) {
    if (state[u] != 0) {
        if (!retire && !lane) pick[u] = 0;
        return;
    }
    Vertex node = vertices[u];
    long s = rows[node.original].score;
    uint blocked = 0;
    for (uint range = 0; range < 2; ++range) {
        uint start = range ? node.netFirst : node.first;
        uint end = range ? node.netEnd : node.end;
        for (ulong k = ulong(start) + lane; k < end; k += width) {
            uint v = range ? uint(k) : edges[k];
            if (retire) {
                blocked |= pick[v];
            } else if (state[v] == 0) {
                long other = rows[vertices[v].original].score;
                blocked |= uint(other > s || (other == s && v < u));
            }
        }
    }
    uint any = simd_max(blocked);
    if (!lane) {
        if (!retire) pick[u] = uint(!any);
        else state[u] = pick[u] ? 1 : (any ? 2 : 0);
    }
}
)metal";

using Terms = std::array<std::int64_t, 8>;
struct Row { Terms v; std::int64_t score; };
struct Vertex { std::uint32_t first, end, net_first, net_end, original; };
static_assert(sizeof(Row) == 72 && sizeof(Vertex) == 20);

struct Engine {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLComputePipelineState> score, round;
    Engine() {
        if (!device.hasUnifiedMemory || ![device supportsFamily:MTLGPUFamilyApple7] || !queue)
            throw std::runtime_error("unified Apple GPU unavailable");
        NSError* error = nil;
        auto lib = [device newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
        if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
        auto compile = [&](NSString* name) {
            auto fn = [lib newFunctionWithName:name];
            auto pipeline = [device newComputePipelineStateWithFunction:fn error:&error];
            if (!pipeline) throw std::runtime_error(error.localizedDescription.UTF8String);
            return pipeline;
        };
        score = compile(@"score");
        round = compile(@"round_mis");
    }
};

struct Dispatch {
    const Engine& engine;
    DeviceInfo& info;
    std::size_t limit;

    // mmap supplies independent, page-aligned regions. The last Metal reference
    // owns the mapping even if an encoder or submission fails.
    id<MTLBuffer> shared(std::size_t bytes) {
        const auto page = static_cast<std::size_t>(getpagesize());
        const auto size = ((std::max(bytes, std::size_t{1}) + page - 1) / page) * page;
        if (size > engine.device.maxBufferLength || size > limit - info.shared_bytes)
            throw std::runtime_error("device memory limit exceeded");
        void* ptr = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (ptr == MAP_FAILED) throw std::runtime_error("shared page allocation failed");
        auto buffer = [engine.device newBufferWithBytesNoCopy:ptr length:size options:MTLResourceStorageModeShared
                       deallocator:^(void* p, NSUInteger length) { munmap(p, length); }];
        if (!buffer) {
            munmap(ptr, size);
            throw std::runtime_error("Metal buffer allocation failed");
        }
        if (buffer.contents != ptr || buffer.storageMode != MTLStorageModeShared)
            throw std::runtime_error("Metal buffer does not alias shared pages");
        info.shared_bytes += size;
        return buffer;
    }

    template<class Encode>
    void run(id<MTLComputePipelineState> pipeline, Encode encode) {
        @autoreleasepool {
            auto cmd = [engine.queue commandBuffer];
            auto enc = [cmd computeCommandEncoder];
            if (!enc) throw std::runtime_error("Metal encoder unavailable");
            [enc setComputePipelineState:pipeline];
            encode(enc);
            [enc endEncoding];
            [cmd commit];
            [cmd waitUntilCompleted];
            if (cmd.status != MTLCommandBufferStatusCompleted)
                throw std::runtime_error("Metal command failed");
            ++info.dispatches;
        }
    }
};

Terms fill(Row* rows, const MisBatch& b) {
    for (std::size_t i = 0; i < b.metrics.size(); ++i) {
        const auto& m = b.metrics[i];
        rows[i].v = {m.wire_length_nm, m.via_count, m.bend_count, m.congestion_cost_fp,
                     m.history_cost_fp, m.conflict_degree, m.priority_bonus_fp};
    }
    const auto& w = b.weights;
    return {w.length_weight, w.via_weight, w.bend_weight, w.congestion_weight, w.history_weight,
            w.degree_weight, w.priority_weight};
}

Terms fill(Row* rows, const EscapeBatch& batch) {
    const auto& b = batch.rows;
    for (std::size_t i = 0; i < b.size(); ++i)
        rows[i].v = {b.length_nm[i], b.via_count[i], b.via_span_layers[i], b.channel_demand[i],
                     b.crossing_inversions[i], b.target_misalign_nm[i], b.ring_layer_mismatch[i],
                     b.non_primary_dogbone[i]};
    const auto& w = batch.weights;
    return {w.length_per_um, w.via_penalty, w.via_span_penalty, w.congestion_penalty,
            w.crossing_inversion_penalty, w.target_misalign_per_mm, w.ring_layer_penalty,
            w.non_primary_dogbone_penalty};
}

Terms fill(Row* rows, const LayerBatch& batch) {
    const auto& b = batch.rows;
    for (std::size_t i = 0; i < b.size(); ++i)
        rows[i].v = {b.tile_overflow_delta[i], b.via_span_cost[i], b.non_pref_dir_penalty[i],
                     b.ref_plane_dist_penalty[i], b.bus_mismatch_penalty[i], b.legal[i]};
    const auto& w = batch.weights;
    return {w.alpha_overflow, w.beta_via_span, w.gamma_non_pref_dir, w.delta_ref_plane_dist,
            w.bus_cohesion_penalty};
}

// Reserve the whole graph before the first submission. A budget refusal must
// never leave even a partial score dispatch behind.
struct GraphBuffers {
    id<MTLBuffer> nodes, edges, state, pick;

    GraphBuffers(Dispatch& d, const MisConflictGraph& graph) {
        const auto n = graph.keys.size();
        if (graph.edges.size() > UINT32_MAX / 2) throw std::runtime_error("MIS edge range exceeded");
        nodes = d.shared(n * sizeof(Vertex));
        edges = d.shared(2 * graph.edges.size() * sizeof(uint32_t));
        state = d.shared(n * sizeof(uint32_t));
        pick = d.shared(n * sizeof(uint32_t));
    }
};

// Keep same-net cliques as canonical ranges. Duplicate edges are harmless
// because both reductions are Boolean. Ignore self and out-of-range edges.
void select(Dispatch& d, id<MTLBuffer> rows, const MisConflictGraph& graph,
            const GraphBuffers& buffers, Answers& out) {
    const auto n = graph.keys.size();
    const auto& [nodes, edges, state, pick] = buffers;
    auto* vertices = static_cast<Vertex*>(nodes.contents);
    auto* neighbours = static_cast<uint32_t*>(edges.contents);
    auto* status = static_cast<uint32_t*>(state.contents);
    std::vector<uint32_t> order(n), rank(n);
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return graph.keys[a] < graph.keys[b]; });
    for (uint32_t i = 0; i < n; ++i) rank[order[i]] = i;
    for (uint32_t begin = 0; begin < n;) {
        const int net = graph.keys[order[begin]].net_id;
        uint32_t end = begin + 1;
        if (graph.enforce_one_per_net && net >= 0)
            while (end < n && graph.keys[order[end]].net_id == net) ++end;
        for (auto j = begin; j < end; ++j) vertices[j] = {0, 0, begin, end, order[j]};
        begin = end;
    }
    auto visit_edges = [&](auto add) {
        for (auto [u, v] : graph.edges) {
            if (u == v || u < 0 || v < 0 || uint32_t(u) >= n || uint32_t(v) >= n) continue;
            add(rank[u], rank[v]);
            add(rank[v], rank[u]);
        }
    };
    visit_edges([&](auto u, auto) { ++vertices[u].end; });
    uint32_t offset = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto count = vertices[i].end;
        vertices[i].first = vertices[i].end = offset;
        offset += count;
    }
    visit_edges([&](auto u, auto v) { neighbours[vertices[u].end++] = v; });

    std::size_t active = n;  // anonymous pages start at zero
    while (active) {
        for (uint32_t retire : {0u, 1u}) {
            d.run(d.engine.round, [&](id<MTLComputeCommandEncoder> enc) {
                [enc setBuffer:rows offset:0 atIndex:0];
                [enc setBuffer:nodes offset:0 atIndex:1];
                [enc setBuffer:edges offset:0 atIndex:2];
                [enc setBuffer:state offset:0 atIndex:3];
                [enc setBuffer:pick offset:0 atIndex:4];
                [enc setBytes:&retire length:sizeof(retire) atIndex:5];
                [enc dispatchThreadgroups:MTLSizeMake(n, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(d.engine.round.threadExecutionWidth, 1, 1)];
            });
        }
        const auto remaining = static_cast<std::size_t>(std::count(status, status + n, 0u));
        if (remaining >= active) throw std::runtime_error("Metal MIS made no progress");
        active = remaining;
    }
    for (std::size_t i = 0; i < n; ++i)
        if (status[i] == 1) out.selected_indices.push_back(order[i]);
}

}  // namespace

std::string submit_metal(const Batch& batch, std::size_t limit, Answers& out, DeviceInfo& info) {
    @autoreleasepool {
        try {
            static const Engine engine;
            const auto device = engine.device;
            info = {device.name.UTF8String, bool(device.hasUnifiedMemory), device.maxThreadsPerThreadgroup.width,
                    engine.score.threadExecutionWidth};
            Dispatch d{engine, info, limit};
            const auto n = std::visit([](const auto& b) {
                if constexpr (std::is_same_v<std::decay_t<decltype(b)>, MisBatch>) return b.metrics.size();
                else return b.rows.size();
            }, batch);
            if (n > UINT32_MAX) return "Metal score index range exceeded";
            auto buffer = d.shared(n * sizeof(Row));
            auto* rows = static_cast<Row*>(buffer.contents);
            const auto* mis = std::get_if<MisBatch>(&batch);
            std::optional<GraphBuffers> graph;
            if (mis) graph.emplace(d, mis->graph);
            auto weights = std::visit([&](const auto& b) { return fill(rows, b); }, batch);
            const uint32_t kind = batch.index();  // MIS, escape, layer
            for (std::size_t first = 0; first < n; first += kGpu2MaxCandidatesPerChunk) {
                const auto count = std::min<std::size_t>(n - first, kGpu2MaxCandidatesPerChunk);
                d.run(engine.score, [&](id<MTLComputeCommandEncoder> enc) {
                    [enc setBuffer:buffer offset:first * sizeof(Row) atIndex:0];
                    [enc setBytes:weights.data() length:sizeof(weights) atIndex:1];
                    [enc setBytes:&kind length:sizeof(kind) atIndex:2];
                    [enc dispatchThreads:MTLSizeMake(count, 1, 1)
                       threadsPerThreadgroup:MTLSizeMake(info.simd_width, 1, 1)];
                });
            }
            out = {};
            if (mis) select(d, buffer, mis->graph, *graph, out);
            out.scores.reserve(n);
            for (std::size_t i = 0; i < n; ++i) out.scores.push_back(rows[i].score);
            return {};
        } catch (const std::exception& e) {
            return e.what();
        }
    }
}

}  // namespace kr::gpu::scoped_metal
