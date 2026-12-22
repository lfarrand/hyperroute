#pragma once

#include "kr/device_selector.hpp"
#include <string>
#include <filesystem>

namespace kr {

struct RouterOptions {
    std::filesystem::path input;
    std::filesystem::path output;
    std::string backend = "auto";  // auto | cpu | hip | metal | cuda | vulkan | sycl
    bool verbose = false;
    int max_iterations = 100;
    // Future: length matching, diff pairs, curved, rules...
};

struct RouterResult {
    bool success = false;
    double elapsed_seconds = 0.0;
    int nets_routed = 0;
    int drc_violations = -1;  // -1 if not checked
    std::string message;
};

// High-level entry point used by the CLI.
// 1. Creates temporary working copy of the board
// 2. Selects device via DeviceSelector
// 3. Builds graph / runs persistent Delta-Stepping (backend-specific)
// 4. Post-processes and writes result
class Router {
public:
    explicit Router(RouterOptions opts);
    RouterResult run();

private:
    RouterOptions opts_;
    DeviceInfo device_;

    bool prepare_temp_copy();
    bool route_on_device();
    bool write_output();
};

} // namespace kr
