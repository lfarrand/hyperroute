// SPDX-License-Identifier: AGPL-3.0-or-later
#include <hip/hip_runtime.h>

#include "kr/placer_hip.hpp"
#include "gpu_placer_internal.hpp"

#include <stdexcept>

namespace kr::hip_placer {
using namespace grid_placement;
namespace {

void check(hipError_t code) {
    if (code != hipSuccess) throw std::runtime_error(hipGetErrorString(code));
}

struct Allocation {
    Record* ptr = nullptr;
    ~Allocation() { if (ptr) (void)hipFree(ptr); }
};

struct RestoreDevice {
    int previous;
    ~RestoreDevice() { (void)hipSetDevice(previous); }
};

__device__ float2 delta(unsigned cell, Step s, Record pos, Record shape) {
    return {(cell % 16 + 0.5f) * (s.width / 16) - pos.x - shape.x,
            (cell / 16 + 0.5f) * (s.height / 16) - pos.y - shape.y};
}

__device__ float deposit(float2 d, Record shape, float area) {
    const float x = d.x / shape.z, y = d.y / shape.w;
    return area * expf(-0.5f * (x*x + y*y));
}

template<bool X>
__device__ float wire(const Record* data, const Record* poses, Record link, float gamma) {
    auto coordinate = [&](unsigned j) {
        const auto pin = data[j], p = poses[unsigned(pin.z)];
        return X ? p.x + pin.x : p.y + pin.y;
    };
    const float at = coordinate(unsigned(link.x));
    float lo = at, hi = at;
    for (unsigned j = unsigned(link.y); j < unsigned(link.z); ++j) {
        const float p = coordinate(j);
        lo = fminf(lo, p);
        hi = fmaxf(hi, p);
    }
    float positive = 0, negative = 0;
    for (unsigned j = unsigned(link.y); j < unsigned(link.z); ++j) {
        const float p = coordinate(j);
        positive += expf((p - hi) / gamma);
        negative += expf((lo - p) / gamma);
    }
    return link.w * (expf((at - hi) / gamma) / positive - expf((lo - at) / gamma) / negative);
}

// Two Wave32 waves per start. No inter-block dependencies. Each cell and
// each pose has one writer and every sum visits its inputs in index order.
__global__ void grid(Record* data, Step s, int iterations) {
    __shared__ float density[256][2];
    const unsigned offset = blockIdx.x * s.count;
    auto* in = data + s.input + offset;
    auto* out = data + s.output + offset;
    for (int t = 0; t < iterations; ++t) {
        const float step = fminf(s.width, s.height) / (16.f + 4.f * t);
        for (unsigned c = threadIdx.x; c < 256; c += blockDim.x) {
            float sum[2]{};
            for (unsigned i = 0; i < s.count; ++i) {
                const auto shape = data[2*i], part = data[2*i+1];
                sum[unsigned(part.z)] += deposit(delta(c, s, in[i], shape), shape, part.w);
            }
            density[c][0] = sum[0];
            density[c][1] = sum[1];
        }
        __syncthreads();
        for (unsigned i = threadIdx.x; i < s.count; i += blockDim.x) {
            auto pos = in[i];
            if (pos.z != 0) {
                const auto shape = data[2*i], part = data[2*i+1];
                float gx = 0, gy = 0;
                for (unsigned j = unsigned(part.x); j < unsigned(part.y); ++j) {
                    gx += wire<true>(data, in, data[j], s.gamma);
                    gy += wire<false>(data, in, data[j], s.gamma);
                }
                for (unsigned c = 0; c < 256; ++c) {
                    const auto d = delta(c, s, pos, shape);
                    const float scale = s.density_weight * density[c][unsigned(part.z)] * deposit(d, shape, part.w);
                    gx += scale * d.x / (shape.z * shape.z);
                    gy += scale * d.y / (shape.w * shape.w);
                }
                const float divisor = fmaxf(1.f, hypotf(gx, gy));
                pos.x = fminf(s.width, fmaxf(0.f, pos.x - step * gx / divisor));
                pos.y = fminf(s.height, fmaxf(0.f, pos.y - step * gy / divisor));
            }
            out[i] = pos;
        }
        // Publish global writes and finish all grid reads before reusing LDS.
        __syncthreads();
        auto* tmp = in;
        in = out;
        out = tmp;
    }
}
}  // namespace

std::vector<Device> enumerate() {
    int count = 0, driver = 0;
    check(hipGetDeviceCount(&count));
    check(hipDriverGetVersion(&driver));
    std::vector<Device> devices;
    for (int i = 0; i < count; ++i) {
        hipDeviceProp_t p{};
        check(hipGetDeviceProperties(&p, i));
        devices.push_back({i, p.name, p.gcnArchName, p.integrated != 0, p.totalGlobalMem,
                           p.multiProcessorCount, p.warpSize, driver});
    }
    return devices;
}

void descend(const Device& device, Data& data, Step& s, unsigned starts, int iterations) {
    int current = 0;
    check(hipGetDevice(&current));
    RestoreDevice restore{current};
    check(hipSetDevice(device.ordinal));
    // Resolve the image before launching. A mixed-architecture runtime may
    // reject a single-target binary when the first visible device is an APU.
    hipFuncAttributes attributes{};
    check(hipFuncGetAttributes(&attributes, reinterpret_cast<const void*>(grid)));
    Allocation buffer;
    check(hipMalloc(&buffer.ptr, data.size() * sizeof(Record)));
    check(hipMemcpy(buffer.ptr, data.data(), s.output * sizeof(Record), hipMemcpyHostToDevice));
    grid<<<starts, 64>>>(buffer.ptr, s, iterations);
    check(hipGetLastError());
    const auto final = iterations % 2 ? s.output : s.input;
    check(hipMemcpy(data.data() + final, buffer.ptr + final, starts * s.count * sizeof(Record),
                    hipMemcpyDeviceToHost));
    if (iterations % 2) std::swap(s.input, s.output);
}
}  // namespace kr::hip_placer
