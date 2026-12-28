// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_accel.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif
#ifdef KR_FDTD_VULKAN
#include <vulkan/vulkan.h>
#endif

namespace kr {
namespace {
using Clock = std::chrono::steady_clock;
using detail::Difference;
using detail::Phasors;
using Size = std::uint64_t;

double seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

struct Refusal : std::runtime_error {
    using std::runtime_error::runtime_error;
};

Size product(Size a, Size b) {
    if (b && a > std::numeric_limits<Size>::max() / b) throw Refusal("Field storage size overflow");
    return a * b;
}

struct Span {
    std::size_t start, length;
    double scale;
    Difference u, v;
    std::size_t history;
};

// Each span shares one material coefficient and two graded differences.
// The two transverse histories belong exclusively to this output component.
struct Kernel : detail::FieldKernel {
    const FdtdOptions& options;
    FdtdProfile& profile;
    const std::size_t nodes;
    std::array<std::vector<Span>, 4> groups; // H, H absorber, E, E absorber
    std::size_t history = 0, dft = 0;
    Size grid_bytes;
    double* data = nullptr;
    Clock::time_point opened = Clock::now();

    Kernel(const FdtdOptions& o, FdtdProfile& p, std::size_t n, Size bytes)
        : options(o), profile(p), nodes(n), grid_bytes(bytes) {}

    void account(Size extra) {
        Size total = grid_bytes;
        auto count = [&](Size bytes) {
            if (bytes > options.host_limit - total) throw Refusal("Host memory limit exceeded");
            total += bytes;
        };
        for (const auto& g : groups) count(product(g.capacity(), sizeof(Span)));
        count(extra);
        profile.peak_host = std::max(profile.peak_host, total);
    }

    void add(std::size_t pos, double scale, Difference u, Difference v) override {
        const bool absorber = u.a || v.a;
        auto& group = groups[(pos < 3 * nodes ? 2 : 0) + (options.separate_cpml && absorber)];
        if (!group.empty()) {
            auto& s = group.back();
            if (s.start / nodes == pos / nodes && s.start + s.length == pos &&
                s.scale == scale && s.u == u && s.v == v) {
                ++s.length;
                return;
            }
        }
        if (group.size() == group.capacity()) {
            const auto capacity = std::max<std::size_t>(1, 2 * group.size());
            account(product(capacity, sizeof(Span)));
            group.reserve(capacity);
        }
        group.push_back({pos, 1, scale, u, v, 0});
        ++profile.spans;
    }

    virtual void allocate(std::size_t words) = 0;
    virtual void step() = 0;
    virtual void sum(std::size_t count) = 0;

    void prepare(FdtdResult&, std::size_t bins) override {
        history = 6 * nodes;
        for (auto& g : groups)
            for (auto& s : g)
                if (s.u.a || s.v.a) {
                    s.history = history;
                    history += 2 * s.length;
                }
        dft = history;
        // Four inputs, four sums and four compensation values per strip and bin.
        if (bins > (std::numeric_limits<std::size_t>::max() - dft) / 12) throw Refusal("Too many bins");
        allocate(dft + 12 * bins);
        profile.setup_s = seconds(opened);
    }

    void advance(FdtdResult& result) override {
        auto t = Clock::now();
        // The port can change E after every step. Leave H and CPML resident.
        const int components = result.steps == 0 ? 6 : 3;
        for (int d = 0; d < components; ++d)
            for (std::size_t i = 0; i < nodes; ++i) data[d * nodes + i] = result.fields[i][d];
        profile.transfer_s += seconds(t);
        t = Clock::now();
        step();
        profile.update_s += seconds(t);
        t = Clock::now();
        for (int d = 0; d < 6; ++d)
            for (std::size_t i = 0; i < nodes; ++i) result.fields[i][d] = data[d * nodes + i];
        profile.transfer_s += seconds(t);
        if (options.backend == FdtdBackend::vulkan) {
            profile.uploaded += components * nodes * sizeof(double);
            profile.downloaded += 6 * nodes * sizeof(double);
        }
    }

    void accumulate(std::span<Phasors> terms) override {
        auto t = Clock::now();
        auto* input = data + dft;
        const auto n = terms.size() * 4;
        for (const auto& term : terms) input = std::copy(term.begin(), term.end(), input);
        profile.transfer_s += seconds(t);
        t = Clock::now();
        sum(n);
        profile.update_s += seconds(t);
        t = Clock::now();
        for (auto& term : terms) {
            std::copy_n(input, 4, term.begin());
            input += 4;
        }
        profile.transfer_s += seconds(t);
        if (options.backend == FdtdBackend::vulkan) {
            profile.uploaded += n * sizeof(double);
            profile.downloaded += n * sizeof(double);
        }
    }
};

struct Planes final : Kernel {
    using Kernel::Kernel;
    std::vector<double> storage;

    void allocate(std::size_t words) override {
        account(product(words, sizeof(double)));
        storage.assign(words, 0.0);
        data = storage.data();
    }

    void sum(std::size_t count) override {
        for (auto i = dft; i < dft + count; ++i) {
            auto& total = data[i + count];
            auto& correction = data[i + 2 * count];
            const double y = data[i] - correction;
            const double next = total + y;
            correction = (next - total) - y;
            total = next;
        }
    }

    void update(const Span& s) {
        const auto base = s.start % nodes;
        const auto source = [&](std::ptrdiff_t offset) -> const double* {
            return offset == Difference::zero ? nullptr : data + (static_cast<std::ptrdiff_t>(base) + offset);
        };
        const auto *uh = source(s.u.hi), *ul = source(s.u.lo), *vh = source(s.v.hi), *vl = source(s.v.lo);
        auto* out = data + s.start;
        std::size_t i = 0;
#if defined(__SSE2__) || defined(_M_X64)
        if (!s.history && uh && ul && vh && vl) {
            const auto du = _mm_set1_pd(s.u.spacing), dv = _mm_set1_pd(s.v.spacing);
            const auto scale = _mm_set1_pd(s.scale);
            for (; i + 1 < s.length; i += 2) {
                const auto u = _mm_div_pd(_mm_sub_pd(_mm_loadu_pd(uh + i), _mm_loadu_pd(ul + i)), du);
                const auto v = _mm_div_pd(_mm_sub_pd(_mm_loadu_pd(vh + i), _mm_loadu_pd(vl + i)), dv);
                const auto delta = _mm_mul_pd(scale, _mm_sub_pd(u, v));
                _mm_storeu_pd(out + i, _mm_add_pd(_mm_loadu_pd(out + i), delta));
            }
            profile.vector_pairs += i / 2;
        }
#endif
        for (; i < s.length; ++i) {
            auto difference = [&](const Difference& d, const double* hi, const double* lo, std::size_t slot) {
                const double value = ((hi ? hi[i] : 0) - (lo ? lo[i] : 0)) / d.spacing;
                if (!d.a) return value;
                auto& psi = data[s.history + slot * s.length + i];
                psi = d.b * psi + d.a * value;
                return value + psi;
            };
            out[i] += s.scale * (difference(s.u, uh, ul, 0) - difference(s.v, vh, vl, 1));
        }
    }

    void step() override {
        for (const auto& g : groups)
            for (const auto& s : g) update(s);
    }
};

#ifdef KR_FDTD_VULKAN
void check(VkResult rc, const char* operation) {
    if (rc != VK_SUCCESS) throw Refusal(std::string(operation) + " VkResult " + std::to_string(rc));
}

struct Vulkan final : Kernel {
    using Kernel::Kernel;
    VkInstance instance{};
    VkDevice device{};
    VkQueue queue{};
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkDescriptorSetLayout layout{};
    VkDescriptorPool pool{};
    VkPipelineLayout pipeline_layout{};
    VkShaderModule module{};
    VkPipeline pipeline{};
    VkCommandPool commands{};
    VkCommandBuffer command{};
    VkDescriptorSet set{};
    std::uint32_t max_groups = 0, descriptors = 0;

    ~Vulkan() override {
        if (device) {
            if (data) vkUnmapMemory(device, memory);
            vkDestroyCommandPool(device, commands, nullptr);
            vkDestroyPipeline(device, pipeline, nullptr);
            vkDestroyShaderModule(device, module, nullptr);
            vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
            vkDestroyDescriptorPool(device, pool, nullptr);
            vkDestroyDescriptorSetLayout(device, layout, nullptr);
            vkDestroyBuffer(device, buffer, nullptr);
            vkFreeMemory(device, memory, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    void open(Size bytes) {
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ci.pApplicationInfo = &app;
        check(vkCreateInstance(&ci, nullptr, &instance), "vkCreateInstance");
        std::uint32_t count = 0;
        check(vkEnumeratePhysicalDevices(instance, &count, nullptr), "Count devices");
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "List devices");
        for (auto gpu : devices) {
            VkPhysicalDeviceProperties props{};
            VkPhysicalDeviceFeatures features{};
            vkGetPhysicalDeviceProperties(gpu, &props);
            vkGetPhysicalDeviceFeatures(gpu, &features);
            auto& info = profile.device;
            std::snprintf(info.name, sizeof info.name, "%s", props.deviceName);
            std::snprintf(info.driver, sizeof info.driver, "%u", props.driverVersion);
            auto& flags = info.flags;
            flags.float64 = gpu::flag(features.shaderFloat64);
            flags.int64 = gpu::flag(features.shaderInt64);
            flags.max_buffer_bytes = props.limits.maxStorageBufferRange;
            std::string reason = gpu::missing_flags({.float64 = true, .buffer_bytes = bytes}, flags);
            if (!options.device_name.empty() && options.device_name != info.name) reason += " device name mismatch";
            if (props.apiVersion < VK_API_VERSION_1_1) reason += " needs Vulkan 1.1";
            if (props.limits.maxComputeWorkGroupInvocations < 64 || props.limits.maxComputeWorkGroupSize[0] < 64)
                reason += " needs 64 lanes";
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families.data());
            std::uint32_t family = 0;
            while (family < count && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
            if (family == count) reason += " no compute queue";
            if (!reason.empty()) {
                profile.refusals.push_back(std::string(info.name) + ": " + reason);
                continue;
            }
            max_groups = props.limits.maxComputeWorkGroupCount[0];
            float priority = 1;
            VkDeviceQueueCreateInfo q{};
            q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            q.queueFamilyIndex = family;
            q.queueCount = 1;
            q.pQueuePriorities = &priority;
            VkPhysicalDeviceFeatures enabled{};
            enabled.shaderFloat64 = VK_TRUE;
            VkDeviceCreateInfo dc{};
            dc.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            dc.queueCreateInfoCount = 1;
            dc.pQueueCreateInfos = &q;
            dc.pEnabledFeatures = &enabled;
            check(vkCreateDevice(gpu, &dc, nullptr, &device), "vkCreateDevice");
            vkGetDeviceQueue(device, family, 0, &queue);
            VkCommandPoolCreateInfo pc{};
            pc.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            pc.queueFamilyIndex = family;
            check(vkCreateCommandPool(device, &pc, nullptr, &commands), "Command pool");
            VkCommandBufferAllocateInfo alloc{};
            alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            alloc.commandPool = commands;
            alloc.commandBufferCount = 1;
            check(vkAllocateCommandBuffers(device, &alloc, &command), "Command buffer");
            bind(gpu, bytes);
            return;
        }
        throw Refusal("No suitable Vulkan compute device");
    }

    void bind(VkPhysicalDevice gpu, Size bytes) {
        VkBufferCreateInfo bc{};
        bc.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bc.size = bytes;
        bc.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        check(vkCreateBuffer(device, &bc, nullptr, &buffer), "Storage buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, buffer, &req);
        VkPhysicalDeviceMemoryProperties mem{};
        vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
        constexpr auto required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (std::uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
            const auto& type = mem.memoryTypes[i];
            if (!(req.memoryTypeBits & (1u << i)) || (type.propertyFlags & required) != required ||
                mem.memoryHeaps[type.heapIndex].size < req.size) continue;
            const bool local = type.propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            profile.device.flags.unified_memory = gpu::flag(local && mem.memoryHeapCount == 1);
            if (req.size > options.device_limit) throw Refusal("Device memory limit exceeded");
            if (!local || mem.memoryHeapCount == 1) account(req.size);
            VkMemoryAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            ai.allocationSize = req.size;
            ai.memoryTypeIndex = i;
            check(vkAllocateMemory(device, &ai, nullptr, &memory), "Field memory");
            profile.peak_device = req.size;
            check(vkBindBufferMemory(device, buffer, memory, 0), "Bind field memory");
            void* mapped = nullptr;
            check(vkMapMemory(device, memory, 0, bytes, 0, &mapped), "Map field memory");
            data = static_cast<double*>(mapped);
            return;
        }
        throw Refusal("No coherent host-visible heap fits the field buffer");
    }

    void make_pipeline(Size bytes) {
        constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutBinding binding{0, storage, 1, compute, nullptr};
        VkDescriptorSetLayoutCreateInfo lc{};
        lc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        lc.bindingCount = 1;
        lc.pBindings = &binding;
        check(vkCreateDescriptorSetLayout(device, &lc, nullptr, &layout), "Descriptor layout");
        VkDescriptorPoolSize size{storage, 1};
        VkDescriptorPoolCreateInfo pc{};
        pc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pc.maxSets = pc.poolSizeCount = 1;
        pc.pPoolSizes = &size;
        check(vkCreateDescriptorPool(device, &pc, nullptr, &pool), "Descriptor pool");
        VkDescriptorSetAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &layout;
        check(vkAllocateDescriptorSets(device, &alloc, &set), "Descriptor set");
        VkDescriptorBufferInfo range{buffer, 0, bytes};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = set;
        write.descriptorCount = 1;
        write.descriptorType = storage;
        write.pBufferInfo = &range;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        VkPushConstantRange push{compute, 0, 12};
        VkPipelineLayoutCreateInfo pl{};
        pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pl.setLayoutCount = pl.pushConstantRangeCount = 1;
        pl.pSetLayouts = &layout;
        pl.pPushConstantRanges = &push;
        check(vkCreatePipelineLayout(device, &pl, nullptr, &pipeline_layout), "Pipeline layout");
        static constexpr std::uint32_t shader[] = {
#include "fdtd_yee.inc"
        };
        VkShaderModuleCreateInfo sc{};
        sc.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        sc.codeSize = sizeof shader;
        sc.pCode = shader;
        check(vkCreateShaderModule(device, &sc, nullptr, &module), "Shader module");
        VkComputePipelineCreateInfo cp{};
        cp.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cp.stage.stage = compute;
        cp.stage.module = module;
        cp.stage.pName = "main";
        cp.layout = pipeline_layout;
        check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp, nullptr, &pipeline), "Compute pipeline");
    }

    void allocate(std::size_t words) override {
        constexpr Size limit = std::numeric_limits<std::uint32_t>::max() / sizeof(double);
        if (words > limit || profile.spans > (limit - words) / 14) throw Refusal("Vulkan address limit");
        descriptors = static_cast<std::uint32_t>(words);
        const auto bytes = (words + 14 * profile.spans) * sizeof(double);
        open(bytes);
        make_pipeline(bytes);
        std::fill_n(data, words, 0.0);
        auto* p = data + words;
        for (const auto& group : groups)
            for (const auto& s : group) {
                *p++ = static_cast<double>(s.start);
                *p++ = static_cast<double>(s.length);
                *p++ = s.scale;
                *p++ = static_cast<double>(s.history);
                auto offset = [&](std::ptrdiff_t v) {
                    return v == Difference::zero ? -1.0 : static_cast<double>(s.start % nodes + v);
                };
                for (auto d : {s.u, s.v}) {
                    *p++ = offset(d.hi);
                    *p++ = offset(d.lo);
                    *p++ = d.spacing;
                    *p++ = d.a;
                    *p++ = d.b;
                }
            }
        profile.uploaded += bytes;
    }

    void dispatch(std::uint32_t terms) {
        constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        check(vkBeginCommandBuffer(command, &begin), "Begin compute");
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, nullptr);
        auto launch = [&](std::uint32_t start, std::uint32_t count, std::uint32_t n) {
            const std::uint32_t push[] = {start, count, terms};
            vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, push);
            vkCmdDispatch(command, n, 1, 1);
        };
        VkMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        if (terms) {
            if ((terms + 63) / 64 > max_groups) throw Refusal("Too many DFT groups");
            launch(static_cast<std::uint32_t>(dft), terms, (terms + 63) / 64);
        } else {
            auto first = descriptors;
            for (const auto& group : groups) {
                auto remaining = static_cast<std::uint32_t>(group.size());
                while (remaining) {
                    auto n = std::min(max_groups, remaining);
                    launch(first, n, n);
                    first += n * 14;
                    remaining -= n;
                }
                vkCmdPipelineBarrier(command, compute, compute, 0, 1, &barrier, 0, nullptr, 0, nullptr);
            }
        }
        barrier.dstAccessMask |= VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, compute, compute | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier,
                             0, nullptr, 0, nullptr);
        check(vkEndCommandBuffer(command), "End compute");
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "Submit compute");
        check(vkQueueWaitIdle(queue), "Wait for compute");
    }

    void step() override { dispatch(0); }
    void sum(std::size_t n) override { dispatch(static_cast<std::uint32_t>(n)); }
};
#endif

template<class Result, class Solve>
std::optional<Result> run(const FieldMesh& mesh, const FdtdRequest& request, const FdtdOptions& options,
                          FdtdProfile& profile, Solve solve) {
    const auto start = Clock::now();
    profile = {};
    profile.backend = options.backend;
    try {
        const auto n = product(product(mesh.x.size(), mesh.y.size()), mesh.z.size());
        // The reference grid owns the AoS fields, material weights and two
        // transverse history values at each stretched face and edge.
        Size bytes = product(n, 9 * sizeof(double));
        auto add = [&](Size amount) {
            if (amount > std::numeric_limits<Size>::max() - bytes) throw Refusal("Host storage overflow");
            bytes += amount;
        };
        const std::size_t dims[] = {mesh.x.size(), mesh.y.size(), mesh.z.size()};
        for (int d = 0; d < 3; ++d) {
            const auto depth = request.cpml[d];
            if (depth && dims[d] && depth < dims[d])
                add(product(product(n / dims[d], 4 * depth - 2), 2 * sizeof(double)));
        }
        if (bytes > options.host_limit) throw Refusal("Host memory limit exceeded");
        profile.peak_host = bytes;
        std::unique_ptr<Kernel> kernel;
        switch (options.backend) {
        case FdtdBackend::reference: break;
        case FdtdBackend::planes:
            kernel = std::make_unique<Planes>(options, profile, n, bytes);
            break;
        case FdtdBackend::vulkan:
#ifdef KR_FDTD_VULKAN
            kernel = std::make_unique<Vulkan>(options, profile, n, bytes);
            break;
#else
            throw Refusal("Vulkan field kernel was not built (KR_FDTD_VULKAN)");
#endif
        case FdtdBackend::hip: throw Refusal("HIP field kernel unavailable in this build");
        case FdtdBackend::metal: throw Refusal("Metal field kernel unavailable in this build");
        case FdtdBackend::cuda: throw Refusal("CUDA field kernel unavailable in this build");
        case FdtdBackend::level_zero: throw Refusal("Intel Level Zero field kernel unavailable in this build");
        default: throw Refusal("Unknown field backend");
        }
        if (options.backend != FdtdBackend::vulkan) {
            auto& device = profile.device;
            std::snprintf(device.name, sizeof device.name, "%s", kernel ? "CPU planes" : "CPU reference");
            device.flags.float64 = device.flags.unified_memory = gpu::Flag::Yes;
        }
        auto result = solve(kernel.get());
        kernel.reset();
        profile.total_s = seconds(start);
        return result;
    } catch (const Refusal& e) {
        profile.refusals.emplace_back(e.what());
    } catch (const std::bad_alloc&) {
        profile.refusals.emplace_back("Host allocation failed");
    }
    profile.total_s = seconds(start);
    return std::nullopt;
}
}  // namespace

std::optional<FdtdResult> run_fdtd(const FieldMesh& mesh, const FdtdRequest& r, const FdtdOptions& options,
                                   FdtdProfile& profile) {
    return detail::run_coupled(mesh, r, nullptr, options, profile);
}

std::optional<FdtdResult> detail::run_coupled(const FieldMesh& mesh, const FdtdRequest& r, FdtdCoupling* coupling,
                                              const FdtdOptions& options, FdtdProfile& profile) {
    return run<FdtdResult>(mesh, r, options, profile, [&](detail::FieldKernel* kernel) {
        return detail::solve_kernel(mesh, r, coupling, kernel, 0);
    });
}

std::optional<FdtdReflection> run_fdtd_port(const FieldMesh& mesh, const FdtdRequest& r, const FdtdPort& port,
                                            const FdtdOptions& options, FdtdProfile& profile) {
    return run<FdtdReflection>(mesh, r, options, profile, [&](detail::FieldKernel* kernel) {
        return detail::port_kernel(mesh, r, port, kernel);
    });
}
}  // namespace kr
