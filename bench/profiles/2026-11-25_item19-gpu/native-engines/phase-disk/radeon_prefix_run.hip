// SPDX-License-Identifier: AGPL-3.0-or-later
#include <hip/hip_runtime.h>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include "prefix_search.hip.hpp"

namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}
void checked(hipError_t status) {
    if (status != hipSuccess) throw std::runtime_error(hipGetErrorString(status));
}
struct Buffer {
    unsigned* data = nullptr;
    size_t size = 0;
    void reserve(size_t bytes) {
        if (size >= bytes) return;
        unsigned* next = nullptr;
        checked(hipMalloc(&next, bytes));
        if (data) checked(hipFree(data));
        data = next;
        size = bytes;
    }
    ~Buffer() { if (data) hipFree(data); }
};
struct State {
    Buffer packet, raw, heap, result;
    hipEvent_t events[3]{};
    State() {
        int index;
        hipDeviceProp_t device{};
        checked(hipGetDevice(&index));
        checked(hipGetDeviceProperties(&device,index));
        std::fprintf(stderr,"hr_prefix_device %s %s\n",device.name,device.gcnArchName);
        if (std::string(device.name) != "AMD Radeon RX 9070 XT" ||
            std::string(device.gcnArchName).find("gfx1201") != 0)
            throw std::runtime_error("unexpected Radeon device");
        for (auto& event : events) checked(hipEventCreate(&event));
    }
    ~State() { for (auto event : events) if (event) hipEventDestroy(event); }
};
}

extern "C" __declspec(dllexport) int hr_prefix_run(const unsigned* input, size_t bytes, size_t dense,
                                                   unsigned* output, double* times) {
    try {
        auto start = Clock::now();
        static State state;
        constexpr size_t capacity = 1024;
        state.packet.reserve(bytes);
        state.raw.reserve(dense);
        state.heap.reserve(8 * (1024 + 11 * capacity));
        state.result.reserve(4 * (2 + (73 + 12) * capacity));
        times[0] = elapsed(start);
        start = Clock::now();
        checked(hipMemcpy(state.packet.data, input, bytes, hipMemcpyHostToDevice));
        times[1] = elapsed(start);
        start = Clock::now();
        checked(hipEventRecord(state.events[0], nullptr));
        decode_planes<<<input[0], 64>>>(state.packet.data, state.raw.data);
        checked(hipGetLastError());
        checked(hipEventRecord(state.events[1], nullptr));
        run_patch<<<1, 1>>>(state.raw.data, reinterpret_cast<PrefixKey*>(state.heap.data), state.result.data);
        checked(hipGetLastError());
        checked(hipEventRecord(state.events[2], nullptr));
        checked(hipMemcpy(output, state.result.data, 8, hipMemcpyDeviceToHost));
        times[2] = elapsed(start);
        if (output[0] > capacity || output[1] > 6) throw std::runtime_error("invalid device prefix");
        start = Clock::now();
        const size_t count = output[0];
        if (count) {
            checked(hipMemcpy(output+2, state.result.data+2, 4*73*count, hipMemcpyDeviceToHost));
            checked(hipMemcpy(output+2+73*capacity, state.result.data+2+73*capacity, 4*12*count, hipMemcpyDeviceToHost));
        }
        float decode_ms, search_ms;
        checked(hipEventElapsedTime(&decode_ms, state.events[0], state.events[1]));
        checked(hipEventElapsedTime(&search_ms, state.events[1], state.events[2]));
        times[3] = elapsed(start);
        times[4] = 1000.0 * decode_ms;
        times[5] = 1000.0 * search_ms;
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "hr_prefix_failure %s\n", error.what());
        return 1;
    }
}
