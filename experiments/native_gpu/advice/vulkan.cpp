// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <vulkan/vulkan.hpp>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr unsigned shader[] = {
#include "advice_shader.inc"
};

std::string run(vk::PhysicalDevice physical, unsigned family, std::vector<unsigned>& data) {
    const float priority = 1;
    const vk::DeviceQueueCreateInfo queue_info({}, family, 1, &priority);
    auto device = physical.createDeviceUnique(vk::DeviceCreateInfo({}, queue_info));
    const auto queue = device->getQueue(family, 0);
    const auto bytes = data.size() * sizeof(unsigned);
    vk::UniqueDeviceMemory memory;
    auto buffer = device->createBufferUnique({{}, bytes, vk::BufferUsageFlagBits::eStorageBuffer});
    const auto req = device->getBufferMemoryRequirements(*buffer);
    const auto types = physical.getMemoryProperties();
    constexpr auto flags = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    for (unsigned i = 0; i < types.memoryTypeCount; ++i) {
        if ((req.memoryTypeBits & (1u << i)) && (types.memoryTypes[i].propertyFlags & flags) == flags) {
            memory = device->allocateMemoryUnique({req.size, i});
            break;
        }
    }
    if (!memory) throw std::runtime_error("No coherent host buffer");
    device->bindBufferMemory(*buffer, *memory, 0);
    std::memcpy(device->mapMemory(*memory, 0, bytes), data.data(), bytes);
    device->unmapMemory(*memory);

    constexpr auto storage = vk::DescriptorType::eStorageBuffer;
    constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
    const vk::DescriptorSetLayoutBinding binding(0, storage, 1, compute);
    auto layout = device->createDescriptorSetLayoutUnique(vk::DescriptorSetLayoutCreateInfo({}, binding));
    const vk::DescriptorPoolSize size(storage, 1);
    auto pool = device->createDescriptorPoolUnique(vk::DescriptorPoolCreateInfo({}, 1, size));
    const auto set = device->allocateDescriptorSets({*pool, *layout}).front();
    const vk::DescriptorBufferInfo info(*buffer, 0, bytes);
    const vk::WriteDescriptorSet write(set, 0, 0, 1, storage, nullptr, &info);
    device->updateDescriptorSets(write, {});
    auto pipeline_layout = device->createPipelineLayoutUnique(vk::PipelineLayoutCreateInfo({}, *layout));
    auto module = device->createShaderModuleUnique({{}, sizeof(shader), shader});
    const vk::PipelineShaderStageCreateInfo stage({}, compute, *module, "main");
    auto pipeline = device->createComputePipelineUnique({}, {{}, stage, *pipeline_layout}).value;
    auto commands = device->createCommandPoolUnique({{}, family});
    const auto cmd = device->allocateCommandBuffers({*commands, vk::CommandBufferLevel::ePrimary, 1}).front();
    cmd.begin(vk::CommandBufferBeginInfo{});
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipeline_layout, 0, set, {});
    cmd.dispatch((data[0] + 63) / 64, 1, 1);
    const vk::MemoryBarrier barrier(vk::AccessFlagBits::eShaderWrite, vk::AccessFlagBits::eHostRead);
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eHost,
                        {}, barrier, {}, {});
    cmd.end();
    queue.submit(vk::SubmitInfo(0, nullptr, nullptr, 1, &cmd));
    queue.waitIdle();
    std::memcpy(data.data(), device->mapMemory(*memory, 0, bytes), bytes);
    device->unmapMemory(*memory);
    const auto p = physical.getProperties();
    const char* type = p.deviceType == vk::PhysicalDeviceType::eCpu ? "software" : "gpu";
    return std::string("vulkan ") + type + " " + std::to_string(p.driverVersion) + " " + p.deviceName.data();
}
}  // namespace

std::string dispatch(std::vector<unsigned>& data) {
    auto instance = vk::createInstanceUnique({});
    const auto devices = instance->enumeratePhysicalDevices();
    for (auto type : {vk::PhysicalDeviceType::eDiscreteGpu, vk::PhysicalDeviceType::eIntegratedGpu,
                      vk::PhysicalDeviceType::eVirtualGpu, vk::PhysicalDeviceType::eCpu}) {
        for (auto physical : devices) {
            if (physical.getProperties().deviceType != type) continue;
            const auto queues = physical.getQueueFamilyProperties();
            for (unsigned i = 0; i < queues.size(); ++i)
                if (queues[i].queueFlags & vk::QueueFlagBits::eCompute)
                    return run(physical, i, data);
        }
    }
    throw std::runtime_error("No Vulkan compute device");
}
