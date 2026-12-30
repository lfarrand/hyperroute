// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_scoped_intel_cuda.hpp"

#include <array>
#include <limits>
#include <numeric>
#include <stdexcept>

#ifdef KR_SCOPED_VULKAN
#include <vulkan/vulkan.hpp>
#include "scoped_spv.hpp"
#endif

namespace kr::scoped_gpu {
namespace {
using namespace detail;
using Row = std::array<Word, 8>;

template <class... Columns> void validate(std::size_t n, const Columns&... columns) {
    if (((columns.size() != n) || ...) || n > std::numeric_limits<int>::max())
        throw std::invalid_argument("invalid scoped GPU batch");
}

bool fits(std::uint64_t words, const Options& opt, Report& report) {
    if (words <= opt.memory_limit / sizeof(Word) && words < UINT32_MAX - 32) return true;
    report.refusal = "cpu_fallback:memory_limit";
    return false;
}

template <class GetRow>
Scores evaluate(Scores cpu, const Options& opt, Phase phase, Row weights, GetRow row) {
    const auto n = static_cast<unsigned>(cpu.values.size());
    if (opt.backend == Backend::cpu || !fits(9 + 9ULL * n, opt, cpu.report)) return cpu;
    Job job{phase, n, {}, std::vector<Word>(9 + 9 * n)};
    std::copy(weights.begin(), weights.end(), job.data.begin());
    for (unsigned i = 0; i < n; ++i) {
        auto fields = row(i);
        std::copy(fields.begin(), fields.end(), job.data.begin() + 9 + 8 * i);
    }
    for (unsigned i = 0; i < n; i += kGpu2MaxCandidatesPerChunk)
        job.ranges.push_back({i, std::min(n - i, kGpu2MaxCandidatesPerChunk)});
    if (dispatch(job, opt, cpu.report)) {
        std::vector<Word> advice(job.data.begin() + job.scores(), job.data.end());
        if (certify(cpu.report, cpu.values, advice)) cpu.values.swap(advice);
    }
    return cpu;
}
} // namespace

Scores score(const BgaCandidateBatch& b, const BgaScoringWeights& w, const Options& opt) {
    validate(b.size(), b.length_nm, b.via_count, b.via_span_layers, b.channel_demand, b.crossing_inversions,
             b.target_misalign_nm, b.ring_layer_mismatch, b.non_primary_dogbone);
    auto cpu = b;
    score_bga_escape_batch_cpu(cpu, w, opt.threads);
    return evaluate({std::move(cpu.scores), {}}, opt, detail::escape,
                    {w.length_per_um, w.via_penalty, w.via_span_penalty, w.congestion_penalty,
                     w.crossing_inversion_penalty, w.target_misalign_per_mm, w.ring_layer_penalty,
                     w.non_primary_dogbone_penalty},
                    [&](unsigned i) -> Row {
                        return {b.length_nm[i],           b.via_count[i],           b.via_span_layers[i],
                                b.channel_demand[i],      b.crossing_inversions[i], b.target_misalign_nm[i],
                                b.ring_layer_mismatch[i], b.non_primary_dogbone[i]};
                    });
}

Scores score(const LayerAssignBatch& b, const LayerAssignWeights& w, const Options& opt) {
    validate(b.size(), b.tile_overflow_delta, b.via_span_cost, b.non_pref_dir_penalty,
             b.ref_plane_dist_penalty, b.bus_mismatch_penalty, b.legal);
    auto cpu = b;
    score_layer_assign_batch_cpu(cpu, w, opt.threads);
    return evaluate({std::move(cpu.scores), {}}, opt, detail::layer,
                    {w.alpha_overflow, w.beta_via_span, w.gamma_non_pref_dir, w.delta_ref_plane_dist,
                     w.bus_cohesion_penalty},
                    [&](unsigned i) -> Row {
                        return {b.tile_overflow_delta[i],  b.via_span_cost[i],
                                b.non_pref_dir_penalty[i], b.ref_plane_dist_penalty[i],
                                b.bus_mismatch_penalty[i], b.legal[i]};
                    });
}

Selection select(const MisConflictGraph& g, const std::vector<CandidateMetrics>& metrics,
                 const FixedPointWeights& w, const Options& opt) {
    validate(g.keys.size(), metrics);
    MisOptions options;
    options.threads = opt.threads;
    options.require_cpu_priority = true;
    if (g.edges.size() > std::numeric_limits<int>::max() / 2)
        throw std::invalid_argument("oversized conflict graph");
    auto scores = score_candidates_fixed_point(metrics, w);
    Selection cpu{select_conflict_mis(g, scores, {}, options), {}};
    const auto n = static_cast<unsigned>(metrics.size());
    if (opt.backend == Backend::cpu || !fits(10 + 12ULL * n, opt, cpu.report)) return cpu;

    // Keep the original index for identical keys. All device indices are canonical.
    std::vector<unsigned> orig(n), rank(n), degree(n);
    std::iota(orig.begin(), orig.end(), 0u);
    std::stable_sort(orig.begin(), orig.end(), [&](unsigned a, unsigned b) { return g.keys[a] < g.keys[b]; });
    for (unsigned i = 0; i < n; ++i)
        rank[orig[i]] = i;
    // Count implicit cliques in linear time before committing memory for edges.
    // Repeated edges are harmless in the device's existential neighbor test.
    auto explicit_edges = [&](auto visit) {
        for (auto [a, b] : g.edges)
            if (unsigned(a) < n && unsigned(b) < n && a != b) visit(rank[a], rank[b]);
    };
    auto net_groups = [&](auto visit) {
        if (!g.enforce_one_per_net) return;
        for (unsigned i = 0; i < n;) {
            const int net = g.keys[orig[i]].net_id;
            unsigned end = i + 1;
            while (end < n && g.keys[orig[end]].net_id == net)
                ++end;
            if (net >= 0) visit(i, end);
            i = end;
        }
    };
    explicit_edges([&](unsigned a, unsigned b) {
        ++degree[a];
        ++degree[b];
    });
    net_groups([&](unsigned begin, unsigned end) {
        for (unsigned i = begin; i < end; ++i)
            degree[i] += end - begin - 1;
    });
    if (std::any_of(degree.begin(), degree.end(), [](unsigned d) { return d > kDefaultMaxChunkEdges; })) {
        cpu.report.refusal = "cpu_fallback:chunk_limit";
        return cpu;
    }
    auto words = std::accumulate(degree.begin(), degree.end(), 10 + 12ULL * n);
    if (!fits(words, opt, cpu.report)) return cpu;
    detail::Job job{detail::mis, n, {}, std::vector<Word>(words)};
    Row weights{w.length_weight,  w.via_weight,    w.bend_weight,    w.congestion_weight,
                w.history_weight, w.degree_weight, w.priority_weight};
    std::copy(weights.begin(), weights.end(), job.data.begin());
    const unsigned csr = job.states() + 2 * n;
    unsigned next = csr + n + 1;
    unsigned incident = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (job.ranges.empty() || job.ranges.back().count == kDefaultMaxChunkCandidates ||
            incident + degree[i] > kDefaultMaxChunkEdges) {
            job.ranges.push_back({i, 0});
            incident = 0;
        }
        ++job.ranges.back().count;
        incident += degree[i];
        job.data[csr + i] = next;
        next += degree[i];
        degree[i] = static_cast<unsigned>(job.data[csr + i]); // reuse as insertion cursor
        const auto& m = metrics[orig[i]];
        Row fields{m.wire_length_nm,  m.via_count,       m.bend_count,       m.congestion_cost_fp,
                   m.history_cost_fp, m.conflict_degree, m.priority_bonus_fp};
        std::copy(fields.begin(), fields.end(), job.data.begin() + 9 + 8 * i);
    }
    job.data[csr + n] = next;
    auto connect = [&](unsigned a, unsigned b) {
        job.data[degree[a]++] = b;
        job.data[degree[b]++] = a;
    };
    explicit_edges(connect);
    net_groups([&](unsigned begin, unsigned end) {
        for (unsigned i = begin; i < end; ++i)
            for (unsigned j = i + 1; j < end; ++j)
                connect(i, j);
    });
    if (detail::dispatch(job, opt, cpu.report)) {
        std::vector<int> proposal;
        std::vector<Word> advice(n);
        for (unsigned i = 0; i < n; ++i) {
            advice[orig[i]] = job.data[job.scores() + i];
            if (job.data[job.states() + i] == 1) proposal.push_back(orig[i]);
        }
        if (detail::certify(cpu.report, scores, advice) &&
            detail::certify_selection(cpu.report, g, cpu.result.selected_indices, proposal)) {
            cpu.result.effective_scores.swap(advice);
            cpu.result.selected_indices.swap(proposal);
        }
    }
    return cpu;
}
} // namespace kr::scoped_gpu

// Extract this compute stage at build time. No compiler or file access at run time.
#if 0
// BEGIN scoped.comp
#version 460
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_KHR_shader_subgroup_basic : require
#extension GL_KHR_shader_subgroup_arithmetic : require
layout(local_size_x=16) in;
layout(set=0, binding=0, std430) buffer Arena { int64_t d[]; };
layout(push_constant) uniform Params { uint phase, n, start, count; } p;
const uint MIS=0, ESCAPE=1, LAYER=2, MARK=3;
const int64_t high = 0x7fffffffffffffffL;
const int64_t low = -high - 1L;

int64_t product(int64_t a, int64_t b) {
    bool neg = (a < 0) != (b < 0);
    uint64_t x = a < 0 ? 0UL - uint64_t(a) : uint64_t(a);
    uint64_t y = b < 0 ? 0UL - uint64_t(b) : uint64_t(b);
    uint64_t limit = uint64_t(high) + (neg ? 1UL : 0UL);
    if (y != 0UL && x > limit / y) return neg ? low : high;
    return a * b;
}
int64_t addTerm(int64_t a, int64_t b) {
    if (b > 0 && a > high - b) return high;
    if (b < 0 && a < low - b) return low;
    return a + b;
}
void main() {
    uint scores = 9 + 8 * p.n;
    if (p.phase < MARK) {
        uint row = p.start + gl_GlobalInvocationID.x;
        if (row == 0) d[8] = int64_t(gl_SubgroupSize);
        bool valid = gl_GlobalInvocationID.x < p.count;
        uint base = 9 + 8 * row;
        bool legal = valid && (p.phase != LAYER || d[base + 5] != 0);
        int64_t total = 0L;
        uint terms = p.phase == ESCAPE ? 8 : p.phase == MIS ? 7 : 5;
        // Preserve the scalar saturation order. Only skip uniformly zero terms.
        for (uint j = 0; j < terms; ++j) {
            int64_t v = legal ? d[base + j] : 0L;
            if (subgroupOr(v != 0 ? 1u : 0u) == 0) continue;
            if (p.phase == ESCAPE && (j == 0 || j == 5)) {
                int64_t unit = j == 0 ? 1000L : 1000000L;
                int64_t q = v / unit;
                v = q + (v - q * unit >= unit / 2 ? 1L : 0L);
            }
            total = addTerm(total, product(v, d[j]));
        }
        if (valid) d[scores + row] = legal ? total : high / 4;
        return;
    }
    uint i = p.start + gl_WorkGroupID.x;
    uint state = scores + p.n, picks = state + p.n, csr = picks + p.n;
    uint blocked = 0;
    for (uint e = uint(d[csr + i]) + gl_SubgroupInvocationID; e < uint(d[csr + i + 1]); e += 16) {
        uint j = uint(d[e]);
        if (p.phase == MARK) {
            bool higher = d[scores+j] > d[scores+i] || (d[scores+j] == d[scores+i] && j < i);
            if (higher && d[state+j] == 0) blocked = 1;
        } else if (d[picks+j] != 0) blocked = 1;
    }
    bool clear = subgroupMax(blocked) == 0;
    if (subgroupElect()) {
        if (p.phase == MARK) d[picks+i] = d[state+i] == 0 && clear ? 1L : 0L;
        else if (d[state+i] == 0) d[state+i] = d[picks+i] != 0 ? 1L : clear ? 0L : -1L;
    }
}
// END scoped.comp
#endif

namespace kr::scoped_gpu::detail {
#ifdef KR_SCOPED_VULKAN
namespace {
std::string compute(vk::PhysicalDevice physical, unsigned family, Job& job, const Options& opt) {
    float priority = 1;
    vk::DeviceQueueCreateInfo queueInfo({}, family, 1, &priority);
    vk::PhysicalDeviceFeatures features;
    features.shaderInt64 = true;
    vk::PhysicalDeviceSubgroupSizeControlFeatures control(true, false);
    vk::DeviceCreateInfo create({}, queueInfo, {}, {}, &features, &control);
    auto device = physical.createDeviceUnique(create);
    auto queue = device->getQueue(family, 0);

    // One coherent, directly mapped storage buffer. Destroy the buffer first.
    vk::UniqueDeviceMemory memory;
    auto buffer = device->createBufferUnique({{}, job.bytes(), vk::BufferUsageFlagBits::eStorageBuffer});
    auto req = device->getBufferMemoryRequirements(*buffer);
    auto props = physical.getMemoryProperties();
    auto flags = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    unsigned type = 0;
    for (; type < props.memoryTypeCount; ++type)
        if ((req.memoryTypeBits & (1u << type)) && (props.memoryTypes[type].propertyFlags & flags) == flags)
            break;
    if (type == props.memoryTypeCount) return "no_coherent_memory";
    if (req.size > opt.memory_limit || req.size > props.memoryHeaps[props.memoryTypes[type].heapIndex].size)
        return "memory_limit";
    memory = device->allocateMemoryUnique({req.size, type});
    device->bindBufferMemory(*buffer, *memory, 0);
    auto mapped = static_cast<Word*>(device->mapMemory(*memory, 0, job.bytes()));
    std::copy(job.data.begin(), job.data.end(), mapped);

    constexpr auto storage = vk::DescriptorType::eStorageBuffer;
    constexpr auto stage = vk::ShaderStageFlagBits::eCompute;
    vk::DescriptorSetLayoutBinding binding(0, storage, 1, stage);
    auto setLayout = device->createDescriptorSetLayoutUnique({{}, binding});
    vk::DescriptorPoolSize size(storage, 1);
    auto pool = device->createDescriptorPoolUnique({{}, 1, size});
    auto set = device->allocateDescriptorSets({*pool, *setLayout}).front();
    vk::DescriptorBufferInfo info(*buffer, 0, job.bytes());
    vk::WriteDescriptorSet write(set, 0, 0, 1, storage, nullptr, &info);
    device->updateDescriptorSets(write, {});
    vk::PushConstantRange push(stage, 0, sizeof(Params));
    auto layout = device->createPipelineLayoutUnique({{}, *setLayout, push});
    auto module = device->createShaderModuleUnique({{}, sizeof(scoped_spv), scoped_spv});
    vk::PipelineShaderStageRequiredSubgroupSizeCreateInfo width(16);
    vk::PipelineShaderStageCreateInfo shader({}, stage, *module, "main", nullptr, &width);
    auto pipeline = device->createComputePipelineUnique({}, {{}, shader, *layout}).value;
    auto commands =
        device->createCommandPoolUnique({vk::CommandPoolCreateFlagBits::eResetCommandBuffer, family});
    auto cmd = device->allocateCommandBuffers({*commands, vk::CommandBufferLevel::ePrimary, 1}).front();
    constexpr auto computeStage = vk::PipelineStageFlagBits::eComputeShader;
    constexpr auto bind = vk::PipelineBindPoint::eCompute;
    auto reason = rounds(job, [&](Phase phase) {
        cmd.begin({vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
        cmd.bindPipeline(bind, *pipeline);
        cmd.bindDescriptorSets(bind, *layout, 0, set, {});
        for (auto range : job.ranges) {
            Params p{phase, job.n, range};
            cmd.pushConstants(*layout, stage, 0, sizeof(p), &p);
            cmd.dispatch(phase < mark ? (range.count + 15) / 16 : range.count, 1, 1);
        }
        vk::MemoryBarrier barrier(vk::AccessFlagBits::eShaderWrite,
                                  vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eHostRead);
        cmd.pipelineBarrier(computeStage, computeStage | vk::PipelineStageFlagBits::eHost, {}, barrier, {},
                            {});
        cmd.end();
        vk::SubmitInfo submit;
        submit.setCommandBuffers(cmd);
        queue.submit(submit);
        queue.waitIdle();
        if (phase == mark) return;
        auto offset = phase == retire ? job.states() : job.scores();
        std::copy_n(mapped + offset, job.n, job.data.begin() + offset);
        job.data[8] = mapped[8];
    });
    device->unmapMemory(*memory);
    return reason;
}
} // namespace

std::string run_intel(Job& job, const Options& opt, Report& report) {
    vk::ApplicationInfo app("Scoped compute", 0, nullptr, 0, VK_API_VERSION_1_3);
    auto instance = vk::createInstanceUnique({{}, &app});
    for (auto physical : instance->enumeratePhysicalDevices()) {
        auto props = physical.getProperties();
        if (props.vendorID != 0x8086 ||
            (props.deviceType != vk::PhysicalDeviceType::eIntegratedGpu &&
             props.deviceType != vk::PhysicalDeviceType::eDiscreteGpu) ||
            (!opt.device_name.empty() && opt.device_name != props.deviceName.data()))
            continue;
        auto properties =
            physical.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceSubgroupProperties,
                                    vk::PhysicalDeviceSubgroupSizeControlProperties>();
        auto& group = properties.get<vk::PhysicalDeviceSubgroupProperties>();
        auto& sizes = properties.get<vk::PhysicalDeviceSubgroupSizeControlProperties>();
        auto features =
            physical
                .getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceSubgroupSizeControlFeatures>();
        auto ops = vk::SubgroupFeatureFlagBits::eBasic | vk::SubgroupFeatureFlagBits::eArithmetic;
        if (props.apiVersion < VK_API_VERSION_1_3 ||
            !features.get<vk::PhysicalDeviceFeatures2>().features.shaderInt64 ||
            !features.get<vk::PhysicalDeviceSubgroupSizeControlFeatures>().subgroupSizeControl ||
            (group.supportedOperations & ops) != ops || sizes.minSubgroupSize > 16 ||
            sizes.maxSubgroupSize < 16 ||
            !(sizes.requiredSubgroupSizeStages & vk::ShaderStageFlagBits::eCompute))
            continue;
        if (job.bytes() > props.limits.maxStorageBufferRange) return "memory_limit";
        auto families = physical.getQueueFamilyProperties();
        for (unsigned i = 0; i < families.size(); ++i) {
            if (!(families[i].queueFlags & vk::QueueFlagBits::eCompute)) continue;
            report.device_name = props.deviceName.data();
            report.driver_version = props.driverVersion;
            report.default_width = group.subgroupSize;
            return compute(physical, i, job, opt);
        }
    }
    return "no_valid_adapter";
}
#else
std::string run_intel(Job&, const Options&, Report&) {
    return "vulkan_not_built";
}
#endif
} // namespace kr::scoped_gpu::detail
