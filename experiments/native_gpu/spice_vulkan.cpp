// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "spice_gpu_internal.hpp"
#include "kr/gpu_capability.hpp"
#include <vulkan/vulkan.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>

namespace kr::gpu {
Capabilities vulkan_spice_capabilities(VkPhysicalDevice);
}

namespace kr::spice {
namespace {
constexpr Index shader[] = {
#include "spice_shader.inc"
};

struct Params {
    double dt;
    Index n, m, s, op, start, count, x, prev, old, guess, chord;
};

struct Vulkan final : Solver {
    const Matrix& a;
    const Index iterations;
    std::string name;
    bool stamped = false, factored = false;
    Params p{};
    Index drive, slope, partial;
    vk::UniqueInstance instance;
    vk::UniqueDevice device;
    vk::Queue queue;
    vk::UniqueDeviceMemory memory;
    vk::UniqueBuffer buffer;
    vk::UniqueDescriptorSetLayout layout;
    vk::UniqueDescriptorPool pool;
    vk::DescriptorSet set;
    vk::UniquePipelineLayout pipeline_layout;
    vk::UniquePipeline pipeline;
    vk::UniqueCommandPool commands;
    vk::CommandBuffer cmd;
    double* d = nullptr;

    Vulkan(const Matrix& matrix, Index limit) : a(matrix), iterations(limit) {}
    ~Vulkan() override {
        if (d) device->unmapMemory(*memory);
    }
    void open(const std::string& requested) {
        p.dt = a.dt;
        p.n = a.size();
        p.m = static_cast<Index>(a.col.size());
        p.s = static_cast<Index>(a.loads.size());
        // Match spice.comp. Reserve four solution vectors for two accepted steps
        // and two alternating Newton iterates. No copy on acceptance.
        const auto words = workspace_bytes(a) / sizeof(double);
        if (words > std::numeric_limits<Index>::max())
            throw Failure(SpiceRefusal::Memory, "Vulkan storage exceeds index range");
        const auto bytes = words * sizeof(double);
        drive = 3 * p.n + 1 + 7 * p.m + p.s;
        p.prev = drive + 3 * p.n;
        p.old = p.prev + p.n;
        p.x = p.old + p.n;
        p.guess = p.x + p.n;
        slope = drive + 12 * p.n;
        partial = slope + 3 * p.s;
        instance = vk::createInstanceUnique({});
        SpiceRefusal reason = SpiceRefusal::NoDevice;
        std::string why = "No Vulkan compute device";
        for (auto physical : instance->enumeratePhysicalDevices()) {
            const auto properties = physical.getProperties();
            if (properties.deviceType == vk::PhysicalDeviceType::eCpu ||
                std::string_view(properties.deviceName.data()).find(requested) == std::string_view::npos)
                continue;
            const auto caps = gpu::vulkan_spice_capabilities(physical);
            if (caps.float64 != gpu::Flag::Yes) {
                if (reason == SpiceRefusal::NoDevice) {
                    reason = SpiceRefusal::NoFloat64;
                    why = "Vulkan shaderFloat64 is unavailable";
                }
                continue;
            }
            const auto queues = physical.getQueueFamilyProperties();
            const auto& limits = properties.limits;
            const auto memory_info = physical.getMemoryProperties();
            for (Index family = 0; family < queues.size(); ++family) {
                if (!(queues[family].queueFlags & vk::QueueFlagBits::eCompute)) continue;
                reason = SpiceRefusal::Memory;
                why = "Insufficient Vulkan storage or dispatch capacity";
                if (bytes > caps.max_buffer_bytes || (p.m + 63) / 64 > limits.maxComputeWorkGroupCount[0]) break;
                const float priority = 1;
                vk::DeviceQueueCreateInfo info({}, family, 1, &priority);
                vk::PhysicalDeviceFeatures features;
                features.shaderFloat64 = true;
                device = physical.createDeviceUnique(vk::DeviceCreateInfo({}, info, {}, {}, &features));
                queue = device->getQueue(family, 0);
                buffer = device->createBufferUnique({{}, bytes, vk::BufferUsageFlagBits::eStorageBuffer});
                const auto req = device->getBufferMemoryRequirements(*buffer);
                constexpr auto flags = vk::MemoryPropertyFlagBits::eHostVisible |
                                       vk::MemoryPropertyFlagBits::eHostCoherent |
                                       vk::MemoryPropertyFlagBits::eDeviceLocal;
                for (Index i = 0; i < memory_info.memoryTypeCount; ++i) {
                    const auto type = memory_info.memoryTypes[i];
                    if (!(req.memoryTypeBits & (1u << i)) || (type.propertyFlags & flags) != flags ||
                        req.size > memory_info.memoryHeaps[type.heapIndex].size)
                        continue;
                    memory = device->allocateMemoryUnique({req.size, i});
                    device->bindBufferMemory(*buffer, *memory, 0);
                    d = static_cast<double*>(device->mapMemory(*memory, 0, bytes));
                    std::fill_n(d, words, 0.0);
                    auto dst = d;
                    for (const auto* v : {&a.row, &a.col, &a.mirror, &a.diag, &a.order, &a.loads})
                        dst = std::copy(v->begin(), v->end(), dst);
                    for (const auto* v : {&a.g, &a.c, &a.l}) dst = std::copy(v->begin(), v->end(), dst);
                    name = properties.deviceName.data();
                    setup(family);
                    return;
                }
                buffer.reset();
                device.reset();
                break;
            }
        }
        throw Failure(reason, why);
    }

    void setup(Index family) {
        constexpr auto storage = vk::DescriptorType::eStorageBuffer;
        constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
        const vk::DescriptorSetLayoutBinding binding(0, storage, 1, compute);
        layout = device->createDescriptorSetLayoutUnique(vk::DescriptorSetLayoutCreateInfo({}, binding));
        const vk::DescriptorPoolSize size(storage, 1);
        pool = device->createDescriptorPoolUnique(vk::DescriptorPoolCreateInfo({}, 1, size));
        set = device->allocateDescriptorSets({*pool, *layout}).front();
        const vk::DescriptorBufferInfo info(*buffer, 0, VK_WHOLE_SIZE);
        const vk::WriteDescriptorSet write(set, 0, 0, 1, storage, nullptr, &info);
        device->updateDescriptorSets(write, {});
        const vk::PushConstantRange range(compute, 0, sizeof(p));
        pipeline_layout = device->createPipelineLayoutUnique(vk::PipelineLayoutCreateInfo({}, *layout, range));
        auto module = device->createShaderModuleUnique({{}, sizeof(shader), shader});
        const vk::PipelineShaderStageCreateInfo stage({}, compute, *module, "main");
        pipeline = device->createComputePipelineUnique({}, {{}, stage, *pipeline_layout}).value;
        commands = device->createCommandPoolUnique({vk::CommandPoolCreateFlagBits::eResetCommandBuffer, family});
        cmd = device->allocateCommandBuffers({*commands, vk::CommandBufferLevel::ePrimary, 1}).front();
    }

    void begin() {
        cmd.begin(vk::CommandBufferBeginInfo{});
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipeline_layout, 0, set, {});
    }
    void dispatch(Index op, Index count, Index start = 0) {
        if (!count) return;
        p.op = op;
        p.start = start;
        p.count = count;
        cmd.pushConstants(*pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(p), &p);
        cmd.dispatch((count + 63) / 64, 1, 1);
        constexpr auto stage = vk::PipelineStageFlagBits::eComputeShader;
        constexpr auto write = vk::AccessFlagBits::eShaderWrite;
        const vk::MemoryBarrier barrier(write, write | vk::AccessFlagBits::eShaderRead);
        cmd.pipelineBarrier(stage, stage, {}, barrier, {}, {});
    }
    void submit() {
        // Make the solution and reductions visible to the mapped host reads.
        const vk::MemoryBarrier readback(vk::AccessFlagBits::eShaderWrite, vk::AccessFlagBits::eHostRead);
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eHost,
                            {}, readback, {}, {});
        cmd.end();
        const vk::SubmitInfo submit_info(0, nullptr, nullptr, 1, &cmd);
        queue.submit(submit_info);
        queue.waitIdle();
    }
    void direct(bool reuse) {
        for (Index i = 1; i < a.levels.size(); ++i)
            dispatch(reuse ? 15 : 3, a.levels[i] - a.levels[i - 1], a.levels[i - 1]);
        for (Index i = static_cast<Index>(a.levels.size()) - 1; i > 0; --i)
            dispatch(4, a.levels[i] - a.levels[i - 1], a.levels[i - 1]);
    }
    void pcg() {
        const auto reduce = [&](Index mode) {
            dispatch(11, (p.n + 63) / 64, mode);
            dispatch(12, 1, mode);
        };
        dispatch(9, p.n);
        reduce(0);
        for (Index k = 0; k < iterations; ++k) {
            dispatch(10, p.n);
            reduce(1);
            dispatch(13, p.n);
            reduce(2);
            dispatch(14, p.n);
        }
    }
    Iteration solve(const Vec& current, const Vec& g, const Vec& offset, bool first, bool chord,
                    SpiceWaveforms& stats) override {
        try {
            stats.device = name;
            std::copy(current.begin(), current.end(), d + drive);
            std::copy(g.begin(), g.end(), d + slope);
            std::copy(offset.begin(), offset.end(), d + slope + p.s);
            if (!first) std::swap(p.x, p.guess);
            const auto spare = p.guess;
            if (first) p.guess = p.prev;
            p.chord = chord;
            for (bool iterative = iterations && !p.s;; iterative = false) {
                begin();
                // Fixed dt makes the passive matrix invariant. Only the shunt
                // diagonals can change, and Chord keeps their previous slope.
                if (!stamped) dispatch(0, p.m);
                dispatch(1, p.n);
                dispatch(2, p.s);
                const bool reuse = factored && (!p.s || chord);
                if (iterative)
                    pcg();
                else
                    direct(reuse);
                dispatch(5, p.n, iterative);
                if (chord) dispatch(6, p.s);
                dispatch(7, (p.n + 63) / 64);
                submit();
                stamped = true;
                double status = 0, charge = 0;
                for (Index i = 0; i < (p.n + 63) / 64; ++i) {
                    status = std::max(status, d[partial + 2 * i]);
                    charge = std::max(charge, d[partial + 2 * i + 1]);
                }
                if (status == 3) {
                    if (iterative) continue;
                    throw Failure(SpiceRefusal::Solver, "Vulkan bad pivot, nonfinite value or KCL failure");
                }
                if (iterative)
                    ++stats.pcg_solves;
                else {
                    if (!reuse) ++stats.vulkan_factorizations;
                    factored = true;
                    ++stats.direct_solves;
                }
                p.guess = spare;
                return {Vec(d + p.x, d + p.x + p.n), status == 0, status == 2, charge};
            }
        } catch (const vk::SystemError& error) {
            throw Failure(SpiceRefusal::Solver, error.what());
        }
    }
    void accept() override {
        try {
            begin();
            dispatch(8, p.n);
            submit();
            std::swap(p.old, p.prev);
            std::swap(p.prev, p.x);
        } catch (const vk::SystemError& error) {
            throw Failure(SpiceRefusal::Solver, error.what());
        }
    }
};
}  // namespace

std::unique_ptr<Solver> vulkan(const Matrix& a, Index iterations, const std::string& device) {
    try {
        auto solver = std::make_unique<Vulkan>(a, iterations);
        solver->open(device);
        return solver;
    } catch (const vk::OutOfDeviceMemoryError& error) {
        throw Failure(SpiceRefusal::Memory, error.what());
    } catch (const vk::SystemError& error) {
        throw Failure(SpiceRefusal::NoDevice, error.what());
    }
}
}  // namespace kr::spice
