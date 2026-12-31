// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_npu.hpp"

#include <cstddef>
#include <string_view>

#ifdef KR_AI_NPU_ORT
#include <onnxruntime_cxx_api.h>
#endif

namespace kr::ai {

enum class NpuProviderStatus {
    HardwareAbsent, DriverUnavailable, RuntimeProviderAbsent, PendingAudit,
    SilentCpuFallbackRefused, ParityBoundsExceeded, AvailableQualified
};

enum class NpuPrecision { Int8, Bf16, Int4 };

struct NpuParityBounds {
    double int8 = 0.05, bf16 = 0.01, int4 = 0.12;
    double min_cosine = 0.999;
};

struct NpuParity {
    double max_abs_diff = 0, mean_abs_diff = 0, cosine_similarity = 0;
    bool top1_rank_match = false, logit_order_preserved = false, passed = false;
};

// One logit vector in the same stable ID order. A tie must remain a tie.
NpuParity npu_logit_parity(std::span<const float> cpu, std::span<const float> candidate,
                           NpuPrecision precision, NpuParityBounds bounds = {});

struct NpuOrtInventory {
    std::vector<NpuDevice> devices;
    std::vector<std::string> providers;
};

struct NpuNodeAudit {
    void record(NpuProvider requested, std::string_view actual, std::size_t count);
    std::size_t assigned_ep_nodes = 0, cpu_fallback_nodes = 0, other_nodes = 0;
};

std::string_view npu_ep_name(NpuProvider provider);
NpuProviderStatus npu_preflight(const NpuOrtInventory& inventory, NpuProvider provider);

// Evaluate one model and precision. The host supplies the complete assignment
// and synchronized output from the same strict session, plus its CPU reference.
NpuProviderStatus evaluate_npu_evidence(const NpuOrtInventory& inventory, NpuProvider provider,
                                        bool strict, NpuNodeAudit audit, const NpuParity& parity);

#ifdef KR_AI_NPU_ORT
// Opt in only in the approved offline worker. ORT errors abort qualification.
// The inventory call does not create a session or load a model.
NpuOrtInventory discover_npu_ort();
Ort::SessionOptions strict_npu_options();
struct NpuOrtRequest {
    NpuProviderStatus status;
    Ort::SessionOptions options{nullptr};  // usable only for PendingAudit
};
NpuOrtRequest prepare_npu_ort(const Ort::Env& env, const NpuOrtInventory& inventory, NpuProvider provider);
NpuNodeAudit audit_npu_nodes(const Ort::Session& session, NpuProvider provider);
// Use the unchanged options and session that produced these candidate logits.
NpuProviderStatus qualify_npu_ort(const NpuOrtInventory& inventory, NpuProvider provider,
                                  const Ort::SessionOptions& options, const Ort::Session& session,
                                  std::span<const float> cpu, std::span<const float> candidate,
                                  NpuPrecision precision, NpuParityBounds bounds = {});
#endif

}  // namespace kr::ai
