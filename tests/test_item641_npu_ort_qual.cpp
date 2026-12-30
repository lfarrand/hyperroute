// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_npu_ort_qual.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

namespace {
using namespace kr::ai;
using Status = NpuProviderStatus;
using Precision = NpuPrecision;
constexpr auto vitis = NpuProvider::OnnxVitisAi;
constexpr auto openvino = NpuProvider::OnnxOpenVinoNpu;
constexpr std::array<float, 3> reference{1, 0.5f, -1};

NpuOrtInventory fixture() {
    const ComputeAccelerator adapters[] = {
        {"PCI\\VEN_1022&DEV_17F0", "1", true}, {"PCI\\VEN_8086&DEV_7D1D", "2", true}
    };
    return {windows_npus(adapters), {"VitisAIExecutionProvider", "OpenVINOExecutionProvider"}};
}

TEST_CASE("641 parity bounds apply independently to the three precisions", "[npu]") {
    const auto inventory = fixture();
    for (auto precision : {Precision::Int8, Precision::Bf16, Precision::Int4}) {
        const double bound = precision == Precision::Int8 ? 0.05 : precision == Precision::Bf16 ? 0.01 : 0.12;
        const std::array<float, 2> cpu{10, 0};
        const auto below = std::nextafter(static_cast<float>(bound), 0.f);
        const auto above = std::nextafter(static_cast<float>(bound), 1.f);
        const auto good = npu_logit_parity(cpu, std::array{10.f, below}, precision);
        REQUIRE(good.passed);
        CHECK(good.max_abs_diff == below);
        CHECK(good.mean_abs_diff == below / 2.0);
        CHECK(good.cosine_similarity > 0.999);
        CHECK(good.cosine_similarity < 1);
        CHECK(good.top1_rank_match);
        CHECK(good.logit_order_preserved);
        const auto bad = npu_logit_parity(cpu, std::array{10.f, above}, precision);
        CHECK_FALSE(bad.passed);
        CHECK(bad.top1_rank_match);
        for (auto ep : {vitis, openvino}) {
            CHECK(evaluate_npu_evidence(inventory, ep, true, {3}, good) == Status::AvailableQualified);
            CHECK(evaluate_npu_evidence(inventory, ep, true, {3}, bad) == Status::ParityBoundsExceeded);
        }
    }
    const std::array<float, 3> shifted{1.125f, 0.5625f, -1.125f};
    CHECK(npu_logit_parity(reference, shifted, Precision::Int4, {.int4 = 0.125}).passed);
    CHECK_FALSE(npu_logit_parity(reference, shifted, Precision::Int4).passed);
}

TEST_CASE("641 invalid evidence, changed ties and small rank inversions fail closed", "[npu]") {
    const auto parity = [](auto a, auto b, NpuParityBounds bounds = {}) {
        return npu_logit_parity(a, b, Precision::Bf16, bounds);
    };
    const std::array<float, 3> close{1, 0.999f, 0.998f};
    const auto flip = parity(close, std::array{0.999f, 1.f, 0.998f});
    CHECK_FALSE(flip.passed);
    CHECK_FALSE(flip.top1_rank_match);
    CHECK(flip.cosine_similarity > 0.999);
    CHECK(evaluate_npu_evidence(fixture(), vitis, true, {1}, flip) == Status::ParityBoundsExceeded);
    const auto lower = parity(close, std::array{1.f, 0.998f, 0.999f});
    CHECK(lower.top1_rank_match);
    CHECK_FALSE(lower.logit_order_preserved);
    CHECK_FALSE(lower.passed);
    const std::array<float, 3> tie{1, 1, 0.998f};
    CHECK(parity(tie, tie).passed);
    CHECK_FALSE(parity(close, tie).passed);
    CHECK_FALSE(parity(tie, close).passed);
    const std::array<float, 2> zeros{}, small{0.001f, 0.001f};
    CHECK(parity(zeros, zeros).passed);
    CHECK_FALSE(parity(zeros, small, {.min_cosine = 0}).passed);
    CHECK_FALSE(parity(small, zeros).passed);
    CHECK_FALSE(parity(std::array{0.001f, 0.f}, std::array{0.f, -0.001f}).passed);
    CHECK_FALSE(parity(zeros, close).passed);
    CHECK_FALSE(npu_logit_parity({}, {}, Precision::Int8).passed);
    CHECK_FALSE(npu_logit_parity(close, close, static_cast<Precision>(99)).passed);
    for (float value : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        CHECK_FALSE(parity(std::array{value, 1.f}, small).passed);
        CHECK_FALSE(parity(small, std::array{1.f, value}).passed);
        CHECK_FALSE(parity(close, close, {.bf16 = value}).passed);
        CHECK_FALSE(parity(close, close, {.min_cosine = value}).passed);
    }
    CHECK_FALSE(parity(close, close, {.bf16 = -1}).passed);
}

TEST_CASE("641 strict placement requires a ready matching device and a complete NPU assignment", "[npu]") {
    auto inventory = fixture();
    REQUIRE(inventory.devices.size() == 2);
    const auto same = npu_logit_parity(reference, reference, Precision::Int8);
    CHECK(npu_preflight(inventory, NpuProvider::None) == Status::RuntimeProviderAbsent);
    for (auto ep : {vitis, openvino}) {
        CHECK(npu_preflight(inventory, ep) == Status::PendingAudit);
        CHECK(evaluate_npu_evidence(inventory, ep, false, {1}, same) == Status::SilentCpuFallbackRefused);
        for (auto audit : {NpuNodeAudit{}, NpuNodeAudit{0, 1}, NpuNodeAudit{3, 1}, NpuNodeAudit{3, 0, 1}})
            CHECK(evaluate_npu_evidence(inventory, ep, true, audit, same) == Status::SilentCpuFallbackRefused);
        CHECK(evaluate_npu_evidence(inventory, ep, true, {1}, {}) == Status::ParityBoundsExceeded);
    }
    NpuNodeAudit mixed;
    mixed.record(vitis, "VitisAIExecutionProvider", 3);
    mixed.record(vitis, "VitisAIExecutionProvider", 2);
    mixed.record(vitis, "CPUExecutionProvider", 1);
    mixed.record(vitis, "OpenVINOExecutionProvider", 4);
    mixed.record(vitis, "", 1);
    CHECK(mixed.assigned_ep_nodes == 5);
    CHECK(mixed.cpu_fallback_nodes == 1);
    CHECK(mixed.other_nodes == 5);
    CHECK(evaluate_npu_evidence(inventory, vitis, true, mixed, same) == Status::SilentCpuFallbackRefused);
    inventory.devices.pop_back();
    CHECK(evaluate_npu_evidence(inventory, openvino, true, {1}, same) == Status::HardwareAbsent);
    inventory.providers = {"CPUExecutionProvider", "VitisAIExecutionProviderOther", "OpenVINOExecutionProvider"};
    CHECK(npu_preflight(inventory, vitis) == Status::RuntimeProviderAbsent);
    inventory.devices.front().status = NpuStatus::PermissionDenied;
    CHECK(npu_preflight(inventory, vitis) == Status::DriverUnavailable);
    inventory.devices.front().status = NpuStatus::Ready;
    inventory.devices.front().architecture = "unknown";
    CHECK(npu_preflight(inventory, vitis) == Status::DriverUnavailable);
}

#ifdef KR_AI_NPU_ORT
TEST_CASE("641 live ORT preflight never supplies CPU options for missing providers", "[npu][ort]") {
    const auto live = discover_npu_ort();
    Ort::Env env(ORT_LOGGING_LEVEL_FATAL, "item641-probe");
    env.DisableTelemetryEvents();
    CHECK(prepare_npu_ort(Ort::Env{nullptr}, live, vitis).status == Status::RuntimeProviderAbsent);
    std::cout << "ORT " << Ort::GetVersionString() << " devices=" << live.devices.size() << " providers:";
    for (const auto& ep : live.providers) std::cout << ' ' << ep;
    std::cout << '\n';
    for (auto ep : {vitis, openvino}) {
        const auto name = npu_ep_name(ep);
        const auto preflight = npu_preflight(live, ep);
        const auto request = prepare_npu_ort(env, live, ep);
        const bool available = std::find(live.providers.begin(), live.providers.end(), name) != live.providers.end();
        CHECK(request.status == (available ? preflight : Status::RuntimeProviderAbsent));
        CHECK((static_cast<const OrtSessionOptions*>(request.options) != nullptr) ==
              (request.status == Status::PendingAudit));
        if (preflight == Status::HardwareAbsent) std::cout << name << " HardwareAbsent\n";
        if (!available) {
            CHECK(request.status == Status::RuntimeProviderAbsent);
            // Simulate a stale positive inventory. The real ORT append must also fail.
            try {
                static_cast<void>(prepare_npu_ort(env, fixture(), ep));
                FAIL("ORT accepted an unadvertised provider");
            } catch (const Ort::Exception& error) {
                const std::string message = error.what();
                std::cout << name << " RuntimeProviderAbsent, ORT append refused: " << message << '\n';
                const auto api = ep == vitis ? "SessionOptionsAppendExecutionProvider_VitisAI"
                                             : "SessionOptionsAppendExecutionProvider_OpenVINO_V2";
                REQUIRE(message.find(api) != std::string::npos);
                REQUIRE(message.find("Failed to load shared library") != std::string::npos);
            }
        }
        auto absent = fixture();
        absent.devices.clear();
        CHECK(prepare_npu_ort(env, absent, ep).status == Status::HardwareAbsent);
    }
}

TEST_CASE("641 ORT refuses a CPU-only graph and exposes the CPU assignment in a separate control", "[npu][ort]") {
    // ONNX IR 8, opset 13, float[2] x -> Relu -> y. No external data or weights.
    constexpr unsigned char model[] = {
        8, 8, 58, 63, 10, 18, 10, 1, 120, 18, 1, 121, 26, 4, 114, 101, 108, 117, 34, 4, 82, 101, 108,
        117, 18, 7, 99, 111, 110, 116, 114, 111, 108, 90, 15, 10, 1, 120, 18, 10, 10, 8, 8, 1, 18, 4,
        10, 2, 8, 2, 98, 15, 10, 1, 121, 18, 10, 10, 8, 8, 1, 18, 4, 10, 2, 8, 2, 66, 4, 10, 0, 16, 13
    };
    auto options = strict_npu_options();
    Ort::Env env(ORT_LOGGING_LEVEL_FATAL, "item641");
    env.DisableTelemetryEvents();
    REQUIRE(options.GetConfigEntry("session.disable_cpu_ep_fallback") == "1");
    REQUIRE(options.GetConfigEntry("session.record_ep_graph_assignment_info") == "1");
    try {
        Ort::Session unexpected(env, model, sizeof(model), options);
        FAIL("CPU-only session accepted under strict NPU policy");
    } catch (const Ort::Exception& error) {
        const std::string message = error.what();
        std::cout << "Strict session refused: " << message << '\n';
        REQUIRE(message.find("CPU") != std::string::npos);
        REQUIRE(message.find("fallback") != std::string::npos);
    }
    Ort::SessionOptions control;
    control.AddConfigEntry("session.record_ep_graph_assignment_info", "1");
    Ort::Session cpu(env, model, sizeof(model), control);
    for (auto ep : {vitis, openvino}) {
        const auto audit = audit_npu_nodes(cpu, ep);
        REQUIRE(audit.assigned_ep_nodes == 0);
        REQUIRE(audit.cpu_fallback_nodes == 1);
        REQUIRE(audit.other_nodes == 0);
        CHECK(qualify_npu_ort(fixture(), ep, control, cpu, reference, reference, Precision::Int8) ==
              Status::SilentCpuFallbackRefused);
        // Even if strict options were requested and logits match exactly, CPU placement vetoes them.
        CHECK(qualify_npu_ort(fixture(), ep, options, cpu, reference, reference, Precision::Int8) ==
              Status::SilentCpuFallbackRefused);
    }
}
#endif
}  // namespace
