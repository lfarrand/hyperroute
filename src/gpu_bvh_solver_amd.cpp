// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_bvh_solver_amd.hpp"
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <bit>
#include <numeric>
#include <stdexcept>

#ifdef KR_HAS_VULKAN
#include <cstring>
#include <deque>
#include <vulkan/vulkan.h>
// Build the shader offline. Add the output directory to the include path.
// sed -n '/^#version/,/^}$/p' src/gpu_bvh_solver_amd.cpp > out/query.comp
// glslangValidator -V --target-env vulkan1.2 --vn query_spv out/query.comp -o out/amd_query.inc
/*
#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference2 : require
layout(local_size_x=64) in;
layout(buffer_reference, std430, buffer_reference_align=8) readonly buffer Points { vec2 p[]; };
layout(buffer_reference, std430, buffer_reference_align=4) buffer Masks { uint m[]; };
layout(push_constant) uniform Batch { uvec2 scene; Points centres; Masks hits; uint count; uint words; };
void main() {
    uint i=gl_GlobalInvocationID.x;
    if (i>=count) return;
    uint base=i*words;
    for (uint j=0;j<words;++j) hits.m[base+j]=0;
    rayQueryEXT q;
    rayQueryInitializeEXT(q,accelerationStructureEXT(scene),gl_RayFlagsNoOpaqueEXT,255,
                          vec3(centres.p[i],-2),0,vec3(0,0,1),4);
    while (rayQueryProceedEXT(q)) {
        if (rayQueryGetIntersectionTypeEXT(q,false)==gl_RayQueryCandidateIntersectionAABBEXT) {
            uint j=rayQueryGetIntersectionPrimitiveIndexEXT(q,false);
            hits.m[base+(j>>5)] |= 1u<<(j&31u);
        }
    }
}
*/
#include "amd_query.inc"
#endif

namespace kr::gpu {
namespace {
#ifdef _MSC_VER
struct U128 {
    std::uint64_t lo = 0, hi = 0;
    constexpr U128() = default;
    constexpr U128(std::uint64_t v) : lo(v), hi(0) {}
    constexpr U128(std::uint64_t l, std::uint64_t h) : lo(l), hi(h) {}
    constexpr explicit operator bool() const { return lo != 0 || hi != 0; }
    friend U128 operator*(U128 a, U128 b) {
        std::uint64_t hi_mul = 0;
        const std::uint64_t lo_mul = _umul128(a.lo, b.lo, &hi_mul);
        return {lo_mul, hi_mul + a.lo * b.hi + a.hi * b.lo};
    }
    friend constexpr bool operator<(U128 a, U128 b) { return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo; }
};
struct I128 {
    std::uint64_t lo = 0;
    std::int64_t hi = 0;
    constexpr I128() = default;
    constexpr I128(int v) : lo(static_cast<std::uint64_t>(static_cast<std::int64_t>(v))), hi(v < 0 ? -1 : 0) {}
    constexpr I128(std::uint32_t v) : lo(v), hi(0) {}
    constexpr I128(std::int64_t v) : lo(static_cast<std::uint64_t>(v)), hi(v < 0 ? -1 : 0) {}
    constexpr I128(std::uint64_t v) : lo(v), hi(0) {}
    constexpr I128(std::uint64_t l, std::int64_t h) : lo(l), hi(h) {}
    constexpr I128 operator-() const {
        const std::uint64_t nl = ~lo + 1u;
        return {nl, ~hi + (nl == 0 ? 1 : 0)};
    }
    friend constexpr I128 operator+(I128 a, I128 b) {
        const std::uint64_t l = a.lo + b.lo;
        const std::uint64_t c = l < a.lo ? 1u : 0u;
        return {l, static_cast<std::int64_t>(static_cast<std::uint64_t>(a.hi) +
                                             static_cast<std::uint64_t>(b.hi) + c)};
    }
    friend constexpr I128 operator-(I128 a, I128 b) { return a + (-b); }
    friend I128 operator*(I128 a, I128 b) {
        const bool neg = (a.hi < 0) != (b.hi < 0);
        const I128 ua = a.hi < 0 ? -a : a;
        const I128 ub = b.hi < 0 ? -b : b;
        std::uint64_t hi_mul = 0;
        const std::uint64_t lo_mul = _umul128(ua.lo, ub.lo, &hi_mul);
        const std::uint64_t cross_hi = hi_mul + ua.lo * static_cast<std::uint64_t>(ub.hi) +
                                       static_cast<std::uint64_t>(ua.hi) * ub.lo;
        const I128 res{lo_mul, static_cast<std::int64_t>(cross_hi)};
        return neg ? -res : res;
    }
    constexpr explicit operator U128() const { return {lo, static_cast<std::uint64_t>(hi)}; }
    friend constexpr bool operator<(I128 a, I128 b) { return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo; }
    friend constexpr bool operator<=(I128 a, I128 b) { return !(b < a); }
    friend constexpr bool operator>(I128 a, I128 b) { return b < a; }
    friend constexpr bool operator>=(I128 a, I128 b) { return !(a < b); }
};
using I = I128;
using U = U128;
#else
using I = __int128_t;
using U = __uint128_t;
#endif
struct Point {
    int64_t x, y;
};
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
I cross(Point a, Point b) { return I(a.x) * b.y - I(a.y) * b.x; }
I dot(Point a, Point b) { return I(a.x) * b.x + I(a.y) * b.y; }
U square(I n) { return U(n) * U(n); }
bool near(Point p, Point a, Point b, U limit) {
    const auto d = b - a, t = p - a;
    const auto along = dot(t, d), length = dot(d, d);
    if (along <= 0) return U(dot(t, t)) < limit;
    if (along >= length) return U(dot(p - b, p - b)) < limit;
    // Twice a triangle's area fits in 64 unsigned bits inside the
    // int32 coordinate square. limit * length < (3e9)^2 * 2^65.
    return square(cross(d, t)) < limit * U(length);
}
bool straddles(Point a, Point b, Point c, Point d) {
    const auto u = cross(b - a, c - a), v = cross(b - a, d - a);
    return (u < 0 && v > 0) || (u > 0 && v < 0);
}
void dimension(uint32_t nm) {
    if (nm > 1000000000) throw std::invalid_argument("copper dimension exceeds exact nm range");
}

#ifdef KR_HAS_VULKAN
void vk_check(VkResult code) {
    if (code != VK_SUCCESS) throw std::runtime_error("Vulkan error " + std::to_string(code));
}
template <class T> T info(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

struct Storage {
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkDeviceAddress address{};
    void* mapped{};
};
struct Scene {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkShaderModule module{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    std::deque<Storage> buffers;
    VkAccelerationStructureKHR blas{}, tlas{};
    uint32_t alignment{};
    PFN_vkCreateAccelerationStructureKHR create{};
    PFN_vkDestroyAccelerationStructureKHR destroy{};
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes{};
    PFN_vkGetAccelerationStructureDeviceAddressKHR address{};
    PFN_vkCmdBuildAccelerationStructuresKHR build{};
    ~Scene() {
        if (device) {
            vkDeviceWaitIdle(device);
            vkDestroyPipeline(device, pipeline, nullptr);
            vkDestroyPipelineLayout(device, layout, nullptr);
            vkDestroyShaderModule(device, module, nullptr);
            vkDestroyCommandPool(device, pool, nullptr);
            if (tlas) destroy(device, tlas, nullptr);
            if (blas) destroy(device, blas, nullptr);
            for (auto& b : buffers) {
                if (b.mapped) vkUnmapMemory(device, b.memory);
                vkDestroyBuffer(device, b.buffer, nullptr);
                vkFreeMemory(device, b.memory, nullptr);
            }
            vkDestroyDevice(device, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    template <class Fn> void load(Fn& fn, const char* name) {
        fn = reinterpret_cast<Fn>(vkGetDeviceProcAddr(device, name));
        if (!fn) throw std::runtime_error(name);
    }
    std::string open(size_t primitives) {
        auto app = info<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
        app.apiVersion = VK_API_VERSION_1_2;
        auto ci = info<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
        ci.pApplicationInfo = &app;
        vk_check(vkCreateInstance(&ci, nullptr, &instance));
        uint32_t count = 0;
        vk_check(vkEnumeratePhysicalDevices(instance, &count, nullptr));
        std::vector<VkPhysicalDevice> devices(count);
        vk_check(vkEnumeratePhysicalDevices(instance, &count, devices.data()));
        auto ray =
            info<VkPhysicalDeviceRayQueryFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR);
        auto accel = info<VkPhysicalDeviceAccelerationStructureFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);
        auto bda = info<VkPhysicalDeviceBufferDeviceAddressFeatures>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES);
        auto features = info<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        features.pNext = &ray;
        ray.pNext = &accel;
        accel.pNext = &bda;
        auto limits = info<VkPhysicalDeviceAccelerationStructurePropertiesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR);
        auto props = info<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        props.pNext = &limits;
        for (auto candidate : devices) {
            vkGetPhysicalDeviceProperties2(candidate, &props);
            const auto& p = props.properties;
            if (p.vendorID != 0x1002 || p.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
                p.apiVersion < VK_API_VERSION_1_2)
                continue;
            vkGetPhysicalDeviceFeatures2(candidate, &features);
            if (ray.rayQuery && accel.accelerationStructure && bda.bufferDeviceAddress &&
                primitives <= limits.maxPrimitiveCount) {
                physical = candidate;
                break;
            }
        }
        if (!physical) throw std::runtime_error("no AMD discrete Vulkan ray query device");
        alignment = limits.minAccelerationStructureScratchOffsetAlignment;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        auto q = info<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        while (q.queueFamilyIndex < count && !(families[q.queueFamilyIndex].queueFlags & VK_QUEUE_COMPUTE_BIT))
            ++q.queueFamilyIndex;
        if (q.queueFamilyIndex == count) throw std::runtime_error("no Vulkan compute queue");
        float priority = 1;
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        const char* ext[] = {VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                             VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
        auto dc = info<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        dc.pNext = &ray;
        dc.queueCreateInfoCount = 1;
        dc.pQueueCreateInfos = &q;
        dc.enabledExtensionCount = std::size(ext);
        dc.ppEnabledExtensionNames = ext;
        vk_check(vkCreateDevice(physical, &dc, nullptr, &device));
        vkGetDeviceQueue(device, q.queueFamilyIndex, 0, &queue);
        load(create, "vkCreateAccelerationStructureKHR");
        load(destroy, "vkDestroyAccelerationStructureKHR");
        load(sizes, "vkGetAccelerationStructureBuildSizesKHR");
        load(address, "vkGetAccelerationStructureDeviceAddressKHR");
        load(build, "vkCmdBuildAccelerationStructuresKHR");
        auto pc = info<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        pc.queueFamilyIndex = q.queueFamilyIndex;
        vk_check(vkCreateCommandPool(device, &pc, nullptr, &pool));
        auto ac = info<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        ac.commandPool = pool;
        ac.commandBufferCount = 1;
        vk_check(vkAllocateCommandBuffers(device, &ac, &cmd));
        auto begin = info<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        vk_check(vkBeginCommandBuffer(cmd, &begin));
        return props.properties.deviceName;
    }

    Storage& allocate(VkDeviceSize bytes, VkBufferUsageFlags usage, bool host = false) {
        auto& b = buffers.emplace_back();
        auto bc = info<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        bc.size = bytes;
        bc.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        vk_check(vkCreateBuffer(device, &bc, nullptr, &b.buffer));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, b.buffer, &req);
        VkPhysicalDeviceMemoryProperties mem{};
        vkGetPhysicalDeviceMemoryProperties(physical, &mem);
        auto flags = info<VkMemoryAllocateFlagsInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO);
        flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        auto m = info<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        m.pNext = &flags;
        m.allocationSize = req.size;
        const VkMemoryPropertyFlags need =
            host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                 : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        for (; m.memoryTypeIndex < mem.memoryTypeCount; ++m.memoryTypeIndex)
            if ((req.memoryTypeBits & (1u << m.memoryTypeIndex)) &&
                (mem.memoryTypes[m.memoryTypeIndex].propertyFlags & need) == need)
                break;
        if (m.memoryTypeIndex == mem.memoryTypeCount) throw std::runtime_error("no suitable Vulkan memory");
        vk_check(vkAllocateMemory(device, &m, nullptr, &b.memory));
        vk_check(vkBindBufferMemory(device, b.buffer, b.memory, 0));
        if (host) vk_check(vkMapMemory(device, b.memory, 0, bytes, 0, &b.mapped));
        auto ai = info<VkBufferDeviceAddressInfo>(VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO);
        ai.buffer = b.buffer;
        b.address = vkGetBufferDeviceAddress(device, &ai);
        return b;
    }
    void barrier(VkPipelineStageFlags source, VkAccessFlags write, VkPipelineStageFlags dest,
                 VkAccessFlags read) {
        auto m = info<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
        m.srcAccessMask = write;
        m.dstAccessMask = read;
        vkCmdPipelineBarrier(cmd, source, dest, 0, 1, &m, 0, nullptr, 0, nullptr);
    }

    VkDeviceAddress hierarchy(VkAccelerationStructureKHR& as, const void* data, uint32_t count, bool top) {
        const size_t bytes =
            count * (top ? sizeof(VkAccelerationStructureInstanceKHR) : sizeof(VkAabbPositionsKHR));
        auto& input =
            allocate(bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true);
        std::memcpy(input.mapped, data, bytes);
        auto g =
            info<VkAccelerationStructureGeometryKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
        if (top) {
            g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
            auto& inst = g.geometry.instances;
            inst.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
            inst.data.deviceAddress = input.address;
        } else {
            g.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
            auto& boxes = g.geometry.aabbs;
            boxes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
            boxes.data.deviceAddress = input.address;
            boxes.stride = sizeof(VkAabbPositionsKHR);
        }
        auto bi = info<VkAccelerationStructureBuildGeometryInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR);
        bi.type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
                      : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        bi.geometryCount = 1;
        bi.pGeometries = &g;
        auto size = info<VkAccelerationStructureBuildSizesInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR);
        sizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &count, &size);
        auto ac = info<VkAccelerationStructureCreateInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR);
        ac.type = bi.type;
        ac.size = size.accelerationStructureSize;
        ac.buffer = allocate(ac.size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR).buffer;
        vk_check(create(device, &ac, nullptr, &as));
        bi.dstAccelerationStructure = as;
        const auto scratch =
            allocate(size.buildScratchSize + alignment, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT).address;
        bi.scratchData.deviceAddress = (scratch + alignment - 1) & ~(VkDeviceAddress(alignment) - 1);
        VkAccelerationStructureBuildRangeInfoKHR range{count, 0, 0, 0};
        const auto* ranges = &range;
        build(cmd, 1, &bi, &ranges);
        barrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                top ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                    : VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        auto ai = info<VkAccelerationStructureDeviceAddressInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR);
        ai.accelerationStructure = as;
        return address(device, &ai);
    }

    struct Batch {
        VkDeviceAddress scene, centres, hits;
        uint32_t count, words;
    };
    void dispatch(const Batch& params) {
        auto mc = info<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        mc.codeSize = sizeof(query_spv);
        mc.pCode = query_spv;
        vk_check(vkCreateShaderModule(device, &mc, nullptr, &module));
        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Batch)};
        auto lc = info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        lc.pushConstantRangeCount = 1;
        lc.pPushConstantRanges = &range;
        vk_check(vkCreatePipelineLayout(device, &lc, nullptr, &layout));
        auto pc = info<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        pc.layout = layout;
        pc.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pc.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pc.stage.module = module;
        pc.stage.pName = "main";
        vk_check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pc, nullptr, &pipeline));
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Batch), &params);
        vkCmdDispatch(cmd, (params.count + 63) / 64, 1, 1);
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_HOST_READ_BIT);
        vk_check(vkEndCommandBuffer(cmd));
        auto submit = info<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        vk_check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        vk_check(vkQueueWaitIdle(queue));
    }
};

// Minkowski broad phase. A true pair puts the query midpoint inside
// the board box expanded by query half-span, both radii and clearance.
// Round both bounds outwards *after* the 1 nm guard. Monotonic conversion
// of the midpoint then leaves it strictly inside even for large coordinates.
void filter(std::span<const CopperNm> board, std::span<const CopperNm> queries, uint32_t clearance,
            ClearanceResult& out) {
    const auto words = (board.size() + 31) / 32;
    if (queries.size() > 65535 * 64 || words * queries.size() > UINT32_MAX)
        throw std::runtime_error("ray batch exceeds dispatch or mask limit");
    int64_t rx = 0, ry = 0;
    std::vector<std::array<float, 2>> centres;
    for (auto q : queries) {
        centres.push_back({float((int64_t(q.ax) + q.bx) * 0.5), float((int64_t(q.ay) + q.by) * 0.5)});
        rx = std::max(rx, (std::abs(int64_t(q.ax) - q.bx) + 1) / 2 + q.radius);
        ry = std::max(ry, (std::abs(int64_t(q.ay) - q.by) + 1) / 2 + q.radius);
    }
    std::vector<VkAabbPositionsKHR> boxes;
    auto lo = [](int64_t x) { return std::nextafter(float(x - 1), -INFINITY); };
    auto hi = [](int64_t x) { return std::nextafter(float(x + 1), INFINITY); };
    for (auto b : board) {
        const int64_t x = rx + clearance + b.radius, y = ry + clearance + b.radius;
        boxes.push_back({lo(std::min(b.ax, b.bx) - x), lo(std::min(b.ay, b.by) - y), -1,
                         hi(std::max(b.ax, b.bx) + x), hi(std::max(b.ay, b.by) + y), 1});
    }
    Scene scene;
    auto name = scene.open(board.size());
    VkAccelerationStructureInstanceKHR instance{};
    for (int i = 0; i < 3; ++i) instance.transform.matrix[i][i] = 1;
    instance.mask = 255;
    instance.accelerationStructureReference = scene.hierarchy(scene.blas, boxes.data(), boxes.size(), false);
    const auto top = scene.hierarchy(scene.tlas, &instance, 1, true);
    auto& points =
        scene.allocate(centres.size() * sizeof(centres[0]), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    std::memcpy(points.mapped, centres.data(), centres.size() * sizeof(centres[0]));
    auto& masks =
        scene.allocate(queries.size() * words * sizeof(uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    scene.dispatch({top, points.address, masks.address, uint32_t(queries.size()), uint32_t(words)});
    const auto* bits = static_cast<const uint32_t*>(masks.mapped);
    for (uint32_t i = 0; i < queries.size(); ++i)
        for (size_t word = 0; word < words; ++word) {
            auto mask = bits[i * words + word];
            while (mask) {
                const auto j = word * 32 + std::countr_zero(mask);
                if (j >= board.size()) throw std::runtime_error("invalid ray query primitive index");
                out.candidates.emplace_back(i, j);
                mask &= mask - 1;
            }
        }
    out.backend = "vulkan_ray_query";
    out.device_name = name;
}
#endif
} // namespace

bool violates_clearance(CopperNm a, CopperNm b, uint32_t clearance) {
    dimension(a.radius);
    dimension(b.radius);
    dimension(clearance);
    const auto limit = square(I(a.radius) + b.radius + clearance);
    const Point p{a.ax, a.ay}, q{a.bx, a.by}, r{b.ax, b.ay}, s{b.bx, b.by};
    return limit && ((straddles(p, q, r, s) && straddles(r, s, p, q)) || near(p, r, s, limit) ||
                     near(q, r, s, limit) || near(r, p, q, limit) || near(s, p, q, limit));
}
ClearanceResult amd_clearance(std::span<const CopperNm> board, std::span<const CopperNm> queries,
                              uint32_t clearance, bool request_gpu) {
    dimension(clearance);
    for (auto b : board) dimension(b.radius);
    for (auto q : queries) dimension(q.radius);
    if (board.size() > UINT32_MAX || queries.size() > UINT32_MAX)
        throw std::invalid_argument("pair index overflow");
    ClearanceResult out;
    if (board.empty() || queries.empty()) {
        out.reason = "empty batch";
        return out;
    }
    if (!request_gpu)
        out.reason = "cpu_selected";
    else {
#ifdef KR_HAS_VULKAN
        try {
            filter(board, queries, clearance, out);
            for (auto [i, j] : out.candidates)
                if (violates_clearance(queries[i], board[j], clearance)) out.violations.emplace_back(i, j);
            return out;
        } catch (const std::runtime_error& e) {
            out.candidates.clear();
            out.reason = e.what();
        }
#else
        out.reason = "Vulkan not built";
#endif
    }
    for (uint32_t i = 0; i < queries.size(); ++i)
        for (uint32_t j = 0; j < board.size(); ++j)
            if (violates_clearance(queries[i], board[j], clearance)) out.candidates.emplace_back(i, j);
    out.violations = out.candidates;
    return out;
}

namespace detail {
#ifdef KR_HAS_HIP
std::unique_ptr<Krylov> open_solver(const AmdCsr&, std::span<const double>, std::span<const double>,
                                    std::string&);
#endif
namespace {
struct CpuKrylov final : Krylov {
    const AmdCsr& matrix;
    std::span<const double> diag;
    std::array<std::vector<double>, VectorCount> vectors;
    CpuKrylov(const AmdCsr& a, std::span<const double> rhs, std::span<const double> d) : matrix(a), diag(d) {
        for (auto& v : vectors) v.resize(rhs.size());
        vectors[R].assign(rhs.begin(), rhs.end());
        vectors[Shadow] = vectors[R];
    }
    void combine(VectorId out, double a, VectorId u, double b, VectorId v) override {
        for (size_t i = 0; i < diag.size(); ++i) vectors[out][i] = a * vectors[u][i] + b * vectors[v][i];
    }
    void precondition(VectorId out, VectorId u) override {
        for (size_t i = 0; i < diag.size(); ++i) vectors[out][i] = vectors[u][i] / diag[i];
    }
    void multiply(VectorId out, VectorId u) override {
        for (size_t i = 0; i < diag.size(); ++i) {
            double sum = 0;
            for (auto j = matrix.offsets[i]; j < matrix.offsets[i + 1]; ++j)
                sum += matrix.values[j] * vectors[u][matrix.columns[j]];
            vectors[out][i] = sum;
        }
    }
    double dot(VectorId u, VectorId v) override {
        return std::inner_product(vectors[u].begin(), vectors[u].end(), vectors[v].begin(), 0.0);
    }
    std::vector<double> solution() override { return vectors[X]; }
};

void iterate(Krylov& op, AmdSolve& result, bool spd, uint32_t max_iterations) {
    const double norm = std::sqrt(op.dot(R, R));
    const double stop = norm * result.tolerance;
    double last = 1, alpha = 1, omega = 1;
    while (norm > 0 && result.iterations < max_iterations) {
        if (spd) op.precondition(Z, R);
        const double rho = op.dot(spd ? Z : Shadow, R);
        if (!std::isfinite(rho) || rho == 0 || (spd && rho < 0)) break;
        const double beta = result.iterations == 0 ? 0 : (rho / last) * (spd ? 1 : alpha / omega);
        if (!spd) op.combine(P, 1, P, -omega, V);
        op.combine(P, 1, spd ? Z : R, beta, P);
        if (!spd) op.precondition(Y, P);
        op.multiply(V, spd ? P : Y);
        const double denom = op.dot(spd ? P : Shadow, V);
        if (!std::isfinite(denom) || denom == 0 || (spd && denom < 0)) break;
        alpha = rho / denom;
        ++result.iterations;
        op.combine(X, 1, X, alpha, spd ? P : Y);
        op.combine(R, 1, R, -alpha, V);
        if (std::sqrt(op.dot(R, R)) <= stop) break;
        if (!spd) {
            op.precondition(Z, R);
            op.multiply(T, Z);
            const double tt = op.dot(T, T);
            if (!(tt > 0)) break;
            omega = op.dot(T, R) / tt;
            if (omega == 0 || !std::isfinite(omega)) break;
            op.combine(X, 1, X, omega, Z);
            op.combine(R, 1, R, -omega, T);
            if (std::sqrt(op.dot(R, R)) <= stop) break;
        }
        last = rho;
    }
    result.x = op.solution();
}
} // namespace
} // namespace detail

AmdSolve amd_solve(const AmdCsr& a, std::span<const double> rhs, bool spd, double tolerance,
                   uint32_t max_iterations, bool request_gpu) {
    const auto n = rhs.size();
    if (!n || n > INT32_MAX || !(tolerance > 0 && tolerance < 1) || !max_iterations ||
        a.offsets.size() != n + 1 || a.offsets.front() != 0 || a.offsets.back() != a.columns.size() ||
        a.values.size() != a.columns.size())
        throw std::invalid_argument("invalid CSR shape or solver limits");
    std::vector<double> diag(n);
    for (size_t i = 0; i < n; ++i) {
        if (a.offsets[i] > a.offsets[i + 1] || a.offsets[i + 1] > a.columns.size() || !std::isfinite(rhs[i]))
            throw std::invalid_argument("invalid CSR row or RHS");
        for (auto j = a.offsets[i]; j < a.offsets[i + 1]; ++j) {
            const auto c = a.columns[j];
            if (c >= n || (j > a.offsets[i] && a.columns[j - 1] >= c) || !std::isfinite(a.values[j]))
                throw std::invalid_argument("invalid CSR coefficient");
            if (c == i) diag[i] = a.values[j];
        }
        if (diag[i] == 0 || (spd && diag[i] < 0)) throw std::invalid_argument("invalid Jacobi diagonal");
    }
    AmdSolve result;
    if (!request_gpu)
        result.reason = "cpu_selected";
    else {
#ifdef KR_HAS_HIP
        try {
            auto op = detail::open_solver(a, rhs, diag, result.device_name);
            result.backend = spd ? "hip_pcg" : "hip_bicgstab";
            result.tolerance = tolerance;
            detail::iterate(*op, result, spd, max_iterations);
        } catch (const std::runtime_error& e) {
            result = AmdSolve{};
            result.reason = e.what();
        }
#else
        result.reason = "HIP not built";
#endif
    }
    result.tolerance = tolerance;
    if (result.backend == "cpu") {
        detail::CpuKrylov op(a, rhs, diag);
        detail::iterate(op, result, spd, max_iterations);
    }
    // Independently recompute ||b-Ax||_2 / ||b||_2 on the host. Avoid
    // accepting a recursively small residual after loss of orthogonality.
    double error = 0, norm = 0;
    for (size_t i = 0; i < n; ++i) {
        double r = rhs[i];
        for (auto j = a.offsets[i]; j < a.offsets[i + 1]; ++j) r -= a.values[j] * result.x[a.columns[j]];
        error = std::hypot(error, r);
        norm = std::hypot(norm, rhs[i]);
    }
    result.relative_residual = norm ? error / norm : error;
    result.converged =
        std::isfinite(norm) && std::isfinite(result.relative_residual) && result.relative_residual <= tolerance;
    if (!result.converged) result.reason += " residual above tolerance or Krylov breakdown";
    return result;
}
} // namespace kr::gpu
