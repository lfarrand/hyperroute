// SPDX-License-Identifier: AGPL-3.0-or-later
// A module that runs the price kernel on the CPU. It takes the file name of a vendor module, so
// that a host without a GPU can test the probe, each variant and each failure (plan item 210).
// It is for tests only: KR_GPU_ENGINES=auto does not build it and no target installs it.
#include "plugin.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using namespace kr::gpu;
// HR_GPU_EMULATED_<name>, or an empty string.
std::string setting(const char* name) {
    const char* value = std::getenv((std::string("HR_GPU_EMULATED_") + name).c_str());
    return value ? value : "";
}
// Is `word` in the comma-separated list?
bool listed(const std::string& list, std::string_view word) {
    return ("," + list + ",").find("," + std::string(word) + ",") != std::string::npos;
}
struct Emulated {
    std::vector<Cell> cells;
    std::vector<float> prices;
    bool wrong{}, slow{};
    long fail_at{}, batches{};  // 0: never fail
    void select(Device& device) {
        if (listed(setting("ABSENT"), HR_EMULATED_ENGINE)) throw std::runtime_error("no emulated device");
        std::snprintf(device.name, sizeof(device.name), "CPU emulation of %s", HR_EMULATED_ENGINE);
        std::snprintf(device.driver, sizeof(device.driver), "test only");
        const auto clear = setting("CLEAR");
        const auto value = [&clear](std::string_view name) { return flag(!listed(clear, name)); };
        auto& flags = device.flags;
        flags.unified_memory = flag(std::string_view(HR_EMULATED_ENGINE) == "metal" && !listed(clear, "unified_memory"));
        flags.ray_traversal = value("ray_traversal");
        flags.int64 = value("int64");
        flags.atomics64 = value("atomics64");
        flags.float64 = value("float64");
        flags.max_buffer_bytes = listed(clear, "max_buffer_bytes") ? 4096 : std::uint64_t{1} << 34;
    }
    void init(unsigned capacity, const char* variant, Queue& queue) {
        wrong = listed(setting("WRONG"), variant);
        slow = listed(setting("SLOW"), variant);
        const auto fail = setting("FAIL");  // variant:batch
        if (const auto colon = fail.find(':'); colon != std::string::npos && fail.substr(0, colon) == variant)
            fail_at = std::strtol(fail.c_str() + colon + 1, nullptr, 10);
        cells.resize(capacity);
        prices.resize(capacity);
        queue.input = cells.data();
        queue.output = prices.data();
    }
    bool submit(unsigned n, float pressure) {
        ++batches;
        if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        for (unsigned i = 0; i < n; ++i) {
            const float base = 1.0f + cells[i].history;
            const auto occupancy = static_cast<float>(cells[i].occupancy);
            prices[i] = cells[i].occupancy == 0 ? base : base * (1.0f + pressure * occupancy);
        }
        if (wrong) prices[n - 1] += 1.0f;
        return true;
    }
    int poll() const { return fail_at && batches >= fail_at ? -1 : 1; }
};
}
HR_GPU_MODULE(Emulated)
