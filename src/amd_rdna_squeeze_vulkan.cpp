// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/amd_rdna_squeeze.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>

#ifdef KR_RDNA_VULKAN
#include <glslang/Include/glslang_c_interface.h>
#include <glslang/Public/resource_limits_c.h>
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <cstring>
#include <memory>
#endif

namespace kr::rdna {
namespace {
constexpr auto max_index = std::numeric_limits<Index>::max();
constexpr std::uint64_t watchdog = 2'000'000'000;
void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}
} // namespace

#ifdef KR_RDNA_HIP
Reduction wave32(std::span<const std::int32_t>, Index);
#endif

Reduction reduce(std::span<const std::int32_t> margins, Index columns, Backend backend) {
    require(columns && margins.size() % columns == 0 && margins.size() <= max_index, "invalid grid");
    Reduction result;
    if (backend == Backend::automatic && !margins.empty()) {
#ifdef KR_RDNA_HIP
        try {
            return wave32(margins, columns);
        } catch (const std::runtime_error& error) {
            result.fallback = error.what();
        }
#else
        result.fallback = "HIP disabled";
#endif
    }
    for (size_t row = 0; row < margins.size(); row += columns) {
        auto best = std::numeric_limits<std::int32_t>::max();
        for (Index x = 0; x < columns; ++x) {
            const auto i = row + x;
            best = std::min(best, margins[i]);
            if (margins[i] < 0) result.edges.push_back(static_cast<Index>(i));
            std::int64_t sum = -4LL * margins[i];
            if (x) sum += margins[i - 1];
            if (x + 1 < columns) sum += margins[i + 1];
            if (row) sum += margins[i - columns];
            if (i + columns < margins.size()) sum += margins[i + columns];
            result.stencil.push_back(sum);
        }
        result.minima.push_back(best);
    }
    return result;
}

bool violates(Disc a, Disc b, Index gap) {
    const auto dx = std::uint64_t(std::abs(std::int64_t(a.x) - b.x));
    const auto dy = std::uint64_t(std::abs(std::int64_t(a.y) - b.y));
    const auto distance = std::uint64_t(a.radius) + b.radius + gap;
#if defined(__SIZEOF_INT128__)
    __extension__ using Wide = unsigned __int128;
    return Wide(dx) * dx + Wide(dy) * dy <= Wide(distance) * distance;
#else
    // dx and dy fit in 32 bits. The sum needs one carry, and any
    // distance >= 2^33 already exceeds the largest possible diagonal.
    if (distance >> 33) return true;
    const auto low = dx * dx + dy * dy;
    const bool carry = low < dx * dx;
    const auto tail = distance & max_index;
    if (distance >> 32 && (tail >= (1ULL << 31) || tail * tail > UINT64_MAX - (tail << 33))) return true;
    return std::pair{carry, low} <= std::pair{bool(distance >> 32), distance * distance};
#endif
}

std::vector<Pair> exhaustive(std::span<const Disc> board, Index gap) {
    require(board.size() <= max_index, "too many discs");
    std::vector<Pair> pairs;
    for (Index i = 0; i < board.size(); ++i)
        for (Index j = i + 1; j < board.size(); ++j)
            if (violates(board[i], board[j], gap)) pairs.emplace_back(i, j);
    return pairs;
}

std::vector<Chunk> plan(Index count, std::uint64_t cost, std::uint64_t budget) {
    require(cost && cost <= budget && budget < watchdog, "unsafe chunk budget");
    std::vector<Chunk> chunks;
    for (Index i = 0; i < count;) {
        const auto n = static_cast<Index>(std::min<std::uint64_t>(count - i, budget / cost));
        chunks.push_back({i, n, n * cost});
        i += n;
    }
    return chunks;
}

#ifdef KR_RDNA_VULKAN
namespace {
namespace vr = vk::raii;
using Usage = vk::BufferUsageFlagBits;
using Memory = vk::MemoryPropertyFlagBits;
using Stage = vk::PipelineStageFlagBits;
using Access = vk::AccessFlagBits;
using Type = vk::DescriptorType;
constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
constexpr auto local = Memory::eDeviceLocal | Memory::eHostVisible | Memory::eHostCoherent;
enum class Work { rays, matrix, deltas };

std::vector<Index> compile(const char* source) {
    struct Compiler {
        Compiler() { require(glslang_initialize_process(), "cannot initialize glslang"); }
        ~Compiler() { glslang_finalize_process(); }
    };
    static const Compiler compiler;
    glslang_input_t input{};
    input.language = GLSLANG_SOURCE_GLSL;
    input.stage = GLSLANG_STAGE_COMPUTE;
    input.client = GLSLANG_CLIENT_VULKAN;
    input.client_version = GLSLANG_TARGET_VULKAN_1_2;
    input.target_language = GLSLANG_TARGET_SPV;
    input.target_language_version = GLSLANG_TARGET_SPV_1_5;
    input.code = source;
    input.default_version = 460;
    input.resource = glslang_default_resource();
    std::unique_ptr<glslang_shader_t, decltype(&glslang_shader_delete)> shader(glslang_shader_create(&input),
                                                                               glslang_shader_delete);
    if (!glslang_shader_preprocess(shader.get(), &input) || !glslang_shader_parse(shader.get(), &input))
        throw std::runtime_error(glslang_shader_get_info_log(shader.get()));
    std::unique_ptr<glslang_program_t, decltype(&glslang_program_delete)> program(glslang_program_create(),
                                                                                  glslang_program_delete);
    glslang_program_add_shader(program.get(), shader.get());
    if (!glslang_program_link(program.get(), GLSLANG_MSG_SPV_RULES_BIT | GLSLANG_MSG_VULKAN_RULES_BIT))
        throw std::runtime_error(glslang_program_get_info_log(program.get()));
    glslang_program_SPIRV_generate(program.get(), input.stage);
    std::vector<Index> words(glslang_program_SPIRV_get_size(program.get()));
    require(!words.empty(), "empty SPIR-V");
    glslang_program_SPIRV_get(program.get(), words.data());
    return words;
}

std::string component(vk::ComponentTypeKHR type) {
    switch (type) {
    case vk::ComponentTypeKHR::eFloat16:
        return "FP16";
    case vk::ComponentTypeKHR::eFloat32:
        return "FP32";
    case vk::ComponentTypeKHR::eSint8:
        return "INT8";
    case vk::ComponentTypeKHR::eUint8:
        return "UINT8";
    case vk::ComponentTypeKHR::eSint32:
        return "INT32";
    case vk::ComponentTypeKHR::eUint32:
        return "UINT32";
    default:
        return static_cast<Index>(type) == 1000141000 ? "BF16" : vk::to_string(type);
    }
}

struct Gpu {
    vr::Context context;
    vk::ApplicationInfo app{"rdna", 1, nullptr, 0, VK_API_VERSION_1_3};
    vr::Instance instance{context, vk::InstanceCreateInfo({}, &app)};
    vr::PhysicalDevice physical{nullptr};
    vr::Device device{nullptr};
    Index family = max_index, transfer = max_index;
    bool dedicated = false;
    vr::Queue queue{nullptr};
    vr::CommandPool pool{nullptr};
    vk::PhysicalDeviceProperties props;
    vk::PhysicalDeviceMemoryProperties memory;

    Gpu(Work work, Execution& out, std::vector<MatrixMode>* modes = nullptr) {
        for (auto& candidate : instance.enumeratePhysicalDevices()) {
            const auto p = candidate.getProperties();
            if (p.vendorID == 0x1002 && p.deviceType == vk::PhysicalDeviceType::eDiscreteGpu &&
                p.apiVersion >= VK_API_VERSION_1_3) {
                physical = std::move(candidate);
                props = p;
                break;
            }
        }
        require(bool(*physical), "no discrete AMD Vulkan 1.3 device");
        out.device = props.deviceName.data();
        memory = physical.getMemoryProperties();
        const auto families = physical.getQueueFamilyProperties();
        using Q = vk::QueueFlagBits;
        for (Index i = 0; i < families.size(); ++i) {
            const auto flags = families[i].queueFlags;
            if ((flags & Q::eCompute) && !(flags & Q::eGraphics)) family = i;
            if ((flags & Q::eTransfer) && !(flags & (Q::eCompute | Q::eGraphics))) {
                transfer = i;
                dedicated = true;
            } else if (!dedicated && (flags & Q::eGraphics))
                transfer = i;
        }
        require(family != max_index, "no asynchronous compute queue");
        const float priority = 1;
        std::vector<vk::DeviceQueueCreateInfo> queues{{{}, family, 1, &priority}};
        const auto available = physical.enumerateDeviceExtensionProperties();
        std::vector<const char*> extensions;
        auto enable = [&](const char* name) {
            require(std::any_of(
                        available.begin(), available.end(),
                        [&](const auto& ext) { return std::strcmp(ext.extensionName.data(), name) == 0; }),
                    name);
            extensions.push_back(name);
        };
        vk::PhysicalDeviceVulkan12Features core;
        vk::PhysicalDeviceVulkan11Features storage;
        vk::PhysicalDeviceVulkan13Features subgroup;
        vk::PhysicalDeviceAccelerationStructureFeaturesKHR accel;
        vk::PhysicalDeviceRayQueryFeaturesKHR ray;
        vk::PhysicalDeviceCooperativeMatrixFeaturesKHR matrix;
        if (work == Work::rays) {
            enable(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
            enable(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            enable(VK_KHR_RAY_QUERY_EXTENSION_NAME);
            core.setBufferDeviceAddress(true).setPNext(&accel);
            accel.setAccelerationStructure(true).setPNext(&ray);
            ray.setRayQuery(true);
        } else if (work == Work::matrix) {
            enable(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
            const auto features = physical.getFeatures2<vk::PhysicalDeviceFeatures2,
                                                        vk::PhysicalDeviceCooperativeMatrixFeaturesKHR>();
            require(features.get<vk::PhysicalDeviceCooperativeMatrixFeaturesKHR>().cooperativeMatrix,
                    "cooperative matrix feature unavailable");
            bool supported = false;
            for (const auto& p : physical.getCooperativeMatrixPropertiesKHR()) {
                modes->push_back({p.MSize, p.NSize, p.KSize, component(p.AType), component(p.BType),
                                  component(p.CType), component(p.ResultType), bool(p.saturatingAccumulation),
                                  static_cast<Index>(p.scope)});
                const auto& mode = modes->back();
                supported |= mode.m == 16 && mode.n == 16 && mode.k == 16 && !mode.saturating &&
                             mode.a == "FP16" && mode.b == "FP16" && mode.c == "FP32" &&
                             mode.result == "FP32" && p.scope == vk::ScopeKHR::eSubgroup;
            }
            require(supported, "no matching cooperative tile");
            using Wave = vk::PhysicalDeviceVulkan13Properties;
            using Matrix = vk::PhysicalDeviceCooperativeMatrixPropertiesKHR;
            const auto limits = physical.getProperties2<vk::PhysicalDeviceProperties2, Wave, Matrix>();
            const auto& wave = limits.get<Wave>();
            require(wave.minSubgroupSize <= 32 && wave.maxSubgroupSize >= 32 &&
                        (wave.requiredSubgroupSizeStages & compute) &&
                        (limits.get<Matrix>().cooperativeMatrixSupportedStages & compute),
                    "no Wave32 compute matrix support");
            core.setShaderFloat16(true).setVulkanMemoryModel(true).setPNext(&storage);
            storage.setStorageBuffer16BitAccess(true).setPNext(&matrix);
            matrix.setCooperativeMatrix(true).setPNext(&subgroup);
            subgroup.setSubgroupSizeControl(true).setComputeFullSubgroups(true);
        } else {
            require(transfer != max_index && families[family].timestampValidBits == 64 &&
                        families[transfer].timestampValidBits == 64,
                    "no timestamped transfer queue");
            queues.emplace_back(vk::DeviceQueueCreateFlags{}, transfer, 1, &priority);
            core.setTimelineSemaphore(true).setHostQueryReset(true);
        }
        vk::DeviceCreateInfo info;
        info.setQueueCreateInfos(queues).setPEnabledExtensionNames(extensions).setPNext(&core);
        device = vr::Device(physical, info);
        queue = device.getQueue(family, 0);
        pool = device.createCommandPool({vk::CommandPoolCreateFlagBits::eResetCommandBuffer, family});
    }
};

struct Buffer {
    vr::DeviceMemory memory{nullptr};
    vr::Buffer buffer{nullptr};
    void* mapped = nullptr;
    vk::DeviceAddress address = 0;
    vk::DeviceSize heap = 0;
    Buffer(Gpu& gpu, vk::DeviceSize bytes, vk::BufferUsageFlags usage, vk::MemoryPropertyFlags flags = local,
           bool shared = false) {
        vk::BufferCreateInfo info({}, bytes, usage);
        const std::array families{gpu.family, gpu.transfer};
        if (shared) info.setSharingMode(vk::SharingMode::eConcurrent).setQueueFamilyIndices(families);
        if (usage & Usage::eStorageBuffer)
            require(bytes <= gpu.props.limits.maxStorageBufferRange, "storage buffer too large");
        buffer = gpu.device.createBuffer(info);
        const auto req = buffer.getMemoryRequirements();
        Index i = 0;
        for (; i < gpu.memory.memoryTypeCount; ++i)
            if ((req.memoryTypeBits & (1u << i)) &&
                (gpu.memory.memoryTypes[i].propertyFlags & flags) == flags)
                break;
        require(i < gpu.memory.memoryTypeCount, "no compatible memory type");
        heap = gpu.memory.memoryHeaps[gpu.memory.memoryTypes[i].heapIndex].size;
        vk::MemoryAllocateInfo alloc(req.size, i);
        vk::MemoryAllocateFlagsInfo addr(vk::MemoryAllocateFlagBits::eDeviceAddress);
        if (usage & Usage::eShaderDeviceAddress) alloc.setPNext(&addr);
        memory = gpu.device.allocateMemory(alloc);
        buffer.bindMemory(*memory, 0);
        if (usage & Usage::eShaderDeviceAddress)
            address = gpu.device.getBufferAddress(vk::BufferDeviceAddressInfo(*buffer));
        if (flags & Memory::eHostVisible) mapped = memory.mapMemory(0, VK_WHOLE_SIZE);
    }
    ~Buffer() {
        if (mapped) memory.unmapMemory();
    }
};

struct Kernel {
    vr::DescriptorSetLayout layout{nullptr};
    vr::PipelineLayout interface{nullptr};
    vr::DescriptorPool pool{nullptr};
    vr::DescriptorSet set{nullptr};
    vr::Pipeline pipeline{nullptr};
    Kernel(Gpu& gpu, const char* source, std::initializer_list<Buffer*> buffers,
           vk::AccelerationStructureKHR top = {}, bool wmma = false) {
        auto& d = gpu.device;
        const Index count = buffers.size();
        std::vector<vk::DescriptorSetLayoutBinding> bindings;
        for (Index i = 0; i < count; ++i)
            bindings.emplace_back(i, Type::eStorageBuffer, 1, compute);
        std::vector<vk::DescriptorPoolSize> sizes{{Type::eStorageBuffer, count}};
        if (top) {
            sizes.emplace_back(Type::eAccelerationStructureKHR, 1);
            bindings.emplace_back(count, Type::eAccelerationStructureKHR, 1, compute);
        }
        layout = d.createDescriptorSetLayout({{}, bindings});
        const vk::PushConstantRange range(compute, 0, 12);
        interface = d.createPipelineLayout({{}, *layout, range});
        pool = d.createDescriptorPool({vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 1, sizes});
        set = std::move(d.allocateDescriptorSets({*pool, *layout}).front());
        Index binding = 0;
        for (const auto* buffer : buffers) {
            const vk::DescriptorBufferInfo info(*buffer->buffer, 0, VK_WHOLE_SIZE);
            vk::WriteDescriptorSet write(*set, binding++, 0, Type::eStorageBuffer, {}, info);
            d.updateDescriptorSets(write, {});
        }
        if (top) {
            vk::WriteDescriptorSetAccelerationStructureKHR as(top);
            vk::WriteDescriptorSet write(*set, count, 0, 1, Type::eAccelerationStructureKHR);
            write.setPNext(&as);
            d.updateDescriptorSets(write, {});
        }
        const auto code = compile(source);
        const auto module = d.createShaderModule({{}, code});
        vk::PipelineShaderStageCreateInfo stage({}, compute, *module, "main");
        vk::PipelineShaderStageRequiredSubgroupSizeCreateInfo wave(32);
        if (wmma)
            stage.setPNext(&wave).setFlags(vk::PipelineShaderStageCreateFlagBits::eRequireFullSubgroups);
        pipeline = d.createComputePipeline(nullptr, {{}, stage, *interface});
    }
    void run(const vr::CommandBuffer& cmd, std::array<Index, 3> args, Index x, Index y = 1) const {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *interface, 0, *set, {});
        cmd.pushConstants<Index>(*interface, compute, 0, args);
        cmd.dispatch(x, y, 1);
    }
};

constexpr char rays[] = R"glsl(#version 460
#extension GL_EXT_ray_query : require
layout(local_size_x=64) in;
layout(binding=0,std430) readonly buffer Origins { vec2 centers[]; };
layout(binding=1,std430) buffer Output { uint masks[]; };
layout(binding=2) uniform accelerationStructureEXT scene;
layout(push_constant) uniform Params { uint count, stride; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= count) return;
    rayQueryEXT q;
    rayQueryInitializeEXT(q, scene, gl_RayFlagsNoneEXT, 255,
                          vec3(centers[i], -2), 0, vec3(0,0,1), 4);
    // Never commit an intersection. We need every candidate, including ties.
    while (rayQueryProceedEXT(q)) {
        if (rayQueryGetIntersectionTypeEXT(q,false) == gl_RayQueryCandidateIntersectionAABBEXT) {
            uint j = rayQueryGetIntersectionPrimitiveIndexEXT(q,false);
            if (i < j) masks[i*stride + j/32] |= 1u << (j%32);
        }
    }
}
)glsl";

constexpr char projection[] = R"glsl(#version 460
#extension GL_KHR_cooperative_matrix : require
#extension GL_KHR_memory_scope_semantics : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_16bit_storage : require
#pragma use_vulkan_memory_model
layout(local_size_x=32) in;
layout(binding=0,std430) readonly buffer Left { float16_t a[]; };
layout(binding=1,std430) readonly buffer Right { float16_t b[]; };
layout(binding=2,std430) writeonly buffer Out { float c[]; };
layout(push_constant) uniform Params { uint n, k; };
void main() {
    uint row = 16*gl_WorkGroupID.y, col = 16*gl_WorkGroupID.x;
    coopmat<float,gl_ScopeSubgroup,16,16,gl_MatrixUseAccumulator> acc =
        coopmat<float,gl_ScopeSubgroup,16,16,gl_MatrixUseAccumulator>(0.0);
    for (uint t=0; t<k; t+=16) {
        coopmat<float16_t,gl_ScopeSubgroup,16,16,gl_MatrixUseA> x;
        coopmat<float16_t,gl_ScopeSubgroup,16,16,gl_MatrixUseB> y;
        coopMatLoad(x,a,row*k+t,k,gl_CooperativeMatrixLayoutRowMajor);
        coopMatLoad(y,b,t*n+col,n,gl_CooperativeMatrixLayoutRowMajor);
        acc = coopMatMulAdd(x,y,acc);
    }
    coopMatStore(acc,c,row*n+col,n,gl_CooperativeMatrixLayoutRowMajor);
}
)glsl";

constexpr char add[] = R"glsl(#version 460
layout(local_size_x=64) in;
layout(binding=0,std430) readonly buffer Base { uint base[]; };
layout(binding=1,std430) readonly buffer Ring { uint delta[]; };
layout(binding=2,std430) writeonly buffer Output { uint result[]; };
layout(push_constant) uniform Params { uint first, slot, count; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i < count) result[slot+i] = base[first+i] + delta[slot+i];
}
)glsl";

void finish(Gpu& gpu, const vr::CommandBuffer& cmd) {
    cmd.pipelineBarrier(Stage::eComputeShader, Stage::eHost, {},
                        vk::MemoryBarrier(Access::eShaderWrite, Access::eHostRead), {}, {});
    cmd.end();
    gpu.queue.submit(vk::SubmitInfo({}, {}, *cmd));
    gpu.queue.waitIdle();
}

// Vulkan leaves the physical BVH layout (including node fanout) to the driver.
// Both the instance and geometry stay at the same addresses on update.
struct Tree {
    vk::AccelerationStructureGeometryKHR geometry;
    vk::AccelerationStructureBuildGeometryInfoKHR info;
    vk::AccelerationStructureBuildRangeInfoKHR range;
    std::unique_ptr<Buffer> storage, scratch;
    vr::AccelerationStructureKHR handle{nullptr};

    Tree(Gpu& gpu, const Buffer& input, Index count, bool top) : range(count) {
        using Kind = vk::AccelerationStructureTypeKHR;
        if (top) {
            geometry.setGeometryType(vk::GeometryTypeKHR::eInstances);
            geometry.geometry.setInstances(
                vk::AccelerationStructureGeometryInstancesDataKHR(false, input.address));
        } else {
            geometry.setGeometryType(vk::GeometryTypeKHR::eAabbs);
            geometry.geometry.setAabbs(
                vk::AccelerationStructureGeometryAabbsDataKHR(input.address, sizeof(vk::AabbPositionsKHR)));
        }
        info.setType(top ? Kind::eTopLevel : Kind::eBottomLevel)
            .setFlags(vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate)
            .setGeometries(geometry);
        const auto sizes = gpu.device.getAccelerationStructureBuildSizesKHR(
            vk::AccelerationStructureBuildTypeKHR::eDevice, info, count);
        storage = std::make_unique<Buffer>(
            gpu, sizes.accelerationStructureSize,
            Usage::eAccelerationStructureStorageKHR | Usage::eShaderDeviceAddress, Memory::eDeviceLocal);
        handle = gpu.device.createAccelerationStructureKHR(
            {{}, *storage->buffer, 0, sizes.accelerationStructureSize, info.type});
        using Properties = vk::PhysicalDeviceAccelerationStructurePropertiesKHR;
        const auto props = gpu.physical.getProperties2<vk::PhysicalDeviceProperties2, Properties>();
        const auto align = props.get<Properties>().minAccelerationStructureScratchOffsetAlignment;
        scratch = std::make_unique<Buffer>(
            gpu, std::max(sizes.buildScratchSize, sizes.updateScratchSize) + align,
            Usage::eStorageBuffer | Usage::eShaderDeviceAddress, Memory::eDeviceLocal);
        info.setDstAccelerationStructure(*handle);
        info.scratchData.deviceAddress = (scratch->address + align - 1) & ~vk::DeviceAddress(align - 1);
    }

    void build(const vr::CommandBuffer& cmd, bool update) {
        using Mode = vk::BuildAccelerationStructureModeKHR;
        info.setMode(update ? Mode::eUpdate : Mode::eBuild);
        info.setSrcAccelerationStructure(update ? *handle : vk::AccelerationStructureKHR{});
        const auto* ranges = &range;
        cmd.buildAccelerationStructuresKHR(info, ranges);
        const auto build = Stage::eAccelerationStructureBuildKHR;
        cmd.pipelineBarrier(
            build, build | Stage::eComputeShader, {},
            vk::MemoryBarrier(Access::eAccelerationStructureWriteKHR, Access::eAccelerationStructureReadKHR),
            {}, {});
    }
};

void trace(Sweep& out, std::span<const Board> boards, Index gap, bool refit) {
    Gpu gpu(Work::rays, out);
    const Index n = boards.front().size();
    const Index words = (n + 31) / 32;
    const size_t bytes = sizeof(Index) * n * words;
    constexpr auto input = Usage::eAccelerationStructureBuildInputReadOnlyKHR | Usage::eShaderDeviceAddress;
    Buffer boxes(gpu, sizeof(vk::AabbPositionsKHR) * n, input);
    Buffer instance(gpu, sizeof(vk::AccelerationStructureInstanceKHR), input);
    Buffer origins(gpu, 2 * sizeof(float) * n, Usage::eStorageBuffer);
    Buffer masks(gpu, bytes, Usage::eStorageBuffer,
                 Memory::eHostVisible | Memory::eHostCoherent | Memory::eHostCached);
    Tree bottom(gpu, boxes, n, false);
    vk::AccelerationStructureInstanceKHR desc;
    desc.transform.matrix[0][0] = desc.transform.matrix[1][1] = desc.transform.matrix[2][2] = 1;
    desc.mask = 255;
    desc.accelerationStructureReference = gpu.device.getAccelerationStructureAddressKHR({*bottom.handle});
    std::memcpy(instance.mapped, &desc, sizeof(desc));
    Tree top(gpu, instance, 1, true);
    Kernel kernel(gpu, rays, {&origins, &masks}, *top.handle);
    auto commands = gpu.device.allocateCommandBuffers({*gpu.pool, vk::CommandBufferLevel::ePrimary, 1});
    const auto& cmd = commands.front();
    for (const Board& board : boards) {
        const auto largest = std::ranges::max_element(board, {}, &Disc::radius)->radius;
        // The instance and ancestor bounds can span a much larger exponent
        // than an individual pad. Allow eight FP32 ulps at scene scale.
        std::int64_t scale = 1;
        for (const auto& d : board)
            scale = std::max({scale, std::abs(std::int64_t(d.x)), std::abs(std::int64_t(d.y))});
        scale += 2LL * largest + gap;
        const auto guard = 1 + (scale >> 20);
        for (Index i = 0; i < n; ++i) {
            const auto [x, y, r] = board[i];
            // A center ray can stand for any query disc. Include its maximum
            // radius and round each exact bound outward past the FP32 center.
            const auto pad = std::int64_t(r) + largest + gap + guard;
            const auto lo = [pad](auto v) { return std::nextafter(float(v - pad), -INFINITY); };
            const auto hi = [pad](auto v) { return std::nextafter(float(v + pad), INFINITY); };
            static_cast<vk::AabbPositionsKHR*>(boxes.mapped)[i] =
                vk::AabbPositionsKHR(lo(x), lo(y), -1, hi(x), hi(y), 1);
            static_cast<float*>(origins.mapped)[2 * i] = float(x);
            static_cast<float*>(origins.mapped)[2 * i + 1] = float(y);
        }
        std::memset(masks.mapped, 0, bytes);
        const bool update = refit && !out.rounds.empty();
        cmd.begin({});
        bottom.build(cmd, update);
        top.build(cmd, update);
        kernel.run(cmd, {n, words, 0}, (n + 63) / 64);
        finish(gpu, cmd);
        Round round;
        round.updated = update;
        for (Index i = 0; i < n; ++i) {
            for (Index w = i / 32; w < words; ++w) {
                auto bits = static_cast<Index*>(masks.mapped)[i * words + w];
                while (bits) {
                    const Index j = 32 * w + std::countr_zero(bits);
                    require(j > i && j < n, "invalid ray candidate");
                    ++round.candidates;
                    if (violates(board[i], board[j], gap)) round.pairs.emplace_back(i, j);
                    bits &= bits - 1;
                }
            }
        }
        out.rounds.push_back(std::move(round));
    }
}

void multiply(Projection& out, std::span<const float> a, std::span<const float> b, Index m, Index n,
              Index k) {
    Gpu gpu(Work::matrix, out, &out.modes);
    require((m | n | k) % 16 == 0 && n / 16 <= gpu.props.limits.maxComputeWorkGroupCount[0] &&
                m / 16 <= gpu.props.limits.maxComputeWorkGroupCount[1],
            "unsupported tile dimensions");
    Buffer left(gpu, a.size() * 2, Usage::eStorageBuffer);
    Buffer right(gpu, b.size() * 2, Usage::eStorageBuffer);
    Buffer result(gpu, sizeof(float) * m * n, Usage::eStorageBuffer);
    auto convert = [](float v) {
        require(std::abs(v) <= 65504, "outside FP16 range");
        return static_cast<_Float16>(v);
    };
    std::ranges::transform(a, static_cast<_Float16*>(left.mapped), convert);
    std::ranges::transform(b, static_cast<_Float16*>(right.mapped), convert);
    Kernel kernel(gpu, projection, {&left, &right, &result}, {}, true);
    auto commands = gpu.device.allocateCommandBuffers({*gpu.pool, vk::CommandBufferLevel::ePrimary, 1});
    const auto& cmd = commands.front();
    cmd.begin({});
    kernel.run(cmd, {n, k, 0}, n / 16, m / 16);
    finish(gpu, cmd);
    const auto* ptr = static_cast<float*>(result.mapped);
    out.values.assign(ptr, ptr + size_t(m) * n);
}

void dispatch(Stream& out, std::span<const Index> base, std::span<const Index> deltas,
              std::span<const Chunk> chunks) {
    Gpu gpu(Work::deltas, out);
    auto& d = gpu.device;
    const auto copy = d.getQueue(gpu.transfer, 0);
    out.dedicated_transfer = gpu.dedicated;
    const Index width = chunks.front().count;
    require(width <= 64ULL * gpu.props.limits.maxComputeWorkGroupCount[0] && chunks.size() <= max_index / 4,
            "stream exceeds device limits");
    Buffer input(gpu, base.size_bytes(), Usage::eStorageBuffer);
    Buffer ring(gpu, 2 * sizeof(Index) * width, Usage::eStorageBuffer);
    Buffer results(gpu, 2 * sizeof(Index) * width, Usage::eStorageBuffer | Usage::eTransferSrc,
                   Memory::eDeviceLocal, true);
    Buffer readback(gpu, base.size_bytes(), Usage::eTransferDst,
                    Memory::eHostVisible | Memory::eHostCoherent);
    out.visible_local_bytes = ring.heap;
    std::memcpy(input.mapped, base.data(), base.size_bytes());
    Kernel kernel(gpu, add, {&input, &ring, &results});
    const auto copy_pool =
        d.createCommandPool({vk::CommandPoolCreateFlagBits::eResetCommandBuffer, gpu.transfer});
    auto producers = d.allocateCommandBuffers({*gpu.pool, vk::CommandBufferLevel::ePrimary, 2});
    auto consumers = d.allocateCommandBuffers({*copy_pool, vk::CommandBufferLevel::ePrimary, 2});
    const vk::SemaphoreTypeCreateInfo timeline(vk::SemaphoreType::eTimeline, 0);
    const auto ready = d.createSemaphore({{}, &timeline});
    const auto done = d.createSemaphore({{}, &timeline});
    const Index count = chunks.size() * 4;
    auto clock = d.createQueryPool({{}, vk::QueryType::eTimestamp, count});
    clock.reset(0, count);
    auto wait = [&](std::uint64_t value) {
        require(d.waitSemaphores({{}, *done, value}, UINT64_MAX) == vk::Result::eSuccess,
                "timeline wait failed");
    };
    auto submit_readback = [&](Index i) {
        const std::uint64_t value = i + 1;
        const vk::TimelineSemaphoreSubmitInfo relay(value, value);
        const vk::PipelineStageFlags stage = Stage::eTopOfPipe;
        copy.submit(vk::SubmitInfo(*ready, stage, *consumers[i % 2], *done, &relay));
    };
    try {
        for (Index i = 0; i < chunks.size(); ++i) {
            const auto chunk = chunks[i];
            const Index slot = i % 2;
            const Index offset = slot * width;
            // Readback i-2 must finish before its buffers and commands are reused.
            if (i >= 2) wait(i - 1);
            std::copy_n(deltas.data() + chunk.first, chunk.count, static_cast<Index*>(ring.mapped) + offset);
            const auto& produce = producers[slot];
            const auto& consume = consumers[slot];
            produce.begin({});
            produce.writeTimestamp(Stage::eTopOfPipe, *clock, 4 * i);
            kernel.run(produce, {chunk.first, offset, chunk.count}, (chunk.count + 63) / 64);
            produce.writeTimestamp(Stage::eBottomOfPipe, *clock, 4 * i + 1);
            produce.end();
            consume.begin({});
            consume.writeTimestamp(Stage::eTopOfPipe, *clock, 4 * i + 2);
            consume.copyBuffer(*results.buffer, *readback.buffer,
                               vk::BufferCopy(sizeof(Index) * offset, sizeof(Index) * chunk.first,
                                              sizeof(Index) * chunk.count));
            consume.writeTimestamp(Stage::eBottomOfPipe, *clock, 4 * i + 3);
            consume.end();

            const std::uint64_t value = i + 1;
            const vk::TimelineSemaphoreSubmitInfo signal({}, value);
            // Queue the previous transfer beside the next dispatch, with
            // no potentially slow host write to the mapped ring in between.
            if (i) submit_readback(i - 1);
            gpu.queue.submit(vk::SubmitInfo({}, {}, *produce, *ready, &signal));
        }
        submit_readback(chunks.size() - 1);
        wait(chunks.size());
    } catch (...) {
        d.waitIdle();
        throw;
    }
    out.completed = done.getCounterValue();
    const auto times =
        clock.getResults<std::uint64_t>(0, count, sizeof(std::uint64_t) * count, sizeof(std::uint64_t),
                                        vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait);
    const auto& t = times.value;
    for (Index i = 0; i < count; i += 2) {
        const auto duration = double(t[i + 1] - t[i]) * gpu.props.limits.timestampPeriod;
        out.max_submit_ns = std::max(out.max_submit_ns, duration);
        if (i >= 4 && i % 4 == 0)
            out.timestamp_overlap |= std::max(t[i - 2], t[i]) < std::min(t[i - 1], t[i + 1]);
    }
    require(out.completed == chunks.size(), "incomplete delta stream");
    const auto* data = static_cast<Index*>(readback.mapped);
    out.values.assign(data, data + base.size());
}
} // namespace
#endif

Sweep query(std::span<const Board> boards, Index gap, bool refit, Backend backend) {
    Sweep out;
    if (boards.empty()) return out;
    const auto size = boards.front().size();
    for (const auto& board : boards)
        require(board.size() == size, "primitive count changed");
    if (backend == Backend::automatic && size) {
#ifdef KR_RDNA_VULKAN
        try {
            require(size <= 65536, "candidate mask too large");
            trace(out, boards, gap, refit);
            out.live = true;
            return out;
        } catch (const std::exception& error) {
            out.rounds.clear();
            out.fallback = error.what();
        }
#else
        (void)refit;
        out.fallback = "Vulkan disabled";
#endif
    }
    for (const auto& board : boards) {
        auto pairs = exhaustive(board, gap);
        const auto count = pairs.size();
        out.rounds.push_back({std::move(pairs), count, false});
    }
    return out;
}

Projection project(std::span<const float> a, std::span<const float> b, Index m, Index n, Index k,
                   Backend backend) {
    require(m && n && k && std::uint64_t(m) * k == a.size() && std::uint64_t(k) * n == b.size() &&
                std::uint64_t(m) * n <= max_index,
            "invalid projection dimensions");
    Projection out;
    if (backend == Backend::automatic) {
#ifdef KR_RDNA_VULKAN
        try {
            multiply(out, a, b, m, n, k);
            out.live = true;
            return out;
        } catch (const std::exception& error) {
            out.fallback = error.what();
        }
#else
        out.fallback = "Vulkan disabled";
#endif
    }
    out.values.resize(size_t(m) * n);
    for (size_t tile = 0; tile < k; tile += 16)
        for (size_t i = 0; i < m; ++i)
            for (size_t t = tile; t < std::min<size_t>(tile + 16, k); ++t)
                for (size_t j = 0; j < n; ++j)
                    out.values[i * n + j] += double(a[i * k + t]) * b[t * n + j];
    return out;
}

Stream stream(std::span<const Index> base, std::span<const Index> deltas, std::uint64_t cost,
              std::uint64_t budget, Backend backend) {
    require(base.size() == deltas.size() && base.size() <= max_index, "invalid delta dimensions");
    const auto chunks = plan(static_cast<Index>(base.size()), cost, budget);
    Stream out;
    if (backend == Backend::automatic && !chunks.empty()) {
#ifdef KR_RDNA_VULKAN
        try {
            dispatch(out, base, deltas, chunks);
            out.live = true;
            return out;
        } catch (const std::exception& error) {
            out.fallback = error.what();
        }
#else
        out.fallback = "Vulkan disabled";
#endif
    }
    out.values.resize(base.size());
    for (size_t i = 0; i < base.size(); ++i)
        out.values[i] = base[i] + deltas[i];
    return out;
}
} // namespace kr::rdna
