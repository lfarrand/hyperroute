// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "driver.hpp"
#include "profile.hpp"
#include <cstddef>
#include <memory>
#include <string_view>
#include <stdexcept>

namespace kr::gpu {
class Engine {
public:
    static constexpr unsigned capacity = 65536;
    // auto selects a usable native engine. An explicit engine or variant must be available.
    // The report gets the device, its flags and what each variant did.
    static std::unique_ptr<Engine> open(std::string_view choice, std::string_view variant, Report& report);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Cell* input() const { return queue_.input; }
    const float* output() const { return queue_.output; }
    void submit(unsigned count, float pressure);
    bool ready();
    // Compare six batches with the CPU bit for bit. Throws at the first difference.
    void class_test();
    // The shortest of three full batches, in microseconds, with the host writes and reads.
    double calibrate();
private:
    Engine() = default;
    static std::unique_ptr<Engine> open_module(std::string_view name, std::string_view variant, Report& report);
    void wait();
    std::shared_ptr<void> library_;  // outlives the queue: ~Engine closes the queue first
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
    Report report() const;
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
    HostProfile profile_;
    void failed(const std::runtime_error& error);
};
}
