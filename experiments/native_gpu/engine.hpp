// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "driver.hpp"
#ifdef KR_NATIVE_GPU_PROFILE
#include "profile.hpp"
#endif
#include <cstddef>
#include <memory>
#include <string_view>
#include <stdexcept>

namespace kr::gpu {
class Engine {
public:
    static constexpr unsigned capacity = 65536;
    // auto selects a usable native engine. An explicit vendor must be available.
    static std::unique_ptr<Engine> open(std::string_view choice);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Cell* input() const { return queue_.input; }
    const float* output() const { return queue_.output; }
    const char* device() const { return queue_.device; }
    void submit(unsigned count, float pressure);
    bool ready();
private:
    Engine() = default;
    void* library_{};
    Queue queue_{};
    bool pending_{};
};

// Frozen cell prices for a single search. The owning router uses only its first worker's
// queue. Other workers and uncovered windows run the existing scalar cost calculation.
class Prices {
public:
    void configure();
    bool begin(long long expansions, int x0, int y0, int x1, int y1, int layers, int nx, int ny,
               const float* history, const std::uint16_t* occupancy, float pressure);
    const float* poll();
    std::uint64_t submitted{}, consumed{};
    bool verify{};
#ifdef KR_NATIVE_GPU_PROFILE
    void report_phase(std::string_view phase);
#endif
private:
    std::unique_ptr<Engine> engine_;
    bool deferred_{};
    bool allow_fallback_{};
    void open();
    bool ready();
#ifdef KR_NATIVE_GPU_PROFILE
    HostProfile profile_;
#endif
    void failed(const std::runtime_error& error);
};
}
