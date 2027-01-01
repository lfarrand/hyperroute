// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_kv_quant_planner.hpp"

#include <array>
#include <limits>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "strict_json.hpp"

namespace {
using namespace kr::ai_kv_quant;
using enum KvQuantType;

constexpr ModelAttentionSpec mha{36, 32, 32, 128, 0, AttentionKind::MHA};
constexpr ModelAttentionSpec gqa{36, 32, 8, 128, 0, AttentionKind::GQA};
constexpr ModelAttentionSpec mla{36, 32, 1, 128, 512, AttentionKind::MLA};
constexpr std::uint32_t tokens = 32768;
constexpr std::uint64_t mib = 1024 * 1024;
constexpr std::uint64_t q8_bytes = 2448 * mib;
constexpr std::uint64_t q4_bytes = 1296 * mib;

KvCacheRequest request_for(std::uint64_t budget) {
    KvCacheRequest request;
    request.model = gqa;
    request.precision = Q8_0;
    request.model_weights_vram_bytes = 4096 * mib;
    request.viewport_3d_reserve_bytes = 1024 * mib;
    request.runtime_overhead_bytes = 512 * mib;
    request.vram_total_bytes = 5632 * mib + budget;
    request.desired_context_tokens = tokens;
    request.flash_attn_supported = true;
    return request;
}

TEST_CASE("KV payload includes both scales in every pair of quantized blocks", "[ai_kv_quant]") {
    for (auto type : {FP16, Q8_0, Q4_0}) {
        const auto full = calculate_kv_cache(mha, tokens, 1, type, type);
        const auto grouped = calculate_kv_cache(gqa, tokens, 1, type, type);
        const auto latent = calculate_kv_cache(mla, tokens, 1, type, type);
        REQUIRE(full);
        REQUIRE(grouped);
        REQUIRE(latent);
        CHECK(grouped->bytes == (type == FP16 ? 4608 * mib : type == Q8_0 ? q8_bytes : q4_bytes));
        CHECK(grouped->fp16_bytes == 4608 * mib);
        CHECK(full->bytes == 4 * grouped->bytes);
        CHECK(full->bytes == 8 * latent->bytes);
        CHECK(grouped->compression_ratio() ==
              Catch::Approx(type == FP16 ? 1.0 : type == Q8_0 ? 1.882353 : 3.555556).epsilon(1e-6));
    }
    const auto mixed = calculate_kv_cache(gqa, tokens, 3, Q8_0, Q4_0);
    REQUIRE(mixed);
    CHECK(mixed->bytes == 3 * (q8_bytes + q4_bytes) / 2);
}

TEST_CASE("KV rejects invalid shapes, partial blocks and overflow", "[ai_kv_quant]") {
    const auto max = std::numeric_limits<std::uint32_t>::max();
    auto invalid = [](ModelAttentionSpec model) {
        return !calculate_kv_cache(model, 1, 1, Q8_0, Q8_0);
    };
    for (auto field : {&ModelAttentionSpec::n_layers, &ModelAttentionSpec::n_q_heads,
                       &ModelAttentionSpec::n_kv_heads, &ModelAttentionSpec::head_dim}) {
        auto model = gqa;
        model.*field = 0;
        CHECK(invalid(model));
    }
    CHECK(invalid({1, 32, 8, 128, 0, AttentionKind::MHA}));
    CHECK(invalid({1, 32, 3, 128, 0, AttentionKind::GQA}));
    CHECK(invalid({1, 32, 1, 128, 0, AttentionKind::MLA}));
    CHECK(invalid({1, 1, 1, 33, 0, AttentionKind::MHA}));
    CHECK(invalid({1, 1, 1, 32, 0, static_cast<AttentionKind>(99)}));
    CHECK(invalid({1, max, max, max, 0, AttentionKind::MHA}));
    CHECK_FALSE(calculate_kv_cache(gqa, max, max, FP16, FP16));
    CHECK_FALSE(calculate_kv_cache(gqa, 0, 1, FP16, FP16));
    CHECK_FALSE(calculate_kv_cache(gqa, 1, 0, FP16, FP16));
    CHECK_FALSE(calculate_kv_cache(gqa, 1, 1, Q8_0, static_cast<KvQuantType>(99)));
}

TEST_CASE("KV planner accounts for all slots, alignment and the default viewport", "[ai_kv_quant]") {
    auto request = request_for(2 * q8_bytes);
    request.n_slots = 2;
    request.desired_context_tokens = tokens - 1;
    request.q4_parity_verified = true;
    const auto plan = plan_kv_cache(request);
    CHECK(plan.status == PlanStatus::Ready);
    CHECK(plan.kv_bytes == 2 * q8_bytes);
    CHECK(plan.context_tokens == tokens - 1);
    CHECK(plan.runtime_parameters() == "--cache-type-k q8_0 --cache-type-v q8_0 --flash-attn on --ctx-size 65536");
    CHECK(std::string(plan.warning()).empty());

    request.viewport_3d_reserve_bytes.reset();
    request.vram_total_bytes = 15000 * mib + 1;
    const auto automatic = plan_kv_cache(request);
    CHECK(automatic.viewport_3d_reserve_bytes == 3000 * mib + 1);
    CHECK(automatic.available_bytes == (12000 - 4608) * mib);
}

TEST_CASE("Production rejects four-bit cache even with parity and flash", "[ai_kv_quant]") {
    auto request = request_for(q4_bytes);
    const auto blocked = plan_kv_cache(request);
    CHECK(blocked.status == PlanStatus::Reduced);
    CHECK(blocked.type_k == Q8_0);
    CHECK(blocked.type_v == Q8_0);
    CHECK(blocked.kv_bytes <= q4_bytes);
    CHECK_FALSE(std::string(blocked.warning()).empty());

    request.q4_parity_verified = true;
    CHECK(plan_kv_cache(request).type_k == Q8_0);
    request.precision = Q4_0;
    const auto refused = plan_kv_cache(request);
    CHECK(refused.status == PlanStatus::Refused);
    CHECK(refused.runtime_parameters().empty());
    CHECK(std::string(refused.warning()).find("incorrect answers") != std::string::npos);
    request.precision = KvCacheRequest{}.precision;
    const auto standard = plan_kv_cache(request);
    CHECK(standard.type_k == FP16);
    CHECK(standard.type_v == FP16);
    CHECK(standard.status == PlanStatus::Reduced);
    request.precision = Q8_0;
    --request.vram_total_bytes;
    const auto reduced = plan_kv_cache(request);
    CHECK(reduced.status == PlanStatus::Reduced);
    CHECK(reduced.kv_bytes < q4_bytes);

    request.flash_attn_supported = false;
    const auto no_flash = plan_kv_cache(request);
    CHECK(no_flash.status == PlanStatus::Reduced);
    CHECK(no_flash.type_k == Q8_0);
    CHECK(no_flash.type_v == FP16);
    CHECK_FALSE(no_flash.flash_attn_on);
    CHECK(no_flash.kv_bytes == no_flash.ctx_size * 36ULL * 32 * (34 + 64));
    CHECK(no_flash.kv_bytes < q4_bytes);
    CHECK(no_flash.runtime_parameters().find("--flash-attn off") != std::string::npos);
}

TEST_CASE("KV fallback cannot supply launch parameters or wrap a budget", "[ai_kv_quant]") {
    auto request = request_for(q4_bytes / 128 - 1);
    request.q4_parity_verified = true;
    const auto fallback = plan_kv_cache(request);
    CHECK(fallback.status == PlanStatus::CpuFallback);
    CHECK(fallback.kv_bytes == 0);
    CHECK(fallback.runtime_parameters().empty());
    CHECK_FALSE(std::string(fallback.warning()).empty());
    request.runtime_overhead_bytes = std::numeric_limits<std::uint64_t>::max();
    CHECK(plan_kv_cache(request).status == PlanStatus::CpuFallback);
    request.desired_context_tokens = 0;
    CHECK(plan_kv_cache(request).status == PlanStatus::Invalid);
    CHECK_FALSE(std::string(plan_kv_cache(request).warning()).empty());
    request = request_for(q8_bytes);
    request.n_slots = 0;
    CHECK(plan_kv_cache(request).status == PlanStatus::Invalid);
    request.n_slots = 1;
    request.vram_total_bytes = std::numeric_limits<std::uint64_t>::max();
    request.desired_context_tokens = std::numeric_limits<std::uint32_t>::max();
    request.q4_parity_verified = true;
    const auto capped = plan_kv_cache(request);
    CHECK(capped.type_k == Q8_0);
    CHECK(capped.ctx_size == 2147483392U);
}

TEST_CASE("KV parity checks every electrical fact and refusal independently", "[ai_kv_quant]") {
    std::array<KvParityProbe, 3> probes{{{4700.0, 4700.0}, {0.0, 0.0}, {{}, {}, true, true}}};
    CHECK(verify_kv_quant_parity(Q8_0, probes).passed);
    CHECK(verify_kv_quant_parity(Q4_0, probes).passed);
    probes[0].quantized_value = 4700.000001;
    const auto lost = verify_kv_quant_parity(Q4_0, probes);
    CHECK_FALSE(lost.passed);
    CHECK(lost.known_fact_regressions == 1);
    CHECK(lost.recommended_safe_kv == Q8_0);
    auto request = request_for(q4_bytes);
    request.q4_parity_verified = lost.passed;
    CHECK(plan_kv_cache(request).type_v == Q8_0);
    CHECK(verify_kv_quant_parity(Q8_0, probes).recommended_safe_kv == FP16);

    probes[0].quantized_value = 4700.0;
    probes[2].quantized_refused = false;
    const auto refusal = verify_kv_quant_parity(Q4_0, probes);
    CHECK_FALSE(refusal.passed);
    CHECK(refusal.refusal_regressions == 1);
    probes[2].quantized_refused = true;
    probes[1].unsupported_claims = 1;
    const auto unsupported = verify_kv_quant_parity(Q8_0, probes);
    CHECK_FALSE(unsupported.passed);
    CHECK(unsupported.unsupported_claims == 1);
    probes[1].unsupported_claims = 0;
    probes[2].quantized_value = 42.0;
    CHECK_FALSE(verify_kv_quant_parity(Q4_0, probes).passed);
    probes[2].quantized_value.reset();
    probes[0].fp16_value = std::numeric_limits<double>::infinity();
    CHECK_FALSE(verify_kv_quant_parity(Q8_0, probes).passed);
    CHECK_FALSE(verify_kv_quant_parity(Q4_0, {}).passed);
    CHECK_FALSE(verify_kv_quant_parity(FP16, probes).passed);
}

TEST_CASE("KV JSON is stable, typed and versioned", "[ai_kv_quant]") {
    const auto request = request_for(q8_bytes);
    const auto json = to_json(plan_kv_cache(request));
    CHECK(json == to_json(plan_kv_cache(request)));
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(parsed, error));
    CHECK(parsed.obj_val.at("schema_version").int_val == 1);
    CHECK(parsed.obj_val.at("kv_bytes").int_val == static_cast<long long>(q8_bytes));
    CHECK(parsed.obj_val.at("flash_attn_on").bool_val);
    CHECK(parsed.obj_val.at("type_k").str_val == "q8_0");
    const std::array probes{KvParityProbe{12.0, 13.0}};
    CHECK(to_json(verify_kv_quant_parity(Q4_0, probes)) ==
          R"({"schema_version":1,"tested_kv":"q4_0","recommended_safe_kv":"q8_0",)"
          R"("known_fact_regressions":1,"refusal_regressions":0,"unsupported_claims":0,"passed":false})");
    const auto unknown = verify_kv_quant_parity(static_cast<KvQuantType>(99), probes);
    CHECK(to_json(unknown).find(R"("tested_kv":"invalid")") != std::string::npos);
}
}  // namespace
