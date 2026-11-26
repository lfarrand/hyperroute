// SPDX-License-Identifier: AGPL-3.0-or-later
#include <hip/hip_runtime.h>
#include <cstdint>
#include <initializer_list>

// One independent result per via centre. The host has already reduced the layers.
__global__ void static_owners(const int32_t* layers, const int32_t* centres, const int2* disk,
                              int32_t* output, uint32_t nx, uint32_t ny, uint32_t offsets) {
    const uint32_t c = blockIdx.x * blockDim.x + threadIdx.x;
    if (c >= uint64_t(nx) * ny) return;
    const uint32_t x = c % nx, y = c / nx;
    int32_t owner = centres[c];
    for (uint32_t i = 0; i < offsets && owner != -2; ++i) {
        const uint32_t xx = x + uint32_t(disk[i].x), yy = y + uint32_t(disk[i].y);
        if (xx >= nx || yy >= ny) { owner = -2; break; }
        const int32_t neighbour = layers[yy * nx + xx];
        if (owner == -1) owner = neighbour;
        else if (neighbour != -1 && owner != neighbour) owner = -2;
    }
    output[c] = owner;
}

namespace {
struct Buffer {
    void* data{};
    ~Buffer() { if (data) (void)hipFree(data); }
};
}

// POD-only boundary between the host compiler and TheRock's device compiler.
extern "C" __declspec(dllexport) int hr_build_hip_owners(const int32_t* layers, const int32_t* centres, const void* disk,
                                   int32_t* output, uint32_t nx, uint32_t ny, uint32_t offsets) {
    int count = 0, ordinal = -1;
    hipError_t status = hipGetDeviceCount(&count);
    if (status != hipSuccess) return status;
    hipDeviceProp_t best{};
    for (int i = 0; i < count; ++i) {
        hipDeviceProp_t next{};
        if (hipGetDeviceProperties(&next, i) != hipSuccess) continue;
        if (ordinal < 0 || next.integrated < best.integrated ||
            (next.integrated == best.integrated && next.totalGlobalMem > best.totalGlobalMem)) {
            ordinal = i;
            best = next;
        }
    }
    if (ordinal < 0) return hipErrorNoDevice;
    status = hipSetDevice(ordinal);
    if (status != hipSuccess) return status;
    const size_t cells = size_t(nx) * ny, bytes = cells * sizeof(int32_t);
    Buffer base, masks, shape, answer;
    for (Buffer* buf : {&base, &masks, &answer}) {
        status = hipMalloc(&buf->data, bytes);
        if (status != hipSuccess) return status;
    }
    const size_t disk_bytes = size_t(offsets) * sizeof(int2);
    status = hipMalloc(&shape.data, disk_bytes);
    if (status != hipSuccess) return status;
    status = hipMemcpy(base.data, layers, bytes, hipMemcpyHostToDevice);
    if (status != hipSuccess) return status;
    status = hipMemcpy(masks.data, centres, bytes, hipMemcpyHostToDevice);
    if (status != hipSuccess) return status;
    status = hipMemcpy(shape.data, disk, disk_bytes, hipMemcpyHostToDevice);
    if (status != hipSuccess) return status;
    static_owners<<<unsigned((cells + 255) / 256), 256>>>(
        static_cast<int32_t*>(base.data), static_cast<int32_t*>(masks.data), static_cast<int2*>(shape.data),
        static_cast<int32_t*>(answer.data), nx, ny, offsets);
    status = hipGetLastError();
    if (status != hipSuccess) return status;
    return hipMemcpy(output, answer.data, bytes, hipMemcpyDeviceToHost);
}
