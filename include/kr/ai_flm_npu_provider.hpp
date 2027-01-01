// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_gpu_arbiter.hpp"
#include "kr/ai_moe_offload_planner.hpp"
#include "kr/ai_native_worker_protocol.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_flm {

struct Config {
    std::filesystem::path binary; // empty searches PATH for flm.exe
    bool require_signed_binary = true;
    std::string origin = "http://127.0.0.1:52625";
    std::string model = "qwen3-it:4b";
    unsigned context_tokens = 8192, seed = 42;
    std::chrono::milliseconds timeout{30000};
};

using VerifyPublisher = std::function<bool(const std::filesystem::path&)>;
using ProbeXdna2 = std::function<bool()>;
using Deadline = std::chrono::steady_clock::time_point;
struct HttpReply {
    unsigned status;
    std::string body;
};
// Trusted host hook. POST only to 127.0.0.1 at this port, without proxies or
// redirects. Honour the absolute deadline, cancellation and worker byte limit.
using Transport = std::function<HttpReply(std::uint16_t port, std::string_view path,
                                          std::string_view body, Deadline, std::stop_token)>;

struct Reply {
    bool abstained = true;
    std::string json; // canonical CopilotResponseWithCitations, empty on failure
    std::string error;
};

class Provider {
public:
    // Throws if discovery, publisher verification, hardware or configuration fails.
    // The supervisor owns the child. Keep the executable stable and confirm the
    // child owns the listening port before sending any board data.
    explicit Provider(Config config, ProbeXdna2 probe = {}, VerifyPublisher verify = {});
    // The supervisor has verified that the signed child owns the port.
    // The one-token warm-up response never enters an answer or a tool.
    std::future<bool> project_open(ai_worker_proto::Request, std::stop_token, Transport = {}) const;
    const std::filesystem::path& executable() const { return config_.binary; }
    std::vector<std::string> serve_args() const;
    // Join infer_stream with prewarm_board.prefix_text for the same board_sha256.
    // Include literal citation IDs such as [ref:U1] in that static snapshot.
    // The outgoing FLM seed is independent of the worker wire protocol.
    // Buffer SSE until a complete, validated answer or abstention is available.
    Reply complete(const ai_worker_proto::Request&, bool stream = false,
                   std::stop_token stop = {}, const Transport& post = {}) const;

private:
    Config config_;
    std::uint16_t port_;
};

enum class Backend { XDNA2_NPU_FLM, VULKAN_IGPU, DISCRETE_GPU, APPLE_METAL, CPU };

// Supply positive sustained rates for the selected model and device. The two
// prefill defaults are the handheld reference midpoint and Vulkan observation.
// Zero means unknown. Supply both rates when comparing free-form generation.
struct Rates {
    double prefill_tps = 0, decode_tps = 0, prefix_speedup = 1;
};
struct HardwareProfile {
    // Set flm_trusted only after successful signed discovery.
    bool xdna2 = false, flm_trusted = false, vulkan_igpu = false, apple_metal = false;
    std::uint64_t discrete_available_mib = 0;
    Rates npu{420, 0, 4.7}, igpu{272, 0, 1}, discrete, metal, cpu;
};
struct PromptWorkload {
    ai_moe::Tier tier = ai_moe::Tier::Fast4B;
    unsigned prompt_tokens = 0, output_tokens = 0, cached_prefix_tokens = 0;
    bool structured = true;
    // Weights, cache and scratch for the planned GPU placement after offload.
    std::uint64_t gpu_allocation_mib = 0;
};
struct Selection {
    Backend backend;
    double estimated_ttft_ms, estimated_decode_ms;
    std::uint64_t vram_reserved_mib;
    std::string rationale;
};

// TTFT models prefill only. Decode covers the entire requested output.
// Throws for invalid workloads, missing rates or an unknown GPU reservation.
Selection select_local_ai_backend(const HardwareProfile&, const PromptWorkload&);

// No selection while prewarm is paused. Interactive work may fall back to
// a trusted NPU or CPU when GPU residency would exceed the live budget.
std::optional<Selection> select_local_ai_backend(HardwareProfile, const PromptWorkload&, ai_gpu::Admission);

// Load a pack before calibration. Do not report timing estimates without rates.
std::optional<Backend> admit_backend(HardwareProfile, const PromptWorkload&, ai_gpu::Admission);

} // namespace kr::ai_flm
