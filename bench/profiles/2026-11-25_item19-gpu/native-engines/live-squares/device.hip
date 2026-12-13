// SPDX-License-Identifier: AGPL-3.0-or-later
#define HR_SQUARE_DEVICE
#include "device.hpp"
#include <hip/hip_runtime.h>
#include <cstring>
#include <cstdlib>
#include <initializer_list>
#include <memory>
using namespace live_squares;

namespace {
#include "hip_kernel.hpp"
struct Hip {
    hipStream_t stream{};
    hipEvent_t done{}, start{}, uploaded{}, kernel{};
    Input* host_input{};
    Input* input{};
    Word* host_output{};
    Word* output{};
    ~Hip() {
        if (stream) (void)hipStreamSynchronize(stream);
        for (auto event : {done,start,uploaded,kernel}) if (event) (void)hipEventDestroy(event);
        if (input) (void)hipFree(input);
        if (output) (void)hipFree(output);
        if (host_input) (void)hipHostFree(host_input);
        if (host_output) (void)hipHostFree(host_output);
        if (stream) (void)hipStreamDestroy(stream);
    }
};
}

bool square_open(Device* d) {
    auto h = std::make_unique<Hip>();
    int count = 0, id = 0;
    if (hipGetDeviceCount(&count) != hipSuccess) return false;
    for (; id < count; ++id) {
        hipDeviceProp_t props{};
        if (hipGetDeviceProperties(&props,id) != hipSuccess) return false;
        if (!props.integrated && std::strncmp(props.gcnArchName,"gfx1201",7)==0) break;
    }
    const bool clock = std::getenv("HR_SQUARE_CLOCK") != nullptr;
    if (id == count || hipSetDevice(id) != hipSuccess ||
        hipStreamCreateWithFlags(&h->stream,hipStreamNonBlocking) != hipSuccess ||
        hipEventCreateWithFlags(&h->done,clock ? hipEventDefault : hipEventDisableTiming) != hipSuccess ||
        (clock && (hipEventCreate(&h->start) != hipSuccess || hipEventCreate(&h->uploaded) != hipSuccess ||
                   hipEventCreate(&h->kernel) != hipSuccess)) ||
        hipHostMalloc(&h->host_input,capacity*sizeof(Input)) != hipSuccess ||
        hipHostMalloc(&h->host_output,capacity*sizeof(Word)) != hipSuccess ||
        hipMalloc(&h->input,capacity*sizeof(Input)) != hipSuccess ||
        hipMalloc(&h->output,capacity*sizeof(Word)) != hipSuccess) return false;
    *d = {h.get(),h->host_input,h->host_output};
    h.release();
    return true;
}
void square_close(Device* d) {
    delete static_cast<Hip*>(d->handle);
    *d = {};
}
bool square_submit(Device* d, unsigned n, unsigned net, unsigned hard, float pressure) {
    auto& h = *static_cast<Hip*>(d->handle);
    if (h.start && hipEventRecord(h.start,h.stream) != hipSuccess) return false;
    if (hipMemcpyAsync(h.input,h.host_input,n*sizeof(Input),hipMemcpyHostToDevice,h.stream) != hipSuccess) return false;
    if (h.uploaded && hipEventRecord(h.uploaded,h.stream) != hipSuccess) return false;
    unsigned bits;
    std::memcpy(&bits,&pressure,sizeof(bits));
    price_squares<<<(n+7)/8,128,0,h.stream>>>(h.input,make_uint4(net,hard,bits,n),h.output);
    return hipGetLastError() == hipSuccess &&
           (!h.kernel || hipEventRecord(h.kernel,h.stream) == hipSuccess) &&
           hipMemcpyAsync(h.host_output,h.output,n*sizeof(Word),hipMemcpyDeviceToHost,h.stream) == hipSuccess &&
           hipEventRecord(h.done,h.stream) == hipSuccess;
}
int square_poll(Device* d) {
    auto status = hipEventQuery(static_cast<Hip*>(d->handle)->done);
    if (status == hipErrorNotReady) return 0;
    return status == hipSuccess ? 1 : -1;
}
bool square_times(Device* d, float out[3]) {
    auto& h = *static_cast<Hip*>(d->handle);
    return hipEventElapsedTime(out, h.start, h.uploaded) == hipSuccess &&
           hipEventElapsedTime(out+1, h.uploaded, h.kernel) == hipSuccess &&
           hipEventElapsedTime(out+2, h.kernel, h.done) == hipSuccess;
}
bool square_wait(Device* d) {
    return hipEventSynchronize(static_cast<Hip*>(d->handle)->done) == hipSuccess;
}
