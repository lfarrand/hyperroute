// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_moe_offload_planner.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <regex>

namespace {
using namespace kr::ai_moe;
constexpr Hardware desktop{128, 16, false, 8, 4, 640, 80, 32};
constexpr auto moe = ProMoe_30B_A3B_Q4;

TEST_CASE("MoE keeps the largest whole expert set inside the renderer budget", "[ai_moe]") {
    const auto p = plan_moe_offload(moe, desktop);
    REQUIRE(p.status == Status::Ok);
    CHECK(p.n_cpu_moe == 35);
    CHECK(p.gpu_vram_used == 7'960'000'000);
    CHECK(p.gpu_vram_used + moe.routed_expert_bytes_per_layer > 8'000'000'000);
    CHECK(p.system_ram_used == 11'200'000'000);
    CHECK(p.layer_args == std::vector<std::string>{"--n-cpu-moe", "35"});
    REQUIRE(p.tensor_args.size() == 70);
    for (int i = 0; i < p.n_cpu_moe; ++i) {
        const auto offset = static_cast<std::size_t>(2 * i);
        CHECK(p.tensor_args[offset] == "-ot");
        const auto& rule = p.tensor_args[offset + 1];
        CHECK(rule == "blk\\." + std::to_string(i) + "\\.ffn_.*_exps\\.=CPU");
        const std::regex re(rule.substr(0, rule.find('=')));
        CHECK(std::regex_search("blk." + std::to_string(i) + ".ffn_up_exps.weight", re));
        CHECK_FALSE(std::regex_search("blk.35.ffn_down_exps.weight", re));
        CHECK_FALSE(std::regex_search("blk." + std::to_string(i) + ".ffn_up.weight", re));
    }
    REQUIRE(p.estimated_tok_per_sec);
    CHECK(std::abs(*p.estimated_tok_per_sec - 1.0 / (3.06 / 640 + 0.70 / 80)) < 1e-10);
    const auto pack = recommend_4tier_pack(desktop);
    CHECK(pack.primary == Tier::ProMoe30B_A3B);
    CHECK(pack.plan.n_cpu_moe == 35);
    CHECK(pack.alternatives == std::vector<Tier>{Tier::Pro8B, Tier::Fast4B, Tier::MicroOnnx});
    CHECK(pack.pro8b_bits_per_weight == 6);
    CHECK(plan_moe_offload(Pro8B_Dense_Q6, desktop).gpu_vram_used == 7'500'000'000);
}

TEST_CASE("MoE spill boundaries agree with an exhaustive byte oracle", "[ai_moe]") {
    auto h = desktop;
    h.vram_3d_reserve_gb = 0;
    h.vram_total_gb = 20;
    for (int i = 0; i <= 48; ++i) {
        for (int delta : {-1, 0, 1}) {
            auto m = moe;
            m.kv_bytes = static_cast<std::uint64_t>(1'840'000'000LL + i * 320'000'000LL + delta);
            const auto p = plan_moe_offload(m, h);
            int k = 0;
            while (k <= 48 && m.kv_bytes + 2'800'000'000ULL + (48 - k) * 320'000'000ULL > 20'000'000'000ULL)
                ++k;
            if (k == 49) {
                CHECK(p.status == Status::InsufficientVram);
                CHECK(p.layer_args.empty());
            } else {
                REQUIRE(p.status == Status::Ok);
                CHECK(p.n_cpu_moe == k);
                CHECK(p.gpu_vram_used <= 20'000'000'000);
                CHECK(p.system_ram_used + p.gpu_vram_used == m.kv_bytes + 18'160'000'000);
                if (k == 48)
                    CHECK(p.tensor_args == std::vector<std::string>{"-ot", ".ffn_.*_exps.=CPU"});
            }
        }
    }
}

TEST_CASE("Unified storage is charged once and both reserves are protected", "[ai_moe]") {
    for (double gb : {48., 128.}) {
        Hardware h{gb, 0, true, 8, 4, 600, 600, 0};
        const auto pack = recommend_4tier_pack(h);
        REQUIRE(pack.primary == Tier::ProMoe30B_A3B);
        const auto& p = pack.plan;
        CHECK(p.status == Status::Ok);
        CHECK(p.n_cpu_moe == 0);
        CHECK(p.layer_args.empty());
        CHECK(p.tensor_args.empty());
        CHECK(p.gpu_vram_used == 0);
        CHECK(p.system_ram_used == 19'160'000'000);
        REQUIRE(p.estimated_tok_per_sec);
        CHECK(std::abs(*p.estimated_tok_per_sec - 600 / 3.76) < 1e-10);
        h.gpu_bandwidth_gbps = 0;
        h.ram_total_gb = 31.16;
        CHECK(plan_moe_offload(moe, h).estimated_tok_per_sec == p.estimated_tok_per_sec);
        h.ram_total_gb = 31;
        CHECK(plan_moe_offload(moe, h).status == Status::InsufficientSystemMemory);
    }
}

TEST_CASE("System staging guard and tier fallbacks protect low memory hosts", "[ai_moe]") {
    for (double gb : {8., 16.}) {
        Hardware h{gb};
        CHECK(plan_moe_offload(moe, h).status == Status::InsufficientSystemMemory);
        const auto pack = recommend_4tier_pack(h);
        CHECK(pack.primary == Tier::Fast4B);
        CHECK(pack.plan.system_ram_used == 3'000'000'000);
        CHECK(pack.alternatives == std::vector<Tier>{Tier::MicroOnnx});
    }
    CHECK(recommend_4tier_pack(Hardware{4, 16}).plan.status == Status::InsufficientSystemMemory);
    Hardware h{16, 16};
    CHECK(plan_moe_offload(moe, h).status == Status::InsufficientSystemMemory);
    CHECK(recommend_4tier_pack(h).primary == Tier::Pro8B);
    h.ram_total_gb = 128;
    CHECK(recommend_4tier_pack(h).plan.n_cpu_moe == 35);
    h = Hardware{64, 24};
    const auto full = recommend_4tier_pack(h);
    CHECK(full.primary == Tier::ProMoe30B_A3B);
    CHECK(full.plan.n_cpu_moe == 0);
    CHECK(full.plan.gpu_vram_used == 19'160'000'000);
    CHECK(full.pro8b_bits_per_weight == 8);
    h.vram_3d_reserve_gb = 8;
    CHECK(recommend_4tier_pack(h).plan.n_cpu_moe == 10);
    h = Hardware{16, 2};
    CHECK(recommend_4tier_pack(h).plan.system_ram_used == 3'000'000'000);
    const auto small = recommend_4tier_pack(Hardware{5});
    CHECK(small.primary == Tier::MicroOnnx);
    CHECK(small.plan.status == Status::Ok);
    CHECK(small.alternatives.empty());
    CHECK(recommend_4tier_pack(Hardware{4}).plan.status == Status::InsufficientSystemMemory);
    CHECK(plan_moe_offload(moe, Hardware{64}).n_cpu_moe == 48);
}

TEST_CASE("Invalid topology, overflow and impossible host values return no launch arguments", "[ai_moe]") {
    const auto invalid = [](MoeModelSpec spec) {
        const auto p = plan_moe_offload(spec, desktop);
        CHECK(p.status == Status::InvalidSpec);
        CHECK(p.layer_args.empty());
        CHECK(p.tensor_args.empty());
        CHECK_FALSE(p.estimated_tok_per_sec);
        CHECK(to_json(p).find("InvalidSpec") != std::string::npos);
    };
    auto m = moe;
    m.n_experts = 0;
    invalid(m);
    m = moe;
    m.active_params_b = 31;
    invalid(m);
    m = moe;
    m.n_active_experts = 0;
    invalid(m);
    m = moe;
    m.n_moe_layers = 49;
    invalid(m);
    m = moe;
    m.n_moe_layers = 0;
    invalid(m);
    m = moe;
    m.kv_bytes = std::numeric_limits<std::uint64_t>::max();
    invalid(m);
    m = moe;
    m.routed_expert_bytes_per_layer = std::numeric_limits<std::uint64_t>::max();
    invalid(m);
    for (double bad : {-1., std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        auto h = desktop;
        h.vram_total_gb = bad;
        CHECK(plan_moe_offload(moe, h).status == Status::InvalidHardware);
        CHECK(recommend_4tier_pack(h).plan.status == Status::InvalidHardware);
        CHECK(to_json(recommend_4tier_pack(h)).find("InvalidHardware") != std::string::npos);
        h = desktop;
        h.pcie_bandwidth_gbps = bad;
        CHECK(plan_moe_offload(moe, h).status == Status::InvalidHardware);
    }
}

TEST_CASE("Versioned plans are repeatable strict JSON with analytical bounds only", "[ai_moe]") {
    const auto json = to_json(recommend_4tier_pack(desktop));
    CHECK(json == to_json(recommend_4tier_pack(desktop)));
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    const auto& doc = root.obj_val;
    CHECK(doc.at("primary").str_val == "ProMoe30B_A3B");
    const auto& p = doc.at("plan").obj_val;
    CHECK(p.at("estimate_kind").str_val == "analytical_bandwidth_bound");
    CHECK(p.at("tensor_args").arr_val.at(1).str_val == "blk\\.0\\.ffn_.*_exps\\.=CPU");
    CHECK(json.starts_with(R"({"schema_version":1,)"));
    CHECK(to_json(recommend_4tier_pack(Hardware{4})).find(R"("primary":null)") != std::string::npos);
    CHECK(to_json(plan_moe_offload(moe, Hardware{16})).find("InsufficientSystemMemory") != std::string::npos);
    CHECK(to_json(plan_moe_offload(moe, Hardware{64, 2})).find("InsufficientVram") != std::string::npos);
    auto h = desktop;
    h.ram_bandwidth_gbps = 0;
    CHECK(to_json(plan_moe_offload(moe, h)).find(R"("estimated_tok_per_sec":null)") != std::string::npos);
    h.gpu_bandwidth_gbps = std::numeric_limits<double>::min();
    CHECK_FALSE(plan_moe_offload(Fast4B_Dense_Q4, h).estimated_tok_per_sec);
}

} // namespace
