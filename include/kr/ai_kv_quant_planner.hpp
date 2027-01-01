// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace kr::ai_kv_quant {

enum class AttentionKind { MHA, GQA, MLA };
enum class KvQuantType { FP16, Q8_0, Q4_0 };

struct ModelAttentionSpec {
    std::uint32_t n_layers = 0, n_q_heads = 0, n_kv_heads = 0, head_dim = 0;
    // MLA stores one latent row per plane per layer, independent of the head count.
    std::uint32_t mla_latent_dim = 0;
    AttentionKind attention_kind = AttentionKind::MHA;
};

struct KvFootprint {
    std::uint64_t bytes;
    std::uint64_t fp16_bytes;
    double compression_ratio() const;
};

// Payload for exactly this many tokens per slot. Quantized rows must contain whole
// 32-element blocks. Invalid layouts or unrepresentable totals return nullopt.
std::optional<KvFootprint> calculate_kv_cache(const ModelAttentionSpec& model,
                                             std::uint32_t context_tokens, std::uint32_t n_slots,
                                             KvQuantType type_k, KvQuantType type_v);

struct KvCacheRequest {
    ModelAttentionSpec model;
    std::uint64_t vram_total_bytes = 0, model_weights_vram_bytes = 0;
    std::optional<std::uint64_t> viewport_3d_reserve_bytes;  // default ceil(total / 5)
    std::uint32_t desired_context_tokens = 0, n_slots = 1;
    bool flash_attn_supported = false, q4_parity_verified = false;
    // Include scratch space and other known allocations outside the cache.
    std::uint64_t runtime_overhead_bytes = 0;
    // Parity evidence alone cannot select a smaller cache.
    KvQuantType precision = KvQuantType::FP16;
};

enum class PlanStatus { Invalid, CpuFallback, Reduced, Ready, Refused };

struct KvCachePlan {
    PlanStatus status = PlanStatus::Invalid;
    std::uint64_t viewport_3d_reserve_bytes = 0, available_bytes = 0, kv_bytes = 0;
    std::uint32_t context_tokens = 0, n_slots = 0;  // usable tokens per slot
    std::uint32_t ctx_size = 0;  // padded allocation across all slots
    KvQuantType type_k = KvQuantType::FP16, type_v = KvQuantType::FP16;
    bool flash_attn_on = false;

    // Empty for invalid requests and CPU fallback. --ctx-size covers all slots.
    std::string runtime_parameters() const;
    const char* warning() const;
};

KvCachePlan plan_kv_cache(const KvCacheRequest& request);

// Pair the same local question and units. A refusal has no numeric answer.
struct KvParityProbe {
    std::optional<double> fp16_value, quantized_value;
    bool fp16_refused = false, quantized_refused = false;
    std::uint32_t unsupported_claims = 0;
};

struct KvParityResult {
    KvQuantType tested_kv, recommended_safe_kv;
    std::uint64_t known_fact_regressions = 0, refusal_regressions = 0, unsupported_claims = 0;
    bool passed = false;
};

KvParityResult verify_kv_quant_parity(KvQuantType candidate, std::span<const KvParityProbe> probes);
std::string to_json(const KvCachePlan& plan);
std::string to_json(const KvParityResult& result);

}  // namespace kr::ai_kv_quant
