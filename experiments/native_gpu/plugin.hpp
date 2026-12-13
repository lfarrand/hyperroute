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
// Construct before initialising so the driver's destructor also cleans up a partial open.
template<class Driver>
bool open_driver(std::uint32_t capacity, Queue* queue, char* reason, std::uint32_t size) noexcept {
    try {
        auto d = std::make_unique<Driver>();
        d->init(capacity, *queue);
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
