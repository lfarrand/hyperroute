// SPDX-License-Identifier: AGPL-3.0-or-later
// HIP and CUDA compile this TU with their native device compiler. The stream API has
// matching operations on both platforms. Host staging is page-locked for asynchronous DMA.
#include "plugin.hpp"
#include <cstring>
#include <stdexcept>
#include <string>
#ifndef _WIN32
#include <unistd.h>
#endif
#ifdef __HIPCC__
#include <hip/hip_runtime.h>
#define GPU(name) hip##name
using Properties = hipDeviceProp_t;
#else
#include <cuda_runtime.h>
#define GPU(name) cuda##name
using Properties = cudaDeviceProp;
#endif

namespace {
using namespace kr::gpu;
__global__ void prices(const Cell* cells, float* result, unsigned count, float pressure) {
    const unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i >= count) return;
    const float base=1.0f+cells[i].history;
    const unsigned occ=cells[i].occupancy;
    result[i]=occ==0 ? base : base*(1.0f+pressure*static_cast<float>(occ));
}
void check(GPU(Error_t) status, const char* op) {
    if (status!=GPU(Success)) throw std::runtime_error(std::string(op)+": "+GPU(GetErrorString)(status));
}
struct Stream {
#ifdef __HIPCC__
    bool mapped = false;
#else
    static constexpr bool mapped = false;
#endif
    int ordinal=-1;
    GPU(Stream_t) stream{};
    GPU(Event_t) done{};
    Cell *host_in{}, *dev_in{};
    float *host_out{}, *dev_out{};
#ifdef KR_NATIVE_GPU_PROFILE
    hipEvent_t marks[4]{};
    unsigned launches{}, samples{};
    bool sample_pending{};
    double upload_ms{}, kernel_ms{}, download_ms{};
    bool collect_sample() {
        if (!sample_pending) return true;
        float upload = 0, kernel = 0, download = 0;
        if (hipEventElapsedTime(&kernel,marks[1],marks[2]) != hipSuccess) return false;
        if (!mapped && (hipEventElapsedTime(&upload,marks[0],marks[1]) != hipSuccess ||
                        hipEventElapsedTime(&download,marks[2],marks[3]) != hipSuccess)) return false;
        upload_ms += upload;
        kernel_ms += kernel;
        download_ms += download;
        ++samples;
        sample_pending = false;
        return true;
    }
#endif
    Properties select(Device& device) {
        int count=0;
        check(GPU(GetDeviceCount)(&count),"enumerate");
        Properties best{};
        for (int i=0; i<count; ++i) {
            Properties candidate{};
            if (GPU(GetDeviceProperties)(&candidate,i)!=GPU(Success)) continue;
            if (ordinal<0 || candidate.integrated<best.integrated ||
                (candidate.integrated==best.integrated && candidate.totalGlobalMem>best.totalGlobalMem)) {
                ordinal=i; best=candidate;
            }
        }
        if (ordinal<0) throw std::runtime_error("no compatible GPU");
        std::snprintf(device.name,sizeof(device.name),"%s",best.name);
        int version=0;
        check(GPU(DriverGetVersion)(&version),"read driver version");
        auto& flags=device.flags;
        flags.unified_memory=flag(best.integrated!=0);
        // Neither API states a limit for one buffer.
        flags.max_buffer_bytes=best.totalGlobalMem;
        flags.int64=Flag::Yes;
        int timeout=0;
#ifdef __HIPCC__
        timeout=best.kernelExecTimeoutEnabled;
#else
        check(cudaDeviceGetAttribute(&timeout,cudaDevAttrKernelExecTimeout,ordinal),"read watchdog");
#endif
        flags.watchdog=flag(timeout!=0);
#ifdef _WIN32
        // The default of Windows (TdrDelay). Item 202 limits each dispatch to it.
        if (timeout) flags.watchdog_ms=2000;
#else
        // WSL uses the Windows driver. Windows has a watchdog, but HIP reports none there.
        if (!timeout && access("/dev/dxg",F_OK)==0) flags.watchdog=Flag::Unknown;
#endif
#ifdef __HIPCC__
        std::snprintf(device.driver,sizeof(device.driver),"HIP %d",version);
        flags.ray_traversal=amd_ray_traversal(best.gcnArchName);
        flags.atomics64=flag(best.arch.hasGlobalInt64Atomics!=0);
        flags.float64=flag(best.arch.hasDoubles!=0);
#else
        // Each device that CUDA supports has both. CUDA has no query for ray hardware.
        std::snprintf(device.driver,sizeof(device.driver),"CUDA %d",version);
        flags.atomics64=Flag::Yes;
        flags.float64=Flag::Yes;
#endif
        return best;
    }
    void init(unsigned capacity, const char* variant, Queue& q) {
        Device device;
        [[maybe_unused]] const Properties best=select(device);
#ifdef __HIPCC__
        mapped = std::strcmp(variant, "hip-mapped") == 0;
        if (!mapped && std::strcmp(variant, "hip-staged") != 0) throw std::runtime_error("unknown HIP variant");
#else
        if (std::strcmp(variant, "cuda-staged") != 0) throw std::runtime_error("unknown CUDA variant");
#endif
        check(GPU(SetDevice)(ordinal),"select GPU");
        check(GPU(StreamCreateWithFlags)(&stream,GPU(StreamNonBlocking)),"create stream");
#ifdef KR_NATIVE_GPU_PROFILE
        for (auto& event : marks) check(hipEventCreate(&event),"create profiling event");
#endif
        unsigned event_flags = GPU(EventDisableTiming);
#ifdef __HIPCC__
        if (mapped && !best.canMapHostMemory) throw std::runtime_error("GPU cannot map host memory");
        // Host reads the result after polling the completion event.
        if (mapped) event_flags |= hipEventReleaseToSystem;
#endif
        check(GPU(EventCreateWithFlags)(&done,event_flags),"create event");
#ifdef __HIPCC__
        const unsigned flags = mapped ? hipHostMallocMapped | hipHostMallocCoherent : hipHostMallocDefault;
        check(hipHostMalloc(reinterpret_cast<void**>(&host_in),sizeof(Cell)*capacity,flags),"allocate pinned input");
        check(hipHostMalloc(reinterpret_cast<void**>(&host_out),sizeof(float)*capacity,flags),"allocate pinned output");
        if (mapped) {
            check(hipHostGetDevicePointer(reinterpret_cast<void**>(&dev_in),host_in,0),"map input");
            check(hipHostGetDevicePointer(reinterpret_cast<void**>(&dev_out),host_out,0),"map output");
        }
#else
        check(cudaMallocHost(reinterpret_cast<void**>(&host_in),sizeof(Cell)*capacity),"allocate pinned input");
        check(cudaMallocHost(reinterpret_cast<void**>(&host_out),sizeof(float)*capacity),"allocate pinned output");
#endif
        if (!mapped) {
            check(GPU(Malloc)(reinterpret_cast<void**>(&dev_in),sizeof(Cell)*capacity),"allocate GPU input");
            check(GPU(Malloc)(reinterpret_cast<void**>(&dev_out),sizeof(float)*capacity),"allocate GPU output");
        }
        q.input=host_in; q.output=host_out;
    }
    bool submit(unsigned n, float pressure) {
        if (GPU(SetDevice)(ordinal)!=GPU(Success)) return false;
#ifdef KR_NATIVE_GPU_PROFILE
        const bool sample = launches++ % 32 == 0;
        if (sample && !mapped && hipEventRecord(marks[0],stream) != hipSuccess) return false;
#endif
        if (!mapped && GPU(MemcpyAsync)(dev_in,host_in,n*sizeof(Cell),GPU(MemcpyHostToDevice),stream)!=GPU(Success)) return false;
#ifdef KR_NATIVE_GPU_PROFILE
        if (sample && hipEventRecord(marks[1],stream) != hipSuccess) return false;
#endif
        prices<<<(n+255)/256,256,0,stream>>>(dev_in,dev_out,n,pressure);
        if (GPU(GetLastError)() != GPU(Success)) return false;
#ifdef KR_NATIVE_GPU_PROFILE
        if (sample && hipEventRecord(marks[2],stream) != hipSuccess) return false;
#endif
        if (!mapped && GPU(MemcpyAsync)(host_out,dev_out,n*sizeof(float),GPU(MemcpyDeviceToHost),stream) != GPU(Success))
            return false;
#ifdef KR_NATIVE_GPU_PROFILE
        if (sample && !mapped && hipEventRecord(marks[3],stream) != hipSuccess) return false;
        sample_pending = sample;
#endif
        return GPU(EventRecord)(done,stream) == GPU(Success);
    }
    int poll() {
        if (GPU(SetDevice)(ordinal)!=GPU(Success)) return -1;
        const auto status=GPU(EventQuery)(done);
#ifdef KR_NATIVE_GPU_PROFILE
        if (status == GPU(Success) && !collect_sample()) return -1;
#endif
        return status==GPU(Success) ? 1 : (status==GPU(ErrorNotReady) ? 0 : -1);
    }
    ~Stream() {
        if (ordinal<0) return;
        (void)GPU(SetDevice)(ordinal);
        if (stream) (void)GPU(StreamSynchronize)(stream);
#ifdef KR_NATIVE_GPU_PROFILE
        const bool complete = collect_sample();
        if (launches) std::fprintf(stderr,"native HIP device launches=%u samples=%u upload_ms=%.6f kernel_ms=%.6f download_ms=%.6f complete=%d\n",
                     launches,samples,upload_ms,kernel_ms,download_ms,static_cast<int>(complete));
        for (auto event : marks) if (event) (void)hipEventDestroy(event);
#endif
        if (!mapped && dev_out) (void)GPU(Free)(dev_out);
        if (!mapped && dev_in) (void)GPU(Free)(dev_in);
#ifdef __HIPCC__
        if (host_out) (void)hipHostFree(host_out);
        if (host_in) (void)hipHostFree(host_in);
#else
        if (host_out) (void)cudaFreeHost(host_out);
        if (host_in) (void)cudaFreeHost(host_in);
#endif
        if (done) (void)GPU(EventDestroy)(done);
        if (stream) (void)GPU(StreamDestroy)(stream);
    }
};
}
HR_GPU_MODULE(Stream)
