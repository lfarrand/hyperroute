// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_autopilot_setup.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#ifdef KR_AI_OPENSSL
#include <openssl/evp.h>
#include <memory>
#endif
#include <stdexcept>

namespace kr::ai_autopilot {
namespace {

// Two ReLU graph filters (self, neighbour mean, threshold), then a
// nonnegative linear readout. Unsigned fixed point, scale 128. Synthetic
// training only. Fit the readout by least squares over x,y = 0..31 / 32
// against d/(1+d), d = x/(1-x) + max(0,y/(1-y)-1)/4 (one-hop spill).
// The first eight bytes are the model. The last 64 bytes sign only this model.
// This key cannot authorize a language pack.
constexpr unsigned char micro[]{
    112, 16, 0, 0, 127, 64, 128, 73,
    0x50, 0x85, 0xc7, 0x11, 0x6c, 0xff, 0x17, 0xf9, 0x8f, 0xe0, 0xe0, 0xbc, 0x0f, 0x7a, 0x77, 0x0a,
    0xf7, 0x0c, 0x01, 0xe2, 0x20, 0x90, 0x3e, 0x3c, 0x9d, 0x03, 0xbc, 0x51, 0x6f, 0xae, 0x14, 0x81,
    0x20, 0x29, 0xba, 0xf4, 0x1c, 0x22, 0xe3, 0x4c, 0x60, 0xb9, 0xee, 0x8c, 0xf7, 0x7d, 0xc0, 0xb9,
    0x45, 0xf3, 0x03, 0xab, 0x6e, 0x33, 0x20, 0x97, 0xb7, 0x28, 0xb1, 0x5e, 0x48, 0xdb, 0x9b, 0x04};
#ifdef KR_AI_OPENSSL
constexpr unsigned char public_key[]{
    0x4d, 0xbf, 0xdc, 0x43, 0x15, 0x38, 0xe3, 0x7a, 0xf0, 0x9b, 0xe2, 0x15, 0xee, 0xb4, 0x05, 0xcf,
    0xb8, 0x3d, 0xc9, 0x1a, 0xc3, 0xa3, 0x02, 0x17, 0x7a, 0x32, 0x65, 0x96, 0xa3, 0x15, 0xac, 0xa5};
#endif
constexpr auto pinned = "076bd58fb368db3569cc1930e6b7f723a8b061da1be769b6965833039f49d497";
constexpr std::size_t micro_limit = 5'000'000;
static_assert(sizeof(micro) == 8 + 64 && sizeof(micro) < micro_limit);

struct Offer {
    const char* archive;
    const char* signed_tier;
    const char* label;
};
constexpr Offer offers[]{
    {"Lite.hrpack", "MicroOnnx", "Lite for basic board checks"},
    {"Fast.hrpack", "Fast4B", "Fast for everyday questions"},
    {"Pro.hrpack", "Pro8B_14B", "Pro for detailed reviews"},
    {"MoE.hrpack", "Pro8B_14B", "Expert for complex boards"},
};

Preset choose(Hardware host, Precision precision, bool parity) {
    auto& memory = host.memory;
    if (!host.metal && !host.vulkan) {
        memory.unified_memory = false;
        memory.vram_total_gb = 0;
    }
    const auto choice = ai_moe::recommend_4tier_pack(memory);
    const bool fits = choice.plan.status == ai_moe::Status::Ok;
    if (precision != Precision::FP16 &&
        !(fits && precision == Precision::Q8_0 && parity && choice.primary == Tier::MicroOnnx))
        throw std::invalid_argument("This setting has not passed the accuracy checks.");
    if (!fits) return {Backend::Cpu, Tier::MicroOnnx, precision, {}, 0};
    Backend backend = Backend::Cpu;
    if (choice.primary == Tier::Fast4B && host.xdna2 && host.flm_trusted &&
        memory.ram_total_gb - memory.ram_os_reserve_gb >= 3)
        backend = Backend::FastFlowLM;
    else if (memory.unified_memory || choice.plan.gpu_vram_used)
        backend = host.metal ? Backend::Metal : Backend::Vulkan;
    return {backend, choice.primary, precision, offers[static_cast<int>(choice.primary)].archive,
            choice.plan.n_cpu_moe};
}

} // namespace

bool matches_tier(const Preset& preset, const ai_hrpack::Metadata& metadata) {
    return !preset.archive.empty() && metadata.model_tier == offers[static_cast<int>(preset.tier)].signed_tier;
}

std::string_view HardwareAutoPilot::embedded_pack() {
    return {reinterpret_cast<const char*>(micro), sizeof(micro)};
}

bool HardwareAutoPilot::verify_micro_pack(std::string_view bytes) {
    if (bytes.size() != sizeof(micro) || input_sha256(bytes.substr(0, 8)) != pinned) return false;
#ifdef KR_AI_OPENSSL
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, public_key, sizeof(public_key)), EVP_PKEY_free);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
    return key && context && EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
           EVP_DigestVerify(context.get(), data + 8, 64, data, 8) == 1;
#else
    return false;
#endif
}

Heatmap HardwareAutoPilot::score_offline(const Board& board) {
    if (!verify_micro_pack(embedded_pack())) throw std::runtime_error("Board checks unavailable.");
    const auto* weights = micro;
    const auto demand = routability::predict(board, 0).congestion;
    constexpr int side = routability::side;
    Heatmap result;
    for (std::size_t i = 0; i < demand.size(); ++i) {
        const int x = i % side, y = (i / side) % side;
        double sum = 0;
        int count = 0;
        auto add = [&](std::size_t j) { sum += demand[j]; ++count; };
        if (x) add(i - 1);
        if (x + 1 < side) add(i + 1);
        if (y) add(i - side);
        if (y + 1 < side) add(i + side);
        double score = 0;
        for (int k = 0; k < 2; ++k) {
            const auto* w = weights + 3 * k;
            const double activation = w[0] * demand[i] + w[1] * (sum / count) - w[2];
            score += weights[6 + k] * std::max(0., activation) / (128 * 128);
        }
        result.pressure.push_back(std::min(1., score));
    }
    result.priority.resize(demand.size());
    std::iota(result.priority.begin(), result.priority.end(), 0);
    std::stable_sort(result.priority.begin(), result.priority.end(), [&](auto a, auto b) {
        return result.pressure[a] > result.pressure[b];
    });
    return result;
}

HardwareAutoPilot::HardwareAutoPilot(Hardware host, Precision request, bool lite_q8_verified)
    : preset_(choose(host, request, lite_q8_verified)) {
    if (preset_.archive.empty()) phase_ = Phase::OfflineOnly;
}

SetupView HardwareAutoPilot::view(bool advanced_expanded) const {
    constexpr std::array labels{"Choose a pack", "Downloading", "Checking files", "Starting",
                                "Ready", "Setup failed", "Cancelled", "Offline only"};
    std::lock_guard lock(mutex_);
    const auto phase = cancelled() ? Phase::Cancelled : phase_;
    const bool protected_now = phase == Phase::Streaming && sandbox_;
    return {phase, offline_ready_, verified_, protected_now, signature_, received_, total_, gauges_,
            preset_.archive.empty() ? "More memory needed to add a pack" : offers[static_cast<int>(preset_.tier)].label,
            labels[static_cast<int>(phase)],
            verified_ ? "Pack verified" : "Pack unverified",
            protected_now ? "Isolation active" : "Isolation not confirmed",
            "Text speed (tokens per second)", "Time to first response (ms)", "Graphics memory used",
            advanced_expanded ? std::optional{preset_} : std::nullopt};
}

bool HardwareAutoPilot::install_on_worker(const Install& job) {
    {
        std::lock_guard lock(mutex_);
        if (cancelled() || phase_ != Phase::Idle) return false;
        phase_ = job.transfer ? Phase::Downloading : Phase::Verifying;
        if (job.transfer) total_ = job.transfer->size_bytes;
    }
    try {
        if (job.transfer) {
            ai_hrpack::ResumableTransferState transfer(job.archive, *job.transfer);
            const auto& done = transfer.completed_chunks();
            for (std::size_t i = 0; i < done.size(); ++i) {
                if (cancelled()) return false;
                if (!done[i]) transfer.accept_chunk(i, job.fetch_chunk(i));
                std::lock_guard lock(mutex_);
                received_ = std::min(total_, (i + 1) * std::uint64_t(job.transfer->chunk_size_bytes));
            }
            if (cancelled()) return false;
            transfer.finish();
            std::lock_guard lock(mutex_);
            phase_ = Phase::Verifying;
        }
        const auto allowed = [&](const ai_hrpack::Inspection& pack) {
            const auto& m = pack.metadata;
            return pack.signature == ai_hrpack::SignatureStatus::Verified && m.release_approved &&
                   m.item634_qualified && m.pack_id == job.pack_id && m.version == job.version &&
                   matches_tier(preset_, m);
        };
        const auto header = ai_hrpack::inspect_hrpack(job.archive, job.verify_ed25519);
        {
            std::lock_guard lock(mutex_);
            signature_ = header.signature;
            if (!allowed(header)) {
                phase_ = Phase::Failed;
                return false;
            }
        }
        if (cancelled()) return false;
        const auto checked = ai_hrpack::extract_and_verify_hrpack(job.archive, job.destination, job.verify_ed25519);
        std::lock_guard lock(mutex_);
        if (cancelled()) return false;
        verified_ = allowed(checked);
        phase_ = verified_ ? Phase::Loading : Phase::Failed;
        return verified_;
    } catch (const std::exception&) {
        std::lock_guard lock(mutex_);
        phase_ = Phase::Failed;
        return false;
    }
}

bool HardwareAutoPilot::report_runtime(bool loaded, bool sandbox_enforced, Gauges gauges) {
    std::lock_guard lock(mutex_);
    if (cancelled() || (phase_ != Phase::Loading && phase_ != Phase::Streaming)) return false;
    sandbox_ = loaded && sandbox_enforced;
    phase_ = sandbox_ ? Phase::Streaming : Phase::Failed;
    if (sandbox_ && std::isfinite(gauges.tokens_per_second) && gauges.tokens_per_second >= 0 &&
        std::isfinite(gauges.first_token_ms) && gauges.first_token_ms >= 0)
        gauges_ = gauges;
    return sandbox_;
}

} // namespace kr::ai_autopilot
