// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "fdtd_kernel.hpp"
#include "kr/fdtd_materials.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>

#if defined(__SSE2__) || defined(_M_X64)
#include <immintrin.h>
#elif defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#ifdef KR_FDTD_HIP
#include <hip/hip_runtime.h>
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

using Refusal = detail::FieldRefusal;
using Coefficients = detail::FieldCoefficients;
using Span = detail::FieldSpan;

Size product(Size a, Size b) {
    if (b && a > std::numeric_limits<Size>::max() / b) throw Refusal("Field storage size overflow");
    return a * b;
}

// Each span shares one material coefficient and two graded differences.
// The two transverse histories belong exclusively to this output component.
struct Kernel : detail::FieldKernel {
    const FdtdOptions& options;
    FdtdProfile& profile;
    const std::size_t nodes;
    std::array<std::vector<Span>, 4> groups; // H, H absorber, E, E absorber
    std::vector<Coefficients> table;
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
        count(product(table.capacity(), sizeof(Coefficients)));
        count(extra);
        profile.peak_host = std::max(profile.peak_host, total);
    }

    template<class T>
    void append(std::vector<T>& v, T entry) {
        if (v.size() == v.capacity()) {
            const auto capacity = std::max<std::size_t>(1, 2 * v.size());
            account(product(capacity, sizeof(T)));
            v.reserve(capacity);
        }
        v.push_back(entry);
    }

    void add(std::size_t pos, double scale, Difference u, Difference v) override {
        const Coefficients entry{scale, u, v};
        const bool absorber = u.a || v.a;
        auto& group = groups[(pos < 3 * nodes ? 2 : 0) + (options.separate_cpml && absorber)];
        if (!group.empty()) {
            auto& s = group.back();
            if (s.start / nodes == pos / nodes && s.start + s.length == pos &&
                table[s.coefficient] == entry) {
                ++s.length;
                return;
            }
        }
        // Bound setup work on a graded grid with a different value at every site.
        std::size_t index = table.size();
        if (options.compact_coefficients) {
            for (std::size_t i = 1; i <= std::min<std::size_t>(32, table.size()); ++i)
                if (table[table.size() - i] == entry) {
                    index = table.size() - i;
                    break;
                }
        }
        if (index == table.size()) append(table, entry);
        profile.coefficients = table.size();
        append(group, {pos, 1, index, 0});
        ++profile.spans;
    }

    // HIP and Metal use one allocation for the planes, history, sums and tables.
    struct Layout { Size size, descriptors, entries, bytes; };
    Layout device_layout(std::size_t words) const {
        const auto size = product(words, sizeof(double));
        const auto descriptors = product(profile.spans, sizeof(Span));
        const auto entries = product(table.size(), sizeof(Coefficients));
        if (size > options.device_limit || descriptors > options.device_limit - size ||
            entries > options.device_limit - size - descriptors) throw Refusal("Device memory limit exceeded");
        return {size, descriptors, entries, size + descriptors + entries};
    }

    virtual void allocate(std::size_t words) = 0;
    virtual void step() = 0;
    virtual void sum(std::size_t count) = 0;

    void prepare(FdtdResult&, std::size_t bins) override {
        history = 6 * nodes;
        for (auto& g : groups)
            for (auto& s : g) {
                const auto& c = table[s.coefficient];
                if (c.u.a || c.v.a) {
                    s.history = history;
                    history += 2 * s.length;
                }
            }
        dft = history;
        // Four inputs, four sums and four compensation values per strip and bin.
        if (bins > (std::numeric_limits<std::size_t>::max() - dft) / 12) throw Refusal("Too many bins");
        allocate(dft + 12 * bins);
        profile.setup_s = seconds(opened);
    }

    virtual void transfer(std::size_t, std::size_t count, bool upload) {
        if (options.backend == FdtdBackend::vulkan || options.backend == FdtdBackend::hip ||
            options.backend == FdtdBackend::metal)
            (upload ? profile.uploaded : profile.downloaded) += count * sizeof(double);
    }

    void advance(FdtdResult& result) override {
        auto t = Clock::now();
        // The port can change E after every step. Leave H and CPML resident.
        const int components = result.steps == 0 ? 6 : 3;
        for (int d = 0; d < components; ++d)
            for (std::size_t i = 0; i < nodes; ++i) data[d * nodes + i] = result.fields[i][d];
        transfer(0, components * nodes, true);
        profile.transfer_s += seconds(t);
        t = Clock::now();
        step();
        profile.update_s += seconds(t);
        t = Clock::now();
        transfer(0, 6 * nodes, false);
        for (int d = 0; d < 6; ++d)
            for (std::size_t i = 0; i < nodes; ++i) result.fields[i][d] = data[d * nodes + i];
        profile.transfer_s += seconds(t);
    }

    void accumulate(std::span<Phasors> terms) override {
        auto t = Clock::now();
        auto* input = data + dft;
        const auto n = terms.size() * 4;
        for (const auto& term : terms) input = std::copy(term.begin(), term.end(), input);
        transfer(dft, n, true);
        profile.transfer_s += seconds(t);
        t = Clock::now();
        sum(n);
        profile.update_s += seconds(t);
        t = Clock::now();
        transfer(dft + n, n, false);
        for (auto& term : terms) {
            std::copy_n(input, 4, term.begin());
            input += 4;
        }
        profile.transfer_s += seconds(t);
    }
};

#if defined(__AVX2__) || (defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)))
// Keep generic binaries usable on older x86 hosts. MSVC uses its explicit
// /arch:AVX2 build, GCC and Clang isolate the four-wide function.
#if !defined(__AVX2__)
__attribute__((target("avx2")))
#endif
std::size_t quads(const Coefficients& c, std::size_t length, double* out,
                  const double* uh, const double* ul, const double* vh, const double* vl) {
    const auto du = _mm256_set1_pd(c.u.spacing), dv = _mm256_set1_pd(c.v.spacing);
    const auto scale = _mm256_set1_pd(c.scale);
    std::size_t i = 0;
    for (; i + 3 < length; i += 4) {
        const auto u = _mm256_div_pd(_mm256_sub_pd(_mm256_loadu_pd(uh + i), _mm256_loadu_pd(ul + i)), du);
        const auto v = _mm256_div_pd(_mm256_sub_pd(_mm256_loadu_pd(vh + i), _mm256_loadu_pd(vl + i)), dv);
        const auto delta = _mm256_mul_pd(scale, _mm256_sub_pd(u, v));
        _mm256_storeu_pd(out + i, _mm256_add_pd(_mm256_loadu_pd(out + i), delta));
    }
    return i;
}
#endif

#if defined(__aarch64__) && defined(__ARM_NEON)
// Only interior pairs enter this loop. Leave walls, CPML and odd tails to update().
std::size_t neon_pairs(const Coefficients& c, std::size_t length, double* out,
                       const double* uh, const double* ul, const double* vh, const double* vl) {
    const auto du = vdupq_n_f64(c.u.spacing), dv = vdupq_n_f64(c.v.spacing);
    const auto scale = vdupq_n_f64(c.scale);
    std::size_t i = 0;
    for (; i + 1 < length; i += 2) {
        const auto u = vdivq_f64(vsubq_f64(vld1q_f64(uh + i), vld1q_f64(ul + i)), du);
        const auto v = vdivq_f64(vsubq_f64(vld1q_f64(vh + i), vld1q_f64(vl + i)), dv);
        const auto delta = vmulq_f64(scale, vsubq_f64(u, v));
        vst1q_f64(out + i, vaddq_f64(vld1q_f64(out + i), delta));
    }
    return i;
}
#endif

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
        const auto& c = table[s.coefficient];
        const auto base = s.start % nodes;
        const auto source = [&](std::ptrdiff_t offset) -> const double* {
            return offset == Difference::zero ? nullptr : data + (static_cast<std::ptrdiff_t>(base) + offset);
        };
        const auto *uh = source(c.u.hi), *ul = source(c.u.lo), *vh = source(c.v.hi), *vl = source(c.v.lo);
        auto* out = data + s.start;
        std::size_t i = 0;
#if defined(__SSE2__) || defined(_M_X64)
        if (!s.history && uh && ul && vh && vl) {
#if defined(__AVX2__)
            i = quads(c, s.length, out, uh, ul, vh, vl);
#elif defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
            if (__builtin_cpu_supports("avx2")) i = quads(c, s.length, out, uh, ul, vh, vl);
#endif
            profile.vector_quads += i / 4;
            const auto du = _mm_set1_pd(c.u.spacing), dv = _mm_set1_pd(c.v.spacing);
            const auto scale = _mm_set1_pd(c.scale);
            for (; i + 1 < s.length; i += 2) {
                const auto u = _mm_div_pd(_mm_sub_pd(_mm_loadu_pd(uh + i), _mm_loadu_pd(ul + i)), du);
                const auto v = _mm_div_pd(_mm_sub_pd(_mm_loadu_pd(vh + i), _mm_loadu_pd(vl + i)), dv);
                const auto delta = _mm_mul_pd(scale, _mm_sub_pd(u, v));
                _mm_storeu_pd(out + i, _mm_add_pd(_mm_loadu_pd(out + i), delta));
            }
            profile.vector_pairs += i / 2;
        }
#elif defined(__aarch64__) && defined(__ARM_NEON)
        if (!s.history && uh && ul && vh && vl) {
            i = neon_pairs(c, s.length, out, uh, ul, vh, vl);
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
            out[i] += c.scale * (difference(c.u, uh, ul, 0) - difference(c.v, vh, vl, 1));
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
            bind(gpu, bytes, props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
            return;
        }
        throw Refusal("No suitable Vulkan compute device");
    }

    void bind(VkPhysicalDevice gpu, Size bytes, bool integrated) {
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
            // An integrated GPU can expose separate heaps backed by the same RAM.
            const bool shared = integrated || mem.memoryHeapCount == 1;
            profile.device.flags.unified_memory = gpu::flag(shared);
            if (req.size > options.device_limit) throw Refusal("Device memory limit exceeded");
            if (!local || shared) account(req.size);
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
                const auto& c = table[s.coefficient];
                *p++ = c.scale;
                *p++ = static_cast<double>(s.history);
                auto offset = [&](std::ptrdiff_t v) {
                    return v == Difference::zero ? -1.0 : static_cast<double>(s.start % nodes + v);
                };
                for (auto d : {c.u, c.v}) {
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

#ifdef KR_FDTD_HIP
void hip_check(hipError_t status, const char* operation) {
    if (status != hipSuccess) throw Refusal(std::string(operation) + ": " + hipGetErrorString(status));
}

__device__ double derivative(double* data, std::size_t base, Difference d, std::size_t history) {
    const double hi = d.hi == Difference::zero ? 0 : data[base + d.hi];
    const double lo = d.lo == Difference::zero ? 0 : data[base + d.lo];
    const double value = (hi - lo) / d.spacing;
    if (!d.a) return value;
    const double psi = d.b * data[history] + d.a * value;
    data[history] = psi;
    return value + psi;
}

__global__ void update_spans(double* data, const Span* spans, const Coefficients* table, std::size_t nodes) {
    const auto s = spans[blockIdx.x];
    const auto c = table[s.coefficient];
    for (std::size_t i = threadIdx.x; i < s.length; i += blockDim.x) {
        const auto base = s.start % nodes + i;
        const double u = derivative(data, base, c.u, s.history + i);
        const double v = derivative(data, base, c.v, s.history + s.length + i);
        data[s.start + i] += c.scale * (u - v);
    }
}

__global__ void add_phasors(double* terms, std::size_t n) {
    const auto i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= n) return;
    const double total = terms[n + i], y = terms[i] - terms[2 * n + i];
    const double next = total + y;
    terms[2 * n + i] = (next - total) - y;
    terms[n + i] = next;
}

struct Hip final : Kernel {
    using Kernel::Kernel;
    std::vector<double> staging;
    double* fields = nullptr;
    Span* spans = nullptr;
    Coefficients* coefficients = nullptr;
    int previous = -1;
    std::size_t max_groups = 0;

    ~Hip() override {
        if (fields) (void)hipFree(fields);
        if (previous >= 0) (void)hipSetDevice(previous);
    }

    void open(Size bytes) {
        int count = 0, driver = 0;
        hip_check(hipGetDeviceCount(&count), "HIP devices");
        hip_check(hipDriverGetVersion(&driver), "HIP driver");
        for (int i = 0; i < count; ++i) {
            hipDeviceProp_t props{};
            hip_check(hipGetDeviceProperties(&props, i), "HIP properties");
            auto& info = profile.device;
            std::snprintf(info.name, sizeof info.name, "%s", props.name);
            std::snprintf(info.driver, sizeof info.driver, "%d", driver);
            info.flags.float64 = gpu::flag(props.arch.hasDoubles);
            info.flags.unified_memory = gpu::flag(props.integrated != 0);
            info.flags.max_buffer_bytes = props.totalGlobalMem;
            auto reason = gpu::missing_flags({.float64 = true, .buffer_bytes = bytes}, info.flags);
            if (!options.device_name.empty() && options.device_name != info.name) reason += " device name mismatch";
            if (props.maxThreadsPerBlock < 64 || props.maxThreadsDim[0] < 64 || props.maxGridSize[0] < 1)
                reason += " needs 64 lanes";
            if (!reason.empty()) {
                profile.refusals.push_back(std::string(info.name) + ": " + reason);
                continue;
            }
            max_groups = props.maxGridSize[0];
            hip_check(hipGetDevice(&previous), "Current HIP device");
            hip_check(hipSetDevice(i), "Select HIP device");
            return;
        }
        throw Refusal("No suitable HIP compute device");
    }

    void allocate(std::size_t words) override {
        // A single aligned allocation holds fields, CPML, DFT, spans and the
        // coefficient table. Only the first three sections change during a run.
        const auto [size, descriptors, entries, bytes] = device_layout(words);
        open(bytes);
        account(size);
        if (profile.device.flags.unified_memory == gpu::Flag::Yes) {
            if (bytes > options.host_limit || size > options.host_limit - bytes)
                throw Refusal("Host memory limit exceeded");
            account(size + bytes);
        }
        staging.assign(words, 0.0);
        data = staging.data();
        hip_check(hipMalloc(&fields, bytes), "HIP field allocation");
        profile.peak_device = bytes;
        hip_check(hipMemset(fields, 0, size), "Clear HIP fields");
        spans = reinterpret_cast<Span*>(fields + words);
        coefficients = reinterpret_cast<Coefficients*>(spans + profile.spans);
        auto* out = spans;
        for (const auto& group : groups) {
            if (group.empty()) continue;
            hip_check(hipMemcpy(out, group.data(), group.size() * sizeof(Span), hipMemcpyHostToDevice), "HIP spans");
            out += group.size();
        }
        if (entries)
            hip_check(hipMemcpy(coefficients, table.data(), entries, hipMemcpyHostToDevice), "HIP coefficients");
        profile.uploaded += descriptors + entries;
    }

    void transfer(std::size_t offset, std::size_t count, bool upload) override {
        auto* host = data + offset;
        auto* gpu = fields + offset;
        hip_check(hipMemcpy(upload ? gpu : host, upload ? host : gpu, count * sizeof(double),
                            upload ? hipMemcpyHostToDevice : hipMemcpyDeviceToHost), "HIP transfer");
        Kernel::transfer(offset, count, upload);
    }

    void step() override {
        auto* first = spans;
        for (const auto& group : groups) {
            if (group.empty()) continue;
            if (group.size() > max_groups) throw Refusal("Too many HIP spans");
            update_spans<<<static_cast<unsigned>(group.size()), 64>>>(fields, first, coefficients, nodes);
            hip_check(hipGetLastError(), "HIP field update");
            first += group.size();
        }
        hip_check(hipStreamSynchronize(nullptr), "HIP field completion");
    }

    void sum(std::size_t n) override {
        const auto blocks = (n + 63) / 64;
        if (blocks > max_groups) throw Refusal("Too many HIP DFT groups");
        add_phasors<<<static_cast<unsigned>(blocks), 64>>>(fields + dft, n);
        hip_check(hipGetLastError(), "HIP transform");
        hip_check(hipStreamSynchronize(nullptr), "HIP transform completion");
    }
};
#endif

#ifdef KR_FDTD_METAL
struct Metal final : Kernel {
    using Kernel::Kernel;
    std::unique_ptr<detail::MetalFields> fields;

    void allocate(std::size_t words) override {
        const auto layout = device_layout(words);
        account(layout.bytes);  // Shared pages also count against the host limit. No staging copy.
        fields = detail::open_metal_fields(options, profile, nodes, layout.bytes, words, groups, table);
        data = fields->contents();
        profile.peak_device = layout.bytes;
        profile.uploaded += layout.descriptors + layout.entries;
    }

    void step() override { fields->step(); }
    void sum(std::size_t count) override { fields->sum(dft, count); }
};
#endif

template<class Result, class Solve>
std::optional<Result> run(const FieldMesh& mesh, const FdtdRequest& request, const FdtdOptions& options,
                          FdtdProfile& profile, const FdtdBand* band, Solve solve) {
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
        std::unique_ptr<detail::FieldKernel> kernel;
        const FdtdMaterials empty;
        const auto& materials = options.materials ? *options.materials : empty;
        if (detail::uses_materials(mesh, materials, band)) {
            if (options.backend != FdtdBackend::reference && options.backend != FdtdBackend::planes
#ifdef KR_FDTD_METAL
                && options.backend != FdtdBackend::metal
#endif
            ) throw Refusal("Material backend unavailable in this build");
            kernel = detail::material_kernel(mesh, request, materials, band, options, profile);
        } else switch (options.backend) {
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
        case FdtdBackend::hip:
#ifdef KR_FDTD_HIP
            kernel = std::make_unique<Hip>(options, profile, n, bytes);
            break;
#else
            throw Refusal("HIP field kernel unavailable in this build");
#endif
        case FdtdBackend::metal:
#ifdef KR_FDTD_METAL
            kernel = std::make_unique<Metal>(options, profile, n, bytes);
            break;
#else
            throw Refusal("Metal field kernel unavailable in this build");
#endif
        case FdtdBackend::cuda: throw Refusal("CUDA field kernel unavailable in this build");
        case FdtdBackend::level_zero: throw Refusal("Intel Level Zero field kernel unavailable in this build");
        default: throw Refusal("Unknown field backend");
        }
        if (options.backend == FdtdBackend::planes || options.backend == FdtdBackend::reference) {
            auto& device = profile.device;
            std::snprintf(device.name, sizeof device.name, "%s",
                          options.backend == FdtdBackend::planes ? "CPU planes" : "CPU reference");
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

FdtdParity compare_fdtd(const FdtdReflection& ref, const FdtdReflection& run,
                        std::string_view reference_route, std::string_view candidate_route) {
    FdtdParity p;
    p.same_route = reference_route == candidate_route;
    p.same_physics = ref.converged && run.converged && ref.blocked == run.blocked && ref.dt == run.dt &&
                     ref.z0 == run.z0 && ref.band == run.band && ref.impedance_sheet == run.impedance_sheet &&
                     ref.bins.size() == run.bins.size();
    for (std::size_t i = 0; i < std::min(ref.bins.size(), run.bins.size()); ++i) {
        const auto& a = ref.bins[i];
        const auto& b = run.bins[i];
        if (a.hz != b.hz || a.state != b.state || a.s11.has_value() != b.s11.has_value()) p.same_physics = false;
        if (a.state != FdtdBinState::valid) continue;
        if (!a.s11 || !b.s11 || b.state != FdtdBinState::valid) {
            p.same_physics = false;
            continue;
        }
        const double error = std::abs(*a.s11 - *b.s11);
        if (!std::isfinite(error) || !std::isfinite(a.incident_w) || !std::isfinite(b.incident_w) ||
            !std::isfinite(a.accepted_w) || !std::isfinite(b.accepted_w)) p.same_physics = false;
        else p.max_s11_error = std::max(p.max_s11_error, error);
        ++p.valid_bins;
    }
    return p;
}

std::optional<FdtdResult> run_fdtd(const FieldMesh& mesh, const FdtdRequest& r, const FdtdOptions& options,
                                   FdtdProfile& profile) {
    return detail::run_coupled(mesh, r, nullptr, options, profile);
}

std::optional<FdtdResult> detail::run_coupled(const FieldMesh& mesh, const FdtdRequest& r, FdtdCoupling* coupling,
                                              const FdtdOptions& options, FdtdProfile& profile) {
    const auto* band = coupling ? coupling->drive_band : nullptr;
    return run<FdtdResult>(mesh, r, options, profile, band, [&](detail::FieldKernel* kernel) {
        return detail::solve_kernel(mesh, r, coupling, kernel, 0);
    });
}

std::optional<FdtdReflection> run_fdtd_port(const FieldMesh& mesh, const FdtdRequest& r, const FdtdPort& port,
                                            const FdtdOptions& options, FdtdProfile& profile) {
    return run<FdtdReflection>(mesh, r, options, profile, &port.band, [&](detail::FieldKernel* kernel) {
        return detail::port_kernel(mesh, r, port, kernel);
    });
}
}  // namespace kr
