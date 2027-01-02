// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api.hpp"

#include <vulkan/vulkan_raii.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace {
namespace v = vk;
namespace r = vk::raii;
using Usage = v::BufferUsageFlagBits;
using Memory = v::MemoryPropertyFlagBits;
using Stage = v::PipelineStageFlagBits;
using Access = v::AccessFlagBits;
using Clock = std::chrono::steady_clock;

static_assert(sizeof(Ray) == 32 && sizeof(Box) == 32 && sizeof(Node) == 48);
constexpr std::array rt_extensions = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};

bool supports_rt(const r::PhysicalDevice& physical) {
    const auto extensions = physical.enumerateDeviceExtensionProperties();
    for (auto name : rt_extensions) {
        if (std::none_of(extensions.begin(), extensions.end(), [&](const auto& ext) {
                return std::strcmp(ext.extensionName.data(), name) == 0;
            })) return false;
    }
    const auto f = physical.getFeatures2<v::PhysicalDeviceFeatures2,
        v::PhysicalDeviceBufferDeviceAddressFeatures,
        v::PhysicalDeviceAccelerationStructureFeaturesKHR, v::PhysicalDeviceRayQueryFeaturesKHR>();
    return f.get<v::PhysicalDeviceBufferDeviceAddressFeatures>().bufferDeviceAddress &&
           f.get<v::PhysicalDeviceAccelerationStructureFeaturesKHR>().accelerationStructure &&
           f.get<v::PhysicalDeviceRayQueryFeaturesKHR>().rayQuery;
}

struct DeviceChoice {
    r::PhysicalDevice physical{nullptr};
    uint32_t family = 0;
};

DeviceChoice select_device(const r::Instance& instance, bool require_rt) {
    DeviceChoice choice;
    int best_score = -1;
    for (auto& physical : instance.enumeratePhysicalDevices()) {
        const auto p = physical.getProperties();
        if (p.apiVersion < VK_API_VERSION_1_2 || p.deviceType == v::PhysicalDeviceType::eCpu)
            continue;
        const auto queues = physical.getQueueFamilyProperties();
        auto it = std::find_if(queues.begin(), queues.end(), [](auto q) {
            return q.queueCount && (q.queueFlags & v::QueueFlagBits::eCompute);
        });
        if (it == queues.end()) continue;
        bool has_rt = supports_rt(physical);
        if (require_rt && !has_rt) continue;
        // Select the same device for both paths when a suitable RT GPU exists.
        int score = 2 * int(has_rt) + int(p.deviceType == v::PhysicalDeviceType::eDiscreteGpu);
        if (score > best_score) {
            best_score = score;
            choice = {std::move(physical), uint32_t(it - queues.begin())};
        }
    }
    if (best_score < 0)
        throw std::runtime_error(require_rt ? "No Vulkan 1.2 GPU with compute and KHR ray query"
                                            : "No Vulkan 1.2 GPU with compute");
    return choice;
}

r::Device open_device(const DeviceChoice& choice, bool rt) {
    float priority = 1;
    v::DeviceQueueCreateInfo queue({}, choice.family, 1, &priority);
    v::DeviceCreateInfo info({}, 1, &queue);
    v::PhysicalDeviceRayQueryFeaturesKHR ray_query(true);
    v::PhysicalDeviceAccelerationStructureFeaturesKHR accel;
    accel.accelerationStructure = true;
    accel.pNext = &ray_query;
    v::PhysicalDeviceBufferDeviceAddressFeatures address;
    address.bufferDeviceAddress = true;
    address.pNext = &accel;
    if (rt) {
        info.pNext = &address;
        info.setPEnabledExtensionNames(rt_extensions);
    }
    return choice.physical.createDevice(info);
}

// Destroy the buffer before releasing its backing allocation.
struct Buffer {
    r::DeviceMemory memory{nullptr};
    r::Buffer handle{nullptr};
    v::DeviceSize bytes = 0;
};

struct Gpu {
    const r::PhysicalDevice& physical;
    const r::Device& device;
    r::Queue queue;
    r::CommandPool pool;
    std::deque<Buffer> buffers;
    std::deque<r::AccelerationStructureKHR> structures;

    Gpu(const DeviceChoice& choice, const r::Device& dev)
        : physical(choice.physical), device(dev), queue(dev.getQueue(choice.family, 0)),
          pool(dev, {{}, choice.family}) {}

    Buffer& buffer(v::DeviceSize n, v::BufferUsageFlags usage,
                   v::MemoryPropertyFlags flags = Memory::eDeviceLocal,
                   v::MemoryPropertyFlags preferred = {}) {
        auto& b = buffers.emplace_back();
        b.bytes = n;
        b.handle = device.createBuffer({{}, n, usage});
        const auto req = b.handle.getMemoryRequirements();
        const auto props = physical.getMemoryProperties();
        uint32_t selected = props.memoryTypeCount;
        for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
            const auto type = props.memoryTypes[i].propertyFlags;
            if (!(req.memoryTypeBits & (uint32_t(1) << i)) || (type & flags) != flags) continue;
            if (selected == props.memoryTypeCount) selected = i;
            if ((type & preferred) == preferred) {
                selected = i;
                break;
            }
        }
        if (selected == props.memoryTypeCount) throw std::runtime_error("No suitable Vulkan memory type");
        v::MemoryAllocateFlagsInfo address_flags(v::MemoryAllocateFlagBits::eDeviceAddress);
        v::MemoryAllocateInfo alloc(req.size, selected);
        if (usage & Usage::eShaderDeviceAddress) alloc.pNext = &address_flags;
        b.memory = device.allocateMemory(alloc);
        b.handle.bindMemory(*b.memory, 0);
        return b;
    }

    Buffer& host_buffer(v::DeviceSize n, v::BufferUsageFlags usage) {
        return buffer(n, usage, Memory::eHostVisible | Memory::eHostCoherent);
    }

    Buffer& upload(const r::CommandBuffer& cmd, const void* data, v::DeviceSize n,
                   v::BufferUsageFlags usage) {
        auto& host = host_buffer(n, Usage::eTransferSrc);
        std::memcpy(host.memory.mapMemory(0, n), data, size_t(n));
        host.memory.unmapMemory();
        auto& local = buffer(n, usage | Usage::eTransferDst);
        cmd.copyBuffer(*host.handle, *local.handle, v::BufferCopy(0, 0, n));
        return local;
    }

    r::CommandBuffer begin() {
        auto commands = device.allocateCommandBuffers({*pool, v::CommandBufferLevel::ePrimary, 1});
        auto cmd = std::move(commands.front());
        cmd.begin({v::CommandBufferUsageFlagBits::eOneTimeSubmit});
        return cmd;
    }

    void submit(const r::CommandBuffer& cmd) {
        cmd.end();
        v::SubmitInfo submit;
        submit.setCommandBuffers(*cmd);
        queue.submit(submit);
        queue.waitIdle();
    }

    v::DeviceAddress address(const Buffer& b) const {
        return device.getBufferAddress(v::BufferDeviceAddressInfo(*b.handle));
    }
};

void barrier(const r::CommandBuffer& cmd, v::PipelineStageFlags src_stage,
             v::AccessFlags src_access, v::PipelineStageFlags dst_stage, v::AccessFlags dst_access) {
    cmd.pipelineBarrier(src_stage, dst_stage, {}, v::MemoryBarrier(src_access, dst_access), {}, {});
}

v::AccelerationStructureKHR build_structure(Gpu& gpu, const r::CommandBuffer& cmd,
        v::AccelerationStructureTypeKHR type, const v::AccelerationStructureGeometryKHR& geometry,
        uint32_t count, v::DeviceSize alignment) {
    v::AccelerationStructureBuildGeometryInfoKHR info;
    info.type = type;
    info.flags = v::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace;
    info.setGeometries(geometry);
    const auto sizes = gpu.device.getAccelerationStructureBuildSizesKHR(
        v::AccelerationStructureBuildTypeKHR::eDevice, info, count);
    auto& storage = gpu.buffer(sizes.accelerationStructureSize,
        Usage::eAccelerationStructureStorageKHR | Usage::eShaderDeviceAddress);
    v::AccelerationStructureCreateInfoKHR create;
    create.buffer = *storage.handle;
    create.size = sizes.accelerationStructureSize;
    create.type = type;
    const auto& structure = gpu.structures.emplace_back(gpu.device, create);
    info.dstAccelerationStructure = *structure;
    auto& scratch = gpu.buffer(sizes.buildScratchSize + alignment - 1,
                              Usage::eStorageBuffer | Usage::eShaderDeviceAddress);
    info.scratchData.deviceAddress = (gpu.address(scratch) + alignment - 1) & ~(alignment - 1);
    v::AccelerationStructureBuildRangeInfoKHR range(count);
    const v::AccelerationStructureBuildRangeInfoKHR* range_ptr = &range;
    cmd.buildAccelerationStructuresKHR(info, range_ptr);
    return *structure;
}

// RT traversal can omit exact face and endpoint contacts. Expand the traversal boxes only.
// The shader checks every candidate against its original box.
std::vector<VkAabbPositionsKHR> traversal_boxes(const std::vector<Box>& boxes,
                                               const std::vector<Ray>& rays) {
    float scale = 1;
    for (const auto& r : rays)
        for (size_t k = 0; k < 3; ++k)
            scale = std::max({scale, std::abs(r.origin[k]), std::abs(r.delta[k])});
    for (const auto& b : boxes)
        for (size_t k = 0; k < 3; ++k)
            scale = std::max({scale, std::abs(b.lo[k]), std::abs(b.hi[k])});
    float pad = scale * (8 * std::numeric_limits<float>::epsilon());
    std::vector<VkAabbPositionsKHR> native;
    native.reserve(boxes.size());
    for (const auto& b : boxes)
        native.push_back({b.lo[0] - pad, b.lo[1] - pad, b.lo[2] - pad,
                          b.hi[0] + pad, b.hi[1] + pad, b.hi[2] + pad});
    return native;
}

v::AccelerationStructureKHR build_scene(Gpu& gpu, const r::CommandBuffer& cmd,
                                        const std::vector<Box>& boxes, const std::vector<Ray>& rays) {
    const auto props = gpu.physical.getProperties2<v::PhysicalDeviceProperties2,
        v::PhysicalDeviceAccelerationStructurePropertiesKHR>();
    const auto& limits = props.get<v::PhysicalDeviceAccelerationStructurePropertiesKHR>();
    if (boxes.size() > limits.maxPrimitiveCount)
        throw std::runtime_error("Box count exceeds the GPU acceleration structure limit");
    const auto alignment = limits.minAccelerationStructureScratchOffsetAlignment;
    const auto inputs = Usage::eAccelerationStructureBuildInputReadOnlyKHR | Usage::eShaderDeviceAddress;
    const auto native = traversal_boxes(boxes, rays);
    auto& aabbs = gpu.upload(cmd, native.data(), native.size() * sizeof(native[0]), inputs);
    barrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eAccelerationStructureBuildKHR,
            Access::eShaderRead);
    v::AccelerationStructureGeometryKHR geometry;
    geometry.geometryType = v::GeometryTypeKHR::eAabbs;
    geometry.geometry.aabbs = v::AccelerationStructureGeometryAabbsDataKHR(
        gpu.address(aabbs), sizeof(native[0]));
    auto blas = build_structure(gpu, cmd, v::AccelerationStructureTypeKHR::eBottomLevel,
                                geometry, uint32_t(boxes.size()), alignment);
    VkAccelerationStructureInstanceKHR inst{};
    for (int i = 0; i < 3; ++i) inst.transform.matrix[i][i] = 1;
    inst.mask = 0xff;
    inst.accelerationStructureReference = gpu.device.getAccelerationStructureAddressKHR(
        v::AccelerationStructureDeviceAddressInfoKHR(blas));
    auto& instances = gpu.upload(cmd, &inst, sizeof(inst), inputs);
    barrier(cmd, Stage::eTransfer | Stage::eAccelerationStructureBuildKHR,
            Access::eTransferWrite | Access::eAccelerationStructureWriteKHR,
            Stage::eAccelerationStructureBuildKHR, Access::eShaderRead | Access::eAccelerationStructureReadKHR);
    geometry.geometryType = v::GeometryTypeKHR::eInstances;
    geometry.geometry.instances = v::AccelerationStructureGeometryInstancesDataKHR(false, gpu.address(instances));
    return build_structure(gpu, cmd, v::AccelerationStructureTypeKHR::eTopLevel, geometry, 1, alignment);
}

std::vector<uint32_t> shader_code(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    auto n = std::streamoff(in.tellg());
    if (n <= 0 || n % 4 != 0) throw std::runtime_error("Cannot read SPIR-V from " + path);
    std::vector<uint32_t> words(size_t(n) / 4);
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(words.data()), n) || words.front() != 0x07230203)
        throw std::runtime_error("Invalid SPIR-V file " + path);
    return words;
}
} // namespace

GpuResult gpu_run(bool rt, const std::vector<Box>& boxes, const std::vector<Node>& nodes,
                  const std::vector<Ray>& rays, const std::string& shader_path) try {
    const auto start = Clock::now();
    r::Context context;
    const v::ApplicationInfo app("gridless_rt", 1, nullptr, 0, VK_API_VERSION_1_2);
    const r::Instance instance(context, v::InstanceCreateInfo({}, &app));
    const auto choice = select_device(instance, rt);
    const auto device = open_device(choice, rt);
    Gpu gpu(choice, device);
    const auto props = choice.physical.getProperties();
    GpuResult result{{}, 0, 0, props.deviceName.data()};
    if (boxes.empty() || rays.empty()) {
        result.setup_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        return result;
    }
    if (nodes.empty() && !rt) throw std::runtime_error("Compute traversal requires a BVH");
    if (boxes.size() > UINT32_MAX - 31 || rays.size() > UINT32_MAX ||
        nodes.size() > INT32_MAX || (rays.size() + 63ull) / 64 > props.limits.maxComputeWorkGroupCount[0])
        throw std::runtime_error("Replay exceeds GPU indexing or dispatch limits");
    const uint64_t word_count = uint64_t(rays.size()) * ((boxes.size() + 31ull) / 32);
    const uint64_t mask_bytes = word_count * sizeof(uint32_t);
    if (std::max<uint64_t>({mask_bytes, boxes.size() * sizeof(Box), nodes.size() * sizeof(Node),
                            rays.size() * sizeof(Ray)}) > props.limits.maxStorageBufferRange)
        throw std::runtime_error("Replay exceeds the GPU storage buffer range");
    result.masks.resize(size_t(word_count));

    const auto setup = gpu.begin();
    const Node dummy{}; // Binding 1 exists on both paths. RT does not read the nodes.
    const auto& box_data = gpu.upload(setup, boxes.data(), boxes.size() * sizeof(Box), Usage::eStorageBuffer);
    const auto& node_data = gpu.upload(setup, rt ? &dummy : nodes.data(), rt ? sizeof(Node) :
                                       nodes.size() * sizeof(Node), Usage::eStorageBuffer);
    const auto& ray_data = gpu.upload(setup, rays.data(), rays.size() * sizeof(Ray), Usage::eStorageBuffer);
    const auto& output = gpu.buffer(mask_bytes, Usage::eStorageBuffer | Usage::eTransferSrc);
    const auto& readback = gpu.buffer(mask_bytes, Usage::eTransferDst,
                                      Memory::eHostVisible | Memory::eHostCoherent, Memory::eHostCached);
    v::AccelerationStructureKHR tlas;
    if (rt) {
        tlas = build_scene(gpu, setup, boxes, rays);
        barrier(setup, Stage::eAccelerationStructureBuildKHR, Access::eAccelerationStructureWriteKHR,
                Stage::eComputeShader, Access::eAccelerationStructureReadKHR);
    }
    barrier(setup, Stage::eTransfer, Access::eTransferWrite, Stage::eComputeShader, Access::eShaderRead);
    gpu.submit(setup);

    constexpr auto compute = v::ShaderStageFlagBits::eCompute;
    constexpr auto storage = v::DescriptorType::eStorageBuffer;
    constexpr auto accel = v::DescriptorType::eAccelerationStructureKHR;
    std::vector<v::DescriptorSetLayoutBinding> bindings;
    for (uint32_t i = 0; i < 4; ++i) bindings.emplace_back(i, storage, 1, compute);
    if (rt) bindings.emplace_back(4, accel, 1, compute);
    const auto layout = device.createDescriptorSetLayout(v::DescriptorSetLayoutCreateInfo({}, bindings));
    std::vector<v::DescriptorPoolSize> pool_sizes{{storage, 4}};
    if (rt) pool_sizes.emplace_back(accel, 1);
    const auto pool = device.createDescriptorPool(
        {v::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 1, pool_sizes});
    const auto sets = device.allocateDescriptorSets({*pool, *layout});
    const auto set = *sets.front();
    std::array infos = {v::DescriptorBufferInfo(*box_data.handle, 0, box_data.bytes),
                        v::DescriptorBufferInfo(*node_data.handle, 0, node_data.bytes),
                        v::DescriptorBufferInfo(*ray_data.handle, 0, ray_data.bytes),
                        v::DescriptorBufferInfo(*output.handle, 0, output.bytes)};
    std::vector<v::WriteDescriptorSet> writes;
    for (uint32_t i = 0; i < infos.size(); ++i)
        writes.emplace_back(set, i, 0, 1, storage, nullptr, &infos[i]);
    const v::WriteDescriptorSetAccelerationStructureKHR write_tlas(1, &tlas);
    if (rt) {
        writes.emplace_back(set, 4, 0, 1, accel);
        writes.back().pNext = &write_tlas;
    }
    device.updateDescriptorSets(writes, {});

    std::array<uint32_t, 2> params = {uint32_t(rays.size()), uint32_t(boxes.size())};
    const v::PushConstantRange range(compute, 0, sizeof(params));
    const auto pipeline_layout = device.createPipelineLayout({{}, *layout, range});
    const auto code = shader_code(shader_path);
    const auto shader = device.createShaderModule(v::ShaderModuleCreateInfo({}, code));
    const v::PipelineShaderStageCreateInfo stage({}, compute, *shader, "main");
    const auto pipeline = device.createComputePipeline(nullptr, {{}, stage, *pipeline_layout});
    const auto split = Clock::now();
    result.setup_ms = std::chrono::duration<double, std::milli>(split - start).count();

    const auto cmd = gpu.begin();
    cmd.bindPipeline(v::PipelineBindPoint::eCompute, *pipeline);
    cmd.bindDescriptorSets(v::PipelineBindPoint::eCompute, *pipeline_layout, 0, set, {});
    cmd.pushConstants(*pipeline_layout, compute, 0, sizeof(params), params.data());
    cmd.dispatch(uint32_t((rays.size() + 63ull) / 64), 1, 1);
    barrier(cmd, Stage::eComputeShader, Access::eShaderWrite, Stage::eTransfer, Access::eTransferRead);
    cmd.copyBuffer(*output.handle, *readback.handle, v::BufferCopy(0, 0, mask_bytes));
    barrier(cmd, Stage::eTransfer, Access::eTransferWrite, Stage::eHost, Access::eHostRead);
    gpu.submit(cmd);
    std::memcpy(result.masks.data(), readback.memory.mapMemory(0, mask_bytes), size_t(mask_bytes));
    readback.memory.unmapMemory();
    result.query_ms = std::chrono::duration<double, std::milli>(Clock::now() - split).count();
    return result;
} catch (const vk::SystemError& error) {
    throw std::runtime_error(std::string(error.what()) + " (VkResult " +
                             std::to_string(error.code().value()) + ")");
}

#include "persistent.hpp"

struct PersistentRayIndex::Impl {
    r::Context context;
    v::ApplicationInfo app{"hyperroute-persistent", 1, nullptr, 0, VK_API_VERSION_1_2};
    r::Instance instance{context, v::InstanceCreateInfo({}, &app)};
    DeviceChoice choice = select_device(instance, true);
    r::Device device = open_device(choice, true);
    Gpu gpu{choice, device};
    Buffer& input = gpu.host_buffer(capacity * sizeof(Ray), Usage::eStorageBuffer);
    Buffer& output = gpu.buffer(capacity * sizeof(uint32_t), Usage::eStorageBuffer,
        Memory::eHostVisible | Memory::eHostCoherent, Memory::eHostCached);
    r::DescriptorSetLayout layout{nullptr};
    r::DescriptorPool descriptors{nullptr};
    std::vector<r::DescriptorSet> sets;
    r::PipelineLayout pipeline_layout{nullptr};
    r::Pipeline pipeline{nullptr};
    void* input_ptr{};
    void* output_ptr{};

    Impl(const std::vector<Box>& boxes, const std::string& shader) {
        const auto cmd = gpu.begin();
        const auto tlas = build_scene(gpu, cmd, boxes, {});
        barrier(cmd, Stage::eAccelerationStructureBuildKHR, Access::eAccelerationStructureWriteKHR,
                Stage::eComputeShader, Access::eAccelerationStructureReadKHR);
        gpu.submit(cmd);
        const auto compute = v::ShaderStageFlagBits::eCompute;
        const auto ssbo = v::DescriptorType::eStorageBuffer;
        const auto accel = v::DescriptorType::eAccelerationStructureKHR;
        std::array bindings = {v::DescriptorSetLayoutBinding(0, ssbo, 1, compute),
            v::DescriptorSetLayoutBinding(1, ssbo, 1, compute), v::DescriptorSetLayoutBinding(2, accel, 1, compute)};
        layout = device.createDescriptorSetLayout({{}, bindings});
        std::array sizes = {v::DescriptorPoolSize(ssbo, 2), v::DescriptorPoolSize(accel, 1)};
        descriptors = device.createDescriptorPool({v::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 1, sizes});
        sets = device.allocateDescriptorSets({*descriptors, *layout});
        v::DescriptorBufferInfo in(*input.handle, 0, input.bytes), out(*output.handle, 0, output.bytes);
        v::WriteDescriptorSetAccelerationStructureKHR top(1, &tlas);
        std::array writes = {v::WriteDescriptorSet(*sets.front(), 0, 0, 1, ssbo, nullptr, &in),
            v::WriteDescriptorSet(*sets.front(), 1, 0, 1, ssbo, nullptr, &out),
            v::WriteDescriptorSet(*sets.front(), 2, 0, 1, accel)};
        writes[2].pNext = &top;
        device.updateDescriptorSets(writes, {});
        v::PushConstantRange range(compute, 0, sizeof(uint32_t));
        pipeline_layout = device.createPipelineLayout({{}, *layout, range});
        auto code = shader_code(shader);
        auto module = device.createShaderModule(v::ShaderModuleCreateInfo({}, code));
        pipeline = device.createComputePipeline(nullptr, {{}, {{}, compute, *module, "main"}, *pipeline_layout});
        input_ptr = input.memory.mapMemory(0, input.bytes);
        output_ptr = output.memory.mapMemory(0, output.bytes);
    }
    ~Impl() {
        input.memory.unmapMemory();
        output.memory.unmapMemory();
    }
};
PersistentRayIndex::PersistentRayIndex(const std::vector<Box>& boxes, const std::string& shader)
    : impl_(std::make_unique<Impl>(boxes, shader)) {}
PersistentRayIndex::~PersistentRayIndex() = default;
std::string PersistentRayIndex::device_name() const {
    return impl_->choice.physical.getProperties().deviceName.data();
}
void PersistentRayIndex::query(const Ray* rays, uint32_t n, uint32_t* possible) {
    if (!n) return;
    if (n > capacity) throw std::length_error("Persistent ray batch exceeds capacity");
    auto& p = *impl_;
    std::memcpy(p.input_ptr, rays, n * sizeof(Ray));
    auto cmd = p.gpu.begin();
    auto compute = v::ShaderStageFlagBits::eCompute;
    cmd.bindPipeline(v::PipelineBindPoint::eCompute, *p.pipeline);
    cmd.bindDescriptorSets(v::PipelineBindPoint::eCompute, *p.pipeline_layout, 0, *p.sets.front(), {});
    cmd.pushConstants(*p.pipeline_layout, compute, 0, sizeof(n), &n);
    cmd.dispatch((n + 63) / 64, 1, 1);
    barrier(cmd, Stage::eComputeShader, Access::eShaderWrite, Stage::eHost, Access::eHostRead);
    p.gpu.submit(cmd);
    std::memcpy(possible, p.output_ptr, n * sizeof(uint32_t));
}

PersistentRayDeviceInfo probe_persistent_rt_device() {
    PersistentRayDeviceInfo info;
    try {
        r::Context context;
        const v::ApplicationInfo app("hyperroute-persistent-probe", 1, nullptr, 0, VK_API_VERSION_1_2);
        const r::Instance instance(context, v::InstanceCreateInfo({}, &app));
        const auto choice = select_device(instance, true);
        const auto props = choice.physical.getProperties();
        info.available = true;
        info.device_name = props.deviceName.data();
        info.api_version = std::to_string(VK_API_VERSION_MAJOR(props.apiVersion)) + "." +
                           std::to_string(VK_API_VERSION_MINOR(props.apiVersion)) + "." +
                           std::to_string(VK_API_VERSION_PATCH(props.apiVersion));
    } catch (const vk::SystemError& error) {
        info.reason = std::string(error.what()) + " (VkResult " + std::to_string(error.code().value()) + ")";
    } catch (const std::exception& error) {
        info.reason = error.what();
    }
    return info;
}
