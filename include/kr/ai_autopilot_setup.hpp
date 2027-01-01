// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_hrpack_bundle.hpp"
#include "kr/ai_kv_quant_planner.hpp"
#include "kr/ai_moe_offload_planner.hpp"
#include "kr/ai_routability.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_autopilot {

using Precision = ai_kv_quant::KvQuantType;
using Tier = ai_moe::Tier;
enum class Backend { Metal, Vulkan, FastFlowLM, Cpu };

// Trusted host probes. Set the NPU flag only after signed discovery and
// parity checks for this runtime. The planner uses decimal GB.
struct Hardware {
    ai_moe::Hardware memory;
    bool metal = false, vulkan = false, xdna2 = false, flm_trusted = false;
};

struct Preset {
    Backend backend;
    Tier tier;
    Precision precision;
    std::string_view archive; // empty if only the embedded scorer fits
    int cpu_expert_layers;
};

bool matches_tier(const Preset&, const ai_hrpack::Metadata&);

struct Heatmap {
    // Same tile order as routability::Forecast. Highest pressure first,
    // ties by tile index. Advisory scores only, never route certificates.
    std::vector<double> pressure;
    std::vector<std::size_t> priority;
};

enum class Phase { Idle, Downloading, Verifying, Loading, Streaming, Failed, Cancelled, OfflineOnly };

struct Gauges {
    double tokens_per_second = 0, first_token_ms = 0;
    std::uint64_t vram_bytes = 0, vram_total_bytes = 0;
};

struct SetupView {
    Phase phase;
    bool offline_ready, pack_verified, sandbox_enforced;
    ai_hrpack::SignatureStatus signature; // signed header only, never proof of intact payload
    std::uint64_t received_bytes, total_bytes;
    Gauges gauges;
    std::string_view recommendation, status, pack_badge, sandbox_badge;
    std::string_view speed_label, delay_label, memory_label;
    std::optional<Preset> advanced;
};

struct Install {
    // Exclusive, stable local paths. Omit transfer to import an existing archive.
    std::filesystem::path archive, destination;
    std::string pack_id, version; // from the trusted catalog for the selected preset
    ai_hrpack::Verify verify_ed25519;
    std::optional<ai_hrpack::TransferPlan> transfer;
    std::function<std::string(std::size_t)> fetch_chunk;
};

// One instance per attempt. The host queues install_on_worker on its executor
// and owns this object through worker exit. No join, I/O or runtime callbacks
// on the UI path. A new attempt can resume the same private checkpoint.
class HardwareAutoPilot {
public:
    static std::string_view embedded_pack();
    static bool verify_micro_pack(std::string_view bytes);
    static Heatmap score_offline(const Board& board);

    // Q8 requires an explicit request and independent parity on Lite.
    // Unsupported precision throws before any transfer or worker launch.
    explicit HardwareAutoPilot(Hardware host, Precision request = Precision::FP16,
                               bool lite_q8_verified = false);
    const Preset& preset() const { return preset_; }
    SetupView view(bool advanced_expanded = false) const;
    void cancel() noexcept { cancelled_.store(true); }
    bool cancelled() const noexcept { return cancelled_.load(); }

    // Success authorizes loading the extracted files on the worker only.
    // Report actual sandbox enforcement after loading and on each update.
    // A failed load or lost enforcement terminates the session.
    bool install_on_worker(const Install& job);
    bool report_runtime(bool loaded, bool sandbox_enforced, Gauges gauges = {});

private:
    const Preset preset_;
    const bool offline_ready_ = verify_micro_pack(embedded_pack());
    std::atomic<bool> cancelled_{false};
    mutable std::mutex mutex_;
    Phase phase_ = Phase::Idle;
    ai_hrpack::SignatureStatus signature_ = ai_hrpack::SignatureStatus::Unchecked;
    bool verified_ = false, sandbox_ = false;
    std::uint64_t received_ = 0, total_ = 0;
    Gauges gauges_;
};

} // namespace kr::ai_autopilot
