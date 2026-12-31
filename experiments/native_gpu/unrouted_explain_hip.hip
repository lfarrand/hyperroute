// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/unrouted_explain_gpu.hpp"

#include <hip/hip_runtime.h>

namespace kr::explain {
namespace {

// Each block owns disjoint slices. Only the queue insertion order depends on
// scheduling. No predecessor, witness order or priority is inferred from it.
__global__ void explain_kernel(const detail::Job* jobs, const unsigned* input, unsigned* scratch, unsigned* output) {
    const auto j = jobs[blockIdx.x];
    const unsigned lane = threadIdx.x;
    const auto* offsets = input + j.input;
    const auto* edges = offsets + j.vertices + 1;
    const auto* flags = edges + j.edges;
    const auto* occupied = flags + j.vertices;
    const auto* slots = occupied + j.path;
    auto* seen = scratch + j.scratch;
    auto* queue = seen + j.vertices;
    auto* row = output + j.output;
    __shared__ unsigned tail, reached;
    if (lane == 0) {
        tail = reached = 0;
        row[1] = 0;
        row[2] = j.path;
    }
    for (unsigned i = lane; i < j.nets; i += blockDim.x)
        row[3 + i] = 0;
    __syncthreads();
    for (unsigned i = lane; i < j.vertices; i += blockDim.x) {
        seen[i] = flags[i] & Pad::source;
        if (seen[i]) queue[atomicAdd(&tail, 1u)] = i;
    }
    for (unsigned i = lane; i < j.path; i += blockDim.x) {
        if (occupied[i]) {
            atomicAdd(row + 1, 1u);
            atomicMin(row + 2, i);
        }
    }
    for (unsigned i = lane; i < j.hits; i += blockDim.x)
        atomicAdd(row + 3 + slots[i], 1u);
    __syncthreads();

    unsigned first = 0;
    while (first < tail && !reached) {
        const unsigned end = tail;
        __syncthreads(); // snapshot the whole frontier before any appends
        for (unsigned i = first + lane; i < end; i += blockDim.x) {
            const unsigned v = queue[i];
            if (flags[v] & Pad::target) atomicExch(&reached, 1u);
            for (auto e = offsets[v]; e < offsets[v + 1]; ++e) {
                const auto next = edges[e];
                if (!atomicCAS(seen + next, 0u, 1u)) queue[atomicAdd(&tail, 1u)] = next;
            }
        }
        first = end;
        __syncthreads();
    }
    if (lane == 0) row[0] = reached;
}

// Retain one allocation per submitting thread. A change of device invalidates
// the previous arena. No prior contents are required, even for empty graphs.
struct Arena {
    void* data = nullptr;
    std::size_t bytes = 0;
    int device = -1;
    ~Arena() {
        if (data) (void)hipFree(data);
    }
    bool reserve(int id, std::size_t n) {
        if (id == device && n <= bytes) return true;
        if (data && hipFree(data) != hipSuccess) return false;
        data = nullptr;
        bytes = 0;
        if (hipMalloc(&data, n) != hipSuccess) return false;
        bytes = n;
        device = id;
        return true;
    }
};

} // namespace

Fallback hip_batch(const std::vector<detail::Job>& jobs, const std::vector<unsigned>& input, unsigned scratch,
                   std::vector<unsigned>& output, bool poison) {
    int id;
    if (hipGetDevice(&id) != hipSuccess) return Fallback::unavailable;
    const auto job_bytes = jobs.size() * sizeof(detail::Job);
    const auto bytes = job_bytes + (input.size() + scratch + output.size()) * sizeof(unsigned);
    thread_local Arena arena;
    if (!arena.reserve(id, bytes) || (poison && hipMemset(arena.data, 0xa5, bytes) != hipSuccess))
        return Fallback::dispatch_failed;
    auto* work = static_cast<detail::Job*>(arena.data);
    auto* in = reinterpret_cast<unsigned*>(work + jobs.size());
    auto* temp = in + input.size();
    auto* out = temp + scratch;
    if (hipMemcpy(work, jobs.data(), job_bytes, hipMemcpyHostToDevice) != hipSuccess ||
        hipMemcpy(in, input.data(), input.size() * sizeof(unsigned), hipMemcpyHostToDevice) != hipSuccess)
        return Fallback::dispatch_failed;
    explain_kernel<<<static_cast<unsigned>(jobs.size()), 128>>>(work, in, temp, out);
    if (hipGetLastError() != hipSuccess ||
        hipMemcpy(output.data(), out, output.size() * sizeof(unsigned), hipMemcpyDeviceToHost) != hipSuccess)
        return Fallback::dispatch_failed;
    return Fallback::none;
}

} // namespace kr::explain
