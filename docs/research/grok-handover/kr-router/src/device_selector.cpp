#include "kr/device_selector.hpp"
#include <algorithm>
#include <iostream>

namespace kr {

std::optional<DeviceType> DeviceSelector::forced_;

void DeviceSelector::force_backend(DeviceType type) {
    forced_ = type;
}

std::vector<DeviceInfo> DeviceSelector::detect_all() {
    std::vector<DeviceInfo> devices;

    // CPU is always available
    DeviceInfo cpu;
    cpu.type = DeviceType::CPU;
    cpu.name = "CPU (AVX2 if available)";
    cpu.wavefront_size = 1;
    cpu.estimated_score = 10.0;  // baseline for small boards
    devices.push_back(cpu);

#ifdef KR_HAS_AVX
    // AVX2 path is preferred on x86 when CPU is selected
    cpu.estimated_score = 40.0;
#endif

    // GPU detection stubs — real implementations query ROCm, Metal, CUDA, Vulkan, etc.
    // On the target RX 9700 XT (RDNA4) the HIP path would score highest for pathfinding.

#if defined(__APPLE__)
    DeviceInfo metal;
    metal.type = DeviceType::GPU_METAL;
    metal.name = "Apple Silicon (Metal)";
    metal.wavefront_size = 32;
    metal.supports_wave32 = true;
    metal.estimated_score = 80.0;
    devices.push_back(metal);
#endif

    // HIP / ROCm (AMD) — primary target for RX 9700 XT
    // Real code would call hipGetDeviceCount + rocminfo or HIP runtime.
    DeviceInfo hip;
    hip.type = DeviceType::GPU_HIP;
    hip.name = "AMD GPU (HIP/ROCm, Wave32 preferred)";
    hip.wavefront_size = 32;
    hip.supports_wave32 = true;
    hip.estimated_score = 100.0;  // highest for parallel phases on RDNA
    devices.push_back(hip);

    // Additional backends would be added similarly when enabled.

    return devices;
}

std::vector<DeviceInfo> DeviceSelector::enumerate() {
    return detect_all();
}

DeviceInfo DeviceSelector::select(const std::string& task_hint) {
    if (forced_) {
        auto all = detect_all();
        for (const auto& d : all) {
            if (d.type == *forced_) return d;
        }
    }

    auto all = detect_all();
    if (all.empty()) {
        DeviceInfo fallback;
        fallback.type = DeviceType::CPU;
        fallback.name = "CPU fallback";
        return fallback;
    }

    // Prefer GPU for parallel pathfinding / congestion; CPU for parsing / post-process / tiny boards
    bool prefer_gpu = (task_hint == "pathfinding" || task_hint == "congestion");

    if (prefer_gpu) {
        auto it = std::max_element(all.begin(), all.end(),
            [](const DeviceInfo& a, const DeviceInfo& b) {
                return a.estimated_score < b.estimated_score;
            });
        if (it != all.end() && it->type != DeviceType::CPU)
            return *it;
    }

    // Default to best CPU (or highest overall if no strong preference)
    auto cpu_it = std::find_if(all.begin(), all.end(),
        [](const DeviceInfo& d) { return d.type == DeviceType::CPU; });
    if (cpu_it != all.end()) return *cpu_it;

    return all.front();
}

} // namespace kr
