// SPDX-License-Identifier: AGPL-3.0-or-later
// HIP and CUDA compile this TU with their native device compiler. The stream API has
// matching operations on both platforms. Host staging is page-locked for asynchronous DMA.
#include "plugin.hpp"
#include <stdexcept>
#include <string>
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
    int ordinal=-1;
    GPU(Stream_t) stream{};
    GPU(Event_t) done{};
    Cell *host_in{}, *dev_in{};
    float *host_out{}, *dev_out{};
    void init(unsigned capacity, Queue& q) {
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
        check(GPU(SetDevice)(ordinal),"select GPU");
        check(GPU(StreamCreateWithFlags)(&stream,GPU(StreamNonBlocking)),"create stream");
        check(GPU(EventCreateWithFlags)(&done,GPU(EventDisableTiming)),"create event");
#ifdef __HIPCC__
        check(hipHostMalloc(reinterpret_cast<void**>(&host_in),sizeof(Cell)*capacity),"allocate pinned input");
        check(hipHostMalloc(reinterpret_cast<void**>(&host_out),sizeof(float)*capacity),"allocate pinned output");
#else
        check(cudaMallocHost(reinterpret_cast<void**>(&host_in),sizeof(Cell)*capacity),"allocate pinned input");
        check(cudaMallocHost(reinterpret_cast<void**>(&host_out),sizeof(float)*capacity),"allocate pinned output");
#endif
        check(GPU(Malloc)(reinterpret_cast<void**>(&dev_in),sizeof(Cell)*capacity),"allocate GPU input");
        check(GPU(Malloc)(reinterpret_cast<void**>(&dev_out),sizeof(float)*capacity),"allocate GPU output");
        q.integrated=best.integrated!=0;
        q.input=host_in; q.output=host_out;
        std::snprintf(q.device,sizeof(q.device),"%s",best.name);
    }
    bool submit(unsigned n, float pressure) {
        if (GPU(SetDevice)(ordinal)!=GPU(Success) ||
            GPU(MemcpyAsync)(dev_in,host_in,n*sizeof(Cell),GPU(MemcpyHostToDevice),stream)!=GPU(Success)) return false;
        prices<<<(n+255)/256,256,0,stream>>>(dev_in,dev_out,n,pressure);
        return GPU(GetLastError)()==GPU(Success) &&
               GPU(MemcpyAsync)(host_out,dev_out,n*sizeof(float),GPU(MemcpyDeviceToHost),stream)==GPU(Success) &&
               GPU(EventRecord)(done,stream)==GPU(Success);
    }
    int poll() {
        if (GPU(SetDevice)(ordinal)!=GPU(Success)) return -1;
        const auto status=GPU(EventQuery)(done);
        return status==GPU(Success) ? 1 : (status==GPU(ErrorNotReady) ? 0 : -1);
    }
    ~Stream() {
        if (ordinal<0) return;
        (void)GPU(SetDevice)(ordinal);
        if (stream) (void)GPU(StreamSynchronize)(stream);
        if (dev_out) (void)GPU(Free)(dev_out);
        if (dev_in) (void)GPU(Free)(dev_in);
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
extern "C" HR_GPU_EXPORT bool hr_open_gpu_v1(unsigned n, kr::gpu::Queue* q, char* error, unsigned size) noexcept {
    return kr::gpu::open_driver<Stream>(n,q,error,size);
}
