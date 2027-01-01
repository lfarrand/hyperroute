// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_moe_offload_planner.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <utility>

namespace kr::ai_moe {
namespace {

using Bytes = std::uint64_t;
constexpr double billion = 1'000'000'000;

bool valid_model(const MoeModelSpec& m) {
    if (!std::isfinite(m.total_params_b) || !(m.active_params_b > 0 && m.active_params_b <= m.total_params_b) ||
        !std::isfinite(m.bits_per_weight) || m.bits_per_weight <= 0 || m.n_layers <= 0 ||
        m.attention_and_shared_bytes == 0 || m.kv_bytes > std::numeric_limits<Bytes>::max() - m.attention_and_shared_bytes)
        return false;
    if (m.n_moe_layers == 0)
        return m.n_experts == 0 && m.n_active_experts == 0 && m.routed_expert_bytes_per_layer == 0 &&
               m.active_params_b == m.total_params_b;
    // Bound the number of generated override arguments even for malformed metadata.
    return m.n_moe_layers > 0 && m.n_moe_layers <= m.n_layers && m.n_moe_layers <= 65536 &&
           m.n_active_experts > 0 && m.n_active_experts <= m.n_experts && m.routed_expert_bytes_per_layer > 0 &&
           m.routed_expert_bytes_per_layer <=
               (std::numeric_limits<Bytes>::max() - m.attention_and_shared_bytes - m.kv_bytes) /
                   static_cast<Bytes>(m.n_moe_layers);
}

bool valid_host(const Hardware& h) {
    for (const auto gb : {h.ram_total_gb, h.vram_total_gb, h.ram_os_reserve_gb, h.vram_3d_reserve_gb})
        if (!(gb >= 0 && gb * billion < 0x1p64))
            return false;
    for (const auto rate : {h.gpu_bandwidth_gbps, h.ram_bandwidth_gbps, h.pcie_bandwidth_gbps})
        if (!std::isfinite(rate) || rate < 0)
            return false;
    return true;
}

Bytes budget(double total, double reserve) {
    const auto available = static_cast<Bytes>(total * billion);
    const auto reserved = static_cast<Bytes>(std::ceil(reserve * billion));
    return available > reserved ? available - reserved : 0;
}

// A streaming bound for weights only. CPU-resident experts execute on the CPU.
// Activations crossing the bus, cache traffic and compute have no specified cost here.
std::optional<double> estimate(const MoeModelSpec& m, const Hardware& h, int spilled) {
    const double active = m.n_moe_layers == 0 ? 0 :
        static_cast<double>(m.routed_expert_bytes_per_layer) * m.n_active_experts / m.n_experts;
    const double resident = static_cast<double>(m.attention_and_shared_bytes) + active * (m.n_moe_layers - spilled);
    const bool use_ram = h.unified_memory ? h.gpu_bandwidth_gbps == 0 : h.vram_total_gb == 0;
    const double rate = use_ram ? h.ram_bandwidth_gbps : h.gpu_bandwidth_gbps;
    if (rate == 0 || (spilled && h.ram_bandwidth_gbps == 0))
        return std::nullopt;
    double cost = resident / rate;
    if (spilled)
        cost += active * spilled / h.ram_bandwidth_gbps;
    const double bound = billion / cost;
    if (!std::isfinite(bound) || bound == 0)
        return std::nullopt;
    return bound;
}

void overrides(OffloadPlan& p, int layers) {
    p.layer_args = {"--n-cpu-moe", std::to_string(p.n_cpu_moe)};
    if (p.n_cpu_moe == layers) {
        p.tensor_args = {"-ot", ".ffn_.*_exps.=CPU"};
        return;
    }
    for (int i = 0; i < p.n_cpu_moe; ++i) {
        p.tensor_args.emplace_back("-ot");
        p.tensor_args.push_back("blk\\." + std::to_string(i) + "\\.ffn_.*_exps\\.=CPU");
    }
}

} // namespace

std::uint64_t available_vram(std::uint64_t free, std::uint64_t total, std::uint64_t ceiling) {
    const auto reserve = std::clamp<std::uint64_t>(total / 5, 512ULL << 20, 4ULL << 30);
    if (free > total || free <= reserve) return 0;
    return std::min(ceiling, free - reserve);
}

OffloadPlan plan_moe_offload(const MoeModelSpec& m, const Hardware& h, int minimum_cpu_layers) {
    if (!valid_model(m))
        return OffloadPlan(Status::InvalidSpec);
    if (!valid_host(h))
        return OffloadPlan(Status::InvalidHardware);

    const Bytes total = m.attention_and_shared_bytes + m.kv_bytes +
                        static_cast<Bytes>(m.n_moe_layers) * m.routed_expert_bytes_per_layer;
    const Bytes ram = budget(h.ram_total_gb, h.ram_os_reserve_gb);
    const bool cpu_only = !h.unified_memory && h.vram_total_gb == 0;
    // Require space to stage the entire sparse model even when only a few layers spill.
    if (ram == 0 || ((m.n_moe_layers || cpu_only || h.unified_memory) && total > ram))
        return OffloadPlan(Status::InsufficientSystemMemory);

    if (h.unified_memory && total > h.gpu_budget_bytes)
        return OffloadPlan(Status::InsufficientVram);
    OffloadPlan plan(Status::Ok);
    if (h.unified_memory || cpu_only) {
        if (h.unified_memory && static_cast<Bytes>(std::ceil(h.vram_3d_reserve_gb * billion)) > ram - total)
            return OffloadPlan(Status::InsufficientSystemMemory);
        plan.system_ram_used = total;
        if (cpu_only && m.n_moe_layers) {
            plan.n_cpu_moe = m.n_moe_layers;
            overrides(plan, m.n_moe_layers);
        }
    } else {
        const Bytes vram = std::min(h.gpu_budget_bytes, budget(h.vram_total_gb, h.vram_3d_reserve_gb));
        if (m.attention_and_shared_bytes + m.kv_bytes > vram)
            return OffloadPlan(Status::InsufficientVram);
        if (total > vram || (minimum_cpu_layers > 0 && m.n_moe_layers)) {
            // The fixed block fits. Round the excess up to whole expert layers.
            const Bytes count = total > vram ? 1 + (total - vram - 1) / m.routed_expert_bytes_per_layer : 0;
            plan.n_cpu_moe = std::clamp(minimum_cpu_layers, static_cast<int>(count), m.n_moe_layers);
            plan.system_ram_used = static_cast<Bytes>(plan.n_cpu_moe) * m.routed_expert_bytes_per_layer;
            overrides(plan, m.n_moe_layers);
        }
        plan.gpu_vram_used = total - plan.system_ram_used;
    }
    plan.estimated_tok_per_sec = estimate(m, h, plan.n_cpu_moe);
    return plan;
}

PackRecommendation recommend_4tier_pack(const Hardware& host) {
    PackRecommendation pack;
    if (!valid_host(host)) {
        pack.plan.status = Status::InvalidHardware;
        return pack;
    }
    Hardware h = host;
    if (!h.unified_memory && h.vram_total_gb == 16)
        h.vram_3d_reserve_gb = std::max(h.vram_3d_reserve_gb, 8.0);

    const auto consider = [&](Tier tier, OffloadPlan candidate) {
        if (candidate.status != Status::Ok)
            return;
        if (pack.plan.status == Status::Ok) {
            pack.alternatives.push_back(tier);
        } else {
            pack.primary = tier;
            pack.plan = std::move(candidate);
        }
    };
    if (h.unified_memory || h.vram_total_gb > 0) {
        consider(Tier::ProMoe30B_A3B, plan_moe_offload(ProMoe_30B_A3B_Q4, h));
        for (const auto& model : {Pro8B_Dense_Q8, Pro8B_Dense_Q6}) {
            auto pro = plan_moe_offload(model, h);
            if (pro.status == Status::Ok) {
                pack.pro8b_bits_per_weight = static_cast<int>(model.bits_per_weight);
                consider(Tier::Pro8B, std::move(pro));
                break;
            }
        }
    }
    auto fast = plan_moe_offload(Fast4B_Dense_Q4, h);
    // A small discrete card may have no room left after the rendering reserve.
    h.vram_total_gb = 0;
    h.unified_memory = false;
    if (fast.status == Status::InsufficientVram)
        fast = plan_moe_offload(Fast4B_Dense_Q4, h);
    consider(Tier::Fast4B, std::move(fast));
    constexpr MoeModelSpec micro{0.1, 0.1, 1, 0, 0, 0, 8, 128'000'000, 0, 0};
    consider(Tier::MicroOnnx, plan_moe_offload(micro, h));
    return pack;
}

namespace {

const char* name(Tier tier) {
    switch (tier) {
    case Tier::MicroOnnx: return "MicroOnnx";
    case Tier::Fast4B: return "Fast4B";
    case Tier::Pro8B: return "Pro8B";
    case Tier::ProMoe30B_A3B: return "ProMoe30B_A3B";
    }
    return "Unknown";
}

const char* name(Status status) {
    switch (status) {
    case Status::Ok: return "Ok";
    case Status::InvalidSpec: return "InvalidSpec";
    case Status::InvalidHardware: return "InvalidHardware";
    case Status::InsufficientSystemMemory: return "InsufficientSystemMemory";
    case Status::InsufficientVram: return "InsufficientVram";
    }
    return "Unknown";
}

void write_args(std::ostream& out, const std::vector<std::string>& args) {
    out << '[';
    bool first = true;
    for (const auto& arg : args) {
        if (!first)
            out << ',';
        first = false;
        out << std::quoted(arg);
    }
    out << ']';
}

} // namespace

std::string to_json(const OffloadPlan& p) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << R"({"schema_version":1,"status":")" << name(p.status)
        << R"(","n_cpu_moe":)" << p.n_cpu_moe
        << R"(,"gpu_vram_used":)" << p.gpu_vram_used
        << R"(,"system_ram_used":)" << p.system_ram_used
        << R"(,"layer_args":)";
    write_args(out, p.layer_args);
    out << R"(,"tensor_args":)";
    write_args(out, p.tensor_args);
    out << R"(,"estimate_kind":"analytical_bandwidth_bound","estimated_tok_per_sec":)";
    if (p.estimated_tok_per_sec)
        out << std::setprecision(std::numeric_limits<double>::max_digits10) << *p.estimated_tok_per_sec;
    else
        out << "null";
    out << '}';
    return out.str();
}

std::string to_json(const PackRecommendation& pack) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << R"({"schema_version":1,"primary":)";
    if (pack.plan.status == Status::Ok)
        out << std::quoted(name(pack.primary));
    else
        out << "null";
    out << R"(,"pro8b_bits_per_weight":)" << pack.pro8b_bits_per_weight << R"(,"alternatives":[)";
    for (std::size_t i = 0; i < pack.alternatives.size(); ++i) {
        if (i)
            out << ',';
        out << std::quoted(name(pack.alternatives[i]));
    }
    out << R"(],"plan":)" << to_json(pack.plan) << '}';
    return out.str();
}

} // namespace kr::ai_moe
