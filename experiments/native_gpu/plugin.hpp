// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "driver.hpp"
#include <cstdio>
#include <exception>
#include <memory>

#if defined(__HIP_DEVICE_COMPILE__) || defined(__CUDA_ARCH__)
#define HR_GPU_EXPORT
#elif defined(_WIN32)
#define HR_GPU_EXPORT __declspec(dllexport)
#else
#define HR_GPU_EXPORT __attribute__((visibility("default")))
#endif

namespace kr::gpu {
template<class Driver>
bool probe_driver(Device* device, char* reason, std::uint32_t size) noexcept {
    try {
        Driver().select(*device);
        return true;
    } catch (const std::exception& e) {
        std::snprintf(reason, size, "%s", e.what());
        *device = {};
        return false;
    }
}
// Construct before initialising so the driver's destructor also cleans up a partial open.
template<class Driver>
bool open_driver(std::uint32_t capacity, const char* variant, Queue* queue, char* reason, std::uint32_t size) noexcept {
    try {
        auto d = std::make_unique<Driver>();
        d->init(capacity, variant, *queue);
        queue->submit = [](void* p, std::uint32_t n, float pressure) noexcept {
            return static_cast<Driver*>(p)->submit(n, pressure);
        };
        queue->poll = [](void* p) noexcept { return static_cast<Driver*>(p)->poll(); };
        queue->close = [](void* p) noexcept { delete static_cast<Driver*>(p); };
        queue->context = d.release();
        return true;
    } catch (const std::exception& e) {
        std::snprintf(reason, size, "%s", e.what());
        *queue = {};
        return false;
    }
}
}

// The two symbols of a module (driver.hpp).
#define HR_GPU_MODULE(Driver) \
extern "C" HR_GPU_EXPORT bool hr_probe_gpu_v2(kr::gpu::Device* d, char* reason, std::uint32_t size) noexcept { \
    return kr::gpu::probe_driver<Driver>(d, reason, size); \
} \
extern "C" HR_GPU_EXPORT bool hr_open_gpu_v2(std::uint32_t n, const char* variant, kr::gpu::Queue* q, char* reason, \
                                             std::uint32_t size) noexcept { \
    return kr::gpu::open_driver<Driver>(n, variant, q, reason, size); \
}
