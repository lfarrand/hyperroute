// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin.hpp"
#include "prices_spirv.hpp"
#include <level_zero/ze_api.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace kr::gpu;
void check(ze_result_t r,const char* operation) {
    if (r!=ZE_RESULT_SUCCESS) throw std::runtime_error(std::string(operation)+" failed ("+std::to_string(r)+")");
}
struct LevelZero {
    ze_context_handle_t context{};
    ze_device_handle_t device{};
    ze_command_queue_handle_t queue{};
    ze_command_list_handle_t list{};
    ze_fence_handle_t fence{};
    ze_module_handle_t module{};
    ze_kernel_handle_t kernel{};
    void *host_in{}, *host_out{}, *dev_in{}, *dev_out{};
    unsigned width{};
    bool used{};
    ze_driver_handle_t select(Device& result) {
        check(zeInit(ZE_INIT_FLAG_GPU_ONLY),"zeInit");
        unsigned n=0;
        check(zeDriverGet(&n,nullptr),"driver count");
        std::vector<ze_driver_handle_t> drivers(n);
        check(zeDriverGet(&n,drivers.data()),"drivers");
        ze_driver_handle_t selected{};
        bool integrated=true;
        uint64_t max_buffer=0;
        for (auto driver : drivers) {
            check(zeDeviceGet(driver,&n,nullptr),"device count");
            std::vector<ze_device_handle_t> devices(n);
            check(zeDeviceGet(driver,&n,devices.data()),"devices");
            for (auto candidate : devices) {
                ze_device_properties_t props{ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES};
                check(zeDeviceGetProperties(candidate,&props),"device properties");
                const bool shared=(props.flags&ZE_DEVICE_PROPERTY_FLAG_INTEGRATED)!=0;
                if (props.vendorId==0x8086 && props.type==ZE_DEVICE_TYPE_GPU && (!device || (integrated && !shared))) {
                    device=candidate; selected=driver; integrated=shared; max_buffer=props.maxMemAllocSize;
                    std::snprintf(result.name,sizeof(result.name),"%s",props.name);
                }
            }
        }
        if (!device) throw std::runtime_error("no Intel GPU");
        ze_driver_properties_t version{ZE_STRUCTURE_TYPE_DRIVER_PROPERTIES};
        check(zeDriverGetProperties(selected,&version),"driver properties");
        std::snprintf(result.driver,sizeof(result.driver),"Level Zero %u",version.driverVersion);
        // A driver without the extension leaves the ray structure at zero, and also its type of
        // answer: only a set bit is an answer.
        ze_device_raytracing_ext_properties_t rays{ZE_STRUCTURE_TYPE_DEVICE_RAYTRACING_EXT_PROPERTIES};
        ze_device_module_properties_t kernels{ZE_STRUCTURE_TYPE_DEVICE_MODULE_PROPERTIES,&rays};
        check(zeDeviceGetModuleProperties(device,&kernels),"module properties");
        auto& flags=result.flags;
        flags.unified_memory=flag(integrated);
        flags.max_buffer_bytes=max_buffer;
        if (rays.flags&ZE_DEVICE_RAYTRACING_EXT_FLAG_RAYQUERY) flags.ray_traversal=Flag::Yes;
        flags.int64=Flag::Yes;
        flags.atomics64=flag((kernels.flags&ZE_DEVICE_MODULE_FLAG_INT64_ATOMICS)!=0);
        flags.float64=flag((kernels.flags&ZE_DEVICE_MODULE_FLAG_FP64)!=0);
        return selected;
    }
    void init(unsigned capacity, const char* variant, Queue& result) {
        if (std::strcmp(variant,"level-zero-staged")!=0) throw std::runtime_error("unknown Level Zero variant");
        Device chosen;
        const auto selected=select(chosen);
        unsigned n=0;
        ze_context_desc_t cd{ZE_STRUCTURE_TYPE_CONTEXT_DESC};
        check(zeContextCreate(selected,&cd,&context),"context");
        check(zeDeviceGetCommandQueueGroupProperties(device,&n,nullptr),"queue group count");
        std::vector<ze_command_queue_group_properties_t> groups(n,{ZE_STRUCTURE_TYPE_COMMAND_QUEUE_GROUP_PROPERTIES});
        check(zeDeviceGetCommandQueueGroupProperties(device,&n,groups.data()),"queue groups");
        auto group=std::find_if(groups.begin(),groups.end(),[](const auto& g){return g.flags&ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COMPUTE;});
        if (group==groups.end()) throw std::runtime_error("no compute queue");
        ze_command_queue_desc_t qd{ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
        qd.ordinal=static_cast<unsigned>(group-groups.begin());
        qd.mode=ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
        check(zeCommandQueueCreate(context,device,&qd,&queue),"command queue");
        ze_command_list_desc_t ld{ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
        ld.commandQueueGroupOrdinal=qd.ordinal;
        check(zeCommandListCreate(context,device,&ld,&list),"command list");
        ze_fence_desc_t fd{ZE_STRUCTURE_TYPE_FENCE_DESC};
        check(zeFenceCreate(queue,&fd,&fence),"fence");
        ze_module_desc_t md{ZE_STRUCTURE_TYPE_MODULE_DESC};
        md.format=ZE_MODULE_FORMAT_IL_SPIRV;
        md.inputSize=sizeof(prices_spirv);
        md.pInputModule=prices_spirv;
        check(zeModuleCreate(context,device,&md,&module,nullptr),"SPIR-V module");
        ze_kernel_desc_t kd{ZE_STRUCTURE_TYPE_KERNEL_DESC};
        kd.pKernelName="prices";
        check(zeKernelCreate(module,&kd,&kernel),"price kernel");
        unsigned gy=1,gz=1;
        check(zeKernelSuggestGroupSize(kernel,capacity,1,1,&width,&gy,&gz),"workgroup width");
        check(zeKernelSetGroupSize(kernel,width,1,1),"workgroup size");
        ze_host_mem_alloc_desc_t hd{ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
        ze_device_mem_alloc_desc_t dd{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
        check(zeMemAllocHost(context,&hd,sizeof(Cell)*capacity,64,&host_in),"host input");
        check(zeMemAllocHost(context,&hd,sizeof(float)*capacity,64,&host_out),"host output");
        check(zeMemAllocDevice(context,&dd,sizeof(Cell)*capacity,64,device,&dev_in),"GPU input");
        check(zeMemAllocDevice(context,&dd,sizeof(float)*capacity,64,device,&dev_out),"GPU output");
        check(zeKernelSetArgumentValue(kernel,0,sizeof(dev_in),&dev_in),"input binding");
        check(zeKernelSetArgumentValue(kernel,1,sizeof(dev_out),&dev_out),"output binding");
        result.input=static_cast<Cell*>(host_in); result.output=static_cast<float*>(host_out);
    }
    bool submit(unsigned n,float pressure) {
        if (used && (zeFenceReset(fence)!=ZE_RESULT_SUCCESS || zeCommandListReset(list)!=ZE_RESULT_SUCCESS)) return false;
        used=true;
        ze_group_count_t groups{(n+width-1)/width,1,1};
        return zeKernelSetArgumentValue(kernel,2,sizeof(n),&n)==ZE_RESULT_SUCCESS &&
            zeKernelSetArgumentValue(kernel,3,sizeof(pressure),&pressure)==ZE_RESULT_SUCCESS &&
            zeCommandListAppendMemoryCopy(list,dev_in,host_in,sizeof(Cell)*n,nullptr,0,nullptr)==ZE_RESULT_SUCCESS &&
            zeCommandListAppendBarrier(list,nullptr,0,nullptr)==ZE_RESULT_SUCCESS &&
            zeCommandListAppendLaunchKernel(list,kernel,&groups,nullptr,0,nullptr)==ZE_RESULT_SUCCESS &&
            zeCommandListAppendBarrier(list,nullptr,0,nullptr)==ZE_RESULT_SUCCESS &&
            zeCommandListAppendMemoryCopy(list,host_out,dev_out,sizeof(float)*n,nullptr,0,nullptr)==ZE_RESULT_SUCCESS &&
            zeCommandListClose(list)==ZE_RESULT_SUCCESS &&
            zeCommandQueueExecuteCommandLists(queue,1,&list,fence)==ZE_RESULT_SUCCESS;
    }
    int poll() {
        auto r=zeFenceQueryStatus(fence);
        return r==ZE_RESULT_SUCCESS ? 1 : (r==ZE_RESULT_NOT_READY ? 0 : -1);
    }
    ~LevelZero() {
        if (queue) zeCommandQueueSynchronize(queue,UINT64_MAX);
        if (list) zeCommandListDestroy(list);
        if (fence) zeFenceDestroy(fence);
        if (kernel) zeKernelDestroy(kernel);
        if (module) zeModuleDestroy(module);
        for (void* p : {dev_out,dev_in,host_out,host_in}) if (p) zeMemFree(context,p);
        if (queue) zeCommandQueueDestroy(queue);
        if (context) zeContextDestroy(context);
    }
};
}
HR_GPU_MODULE(LevelZero)
