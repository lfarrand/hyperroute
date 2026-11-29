// SPDX-License-Identifier: AGPL-3.0-or-later
#include <hip/hip_runtime.h>
#include <cstdint>
#include <cstring>

namespace {
__global__ void build_masks(const uint32_t* cells, uint16_t* masks, unsigned nx, unsigned ny,
                            unsigned sx, unsigned sy, size_t count) {
    const size_t i = size_t(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= count) return;
    const unsigned X = 4 * (i % sx), Y = 4 * ((i / sx) % sy);
    const size_t layer = i / (size_t(sx) * sy);
    uint16_t mask = 0;
    for (unsigned y = Y; y < ny && y < Y+4; ++y) {
        for (unsigned x = X; x < nx && x < X+4; ++x) {
            if (cells[(layer*ny+y)*nx+x] & 0x10000000u)
                mask |= uint16_t(1u << (4*(y-Y)+x-X));
        }
    }
    masks[i] = mask;
}
struct Allocation {
    void* data{};
    ~Allocation() { if (data) (void)hipFree(data); }
};
}

extern "C" __declspec(dllexport) int hr_board_masks(const uint32_t* cells, uint16_t* output,
                                                   unsigned nx, unsigned ny, unsigned layers) {
    int devices = 0;
    auto status = hipGetDeviceCount(&devices);
    if (status != hipSuccess) return status;
    int ordinal = 0;
    for (; ordinal < devices; ++ordinal) {
        hipDeviceProp_t info{};
        status = hipGetDeviceProperties(&info, ordinal);
        if (status != hipSuccess) return status;
        if (!info.integrated && std::strncmp(info.gcnArchName, "gfx1201", 7) == 0) break;
    }
    if (ordinal == devices) return hipErrorNoDevice;
    status = hipSetDevice(ordinal);
    if (status != hipSuccess) return status;
    const unsigned sx = (nx+3)/4, sy = (ny+3)/4;
    const size_t n = size_t(sx)*sy*layers, bytes = size_t(nx)*ny*layers*sizeof(*cells);
    Allocation in, out;
    status = hipMalloc(&in.data, bytes);
    if (status != hipSuccess) return status;
    status = hipMalloc(&out.data, n*sizeof(*output));
    if (status != hipSuccess) return status;
    status = hipMemcpy(in.data, cells, bytes, hipMemcpyHostToDevice);
    if (status != hipSuccess) return status;
    build_masks<<<unsigned((n+255)/256),256>>>(static_cast<uint32_t*>(in.data), static_cast<uint16_t*>(out.data),
                                              nx, ny, sx, sy, n);
    status = hipGetLastError();
    if (status != hipSuccess) return status;
    return hipMemcpy(output, out.data, n*sizeof(*output), hipMemcpyDeviceToHost);
}
