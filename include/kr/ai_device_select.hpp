// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kr/gpu_device.hpp"

namespace kr::ai {

// The caller verifies the local manifest and project grant before it supplies these inputs.
// The manifest covers all dependencies, adapters, rules and checkers. Use one fixed public
// calibration case for this model, task, input size (work units) and precision.
struct Workload {
    std::string model_sha256, manifest_sha256, task, precision;
    std::uint64_t input_size = 0, memory_limit_bytes = 0, seed = 0;
    std::string public_input;
    std::map<std::string, double> tensor_bounds;  // absolute error by output name
    unsigned rounds = 3;
    bool operator==(const Workload&) const = default;
};

struct DeviceProfile {
    std::string hardware, driver, runtime, runtime_sha256;
    bool software_driver = false;
    bool shared_memory = false;
    std::uint64_t available_bytes = 0;  // include current shared memory pressure
    bool operator==(const DeviceProfile&) const = default;
};

DeviceProfile ai_device_profile(const gpu::Device& device, std::string runtime, std::string runtime_sha256,
                                std::uint64_t available_bytes, bool software_driver);

struct Tensor {
    std::vector<std::uint64_t> shape;
    std::vector<double> values;
};

struct Output {
    Tensor scores;  // one normalized score per stable ID
    std::map<std::string, Tensor> tensors;
    std::vector<std::string> ids, verified_claims, refusals, actions;
    std::vector<std::uint8_t> masks;
};

// The runtime must synchronize before return. Trace each operation in execution order.
// Report the cold load on the first call, and peak bytes and transfer time on every call.
struct Sample {
    Output output;
    std::vector<std::string> observed_devices;
    std::uint64_t cold_load_ns = 0, transfer_ns = 0, peak_bytes = 0;
    std::string failure;
};

enum class Phase { Warmup, Measure, Reply };

struct Runtime {
    std::string id;  // stable device and provider ID, also used in the operation trace
    bool cpu = false;
    bool approved = false;
    std::function<DeviceProfile()> probe;
    std::function<Sample(const Workload&, std::string_view, Phase)> run;
};

struct Trial {
    std::string requested;
    bool cpu = false;
    DeviceProfile profile;
    std::vector<std::string> observed_devices;
    std::string rejection;
    std::uint64_t cold_load_ns = 0, peak_bytes = 0;
    double min_ns = 0, median_ns = 0, max_ns = 0, transfer_ns = 0, units_per_second = 0;
    bool operator==(const Trial&) const = default;
};

struct Selection {
    std::string selected;  // empty means evidence only
    std::string reason;
    bool cache_hit = false;
    std::vector<Trial> trials;
    std::string json(const Workload& workload) const;
};

struct Reply {
    Selection selection;
    std::optional<Output> output;
    std::vector<std::string> ranked_ids;  // CPU replay, highest score first
};

// Own one instance per project and workload. Start it before the router starts its budgets.
// A probe refreshes identity and available memory even on a cache hit.
class DeviceSelector {
public:
    using Clock = std::function<std::int64_t()>;  // monotonic nanoseconds
    explicit DeviceSelector(Clock clock = {});
    Selection ai_device_select(const Workload& workload, std::span<const Runtime> runtimes);
    Reply reply(const Workload& workload, std::span<const Runtime> runtimes, std::string_view input);

private:
    struct Cache {
        Workload workload;
        std::vector<Trial> probes;
        Selection selection;
    };
    Clock now_;
    std::optional<Cache> cache_;
};

}  // namespace kr::ai
