// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_kv_quant_planner.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

namespace kr::ai_kv_quant {
namespace {

using enum KvQuantType;

const char* type_name(KvQuantType type) {
    switch (type) {
    case FP16: return "f16";
    case Q8_0: return "q8_0";
    case Q4_0: return "q4_0";
    default: return "invalid";
    }
}

std::uint64_t row_bytes(std::uint64_t width, KvQuantType type) {
    if (type == FP16) return width * 2;
    if (width % 32 != 0) return 0;
    // Each block includes a two-byte scale.
    if (type == Q8_0) return width / 32 * 34;
    if (type == Q4_0) return width / 32 * 18;
    return 0;
}

}  // namespace

double KvFootprint::compression_ratio() const {
    return static_cast<double>(fp16_bytes) / static_cast<double>(bytes);
}

std::optional<KvFootprint> calculate_kv_cache(const ModelAttentionSpec& model,
                                             std::uint32_t context_tokens, std::uint32_t n_slots,
                                             KvQuantType type_k, KvQuantType type_v) {
    if (!model.n_layers || !model.n_q_heads || !model.n_kv_heads || !model.head_dim ||
        !context_tokens || !n_slots)
        return std::nullopt;

    std::uint64_t width = static_cast<std::uint64_t>(model.n_kv_heads) * model.head_dim;
    switch (model.attention_kind) {
    case AttentionKind::MHA:
        if (model.n_kv_heads != model.n_q_heads) return std::nullopt;
        break;
    case AttentionKind::GQA:
        if (model.n_q_heads % model.n_kv_heads != 0) return std::nullopt;
        break;
    case AttentionKind::MLA:
        if (!model.mla_latent_dim) return std::nullopt;
        width = model.mla_latent_dim;
        break;
    default: return std::nullopt;
    }

    // The FP16 reference is an upper bound on every supported K/V pair.
    constexpr auto limit = std::numeric_limits<std::uint64_t>::max();
    if (width > limit / 4) return std::nullopt;
    const auto k = row_bytes(width, type_k);
    const auto v = row_bytes(width, type_v);
    if (!k || !v) return std::nullopt;
    std::uint64_t reference = width * 4;
    for (auto factor : {model.n_layers, context_tokens, n_slots}) {
        if (reference > limit / factor) return std::nullopt;
        reference *= factor;
    }
    return KvFootprint{reference / (width * 4) * (k + v), reference};
}

KvCachePlan plan_kv_cache(const KvCacheRequest& request) {
    KvCachePlan plan;
    const auto total = request.vram_total_bytes;
    plan.viewport_3d_reserve_bytes = request.viewport_3d_reserve_bytes.value_or(total / 5 + (total % 5 != 0));
    const auto slots = request.n_slots;
    const auto desired = request.desired_context_tokens;
    const bool flash = request.flash_attn_supported;
    const auto value_type = flash ? Q8_0 : FP16;
    const auto q8 = calculate_kv_cache(request.model, 1, slots, Q8_0, value_type);
    if (!q8 || !desired || !total) return plan;

    plan.status = PlanStatus::CpuFallback;
    auto remaining = total;
    for (auto bytes : {plan.viewport_3d_reserve_bytes, request.model_weights_vram_bytes,
                       request.runtime_overhead_bytes}) {
        if (bytes > remaining) return plan;
        remaining -= bytes;
    }
    plan.available_bytes = remaining;

    // Round allocations up per slot, and round capacity down. Bound the total
    // context by the runtime's signed argument range before multiplying.
    const std::uint64_t alignment = flash ? 256 : 32;
    const auto wanted = (desired + alignment - 1) / alignment;
    const auto max_blocks = std::numeric_limits<std::int32_t>::max() / slots / alignment;
    const auto capacity = [&](const KvFootprint& row) {
        return std::min(max_blocks, remaining / row.bytes / alignment);
    };
    auto row = *q8;
    auto blocks = capacity(row);
    bool use_q4 = false;
    if (blocks < wanted && flash && request.q4_parity_verified) {
        // Both quantized formats have the same valid widths and FP16 bound.
        const auto q4 = *calculate_kv_cache(request.model, 1, slots, Q4_0, Q4_0);
        if (capacity(q4) > blocks) {
            row = q4;
            blocks = capacity(row);
            use_q4 = true;
        }
    }
    if (!blocks) return plan;

    const auto allocated = std::min(blocks, wanted) * alignment;
    plan.status = blocks < wanted ? PlanStatus::Reduced : PlanStatus::Ready;
    plan.context_tokens = std::min(desired, static_cast<std::uint32_t>(allocated));
    plan.n_slots = slots;
    plan.ctx_size = static_cast<std::uint32_t>(allocated * slots);
    plan.kv_bytes = allocated * row.bytes;
    plan.type_k = use_q4 ? Q4_0 : Q8_0;
    plan.type_v = use_q4 ? Q4_0 : value_type;
    plan.flash_attn_on = flash;
    return plan;
}

const char* KvCachePlan::warning() const {
    switch (status) {
    case PlanStatus::Ready: return "";
    case PlanStatus::Reduced: return "Context reduced to fit the safe cache budget.";
    case PlanStatus::CpuFallback: return "No cache block fits. Use CPU or a smaller model.";
    default: return "Invalid cache dimensions, format or budget.";
    }
}

std::string KvCachePlan::runtime_parameters() const {
    if (!ctx_size) return {};
    return std::string("--cache-type-k ") + type_name(type_k) + " --cache-type-v " + type_name(type_v) +
           " --flash-attn " + (flash_attn_on ? "on" : "off") + " --ctx-size " + std::to_string(ctx_size);
}

KvParityResult verify_kv_quant_parity(KvQuantType candidate, std::span<const KvParityProbe> probes) {
    KvParityResult result{candidate, candidate == Q4_0 ? Q8_0 : FP16};
    bool valid = !probes.empty() && (candidate == Q8_0 || candidate == Q4_0);
    for (const auto& probe : probes) {
        result.unsupported_claims += probe.unsupported_claims;
        if (probe.fp16_refused != probe.quantized_refused) ++result.refusal_regressions;
        if (probe.fp16_refused) {
            if (probe.fp16_value || probe.quantized_value) valid = false;
        } else if (!probe.fp16_value || !std::isfinite(*probe.fp16_value) ||
                   probe.quantized_refused || probe.fp16_value != probe.quantized_value) {
            ++result.known_fact_regressions;
        }
    }
    result.passed = valid && !result.known_fact_regressions && !result.refusal_regressions &&
                    !result.unsupported_claims;
    if (result.passed) result.recommended_safe_kv = candidate;
    return result;
}

std::string to_json(const KvCachePlan& plan) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << R"({"schema_version":1,"viewport_3d_reserve_bytes":)"
        << plan.viewport_3d_reserve_bytes << R"(,"available_bytes":)" << plan.available_bytes
        << R"(,"kv_bytes":)" << plan.kv_bytes << R"(,"context_tokens":)" << plan.context_tokens
        << R"(,"n_slots":)" << plan.n_slots << R"(,"ctx_size":)" << plan.ctx_size
        << R"(,"type_k":")" << type_name(plan.type_k) << R"(","type_v":")" << type_name(plan.type_v)
        << R"(","flash_attn_on":)" << plan.flash_attn_on << R"(,"runtime_parameters":")"
        << plan.runtime_parameters() << R"(","warning":")" << plan.warning() << R"("})";
    return out.str();
}

std::string to_json(const KvParityResult& result) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << R"({"schema_version":1,"tested_kv":")" << type_name(result.tested_kv)
        << R"(","recommended_safe_kv":")" << type_name(result.recommended_safe_kv)
        << R"(","known_fact_regressions":)" << result.known_fact_regressions
        << R"(,"refusal_regressions":)" << result.refusal_regressions
        << R"(,"unsupported_claims":)" << result.unsupported_claims
        << R"(,"passed":)" << result.passed << '}';
    return out.str();
}

}  // namespace kr::ai_kv_quant
