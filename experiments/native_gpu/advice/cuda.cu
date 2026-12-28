// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <cuda_runtime.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
__global__ void select_words(unsigned* data) {
    using uint = unsigned;
    unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
#include "winner.inc"
}

void check(cudaError_t error) {
    if (error != cudaSuccess) throw std::runtime_error(cudaGetErrorString(error));
}
}  // namespace

std::string dispatch(std::vector<unsigned>& data) {
    int device, driver;
    check(cudaGetDevice(&device));
    cudaDeviceProp properties{};
    check(cudaGetDeviceProperties(&properties, device));
    check(cudaDriverGetVersion(&driver));
    const auto bytes = data.size() * sizeof(unsigned);
    unsigned* buffer = nullptr;
    check(cudaMalloc(&buffer, bytes));
    try {
        check(cudaMemcpy(buffer, data.data(), bytes, cudaMemcpyHostToDevice));
        select_words<<<(data[0] + 63) / 64, 64>>>(buffer);
        check(cudaGetLastError());
        check(cudaDeviceSynchronize());
        check(cudaMemcpy(data.data(), buffer, bytes, cudaMemcpyDeviceToHost));
    } catch (...) {
        cudaFree(buffer);
        throw;
    }
    check(cudaFree(buffer));
    return "cuda gpu " + std::to_string(driver) + " " + properties.name;
}
