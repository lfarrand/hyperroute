// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan item 210: GPU workloads, the variants of each, the rule that selects one, and the
// provenance for --report. Nothing here needs a GPU SDK. The selection can change the time of a
// run. It must not change a result, so each permitted variant first passed its class test.

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kr/gpu_device.hpp"

namespace kr::gpu {

// What a result can do (docs/GPU_VENDOR_FEATURES_RESEARCH.md, section 5).
enum class ResultClass : char {
    Exact = 'A',     // bit-identical to the CPU reference: used directly
    Filter = 'B',    // holds each true answer: the CPU runs the exact test on it
    Advice = 'C',    // an order, a bound or a candidate: the CPU decides
    Analysis = 'D',  // numbers for a report, never for the board
};

// The flags that a variant needs. A flag that is Unknown on the device does not satisfy a need.
struct Requirements {
    bool unified_memory = false;
    bool ray_traversal = false;
    bool int64 = false;
    bool atomics64 = false;
    bool float64 = false;
    bool conservative_raster = false;
    std::uint64_t buffer_bytes = 0;
};

struct Variant {
    std::string_view name;
    std::string_view engine;  // the module that has the kernel
    Requirements needs;
};

struct Workload {
    std::string_view name;
    ResultClass result_class;
    std::span<const Variant> variants;  // empty: no module has a kernel for it yet
};

// Every GPU workload of the repository. The first is cell_prices, the one the router can offload.
std::span<const Workload> workloads();
const Workload& cell_prices();

// The flags that the device lacks, or an empty string.
std::string missing_flags(const Requirements& needs, const Capabilities& has);

// What happened when a variant was opened, compared with the CPU and timed on the device.
struct Trial {
    std::optional<bool> class_test;  // empty: the variant did not open
    double microseconds = 0;
    std::string failure;             // empty: the variant can be used
};

struct VariantReport {
    std::string name;
    bool permitted = false;
    std::string reason;  // why it is not permitted
    std::optional<bool> class_test;
    std::optional<double> calibration_us;
};

struct WorkloadReport {
    std::string name;
    ResultClass result_class = ResultClass::Exact;
    std::string variant = "cpu";
    std::string selection = "none";  // "none", "only", "fastest" or "forced"
    std::vector<VariantReport> variants;
    std::uint64_t batches = 0;       // sent to the device
    std::uint64_t results_used = 0;  // read by the CPU
};

struct Report {
#ifdef KR_NATIVE_GPU
    std::string status = "not_opened";
#else
    std::string status = "not_built";
#endif
    // The other states are "cpu_selected", "unavailable", "active" and "failed" (the CPU went on).
    std::string reason;
    std::string engine = "cpu";
    std::optional<Device> device;
    std::vector<WorkloadReport> workloads;
};

// Try each variant of the engine that the flags allow, and select the fastest that passed. Equal
// times keep the order of the table. A name in `forced` leaves the other variants out.
WorkloadReport select_variant(const Workload& workload, std::string_view engine, const Capabilities& flags,
                              std::string_view forced, const std::function<Trial(const Variant&)>& run);

}  // namespace kr::gpu

namespace kr::detail {
std::string gpu_json(const gpu::Report& report);  // cli.cpp: the "gpu" object of --report
}
