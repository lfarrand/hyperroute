// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr::ai_moe {

// Storage is in bytes, independent of rounded parameter counts and nominal quantization.
// Routed blocks are numbered [0, n_moe_layers). Dense models set all expert fields to zero.
struct MoeModelSpec {
    double total_params_b;
    double active_params_b;
    int n_layers;
    int n_moe_layers;
    int n_experts;
    int n_active_experts;
    double bits_per_weight;
    std::uint64_t attention_and_shared_bytes;
    std::uint64_t routed_expert_bytes_per_layer;
    std::uint64_t kv_bytes;
};

// Reference footprints, including a fixed KV allocation. Replace with actual tensor sizes
// and cache reservation when planning a particular model and context.
inline constexpr MoeModelSpec Fast4B_Dense_Q4{4, 4, 36, 0, 0, 0, 4, 2'500'000'000, 0, 500'000'000};
inline constexpr MoeModelSpec Pro8B_Dense_Q6{8, 8, 32, 0, 0, 0, 6, 6'500'000'000, 0, 1'000'000'000};
inline constexpr MoeModelSpec Pro8B_Dense_Q8{8, 8, 32, 0, 0, 0, 8, 8'500'000'000, 0, 1'000'000'000};
inline constexpr MoeModelSpec ProMoe_30B_A3B_Q4{
    30, 3, 48, 48, 128, 8, 4, 2'800'000'000, 320'000'000, 1'000'000'000};

// Decimal GB and GB/s. Zero bandwidth means unknown. Unified memory pays both reserves
// from one pool. On discrete hosts reserve VRAM explicitly for the renderer.
struct Hardware {
    double ram_total_gb = 0;
    double vram_total_gb = 0;
    bool unified_memory = false;
    double vram_3d_reserve_gb = 0;
    double ram_os_reserve_gb = 4;
    double gpu_bandwidth_gbps = 0;
    double ram_bandwidth_gbps = 0;
    double pcie_bandwidth_gbps = 0;
    // Additional hard ceiling from ai_gpu::Admission after foreground claims.
    std::uint64_t gpu_budget_bytes = UINT64_MAX;
};

enum class Status { Ok, InvalidSpec, InvalidHardware, InsufficientSystemMemory, InsufficientVram };
enum class Tier { MicroOnnx, Fast4B, Pro8B, ProMoe30B_A3B };

struct OffloadPlan {
    explicit OffloadPlan(Status outcome) : status(outcome) {}

    Status status;
    int n_cpu_moe = 0;
    std::uint64_t gpu_vram_used = 0;
    std::uint64_t system_ram_used = 0; // Unified allocations appear here only.
    // Equivalent argv forms. Use either the layer count or the explicit overrides.
    std::vector<std::string> layer_args;
    std::vector<std::string> tensor_args;
    std::optional<double> estimated_tok_per_sec;
};

struct PackRecommendation {
    Tier primary = Tier::MicroOnnx;
    OffloadPlan plan{Status::InsufficientSystemMemory};
    // Ordered by preference. Pro8B uses Q8 if it fits and Q6 otherwise.
    std::vector<Tier> alternatives;
    int pro8b_bits_per_weight = 0;
};

// Keep renderer headroom even if another process has already allocated VRAM.
[[nodiscard]] std::uint64_t available_vram(std::uint64_t free, std::uint64_t total, std::uint64_t ceiling);
[[nodiscard]] OffloadPlan plan_moe_offload(const MoeModelSpec& model, const Hardware& host, int minimum_cpu_layers = 0);
// On a 16 GB discrete card the recommender reserves at least 8 GB for rendering.
[[nodiscard]] PackRecommendation recommend_4tier_pack(const Hardware& host);
[[nodiscard]] std::string to_json(const OffloadPlan& plan);
[[nodiscard]] std::string to_json(const PackRecommendation& pack);

} // namespace kr::ai_moe
