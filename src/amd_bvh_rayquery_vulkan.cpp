// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/amd_bvh_rayquery.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
#include <utility>

#ifdef KR_AMD_BVH_VULKAN
#include <array>
#include <cmath>
#include <cstring>
#include <vulkan/vulkan_raii.hpp>
#endif

namespace kr::amd_bvh {
namespace {
using I = std::int64_t;
using U = std::uint64_t;
using Word = std::uint32_t;

// For ordered inputs the unsigned difference is exact even across zero.
U distance(I high, I low) {
    return U(high) - U(low);
}

auto product(U a, U b) {
#ifdef __SIZEOF_INT128__
    __extension__ using U128 = unsigned __int128;
    return static_cast<U128>(a) * b;
#else
    // Portable high and low halves of the same 128-bit product.
    const U ah = a >> 32, al = Word(a), bh = b >> 32, bl = Word(b);
    const U mid = (al * bl >> 32) + Word(ah * bl) + Word(al * bh);
    return std::pair{ah * bh + (ah * bl >> 32) + (al * bh >> 32) + (mid >> 32), a * b};
#endif
}

struct Fraction {
    U n, d;
    bool operator<(Fraction other) const { return product(n, other.d) < product(other.n, d); }
};

// Clip the segment's parameter interval against one closed slab. Only
// form fractions in [0,1]. No signed cross product or 129-bit subtraction.
bool clip(I a, I b, I low, I high, Fraction& enter, Fraction& leave) {
    if (a < b) {
        if (b < low || a > high) return false;
        if (a < low) enter = std::max(enter, Fraction{distance(low, a), distance(b, a)});
        if (b > high) leave = std::min(leave, Fraction{distance(high, a), distance(b, a)});
    } else if (a > b) {
        if (a < low || b > high) return false;
        if (a > high) enter = std::max(enter, Fraction{distance(a, high), distance(a, b)});
        if (b < low) leave = std::min(leave, Fraction{distance(a, low), distance(a, b)});
    } else {
        return low <= a && a <= high;
    }
    return !(leave < enter);
}

Result scan(const detail::Batch& batch, Queries queries, Result out = {}) {
    for (Word q = 0; q < queries.size(); ++q)
        for (Word i = 0; i < batch.boxes.size(); ++i)
            if (intersects(queries[q], batch.boxes[i])) out.exact.push_back({q, i});
    out.candidates = out.exact;
    return out;
}
}  // namespace

Box expanded(Copper copper) {
    Box b = copper.box;
    if (b.xmin > b.xmax || b.ymin > b.ymax) throw std::invalid_argument("inverted copper box");
    // Saturation is exact within the domain of all possible queries.
    // Add separately so even a radius larger than INT64_MAX is supported.
    for (I r : {copper.half_width_nm, copper.clearance_nm}) {
        if (r < 0) throw std::invalid_argument("negative copper radius");
        b.xmin = b.xmin < INT64_MIN + r ? INT64_MIN : b.xmin - r;
        b.ymin = b.ymin < INT64_MIN + r ? INT64_MIN : b.ymin - r;
        b.xmax = b.xmax > INT64_MAX - r ? INT64_MAX : b.xmax + r;
        b.ymax = b.ymax > INT64_MAX - r ? INT64_MAX : b.ymax + r;
    }
    return b;
}

bool intersects(Segment s, Box b) {
    Fraction enter{0, 1}, leave{1, 1};
    return clip(s.x0, s.x1, b.xmin, b.xmax, enter, leave) && clip(s.y0, s.y1, b.ymin, b.ymax, enter, leave);
}

detail::Batch::Batch(Primitives copper, Queries queries) {
    if (copper.size() > UINT32_MAX || queries.size() > UINT32_MAX)
        throw std::length_error("pair index exceeds 32 bits");
    words = static_cast<Word>((U(copper.size()) + 31) / 32);
    count = static_cast<Word>(queries.size());
    boxes.reserve(copper.size());
    for (auto c : copper)
        boxes.push_back(expanded(c));
}

void detail::Batch::confirm(Result& out, Queries queries, const Word* bits) const {
    for (Word q = 0; q < count; ++q) {
        for (Word w = 0; w < words; ++w) {
            for (Word v = *bits++; v; v &= v - 1) {
                const Word i = 32 * w + std::countr_zero(v);
                out.candidates.push_back({q, i});
                if (intersects(queries[q], boxes.at(i))) out.exact.push_back({q, i});
            }
        }
    }
}

Result exhaustive(Primitives copper, Queries queries) {
    return scan(detail::Batch(copper, queries), queries);
}

#ifdef KR_AMD_BVH_VULKAN
namespace {
namespace vr = vk::raii;
using Usage = vk::BufferUsageFlagBits;
using Stage = vk::PipelineStageFlagBits;
using Access = vk::AccessFlagBits;
using Type = vk::DescriptorType;
using AS = vk::AccelerationStructureTypeKHR;

// Source for shader[] below. Extract between the markers as query.comp,
// glslangValidator -V --target-env vulkan1.2 -g0 -Os query.comp -o query.spv
// spirv-val --target-env vulkan1.2 query.spv
// Store the resulting little-endian 32-bit words. No compiler at runtime.
/* BEGIN GLSL
#version 460
#extension GL_EXT_ray_query : require
layout(local_size_x = 64) in;
layout(binding = 0) uniform accelerationStructureEXT scene;
layout(binding = 1, std430) readonly buffer Queries { vec4 rays[]; };
layout(binding = 2, std430) buffer Hits { uint bits[]; };
layout(push_constant) uniform Params { uint stride; };
void main() {
    uint q = gl_GlobalInvocationID.x;
    if (q >= rays.length()) return;
    vec4 ray = rays[q];
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, scene, gl_RayFlagsNoOpaqueEXT, 255,
                          vec3(ray.xy, 0.0), 0.0, vec3(ray.zw, 1.0), 1.25);
    // Never commit a hit. A closer box must not hide a later one.
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionAABBEXT) {
            uint i = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
            bits[q * stride + (i >> 5)] |= 1u << (i & 31u);
        }
    }
}
END GLSL */
// clang-format off
constexpr Word shader[] = {
    0x07230203u, 0x00010500u, 0x0008000bu, 0x0000006bu, 0x00000000u, 0x00020011u, 0x00000001u, 0x00020011u,
    0x00001178u, 0x0006000au, 0x5f565053u, 0x5f52484bu, 0x5f796172u, 0x72657571u, 0x00000079u, 0x0006000bu,
    0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu, 0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u,
    0x000b000fu, 0x00000005u, 0x00000004u, 0x6e69616du, 0x00000000u, 0x0000000bu, 0x00000016u, 0x00000029u,
    0x0000002cu, 0x00000051u, 0x00000055u, 0x00060010u, 0x00000004u, 0x00000011u, 0x00000040u, 0x00000001u,
    0x00000001u, 0x00040047u, 0x0000000bu, 0x0000000bu, 0x0000001cu, 0x00040047u, 0x00000013u, 0x00000006u,
    0x00000010u, 0x00030047u, 0x00000014u, 0x00000002u, 0x00040048u, 0x00000014u, 0x00000000u, 0x00000018u,
    0x00050048u, 0x00000014u, 0x00000000u, 0x00000023u, 0x00000000u, 0x00030047u, 0x00000016u, 0x00000018u,
    0x00040047u, 0x00000016u, 0x00000021u, 0x00000001u, 0x00040047u, 0x00000016u, 0x00000022u, 0x00000000u,
    0x00040047u, 0x0000002cu, 0x00000021u, 0x00000000u, 0x00040047u, 0x0000002cu, 0x00000022u, 0x00000000u,
    0x00040047u, 0x0000004eu, 0x00000006u, 0x00000004u, 0x00030047u, 0x0000004fu, 0x00000002u, 0x00050048u,
    0x0000004fu, 0x00000000u, 0x00000023u, 0x00000000u, 0x00040047u, 0x00000051u, 0x00000021u, 0x00000002u,
    0x00040047u, 0x00000051u, 0x00000022u, 0x00000000u, 0x00030047u, 0x00000053u, 0x00000002u, 0x00050048u,
    0x00000053u, 0x00000000u, 0x00000023u, 0x00000000u, 0x00040047u, 0x00000068u, 0x0000000bu, 0x00000019u,
    0x00020013u, 0x00000002u, 0x00030021u, 0x00000003u, 0x00000002u, 0x00040015u, 0x00000006u, 0x00000020u,
    0x00000000u, 0x00040017u, 0x00000009u, 0x00000006u, 0x00000003u, 0x00040020u, 0x0000000au, 0x00000001u,
    0x00000009u, 0x0004003bu, 0x0000000au, 0x0000000bu, 0x00000001u, 0x0004002bu, 0x00000006u, 0x0000000cu,
    0x00000000u, 0x00040020u, 0x0000000du, 0x00000001u, 0x00000006u, 0x00030016u, 0x00000011u, 0x00000020u,
    0x00040017u, 0x00000012u, 0x00000011u, 0x00000004u, 0x0003001du, 0x00000013u, 0x00000012u, 0x0003001eu,
    0x00000014u, 0x00000013u, 0x00040020u, 0x00000015u, 0x0000000cu, 0x00000014u, 0x0004003bu, 0x00000015u,
    0x00000016u, 0x0000000cu, 0x00040015u, 0x00000018u, 0x00000020u, 0x00000001u, 0x00020014u, 0x0000001bu,
    0x0004002bu, 0x00000018u, 0x00000022u, 0x00000000u, 0x00040020u, 0x00000024u, 0x0000000cu, 0x00000012u,
    0x00021178u, 0x00000027u, 0x00040020u, 0x00000028u, 0x00000006u, 0x00000027u, 0x0004003bu, 0x00000028u,
    0x00000029u, 0x00000006u, 0x000214ddu, 0x0000002au, 0x00040020u, 0x0000002bu, 0x00000000u, 0x0000002au,
    0x0004003bu, 0x0000002bu, 0x0000002cu, 0x00000000u, 0x0004002bu, 0x00000006u, 0x0000002eu, 0x00000002u,
    0x0004002bu, 0x00000006u, 0x0000002fu, 0x000000ffu, 0x0004002bu, 0x00000011u, 0x00000033u, 0x00000000u,
    0x00040017u, 0x00000034u, 0x00000011u, 0x00000003u, 0x0004002bu, 0x00000011u, 0x0000003au, 0x3f800000u,
    0x0004002bu, 0x00000011u, 0x0000003eu, 0x3fa00000u, 0x0004002bu, 0x00000006u, 0x00000047u, 0x00000001u,
    0x0003001du, 0x0000004eu, 0x00000006u, 0x0003001eu, 0x0000004fu, 0x0000004eu, 0x00040020u, 0x00000050u,
    0x0000000cu, 0x0000004fu, 0x0004003bu, 0x00000050u, 0x00000051u, 0x0000000cu, 0x0003001eu, 0x00000053u,
    0x00000006u, 0x00040020u, 0x00000054u, 0x00000009u, 0x00000053u, 0x0004003bu, 0x00000054u, 0x00000055u,
    0x00000009u, 0x00040020u, 0x00000056u, 0x00000009u, 0x00000006u, 0x0004002bu, 0x00000018u, 0x0000005bu,
    0x00000005u, 0x0004002bu, 0x00000006u, 0x0000005fu, 0x0000001fu, 0x00040020u, 0x00000062u, 0x0000000cu,
    0x00000006u, 0x0004002bu, 0x00000006u, 0x00000067u, 0x00000040u, 0x0006002cu, 0x00000009u, 0x00000068u,
    0x00000067u, 0x00000047u, 0x00000047u, 0x00050036u, 0x00000002u, 0x00000004u, 0x00000000u, 0x00000003u,
    0x000200f8u, 0x00000005u, 0x000300f7u, 0x00000069u, 0x00000000u, 0x000300fbu, 0x0000000cu, 0x0000006au,
    0x000200f8u, 0x0000006au, 0x00050041u, 0x0000000du, 0x0000000eu, 0x0000000bu, 0x0000000cu, 0x0004003du,
    0x00000006u, 0x0000000fu, 0x0000000eu, 0x00050044u, 0x00000006u, 0x00000017u, 0x00000016u, 0x00000000u,
    0x000500aeu, 0x0000001bu, 0x0000001cu, 0x0000000fu, 0x00000017u, 0x000300f7u, 0x0000001eu, 0x00000000u,
    0x000400fau, 0x0000001cu, 0x0000001du, 0x0000001eu, 0x000200f8u, 0x0000001du, 0x000200f9u, 0x00000069u,
    0x000200f8u, 0x0000001eu, 0x00060041u, 0x00000024u, 0x00000025u, 0x00000016u, 0x00000022u, 0x0000000fu,
    0x0004003du, 0x00000012u, 0x00000026u, 0x00000025u, 0x0004003du, 0x0000002au, 0x0000002du, 0x0000002cu,
    0x00050051u, 0x00000011u, 0x00000035u, 0x00000026u, 0x00000000u, 0x00050051u, 0x00000011u, 0x00000036u,
    0x00000026u, 0x00000001u, 0x00060050u, 0x00000034u, 0x00000037u, 0x00000035u, 0x00000036u, 0x00000033u,
    0x00050051u, 0x00000011u, 0x0000003bu, 0x00000026u, 0x00000002u, 0x00050051u, 0x00000011u, 0x0000003cu,
    0x00000026u, 0x00000003u, 0x00060050u, 0x00000034u, 0x0000003du, 0x0000003bu, 0x0000003cu, 0x0000003au,
    0x00091179u, 0x00000029u, 0x0000002du, 0x0000002eu, 0x0000002fu, 0x00000037u, 0x00000033u, 0x0000003du,
    0x0000003eu, 0x000200f9u, 0x0000003fu, 0x000200f8u, 0x0000003fu, 0x0004117du, 0x0000001bu, 0x00000044u,
    0x00000029u, 0x000400f6u, 0x00000041u, 0x00000042u, 0x00000000u, 0x000400fau, 0x00000044u, 0x00000040u,
    0x00000041u, 0x000200f8u, 0x00000040u, 0x0005117fu, 0x00000006u, 0x00000046u, 0x00000029u, 0x00000022u,
    0x000500aau, 0x0000001bu, 0x00000048u, 0x00000046u, 0x00000047u, 0x000300f7u, 0x0000004au, 0x00000000u,
    0x000400fau, 0x00000048u, 0x00000049u, 0x0000004au, 0x000200f8u, 0x00000049u, 0x00051787u, 0x00000018u,
    0x0000004cu, 0x00000029u, 0x00000022u, 0x0004007cu, 0x00000006u, 0x0000004du, 0x0000004cu, 0x00050041u,
    0x00000056u, 0x00000057u, 0x00000055u, 0x00000022u, 0x0004003du, 0x00000006u, 0x00000058u, 0x00000057u,
    0x00050084u, 0x00000006u, 0x00000059u, 0x0000000fu, 0x00000058u, 0x000500c2u, 0x00000006u, 0x0000005cu,
    0x0000004du, 0x0000005bu, 0x00050080u, 0x00000006u, 0x0000005du, 0x00000059u, 0x0000005cu, 0x000500c7u,
    0x00000006u, 0x00000060u, 0x0000004du, 0x0000005fu, 0x000500c4u, 0x00000006u, 0x00000061u, 0x00000047u,
    0x00000060u, 0x00060041u, 0x00000062u, 0x00000063u, 0x00000051u, 0x00000022u, 0x0000005du, 0x0004003du,
    0x00000006u, 0x00000064u, 0x00000063u, 0x000500c5u, 0x00000006u, 0x00000065u, 0x00000064u, 0x00000061u,
    0x0003003eu, 0x00000063u, 0x00000065u, 0x000200f9u, 0x0000004au, 0x000200f8u, 0x0000004au, 0x000200f9u,
    0x00000042u, 0x000200f8u, 0x00000042u, 0x000200f9u, 0x0000003fu, 0x000200f8u, 0x00000041u, 0x000200f9u,
    0x00000069u, 0x000200f8u, 0x00000069u, 0x000100fdu, 0x00010038u,
};
// clang-format on

struct Buffer {
    vr::DeviceMemory memory{nullptr};
    vr::Buffer buffer;
    vk::DeviceAddress address;

    Buffer(const vr::Device& dev, const vk::PhysicalDeviceMemoryProperties& props, U size,
           vk::BufferUsageFlags usage, bool host = false)
        : buffer(dev, vk::BufferCreateInfo({}, size, usage | Usage::eShaderDeviceAddress)) {
        using Property = vk::MemoryPropertyFlagBits;
        const auto want = host ? Property::eHostVisible | Property::eHostCoherent
                               : vk::MemoryPropertyFlags(Property::eDeviceLocal);
        auto req = buffer.getMemoryRequirements();
        Word i = 0;
        for (; i < props.memoryTypeCount; ++i)
            if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want)
                break;
        if (i == props.memoryTypeCount) throw std::runtime_error("no compatible Vulkan memory");
        vk::MemoryAllocateFlagsInfo flags(vk::MemoryAllocateFlagBits::eDeviceAddress);
        memory = dev.allocateMemory(vk::MemoryAllocateInfo(req.size, i, &flags));
        buffer.bindMemory(*memory, 0);
        address = dev.getBufferAddress(vk::BufferDeviceAddressInfo(*buffer));
    }

    void put(const void* data, U bytes) const {
        auto dst = memory.mapMemory(0, bytes);
        if (data)
            std::memcpy(dst, data, bytes);
        else
            std::memset(dst, 0, bytes);
        memory.unmapMemory();
    }
};

struct Builder {
    const vr::Device& dev;
    vk::PhysicalDeviceMemoryProperties memory;
    const vr::CommandBuffer& cmd;
    U alignment;

    struct Tree {
        Buffer storage, scratch;
        vr::AccelerationStructureKHR handle;
    };

    Tree build(AS type, const vk::AccelerationStructureGeometryKHR& geometry, Word n) const {
        vk::AccelerationStructureBuildGeometryInfoKHR info;
        info.setType(type).setGeometries(geometry);
        auto sizes = dev.getAccelerationStructureBuildSizesKHR(
            vk::AccelerationStructureBuildTypeKHR::eDevice, info, n);
        Tree tree{{dev, memory, sizes.accelerationStructureSize, Usage::eAccelerationStructureStorageKHR},
                  {dev, memory, sizes.buildScratchSize + alignment, Usage::eStorageBuffer},
                  nullptr};
        tree.handle = dev.createAccelerationStructureKHR(vk::AccelerationStructureCreateInfoKHR(
            {}, *tree.storage.buffer, 0, sizes.accelerationStructureSize, type));
        info.dstAccelerationStructure = *tree.handle;
        info.scratchData.deviceAddress = (tree.scratch.address + alignment - 1) & ~(alignment - 1);
        vk::AccelerationStructureBuildRangeInfoKHR range(n);
        const auto* ptr = &range;
        cmd.buildAccelerationStructuresKHR(info, ptr);
        cmd.pipelineBarrier(Stage::eAccelerationStructureBuildKHR,
                            Stage::eAccelerationStructureBuildKHR | Stage::eComputeShader, {},
                            vk::MemoryBarrier(Access::eAccelerationStructureWriteKHR,
                                              Access::eAccelerationStructureReadKHR),
                            {}, {});
        return tree;
    }
};

struct Ray {
    float x, y, dx, dy;
};

float delta(I a, I b) {
    return b >= a ? float(distance(b, a)) : -float(distance(a, b));
}

// Use a batch scale, not the ULP of a small box near zero. For |endpoint|
// <= S the exact direction is <= 2S. Converting origin and direction
// independently displaces any point for t in [0,1] by <= 3 epsilon S.
// The extra factor covers rounding S, the box conversion and padding
// arithmetic. nextafter rounds the final faces outward even at powers of
// two. The z component is always 1, so points and axis-parallel rays are
// valid and both segment ends lie inside the z slab and before tMax.
// This bounds the input conversion error. Hardware traversal itself is
// checked against the exhaustive oracle, including near cancellation.
std::vector<vk::AabbPositionsKHR> inflate(const detail::Batch& batch, Queries queries) {
    static_assert(std::numeric_limits<float>::is_iec559);
    float scale = 1;
    for (auto q : queries)
        for (I v : {q.x0, q.y0, q.x1, q.y1})
            scale = std::max(scale, std::abs(float(v)));
    std::vector<vk::AabbPositionsKHR> boxes;
    for (auto b : batch.boxes) {
        auto face = [scale](I v, float sign) {
            const float x = float(v);
            const float pad = std::max(scale, std::abs(x)) * (32 * std::numeric_limits<float>::epsilon());
            return std::nextafter(x + sign * pad, sign * std::numeric_limits<float>::infinity());
        };
        boxes.emplace_back(face(b.xmin, -1), face(b.ymin, -1), -1, face(b.xmax, 1), face(b.ymax, 1), 2);
    }
    return boxes;
}

void dispatch(const vr::PhysicalDevice& gpu, const vr::Device& dev, Word family, const detail::Batch& batch,
              Queries queries, Result& out) {
    const auto props = gpu.getProperties2<vk::PhysicalDeviceProperties2,
                                          vk::PhysicalDeviceAccelerationStructurePropertiesKHR>();
    const auto& limits = props.get<vk::PhysicalDeviceProperties2>().properties.limits;
    const auto& as = props.get<vk::PhysicalDeviceAccelerationStructurePropertiesKHR>();
    const U groups = (U(batch.count) + 63) / 64;
    const U input_size = U(batch.count) * sizeof(Ray);
    const U output_size = U(batch.words) * batch.count * sizeof(Word);
    if (batch.boxes.size() > as.maxPrimitiveCount || groups > limits.maxComputeWorkGroupCount[0] ||
        std::max(input_size, output_size) > limits.maxStorageBufferRange)
        throw std::length_error("Vulkan batch exceeds device limits");

    vr::CommandPool pool(dev, vk::CommandPoolCreateInfo({}, family));
    vr::CommandBuffers commands(dev, {*pool, vk::CommandBufferLevel::ePrimary, 1});
    auto& cmd = commands.front();
    cmd.begin(vk::CommandBufferBeginInfo{});
    const Builder builder{dev, gpu.getMemoryProperties(), cmd,
                          as.minAccelerationStructureScratchOffsetAlignment};
    const auto& mem = builder.memory;
    constexpr auto input = Usage::eAccelerationStructureBuildInputReadOnlyKHR;
    const auto boxes = inflate(batch, queries);
    const U bytes = boxes.size() * sizeof(boxes[0]);
    Buffer aabbs(dev, mem, bytes, input, true);
    aabbs.put(boxes.data(), bytes);
    vk::AccelerationStructureGeometryKHR geometry;
    geometry.geometryType = vk::GeometryTypeKHR::eAabbs;
    geometry.geometry.aabbs =
        vk::AccelerationStructureGeometryAabbsDataKHR(aabbs.address, sizeof(boxes[0]));
    auto blas = builder.build(AS::eBottomLevel, geometry, static_cast<Word>(boxes.size()));

    vk::AccelerationStructureInstanceKHR instance{};
    for (int i = 0; i < 3; ++i)
        instance.transform.matrix[i][i] = 1;
    instance.mask = 255;
    instance.accelerationStructureReference =
        dev.getAccelerationStructureAddressKHR(vk::AccelerationStructureDeviceAddressInfoKHR(*blas.handle));
    Buffer instances(dev, mem, sizeof(instance), input, true);
    instances.put(&instance, sizeof(instance));
    geometry.geometryType = vk::GeometryTypeKHR::eInstances;
    geometry.geometry.instances =
        vk::AccelerationStructureGeometryInstancesDataKHR(false, instances.address);
    auto tlas = builder.build(AS::eTopLevel, geometry, 1);

    std::vector<Ray> rays;
    for (auto q : queries)
        rays.push_back({float(q.x0), float(q.y0), delta(q.x0, q.x1), delta(q.y0, q.y1)});
    Buffer source(dev, mem, input_size, Usage::eStorageBuffer, true);
    Buffer target(dev, mem, output_size, Usage::eStorageBuffer, true);
    source.put(rays.data(), input_size);
    target.put(nullptr, output_size);

    constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
    using Binding = vk::DescriptorSetLayoutBinding;
    std::array bindings{Binding(0, Type::eAccelerationStructureKHR, 1, compute),
                        Binding(1, Type::eStorageBuffer, 1, compute),
                        Binding(2, Type::eStorageBuffer, 1, compute)};
    vr::DescriptorSetLayout set_layout(dev, vk::DescriptorSetLayoutCreateInfo({}, bindings));
    std::array sizes{vk::DescriptorPoolSize(Type::eAccelerationStructureKHR, 1),
                     vk::DescriptorPoolSize(Type::eStorageBuffer, 2)};
    vr::DescriptorPool descriptors(
        dev, vk::DescriptorPoolCreateInfo(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 1, sizes));
    vr::DescriptorSets sets(dev, vk::DescriptorSetAllocateInfo(*descriptors, *set_layout));
    auto set = *sets.front();
    vk::WriteDescriptorSetAccelerationStructureKHR scene(*tlas.handle);
    vk::DescriptorBufferInfo src(*source.buffer, 0, input_size), dst(*target.buffer, 0, output_size);
    using Write = vk::WriteDescriptorSet;
    std::array writes{
        Write(set, 0, 0, 1, Type::eAccelerationStructureKHR, nullptr, nullptr, nullptr, &scene),
        Write(set, 1, 0, 1, Type::eStorageBuffer, nullptr, &src),
        Write(set, 2, 0, 1, Type::eStorageBuffer, nullptr, &dst)};
    dev.updateDescriptorSets(writes, {});

    vk::PushConstantRange stride(compute, 0, sizeof(Word));
    vr::PipelineLayout layout(dev, vk::PipelineLayoutCreateInfo({}, *set_layout, stride));
    vr::ShaderModule module(dev, vk::ShaderModuleCreateInfo({}, sizeof(shader), shader));
    vk::PipelineShaderStageCreateInfo stage({}, compute, *module, "main");
    vr::Pipeline pipeline(dev, nullptr, vk::ComputePipelineCreateInfo({}, stage, *layout));
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *layout, 0, set, {});
    cmd.pushConstants<Word>(*layout, compute, 0, batch.words);
    cmd.dispatch(static_cast<Word>(groups), 1, 1);
    cmd.pipelineBarrier(Stage::eComputeShader, Stage::eHost, {},
                        vk::MemoryBarrier(Access::eShaderWrite, Access::eHostRead), {}, {});
    cmd.end();
    auto queue = dev.getQueue(family, 0);
    vk::SubmitInfo submission;
    submission.setCommandBuffers(*cmd);
    queue.submit(submission);
    queue.waitIdle();
    auto bits = static_cast<const Word*>(target.memory.mapMemory(0, output_size));
    batch.confirm(out, queries, bits);
    target.memory.unmapMemory();
}

bool run_vulkan(const detail::Batch& batch, Queries queries, Result& out) {
    vr::Context context;
    vk::ApplicationInfo app("BVH", 0, nullptr, 0, VK_API_VERSION_1_2);
    vr::Instance instance(context, vk::InstanceCreateInfo({}, &app));
    auto devices = instance.enumeratePhysicalDevices();
    auto rank = [](const auto& gpu) {
        auto props = gpu.getProperties();
        return 2 * (props.vendorID == 0x1002) + (props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu);
    };
    std::stable_sort(devices.begin(), devices.end(),
                     [&](const auto& a, const auto& b) { return rank(a) > rank(b); });
    const char* extensions[] = {
        VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME};
    for (const auto& gpu : devices) {
        const auto props = gpu.getProperties();
        out.device = props.deviceName.data();
        const auto available = gpu.enumerateDeviceExtensionProperties();
        auto has = [&](const char* name) {
            return std::any_of(available.begin(), available.end(), [&](const auto& e) {
                return std::strcmp(e.extensionName.data(), name) == 0;
            });
        };
        out.acceleration_structure = has(extensions[0]);
        out.ray_query = has(extensions[1]);
        out.deferred_host_operations = has(extensions[2]);
        out.buffer_device_address = has(extensions[3]);
        // Software ICDs may advertise ray queries but are not GPU evidence.
        if (props.deviceType == vk::PhysicalDeviceType::eCpu || props.apiVersion < VK_API_VERSION_1_2 ||
            !out.acceleration_structure || !out.ray_query || !out.deferred_host_operations ||
            !out.buffer_device_address)
            continue;

        using Addresses = vk::PhysicalDeviceBufferDeviceAddressFeatures;
        using Structures = vk::PhysicalDeviceAccelerationStructureFeaturesKHR;
        using Rays = vk::PhysicalDeviceRayQueryFeaturesKHR;
        auto supported = gpu.getFeatures2<vk::PhysicalDeviceFeatures2, Addresses, Structures, Rays>();
        if (!supported.get<Addresses>().bufferDeviceAddress ||
            !supported.get<Structures>().accelerationStructure || !supported.get<Rays>().rayQuery)
            continue;
        auto families = gpu.getQueueFamilyProperties();
        for (Word i = 0; i < families.size(); ++i) {
            if (!(families[i].queueFlags & vk::QueueFlagBits::eCompute)) continue;
            const float priority = 1;
            vk::DeviceQueueCreateInfo queue({}, i, 1, &priority);
            vk::StructureChain<vk::DeviceCreateInfo, Addresses, Structures, Rays> chain;
            chain.get<Addresses>().bufferDeviceAddress = true;
            chain.get<Structures>().accelerationStructure = true;
            chain.get<Rays>().rayQuery = true;
            auto& create = chain.get<vk::DeviceCreateInfo>();
            create.setQueueCreateInfos(queue).setPEnabledExtensionNames(extensions);
            vr::Device dev(gpu, create);
            dispatch(gpu, dev, i, batch, queries, out);
            return true;
        }
    }
    return false;
}
}  // namespace
#endif

Result vulkan(Primitives copper, Queries queries) {
    detail::Batch batch(copper, queries);
    Result out;
    if (!batch.words || !batch.count) return out;
#ifdef KR_AMD_BVH_VULKAN
    try {
        if (run_vulkan(batch, queries, out)) {
            out.backend = Backend::VulkanRayQuery;
            return out;
        }
        out.fallback_reason = "no suitable Vulkan ray query device";
    } catch (const std::exception& e) {
        out.fallback_reason = e.what();
        out.candidates.clear();
        out.exact.clear();
    }
#else
    out.fallback_reason = "Vulkan disabled at build time";
#endif
    out.backend = Backend::CpuFallback;
    return scan(batch, queries, std::move(out));
}
}  // namespace kr::amd_bvh
