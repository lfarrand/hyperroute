// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "dynamic_vk.hpp"

namespace dyn_via {
// One submission at a time. The fence protects the mapped buffer and command buffer.
class PersistentKernel final : public via_probe::Kernel {
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkFence fence{};
    uint32_t* mapped{};
    VkDeviceSize capacity{};
    size_t output_offset{};
    bool submitted{};

    void release_buffer() {
        if (mapped) vkUnmapMemory(device, memory);
        vkDestroyBuffer(device, buffer, nullptr);
        vkFreeMemory(device, memory, nullptr);
        mapped = nullptr;
        buffer = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
        capacity = 0;
    }
    void reserve(VkDeviceSize bytes) {
        if (bytes <= capacity) return;
        if (bytes > properties.limits.maxStorageBufferRange)
            throw std::runtime_error("tile batch exceeds storage buffer limit");
        release_buffer();
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = bytes;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        via_probe::check(vkCreateBuffer(device, &info, nullptr, &buffer), "tile buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, buffer, &req);
        VkPhysicalDeviceMemoryProperties types{};
        vkGetPhysicalDeviceMemoryProperties(physical, &types);
        constexpr auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t index = 0;
        while (index < types.memoryTypeCount && (!(req.memoryTypeBits & (1u << index))
               || (types.memoryTypes[index].propertyFlags & flags) != flags)) ++index;
        if (index == types.memoryTypeCount) throw std::runtime_error("no coherent tile memory");
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.memoryTypeIndex = index;
        alloc.allocationSize = req.size;
        via_probe::check(vkAllocateMemory(device, &alloc, nullptr, &memory), "tile memory");
        via_probe::check(vkBindBufferMemory(device, buffer, memory, 0), "bind tiles");
        void* address{};
        via_probe::check(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &address), "map tiles");
        mapped = static_cast<uint32_t*>(address);
        VkDescriptorBufferInfo storage{buffer, 0, bytes};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &storage;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        capacity = bytes;
    }
public:
    explicit PersistentKernel(const char* path) : Kernel(path) {
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        via_probe::check(vkCreateFence(device, &info, nullptr, &fence), "tile fence");
    }
    ~PersistentKernel() {
        if (submitted) vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        release_buffer();
        vkDestroyFence(device, fence, nullptr);
    }
    uint32_t* prepare(size_t words, bool& grew) {
        if (submitted) throw std::logic_error("tile batch still in flight");
        const VkDeviceSize bytes = words*sizeof(uint32_t);
        grew = bytes > capacity;
        reserve(bytes);
        return mapped;
    }
    void submit(via_probe::Shape shape, const std::vector<uint32_t>& input, size_t outputs) {
        bool grew;
        auto* data = prepare(input.size()+outputs, grew);
        std::memcpy(data, input.data(), input.size()*sizeof(uint32_t));
        dispatch(shape, input.size(), outputs);
    }
    void dispatch(via_probe::Shape shape, size_t offset, size_t outputs) {
        if (submitted || !outputs || offset+outputs > capacity/sizeof(uint32_t))
            throw std::logic_error("invalid tile buffer submission");
        output_offset = offset;
        const uint32_t groups = static_cast<uint32_t>((outputs + 63) / 64);
        shape.groups_x = std::min(groups, properties.limits.maxComputeWorkGroupCount[0]);
        const auto gy = (groups + shape.groups_x - 1) / shape.groups_x;
        if (gy > properties.limits.maxComputeWorkGroupCount[1]) throw std::runtime_error("tile dispatch too large");
        via_probe::check(vkResetCommandBuffer(cmd, 0), "reset tiles");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        via_probe::check(vkBeginCommandBuffer(cmd, &begin), "begin tiles");
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(shape), &shape);
        vkCmdDispatch(cmd, shape.groups_x, gy, 1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
        via_probe::check(vkEndCommandBuffer(cmd), "end tiles");
        VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit_info.commandBufferCount = 1;
        submit_info.pCommandBuffers = &cmd;
        via_probe::check(vkResetFences(device, 1, &fence), "reset tile fence");
        via_probe::check(vkQueueSubmit(queue, 1, &submit_info, fence), "submit tiles");
        submitted = true;
    }
    bool ready() const {
        auto status = vkGetFenceStatus(device, fence);
        if (status == VK_NOT_READY) return false;
        via_probe::check(status, "poll tiles");
        return true;
    }
    const uint32_t* collect() {
        if (!submitted) throw std::logic_error("no tile batch to collect");
        via_probe::check(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "wait for tiles");
        submitted = false;
        return mapped + output_offset;
    }
};
} // namespace dyn_via
