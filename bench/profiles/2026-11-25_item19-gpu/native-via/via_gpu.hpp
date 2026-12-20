// SPDX-License-Identifier: AGPL-3.0-or-later
// Research-only Vulkan adapter used by the isolated CPU router build.
#pragma once
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace via_probe {
inline void check(VkResult result,const char* op) {
    if(result!=VK_SUCCESS) throw std::runtime_error(std::string(op)+" failed: "+std::to_string(result));
}
struct Shape { uint32_t width,height,radius,offset_count,words,groups_x; };
class Kernel {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkPhysicalDeviceProperties properties{};
    VkDevice device{};
    VkQueue queue{};
    VkDescriptorSetLayout binding{};
    VkDescriptorPool set_pool{};
    VkDescriptorSet set{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkCommandPool cmd_pool{};
    VkCommandBuffer cmd{};
public:
    explicit Kernel(const char* path) {
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        check(vkCreateInstance(&ici,nullptr,&instance),"instance");
        uint32_t count=0;
        check(vkEnumeratePhysicalDevices(instance,&count,nullptr),"enumerate");
        std::vector<VkPhysicalDevice> adapters(count);
        check(vkEnumeratePhysicalDevices(instance,&count,adapters.data()),"enumerate");
        for(auto adapter:adapters) {
            vkGetPhysicalDeviceProperties(adapter,&properties);
            if(properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { physical=adapter; break; }
        }
        if(!physical) throw std::runtime_error("discrete GPU required for probe");
        vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,families.data());
        uint32_t family=0;
        while(family<count && !(families[family].queueFlags&VK_QUEUE_COMPUTE_BIT)) family++;
        if(family==count) throw std::runtime_error("missing compute queue");
        float priority=1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex=family; qci.queueCount=1; qci.pQueuePriorities=&priority;
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount=1; dci.pQueueCreateInfos=&qci;
        check(vkCreateDevice(physical,&dci,nullptr,&device),"device");
        vkGetDeviceQueue(device,family,0,&queue);
        VkDescriptorSetLayoutBinding bind{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo bci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        bci.bindingCount=1; bci.pBindings=&bind;
        check(vkCreateDescriptorSetLayout(device,&bci,nullptr,&binding),"binding");
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Shape)};
        VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        lci.setLayoutCount=1; lci.pSetLayouts=&binding; lci.pushConstantRangeCount=1; lci.pPushConstantRanges=&push;
        check(vkCreatePipelineLayout(device,&lci,nullptr,&layout),"pipeline layout");
        std::ifstream shader(path,std::ios::binary|std::ios::ate);
        const std::streamoff bytes=shader.tellg();
        if(bytes<=0 || bytes%4) throw std::runtime_error("invalid shader file");
        shader.seekg(0);
        std::vector<uint32_t> spirv(static_cast<size_t>(bytes)/4);
        if(!shader.read(reinterpret_cast<char*>(spirv.data()),bytes)) throw std::runtime_error("shader read failed");
        VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mci.codeSize=static_cast<size_t>(bytes); mci.pCode=spirv.data();
        VkShaderModule module{};
        check(vkCreateShaderModule(device,&mci,nullptr,&module),"shader");
        VkComputePipelineCreateInfo pci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT; pci.stage.module=module; pci.stage.pName="main"; pci.layout=layout;
        check(vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&pci,nullptr,&pipeline),"pipeline");
        vkDestroyShaderModule(device,module,nullptr);
        VkDescriptorPoolSize poolsize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1};
        VkDescriptorPoolCreateInfo sci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        sci.maxSets=1; sci.poolSizeCount=1; sci.pPoolSizes=&poolsize;
        check(vkCreateDescriptorPool(device,&sci,nullptr,&set_pool),"set pool");
        VkDescriptorSetAllocateInfo sai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        sai.descriptorPool=set_pool; sai.descriptorSetCount=1; sai.pSetLayouts=&binding;
        check(vkAllocateDescriptorSets(device,&sai,&set),"set");
        VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpi.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; cpi.queueFamilyIndex=family;
        check(vkCreateCommandPool(device,&cpi,nullptr,&cmd_pool),"command pool");
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool=cmd_pool; cai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount=1;
        check(vkAllocateCommandBuffers(device,&cai,&cmd),"command buffer");
        std::cerr<<"via GPU: "<<properties.deviceName<<"\n";
    }
    ~Kernel() {
        vkDestroyCommandPool(device,cmd_pool,nullptr);
        vkDestroyDescriptorPool(device,set_pool,nullptr);
        vkDestroyPipeline(device,pipeline,nullptr);
        vkDestroyPipelineLayout(device,layout,nullptr);
        vkDestroyDescriptorSetLayout(device,binding,nullptr);
        vkDestroyDevice(device,nullptr);
        vkDestroyInstance(instance,nullptr);
    }
    void run(uint32_t w,uint32_t h,uint32_t radius,const std::vector<int>& disk,
             const uint8_t* free2d,const uint8_t* no_via,uint8_t* sites) {
        size_t n=size_t(w)*h, words=(n+3)/4;
        VkDeviceSize bytes=(3*words+disk.size())*4;
        if(bytes>properties.limits.maxStorageBufferRange || n>UINT32_MAX) throw std::runtime_error("via map exceeds probe limits");
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size=bytes; bci.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT; bci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        VkBuffer buffer{};
        check(vkCreateBuffer(device,&bci,nullptr,&buffer),"buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device,buffer,&req);
        VkPhysicalDeviceMemoryProperties types{};
        vkGetPhysicalDeviceMemoryProperties(physical,&types);
        const auto required=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t type=0;
        while(type<types.memoryTypeCount && (!(req.memoryTypeBits & (1u<<type)) ||
              (types.memoryTypes[type].propertyFlags & required)!=required)) type++;
        if(type==types.memoryTypeCount) throw std::runtime_error("no coherent host-visible memory");
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.memoryTypeIndex=type; mai.allocationSize=req.size;
        VkDeviceMemory memory{};
        check(vkAllocateMemory(device,&mai,nullptr,&memory),"memory");
        check(vkBindBufferMemory(device,buffer,memory,0),"bind");
        void* data=nullptr;
        check(vkMapMemory(device,memory,0,VK_WHOLE_SIZE,0,&data),"map");
        auto ptr=static_cast<uint32_t*>(data);
        ptr[3*words-1]=0; // Defined padding in the final packed result word.
        std::memcpy(ptr,free2d,n);
        std::memcpy(ptr+words,no_via,n);
        std::memcpy(ptr+2*words,sites,n);
        std::memcpy(ptr+3*words,disk.data(),4*disk.size());
        VkDescriptorBufferInfo info{buffer,0,bytes};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=set; write.dstBinding=0; write.descriptorCount=1;
        write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; write.pBufferInfo=&info;
        vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        check(vkResetCommandBuffer(cmd,0),"reset");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(vkBeginCommandBuffer(cmd,&begin),"begin");
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        uint32_t groups=static_cast<uint32_t>((words+63)/64);
        uint32_t gx=std::min(groups,properties.limits.maxComputeWorkGroupCount[0]);
        Shape shape{w,h,radius,static_cast<uint32_t>(disk.size()),static_cast<uint32_t>(words),gx};
        const uint32_t gy=(groups+gx-1)/gx;
        if(gy>properties.limits.maxComputeWorkGroupCount[1]) throw std::runtime_error("dispatch exceeds device limits");
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(shape),&shape);
        vkCmdDispatch(cmd,gx,gy,1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
        check(vkEndCommandBuffer(cmd),"end");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount=1; submit.pCommandBuffers=&cmd;
        check(vkQueueSubmit(queue,1,&submit,VK_NULL_HANDLE),"submit");
        check(vkQueueWaitIdle(queue),"wait");
        std::memcpy(sites,ptr+2*words,n);
        vkUnmapMemory(device,memory);
        vkDestroyBuffer(device,buffer,nullptr);
        vkFreeMemory(device,memory,nullptr);
    }
};
} // namespace via_probe
