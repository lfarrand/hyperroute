// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/intel_gpu_npu_squeeze.hpp"
#include <shaderc/shaderc.hpp>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>

namespace kr::gpu::cq {
namespace {
// Extract between the GLSL delimiters and compile with -DBALLOT16=1 or 0.
// One persistently mapped allocation. No transfer commands or staging buffers.
constexpr char shader[] = R"GLSL(#version 450
#if BALLOT16
#extension GL_KHR_shader_subgroup_ballot : require
#endif
layout(local_size_x=64) in;
layout(set=0,binding=0,std430) buffer Storage { uint data[]; };
layout(push_constant) uniform Params { uint n, mode, arg, nnz; };
void main() {
    uint i=gl_GlobalInvocationID.x;
    if(mode==0) {
#if BALLOT16
        // Do not assume the implementation maps local invocation indices
        // to consecutive subgroup lanes. Pipeline creation requires full groups.
        i=gl_WorkGroupID.x*64+gl_SubgroupID*16+gl_SubgroupInvocationID;
        bool hit=false;
        if(i<n) hit=data[i]>arg;
        uvec4 mask=subgroupBallot(hit);
        if(gl_SubgroupInvocationID==0 && i<n) data[n+i/16]=mask.x;
        if(i==0) data[n+(n+15)/16]=gl_SubgroupSize;
#else
        if(i*16<n) {
            uint mask=0;
            for(uint j=0;j<16 && i*16+j<n;++j)
                if(data[i*16+j]>arg) mask |= 1u<<j;
            data[n+i]=mask;
        }
        if(i==0) data[n+(n+15)/16]=0;
#endif
        return;
    }
    // CSR, defect, two alternating Jacobi vectors. Never read a neighbor
    // from the output of this dispatch.
    if(i>=n) return;
    uint c=n+1, a=c+nnz, b=a+nnz;
    uint x=b+n+arg*n, y=b+n+(1-arg)*n;
    precise float r=uintBitsToFloat(data[b+i]);
    float diagonal=0;
    for(uint k=data[i];k<data[i+1];++k) {
        uint j=data[c+k];
        float v=uintBitsToFloat(data[a+k]);
        if(j==i) diagonal=v;
        else r-=v*uintBitsToFloat(data[x+j]);
    }
    data[y+i]=floatBitsToUint(r/diagonal);
}
)GLSL";

template <class T> T vk(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

struct Params {
    unsigned n, mode, arg, nnz;
};

unsigned bits(double d) { return std::bit_cast<unsigned>(static_cast<float>(d)); }
} // namespace

struct Intel::Impl {
    IntelCaps caps;
    VkInstance instance{};
    VkDevice device{};
    VkQueue queue{};
    VkDeviceMemory memory{};
    VkBuffer buffer{};
    VkDescriptorSetLayout layout{};
    VkDescriptorPool descriptors{};
    VkDescriptorSet set{};
    VkPipelineLayout pipeline_layout{};
    VkPipeline pipeline{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    unsigned* mapped = nullptr;
    unsigned capacity = 0, count = 0, observed = 0;

    ~Impl() {
        if (device) {
            vkDeviceWaitIdle(device);
            vkDestroyCommandPool(device, pool, nullptr);
            vkDestroyPipeline(device, pipeline, nullptr);
            vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
            vkDestroyDescriptorPool(device, descriptors, nullptr);
            vkDestroyDescriptorSetLayout(device, layout, nullptr);
            if (mapped) vkUnmapMemory(device, memory);
            vkDestroyBuffer(device, buffer, nullptr);
            vkFreeMemory(device, memory, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        vkDestroyInstance(instance, nullptr);
    }

    Status open(unsigned words, bool request16) {
        if (!words || words > (1u << 28)) return Status::InvalidInput;
        capacity = words;
        auto app = vk<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
        app.apiVersion = VK_API_VERSION_1_2;
        auto ic = vk<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
        ic.pApplicationInfo = &app;
        if (vkCreateInstance(&ic, nullptr, &instance)) return Status::DriverAbsent;
        unsigned n = 0;
        if (vkEnumeratePhysicalDevices(instance, &n, nullptr) || !n) return Status::HardwareAbsent;
        std::vector<VkPhysicalDevice> devices(n);
        if (vkEnumeratePhysicalDevices(instance, &n, devices.data())) return Status::DriverAbsent;
        for (auto pd : devices) {
            VkPhysicalDeviceProperties p{};
            vkGetPhysicalDeviceProperties(pd, &p);
            if (p.vendorID != 0x8086) continue;
            caps.device = p.deviceName;
            caps.integrated = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
            if (p.apiVersion < VK_API_VERSION_1_2 || words * 4 > p.limits.maxStorageBufferRange ||
                words > 64ull * p.limits.maxComputeWorkGroupCount[0])
                return Status::CapabilityUnsupported;
            return configure(pd, request16);
        }
        return Status::HardwareAbsent;
    }

    Status configure(VkPhysicalDevice pd, bool request16) {
        unsigned n = 0;
        if (vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr)) return Status::DriverAbsent;
        std::vector<VkExtensionProperties> extensions(n);
        if (vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, extensions.data()))
            return Status::DriverAbsent;
        auto has = [&](const char* name) {
            return std::any_of(extensions.begin(), extensions.end(),
                               [&](auto& ext) { return !std::strcmp(ext.extensionName, name); });
        };
        const char* control = VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME;
        auto subgroup =
            vk<VkPhysicalDeviceSubgroupProperties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES);
        auto sizes = vk<VkPhysicalDeviceSubgroupSizeControlPropertiesEXT>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES_EXT);
        auto props = vk<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        props.pNext = &subgroup;
        if (has(control)) subgroup.pNext = &sizes;
        vkGetPhysicalDeviceProperties2(pd, &props);
        caps.default_width = subgroup.subgroupSize;
        auto features = vk<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        auto size = vk<VkPhysicalDeviceSubgroupSizeControlFeaturesEXT>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT);
        auto matrix = vk<VkPhysicalDeviceCooperativeMatrixFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR);
        auto ray =
            vk<VkPhysicalDeviceRayQueryFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR);
        auto accel = vk<VkPhysicalDeviceAccelerationStructureFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);
        auto chain = [&](auto& f, const char* name) {
            if (has(name)) {
                f.pNext = features.pNext;
                features.pNext = &f;
            }
        };
        chain(size, control);
        chain(matrix, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
        chain(ray, VK_KHR_RAY_QUERY_EXTENSION_NAME);
        chain(accel, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        vkGetPhysicalDeviceFeatures2(pd, &features);
        caps.fp64 = features.features.shaderFloat64;
        if (matrix.cooperativeMatrix) caps.matrix = Status::Ready;
        if (ray.rayQuery && accel.accelerationStructure) caps.ray = Status::Ready;
        caps.ballot16 = request16 && size.subgroupSizeControl && size.computeFullSubgroups &&
                        sizes.minSubgroupSize <= 16 && sizes.maxSubgroupSize >= 16 &&
                        (sizes.requiredSubgroupSizeStages & VK_SHADER_STAGE_COMPUTE_BIT) &&
                        (subgroup.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) &&
                        (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT);
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, nullptr);
        std::vector<VkQueueFamilyProperties> families(n);
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, families.data());
        unsigned family = 0;
        while (family < n && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
        if (family == n) return Status::CapabilityUnsupported;
        float priority = 1;
        auto q = vk<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        q.queueFamilyIndex = family;
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        auto dc = vk<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        dc.pQueueCreateInfos = &q;
        dc.queueCreateInfoCount = 1;
        if (caps.ballot16) {
            size.pNext = nullptr;
            dc.enabledExtensionCount = 1;
            dc.ppEnabledExtensionNames = &control;
            dc.pNext = &size;
        }
        if (vkCreateDevice(pd, &dc, nullptr, &device)) return Status::DriverAbsent;
        vkGetDeviceQueue(device, family, 0, &queue);
        auto bc = vk<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        bc.size = capacity * 4;
        bc.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        if (vkCreateBuffer(device, &bc, nullptr, &buffer)) return Status::ExecutionFailed;
        VkMemoryRequirements req;
        VkPhysicalDeviceMemoryProperties mem;
        vkGetBufferMemoryRequirements(device, buffer, &req);
        vkGetPhysicalDeviceMemoryProperties(pd, &mem);
        constexpr unsigned flags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        unsigned type = 0;
        while (type < mem.memoryTypeCount && (!(req.memoryTypeBits & (1u << type)) ||
                                              (mem.memoryTypes[type].propertyFlags & flags) != flags))
            ++type;
        if (type == mem.memoryTypeCount) return Status::CapabilityUnsupported;
        auto alloc = vk<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = type;
        void* address = nullptr;
        if (vkAllocateMemory(device, &alloc, nullptr, &memory) ||
            vkBindBufferMemory(device, buffer, memory, 0) ||
            vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &address))
            return Status::ExecutionFailed;
        mapped = static_cast<unsigned*>(address);
        caps.coherent_local = true;
        return prepare(family) ? Status::Ready : Status::ExecutionFailed;
    }

    bool prepare(unsigned family) {
        VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                             VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        auto lc = vk<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        lc.bindingCount = 1;
        lc.pBindings = &binding;
        if (vkCreateDescriptorSetLayout(device, &lc, nullptr, &layout)) return false;
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
        auto pc = vk<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        pc.poolSizeCount = pc.maxSets = 1;
        pc.pPoolSizes = &size;
        if (vkCreateDescriptorPool(device, &pc, nullptr, &descriptors)) return false;
        auto da = vk<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        da.descriptorPool = descriptors;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &layout;
        if (vkAllocateDescriptorSets(device, &da, &set)) return false;
        VkDescriptorBufferInfo region{buffer, 0, VK_WHOLE_SIZE};
        auto write = vk<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        write.dstSet = set;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &region;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Params)};
        auto pl = vk<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pl.setLayoutCount = pl.pushConstantRangeCount = 1;
        pl.pSetLayouts = &layout;
        pl.pPushConstantRanges = &range;
        if (vkCreatePipelineLayout(device, &pl, nullptr, &pipeline_layout)) return false;
        shaderc::CompileOptions options;
        options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_2);
        options.AddMacroDefinition("BALLOT16", caps.ballot16 ? "1" : "0");
        options.SetWarningsAsErrors();
        auto code = shaderc::Compiler().CompileGlslToSpv(shader, shaderc_compute_shader, "cq.comp", options);
        if (code.GetCompilationStatus() != shaderc_compilation_status_success) return false;
        auto sc = vk<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        sc.pCode = code.cbegin();
        sc.codeSize = 4 * (code.cend() - code.cbegin());
        VkShaderModule module{};
        if (vkCreateShaderModule(device, &sc, nullptr, &module)) return false;
        auto required = vk<VkPipelineShaderStageRequiredSubgroupSizeCreateInfoEXT>(
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO_EXT);
        required.requiredSubgroupSize = 16;
        auto cp = vk<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        cp.layout = pipeline_layout;
        cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cp.stage.pNext = caps.ballot16 ? &required : nullptr;
        if (caps.ballot16) cp.stage.flags = VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT_EXT;
        cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cp.stage.module = module;
        cp.stage.pName = "main";
        auto result = vkCreateComputePipelines(device, {}, 1, &cp, nullptr, &pipeline);
        vkDestroyShaderModule(device, module, nullptr);
        if (result) return false;
        auto pool_info = vk<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool_info.queueFamilyIndex = family;
        if (vkCreateCommandPool(device, &pool_info, nullptr, &pool)) return false;
        auto ca = vk<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        ca.commandPool = pool;
        ca.commandBufferCount = 1;
        return !vkAllocateCommandBuffers(device, &ca, &cmd);
    }

    bool dispatch(Params p) {
        auto begin = vk<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        if (vkBeginCommandBuffer(cmd, &begin)) return false;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, nullptr);
        unsigned passes = p.mode ? 16 : 1;
        for (unsigned pass = 0; pass < passes; ++pass) {
            if (p.mode) p.arg = pass % 2;
            vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(p), &p);
            vkCmdDispatch(cmd, (p.n + 63) / 64, 1, 1);
            bool last = pass + 1 == passes;
            auto barrier = vk<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = last ? VK_ACCESS_HOST_READ_BIT : VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 last ? VK_PIPELINE_STAGE_HOST_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                                 1, &barrier, 0, nullptr, 0, nullptr);
        }
        auto submit = vk<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        return !vkEndCommandBuffer(cmd) && !vkQueueSubmit(queue, 1, &submit, {}) && !vkQueueWaitIdle(queue);
    }
};

Intel::Intel(unsigned words, bool request16) : impl_(std::make_unique<Impl>()) {
    impl_->caps.status = impl_->open(words, request16);
}

Intel::~Intel() = default;

const IntelCaps& Intel::caps() const { return impl_->caps; }

unsigned Intel::observed_width() const { return impl_->observed; }

std::span<unsigned> Intel::prices(unsigned n) {
    auto& v = *impl_;
    v.count = v.observed = 0;
    if (v.caps.status != Status::Ready || !n || n + (n + 15ull) / 16 + 1 > v.capacity) return {};
    v.count = n;
    return {v.mapped, n};
}

std::span<const unsigned> Intel::congested(unsigned limit) {
    auto& v = *impl_;
    if (!v.count || !v.dispatch({v.count, 0, limit, 0})) return {};
    unsigned masks = (v.count + 15) / 16;
    v.observed = v.mapped[v.count + masks];
    if (v.caps.ballot16 && v.observed != 16) return {};
    return {v.mapped + v.count, masks};
}

Solution Intel::refine(const System& s, unsigned corrections) {
    auto& v = *impl_;
    v.count = 0;
    if (!s.valid()) return {};
    if (v.caps.status != Status::Ready) return cpu_lu(s, v.caps.status);
    unsigned n = s.b.size(), nnz = s.a.size();
    if (4 * n + 1 + 2 * nnz > v.capacity) return cpu_lu(s, Status::CapabilityUnsupported);
    auto c = std::copy(s.row.begin(), s.row.end(), v.mapped);
    auto a = std::copy(s.col.begin(), s.col.end(), c);
    auto b = std::transform(s.a.begin(), s.a.end(), a, bits);
    auto y = b + n;
    std::vector<double> x(n);
    auto r = s.b;
    unsigned step = 0;
    Status failure = Status::Accuracy;
    while (step < std::min(corrections, 32u)) {
        std::transform(r.begin(), r.end(), b, bits);
        std::fill_n(y, n, 0u);
        if (!v.dispatch({n, 1, 0, nnz})) {
            failure = Status::ExecutionFailed;
            break;
        }
        ++step;
        for (unsigned i = 0; i < n; ++i) x[i] += std::bit_cast<float>(y[i]);
        r = s.residual(x);
        double error = s.relative(r);
        if (!std::isfinite(error)) break;
        if (error <= 1e-12) {
            auto out = verify_solution(s, std::move(x));
            out.iterations = step;
            return out;
        }
    }
    auto out = cpu_lu(s, failure);
    out.iterations = step;
    return out;
}

Clearance Intel::ray_filter(std::span<const Box> boxes, std::int64_t d, Traverse traverse) const {
    auto status = caps().status == Status::Ready ? caps().ray : caps().status;
    if (status != Status::Ready) return Broadphase({}, status).query(boxes, d);
    return Broadphase(std::move(traverse), Status::RuntimeProviderAbsent).query(boxes, d);
}

Clearance Intel::matrix_filter(std::span<const Box> boxes, std::int64_t d, Traverse traverse) const {
    auto status = caps().status == Status::Ready ? caps().matrix : caps().status;
    if (status != Status::Ready) return Broadphase({}, status).query(boxes, d);
    return Broadphase(std::move(traverse), Status::RuntimeProviderAbsent).query(boxes, d);
}

Status probe_npu() {
    // OpenVINO C ABI. Enumerate actual execution devices, never use AUTO.
    struct Devices {
        char** names;
        std::size_t size;
    };

    void* lib = dlopen("libopenvino_c.so", RTLD_LOCAL | RTLD_NOW);
    if (lib) {
        auto create = reinterpret_cast<int (*)(void**)>(dlsym(lib, "ov_core_create"));
        auto destroy = reinterpret_cast<void (*)(void*)>(dlsym(lib, "ov_core_free"));
        auto enumerate =
            reinterpret_cast<int (*)(const void*, Devices*)>(dlsym(lib, "ov_core_get_available_devices"));
        auto release = reinterpret_cast<void (*)(Devices*)>(dlsym(lib, "ov_available_devices_free"));
        bool found = false;
        void* core = nullptr;
        if (create && destroy && enumerate && release && dlsym(lib, "ov_core_compile_model") &&
            !create(&core)) {
            Devices devices{};
            if (!enumerate(core, &devices)) {
                for (std::size_t i = 0; i < devices.size; ++i)
                    if (std::string_view(devices.names[i]) == "NPU") found = true;
                release(&devices);
            }
            destroy(core);
        }
        dlclose(lib);
        if (found) return Status::Ready;
    }
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator("/sys/class/accel", ec)) {
        std::string vendor;
        std::ifstream(entry.path() / "device/vendor") >> vendor;
        if (vendor == "0x8086") return Status::RuntimeProviderAbsent;
    }
    return Status::HardwareAbsent;
}

Embedding project(std::span<const std::int8_t> x, std::span<const std::int8_t> weights, bool require_npu,
                  const Project& provider) {
    if (x.empty() || x.size() > 131071 || weights.empty() || weights.size() % x.size())
        return {Status::InvalidInput, false, {}};
    auto status = probe_npu();
    std::vector<std::int32_t> values(weights.size() / x.size());
    if (status == Status::Ready) {
        try {
            if (provider && provider("NPU", x, weights, values) == "NPU")
                return {Status::Ready, true, std::move(values)};
        } catch (const std::exception&) {
            // A provider exception must never relax a strict NPU requirement.
        }
        status = Status::RuntimeProviderAbsent;
    }
    if (require_npu) return {status, false, {}};
    std::fill(values.begin(), values.end(), 0);
    for (std::size_t i = 0; i < weights.size(); ++i) values[i / x.size()] += x[i % x.size()] * weights[i];
    return {status, false, std::move(values)};
}
} // namespace kr::gpu::cq
