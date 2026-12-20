// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <hip/hip_runtime.h>
#include "replay.hpp"
#include <cstdio>

namespace {
__global__ void price_squares(const squares::Input* inputs, uint4 params, unsigned* output) {
    const unsigned tid = blockIdx.x * blockDim.x + threadIdx.x;
    const unsigned square = tid / 16, lane = tid % 16, bit = 1u << lane;
    float price = __uint_as_float(0x7f800000u);
    if (square < params.w) {
        const auto& s = inputs[square];
        const unsigned sc = s.cell[lane], owner = sc & 0x0fffffffu;
        const bool track = !(sc & 0x10000000u) && (owner == params.x || owner == 0x0fffffffu);
        const unsigned occ = s.occupancy[lane];
        if ((s.active & bit) && ((s.terminals & bit) || track) && !(params.y && occ)) {
            const float h = 1.0f + __uint_as_float(s.history[lane]);
            price = params.y ? h : h * (1.0f + __uint_as_float(params.z) * float(occ));
            if (price <= 1.0f) price = 1.0f;
        }
    }
    for (int offset = 8; offset; offset /= 2)
        price = fminf(price, __shfl_xor(price, offset, 16));
    if (!lane && square < params.w) output[square] = __float_as_uint(price);
}

void require(hipError_t status) {
    if (status != hipSuccess) throw std::runtime_error(hipGetErrorString(status));
}

template <typename T> struct Buffer {
    T* ptr = nullptr;
    explicit Buffer(std::size_t n) { require(hipMalloc(&ptr, n * sizeof(T))); }
    Buffer(const Buffer&) = delete;
    ~Buffer() { (void)hipFree(ptr); }
};
}

int main(int argc, char** argv) {
    try {
        if (argc < 2) throw std::runtime_error("usage: check-hip BUILD.bin ...");
        int count = 0, ordinal = 0;
        require(hipGetDeviceCount(&count));
        hipDeviceProp_t props{};
        for (; ordinal < count; ++ordinal) {
            require(hipGetDeviceProperties(&props, ordinal));
            if (!props.integrated && std::string(props.gcnArchName).starts_with("gfx1201")) break;
        }
        if (ordinal == count) throw std::runtime_error("RX 9070 XT target unavailable");
        require(hipSetDevice(ordinal));
        for (int i = 1; i < argc; ++i) {
            const auto batch = squares::load(argv[i]);
            const auto n = batch.input.size();
            Buffer<squares::Input> inputs(n);
            Buffer<unsigned> outputs(n);
            require(hipMemcpy(inputs.ptr, batch.input.data(), n*sizeof(squares::Input), hipMemcpyHostToDevice));
            const auto& p = batch.params;
            price_squares<<<(n+7)/8,128>>>(inputs.ptr, make_uint4(p[0],p[1],p[2],p[3]), outputs.ptr);
            require(hipGetLastError());
            std::vector<unsigned> result(n);
            require(hipMemcpy(result.data(), outputs.ptr, n*sizeof(unsigned), hipMemcpyDeviceToHost));
            if (result != batch.expected) throw std::runtime_error(std::string("HIP square differs in ") + argv[i]);
            std::printf("%s %zu bitwise matches on %s\n", argv[i], n, props.name);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
