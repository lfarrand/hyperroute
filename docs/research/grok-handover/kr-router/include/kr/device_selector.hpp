#pragma once

#include <string>
#include <vector>
#include <optional>

namespace kr {

enum class DeviceType {
    CPU,
    GPU_HIP,      // AMD ROCm/HIP (RDNA preferred Wave32)
    GPU_METAL,    // Apple Silicon
    GPU_CUDA,     // NVIDIA
    GPU_VULKAN,   // Portable compute
    GPU_SYCL,     // AdaptiveCpp / oneAPI
    Unknown
};

struct DeviceInfo {
    DeviceType type = DeviceType::Unknown;
    std::string name;
    int compute_units = 0;
    int wavefront_size = 32;  // preferred
    bool supports_wave32 = true;
    double estimated_score = 0.0;  // higher is better for parallel phases
};

class DeviceSelector {
public:
    // Inspect local system and return preferred device for a given task.
    // task_hint: "pathfinding", "congestion", "parsing", "postprocess", etc.
    static DeviceInfo select(const std::string& task_hint = "pathfinding");

    // List all detected devices (for diagnostics / --list-devices)
    static std::vector<DeviceInfo> enumerate();

    // Force a specific backend (overrides auto selection)
    static void force_backend(DeviceType type);

private:
    static std::optional<DeviceType> forced_;
    static std::vector<DeviceInfo> detect_all();
};

} // namespace kr
