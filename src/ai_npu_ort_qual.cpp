// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_npu_ort_qual.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <utility>

#if defined(KR_AI_NPU_ORT) && defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wrl/client.h>
#include <initguid.h>
#include <dxcore.h>
#include <cstdio>
#include <system_error>
#endif

namespace kr::ai {

NpuParity npu_logit_parity(std::span<const float> cpu, std::span<const float> candidate,
                           NpuPrecision precision, NpuParityBounds bounds) {
    double limit = 0;
    switch (precision) {
    case NpuPrecision::Int8: limit = bounds.int8; break;
    case NpuPrecision::Bf16: limit = bounds.bf16; break;
    case NpuPrecision::Int4: limit = bounds.int4; break;
    default: return {};
    }
    if (cpu.empty() || cpu.size() != candidate.size() || !std::isfinite(limit) || limit < 0 ||
        !(bounds.min_cosine >= 0 && bounds.min_cosine <= 1)) return {};

    NpuParity result;
    double dot = 0, aa = 0, bb = 0, sum = 0;
    for (std::size_t i = 0; i < cpu.size(); ++i) {
        const double a = cpu[i], b = candidate[i];
        if (!std::isfinite(a) || !std::isfinite(b)) return {};
        const double diff = std::abs(a - b);
        result.max_abs_diff = std::max(result.max_abs_diff, diff);
        sum += diff;
        dot += a * b;
        aa += a * a;
        bb += b * b;
    }
    result.mean_abs_diff = sum / static_cast<double>(cpu.size());
    const bool same_zero = (aa == 0) == (bb == 0);
    result.cosine_similarity = aa == 0 || bb == 0 ? (same_zero ? 1.0 : 0.0)
        : std::clamp(dot / std::sqrt(aa * bb), -1.0, 1.0);
    result.top1_rank_match = std::max_element(cpu.begin(), cpu.end()) - cpu.begin() ==
                             std::max_element(candidate.begin(), candidate.end()) - candidate.begin();

    // Compare adjacent equivalence classes in CPU order, including ties.
    std::vector<std::size_t> order(cpu.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](auto i, auto j) { return cpu[i] > cpu[j]; });
    result.logit_order_preserved = true;
    for (std::size_t k = 1; k < order.size(); ++k) {
        const auto i = order[k - 1], j = order[k];
        if (cpu[i] == cpu[j] ? candidate[i] != candidate[j] : candidate[i] <= candidate[j]) {
            result.logit_order_preserved = false;
            break;
        }
    }
    result.passed = result.max_abs_diff <= limit && same_zero && result.cosine_similarity >= bounds.min_cosine &&
                    result.top1_rank_match && result.logit_order_preserved;
    return result;
}

std::string_view npu_ep_name(NpuProvider provider) {
    if (provider == NpuProvider::OnnxVitisAi) return "VitisAIExecutionProvider";
    if (provider == NpuProvider::OnnxOpenVinoNpu) return "OpenVINOExecutionProvider";
    return {};
}

NpuProviderStatus npu_preflight(const NpuOrtInventory& inventory, NpuProvider provider) {
    using Status = NpuProviderStatus;
    const auto name = npu_ep_name(provider);
    if (name.empty()) return Status::RuntimeProviderAbsent;
    const auto vendor = provider == NpuProvider::OnnxVitisAi ? NpuVendor::AmdXdna : NpuVendor::IntelNpu;
    bool present = false;
    for (const auto& device : inventory.devices) {
        if (device.vendor != vendor) continue;
        present = true;
        if (device.status != NpuStatus::Ready || device.architecture.empty() || device.architecture == "unknown")
            continue;
        if (std::find(inventory.providers.begin(), inventory.providers.end(), name) == inventory.providers.end())
            return Status::RuntimeProviderAbsent;
        return Status::PendingAudit;
    }
    return present ? Status::DriverUnavailable : Status::HardwareAbsent;
}

void NpuNodeAudit::record(NpuProvider requested, std::string_view actual, std::size_t count) {
    if (actual == "CPUExecutionProvider") cpu_fallback_nodes += count;
    else if (!actual.empty() && actual == npu_ep_name(requested)) assigned_ep_nodes += count;
    else other_nodes += count;
}

NpuProviderStatus evaluate_npu_evidence(const NpuOrtInventory& inventory, NpuProvider provider,
                                        bool strict, NpuNodeAudit audit, const NpuParity& parity) {
    using Status = NpuProviderStatus;
    const auto preflight = npu_preflight(inventory, provider);
    if (preflight != Status::PendingAudit) return preflight;
    if (!strict || !audit.assigned_ep_nodes ||
        audit.cpu_fallback_nodes || audit.other_nodes) return Status::SilentCpuFallbackRefused;
    return parity.passed ? Status::AvailableQualified : Status::ParityBoundsExceeded;
}

#ifdef KR_AI_NPU_ORT
namespace {
constexpr auto disable_cpu = "session.disable_cpu_ep_fallback";
constexpr auto record_nodes = "session.record_ep_graph_assignment_info";

void require_ort_api() {
    // An older system DLL can take precedence over the SDK directory on PATH.
    const auto* base = OrtGetApiBase();
    if (!base->GetApi(ORT_API_VERSION))
        throw std::runtime_error(std::string("Incompatible ONNX Runtime ") + base->GetVersionString());
}

bool strict_options(const Ort::SessionOptions& options) {
    return static_cast<const OrtSessionOptions*>(options) &&
           options.GetConfigEntryOrDefault(disable_cpu, "") == "1" &&
           options.GetConfigEntryOrDefault(record_nodes, "") == "1";
}

#ifdef _WIN32
// Some MCDM devices also appear in ComputeAccelerator. Keep its driver
// information and only supplement it with known hardware PCI IDs.
void add_dxcore_npus(std::vector<NpuDevice>& devices) {
    using Microsoft::WRL::ComPtr;
    const auto check = [](HRESULT hr) {
        if (FAILED(hr)) throw std::system_error(hr, std::system_category(), "DXCore NPU discovery");
    };
    ComPtr<IDXCoreAdapterFactory> factory;
    check(DXCoreCreateAdapterFactory(factory.GetAddressOf()));
    ComPtr<IDXCoreAdapterList> adapters;
    check(factory->CreateAdapterList(1, &DXCORE_ADAPTER_ATTRIBUTE_D3D12_GENERIC_ML, adapters.GetAddressOf()));
    std::vector<ComputeAccelerator> ids;
    for (uint32_t i = 0; i < adapters->GetAdapterCount(); ++i) {
        ComPtr<IDXCoreAdapter> adapter;
        check(adapters->GetAdapter(i, adapter.GetAddressOf()));
        bool physical = false;
        check(adapter->GetProperty(DXCoreAdapterProperty::IsHardware, &physical));
        if (!physical) continue;
        DXCoreHardwareID id{};
        check(adapter->GetProperty(DXCoreAdapterProperty::HardwareID, &id));
        char pci[32]{};
        std::snprintf(pci, sizeof(pci), "PCI\\VEN_%04X&DEV_%04X", id.vendorID, id.deviceID);
        ids.push_back({pci, {}, adapter->IsValid()});
    }
    for (auto& device : windows_npus(ids)) {
        if (device.architecture == "unknown" || std::any_of(devices.begin(), devices.end(),
                [&](const auto& d) { return d.pci_id == device.pci_id; })) continue;
        device.driver = "DXCore";
        devices.push_back(std::move(device));
    }
}
#endif
}  // namespace

NpuOrtInventory discover_npu_ort() {
    require_ort_api();
    NpuOrtInventory inventory{discover_npus(), Ort::GetAvailableProviders()};
#ifdef _WIN32
    add_dxcore_npus(inventory.devices);
#endif
    return inventory;
}

Ort::SessionOptions strict_npu_options() {
    require_ort_api();
    Ort::SessionOptions options;
    options.AddConfigEntry(disable_cpu, "1").AddConfigEntry(record_nodes, "1");
    return options;
}

NpuOrtRequest prepare_npu_ort(const Ort::Env& env, const NpuOrtInventory& inventory, NpuProvider provider) {
    using Status = NpuProviderStatus;
    if (!static_cast<const OrtEnv*>(env)) return {Status::RuntimeProviderAbsent};
    auto options = strict_npu_options();
    if (!strict_options(options)) return {Status::SilentCpuFallbackRefused};
    // Report the explicit provider request independently of physical discovery.
    const auto name = npu_ep_name(provider);
    if (name.empty() || std::find(inventory.providers.begin(), inventory.providers.end(), name) ==
                        inventory.providers.end()) return {Status::RuntimeProviderAbsent};
    const auto status = npu_preflight(inventory, provider);
    if (status != Status::PendingAudit) return {status};
    if (provider == NpuProvider::OnnxVitisAi)
        options.AppendExecutionProvider_VitisAI();
    else
        options.AppendExecutionProvider_OpenVINO_V2({{"device_type", "NPU"}});
    return {status, std::move(options)};
}

NpuNodeAudit audit_npu_nodes(const Ort::Session& session, NpuProvider provider) {
    NpuNodeAudit audit;
    for (const auto& graph : session.GetEpGraphAssignmentInfo())
        audit.record(provider, graph.GetEpName(), graph.GetNodes().size());
    return audit;
}

NpuProviderStatus qualify_npu_ort(const NpuOrtInventory& inventory, NpuProvider provider,
                                  const Ort::SessionOptions& options, const Ort::Session& session,
                                  std::span<const float> cpu, std::span<const float> candidate,
                                  NpuPrecision precision, NpuParityBounds bounds) {
    if (!strict_options(options)) return NpuProviderStatus::SilentCpuFallbackRefused;
    const auto audit = audit_npu_nodes(session, provider);
    return evaluate_npu_evidence(inventory, provider, true, audit,
                                 npu_logit_parity(cpu, candidate, precision, bounds));
}
#endif

}  // namespace kr::ai
