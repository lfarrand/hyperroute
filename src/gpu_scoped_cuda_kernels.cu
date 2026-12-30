// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_scoped_intel_cuda.hpp"

#include <cuda_runtime.h>
#include <climits>
#include <stdexcept>

namespace kr::scoped_gpu::detail {
namespace {
__device__ Word product(Word a, Word b) {
    const bool negative = (a < 0) != (b < 0);
    const auto x = a < 0 ? 0ULL - a : static_cast<unsigned long long>(a);
    const auto y = b < 0 ? 0ULL - b : static_cast<unsigned long long>(b);
    const auto limit = 0x7fffffffffffffffULL + negative;
    if (__umul64hi(x, y) || x * y > limit) return negative ? INT64_MIN : INT64_MAX;
    return a * b;
}

__device__ Word add(Word a, Word b) {
    if (b > 0 && a > INT64_MAX - b) return INT64_MAX;
    if (b < 0 && a < INT64_MIN - b) return INT64_MIN;
    return a + b;
}

constexpr unsigned full = 0xffffffffu;
__global__ void score_rows(Word* data, Params p) {
    const unsigned local = blockIdx.x * blockDim.x + threadIdx.x;
    const unsigned i = p.range.begin + local;
    if (!i) data[8] = warpSize;
    const Word* row = data + 9 + 8 * (local < p.range.count ? i : 0);
    const bool valid = local < p.range.count;
    const bool legal = valid && (p.phase != layer || row[5]);
    Word score = 0;
    const unsigned terms = p.phase == escape ? 8 : p.phase == mis ? 7 : 5;
    // A warp skips any cost column that is zero in all its legal rows.
    for (unsigned j = 0; j < terms; ++j) {
        Word v = legal ? row[j] : 0;
        if (!__ballot_sync(full, v != 0)) continue;
        if (p.phase == escape && (j == 0 || j == 5)) {
            int unit = j ? 1000000 : 1000;
            v = v / unit + (v % unit >= unit / 2);
        }
        score = add(score, product(v, data[j]));
    }
    if (valid) data[9 + 8 * p.n + i] = legal ? score : INT64_MAX / 4;
}

// One warp scans a CSR row. Mark reads states and writes picks. Retire reads
// picks and writes only its own state, so there are no peer write races.
__global__ void mis_round(Word* data, Params p) {
    unsigned lane = threadIdx.x % 32;
    unsigned local = (blockIdx.x * blockDim.x + threadIdx.x) / 32;
    if (local >= p.range.count) return;
    unsigned i = p.range.begin + local;
    Word* scores = data + 9 + 8 * p.n;
    Word* state = scores + p.n;
    Word* picks = state + p.n;
    Word* offsets = picks + p.n;
    unsigned blocked = 0;
    for (unsigned e = offsets[i] + lane; e < offsets[i + 1]; e += 32) {
        unsigned j = data[e];
        if (p.phase == mark)
            blocked |= !state[j] && (scores[j] > scores[i] || (scores[j] == scores[i] && j < i));
        else
            blocked |= picks[j] != 0;
    }
    for (unsigned d = 16; d; d >>= 1)
        blocked |= __shfl_xor_sync(full, blocked, d);
    if (lane == 0) {
        if (p.phase == mark)
            picks[i] = !state[i] && !blocked;
        else if (!state[i])
            state[i] = picks[i] ? 1 : blocked ? -1 : 0;
    }
}

void check(cudaError_t status) {
    if (status != cudaSuccess) throw std::runtime_error(cudaGetErrorString(status));
}
struct DeviceBuffer {
    Word* ptr = nullptr;
    ~DeviceBuffer() {
        if (ptr) cudaFree(ptr);
    }
};
struct RestoreDevice {
    int previous;
    ~RestoreDevice() { cudaSetDevice(previous); }
};
} // namespace

std::string run_cuda(Job& job, const Options& opt, Report& report) {
    int count = 0;
    if (cudaGetDeviceCount(&count) != cudaSuccess || !count) return "no_valid_adapter";
    int previous = 0;
    check(cudaGetDevice(&previous));
    RestoreDevice restore{previous};
    for (int i = 0; i < count; ++i) {
        cudaDeviceProp prop{};
        if (cudaGetDeviceProperties(&prop, i) != cudaSuccess || prop.warpSize != 32 ||
            (prop.major != 8 && !(prop.major == 9 && prop.minor == 0)) ||
            (!opt.device_name.empty() && opt.device_name != prop.name))
            continue;
        check(cudaSetDevice(i));
        report.device_name = prop.name;
        report.default_width = prop.warpSize;
        int driver = 0;
        check(cudaDriverGetVersion(&driver));
        report.driver_version = driver;
        std::size_t free_bytes, total;
        check(cudaMemGetInfo(&free_bytes, &total));
        if (free_bytes < job.bytes()) return "memory_limit";
        DeviceBuffer buffer;
        check(cudaMalloc(&buffer.ptr, job.bytes()));
        check(cudaMemcpy(buffer.ptr, job.data.data(), job.bytes(), cudaMemcpyHostToDevice));
        return rounds(job, [&](Phase phase) {
            for (Range r : job.ranges) {
                Params p{phase, job.n, r};
                if (phase < mark)
                    score_rows<<<(r.count + 127) / 128, 128>>>(buffer.ptr, p);
                else
                    mis_round<<<(r.count + 3) / 4, 128>>>(buffer.ptr, p);
                check(cudaGetLastError());
            }
            if (phase == mark) return;
            if (phase != retire)
                check(cudaMemcpy(job.data.data() + 8, buffer.ptr + 8, sizeof(Word), cudaMemcpyDeviceToHost));
            auto offset = phase == retire ? job.states() : job.scores();
            check(cudaMemcpy(job.data.data() + offset, buffer.ptr + offset, job.n * sizeof(Word),
                             cudaMemcpyDeviceToHost));
        });
    }
    return "no_valid_adapter";
}
} // namespace kr::scoped_gpu::detail
