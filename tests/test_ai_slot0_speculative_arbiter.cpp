// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_flm_npu_provider.hpp"
#include "kr/ai_gpu_arbiter.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace kr::ai_gpu;
using namespace kr::ai_kv_offload;
using namespace std::chrono_literals;
using kr::input_sha256;

struct Cache {
    fs::path root = fs::canonical(fs::temp_directory_path()) / ("slot819-" + std::to_string(std::random_device{}()));
    fs::path file = root / "slot0.kv";
    KvPrefixKey key{input_sha256("m"), input_sha256("b"), input_sha256("r"), input_sha256("d"), "F16"};
    Policy policy{32, 0, root, std::string(32, 'x')};
    Snapshot payload{'k', 0, 'v'};
    std::uint64_t bytes = 0;
    int fills = 0, restores = 0;
    bool compatible = true;
    Backend backend{
        [this](const auto&) { ++fills; bytes = 8; return true; },
        [this] { return payload; },
        [this](auto data) {
            ++restores;
            bytes = 8;
            return compatible && std::ranges::equal(data, payload);
        },
        [this] { bytes = 0; }, [this] { return bytes; },
        [this](const auto& k, auto) { return backend.prefill(k); }
    };

    Cache() { REQUIRE(fs::create_directory(root)); }
    ~Cache() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void seed() {
        Slot0Manager manager(policy, backend);
        REQUIRE(manager.prewarm(key, {}));
        CHECK(manager.telemetry().disk_kv_bytes == 3);
    }
};

TEST_CASE_METHOD(Cache, "Slot 0 authenticates a prefix across worker lifetimes", "[slot819]") {
    seed();
    std::ifstream stream(file, std::ios::binary);
    std::string data(std::istreambuf_iterator<char>(stream), {});
    stream.close();
    REQUIRE(data.size() == 195);
    // Independent HMAC-SHA256 vector for the two hex digests and 32 'x' bytes.
    REQUIRE(data.substr(128, 64) == "88336c771417a59e864ee772675d3a0dfb838b2833a9e36a4eb09d03cddd8d4f");
    Slot0Manager slot(policy, backend);
    auto lease = slot.acquire_slot0(key, Consumer::ExplainPopup, 0);
    CHECK(lease.result == Acquisition::RestoredFromDisk);
    CHECK_FALSE(slot.prewarm(key, {}));
    CHECK_FALSE(slot.yield_gpu(0));
    CHECK(slot.release(lease, 0));
    CHECK(slot.yield_gpu(8));
    REQUIRE(slot.offload_to_disk());
    REQUIRE(slot.prewarm(key, {}));
    CHECK(slot.telemetry().restore_disk_count == 2);
    CHECK(slot.telemetry().restore_over_budget <= 2);
    CHECK(fills == 1);
    CHECK(restores == 2);
    CHECK(slot.prewarm(key, {}));
    CHECK(slot.telemetry().hit_gpu_count == 1);
}

TEST_CASE_METHOD(Cache, "Invalid persistent prefixes are refused and replaced", "[slot819]") {
    seed();
    auto expected = Acquisition::CorruptSnapshotPurged;
    SECTION("payload") { std::fstream(file, std::ios::binary | std::ios::in | std::ios::out).seekp(193).put('!'); }
    SECTION("forged digest") {
        std::fstream edit(file, std::ios::binary | std::ios::in | std::ios::out);
        edit.seekp(64) << input_sha256("bad");
        edit.seekp(192) << "bad";
    }
    SECTION("truncated") { fs::resize_file(file, 192); }
    SECTION("wrong secret") { policy.persistence_key[0] = 'z'; }
    SECTION("different board") {
        key.board_sha256 = input_sha256("b2");
        expected = Acquisition::InvalidatedStale;
    }
    SECTION("incompatible state") { compatible = false; }
    SECTION("oversized file") { fs::resize_file(file, 1024); policy.max_snapshot_bytes = 4; }
    SECTION("hard link") { fs::create_hard_link(file, root / "alias"); }
    {
        Slot0Manager slot(policy, backend);
        CHECK(slot.acquire_slot0(key, Consumer::ExplainPopup, 0).result == expected);
        CHECK(restores == (compatible ? 0 : 1));
        CHECK(fills == 2);
    }
    compatible = true;
    Slot0Manager reopened(policy, backend);
    CHECK(reopened.acquire_slot0(key, Consumer::ExplainPopup, 0).result == Acquisition::RestoredFromDisk);
}

TEST_CASE_METHOD(Cache, "Persistence failures leave a usable resident prefix", "[slot819]") {
    auto bad = policy;
    bad.persistence_key.pop_back();
    CHECK_THROWS_AS(Slot0Manager(bad, backend), std::invalid_argument);
    policy.max_snapshot_bytes = 2;
    Slot0Manager slot(policy, backend);
    REQUIRE(slot.prewarm(key, {}));
    CHECK(slot.telemetry().snapshot_write_failures == 1);
    CHECK(to_json(slot.telemetry()).find("\"snapshot_write_failures\":1") != std::string::npos);
    CHECK_FALSE(fs::exists(file));
    CHECK_FALSE(slot.offload_to_disk());
    CHECK(slot.yield_gpu(0));
    CHECK(bytes == 0);
}

TEST_CASE_METHOD(Cache, "Pressure without a checkpoint never starts slow storage work", "[slot819]") {
    policy.persistence_key.clear();
    int saves = 0;
    backend.save = [&] { ++saves; return payload; };
    Slot0Manager slot(policy, backend);
    REQUIRE(slot.prewarm(key, {}));
    REQUIRE(slot.yield_gpu(0));
    CHECK(saves == 0);
    CHECK(bytes == 0);
}

TEST_CASE_METHOD(Cache, "An unsafe persistent destination cannot be replaced", "[slot819]") {
    REQUIRE(fs::create_directory(file));
    Slot0Manager slot(policy, backend);
    CHECK(slot.acquire_slot0(key, Consumer::ExplainPopup, 0).result == Acquisition::PurgeFailed);
    CHECK(fills == 0);
}

TEST_CASE("Greedy verification commits a matching prefix and exactly one correction", "[slot819]") {
    DraftVerify controller;
    CHECK(controller.stats().acceptance_rate() == 0);
    std::size_t removed = 0;
    Decoders models{
        [](Token t) { return t == 1 ? 9 : t + 1; },
        [](auto input) {
            Tokens result;
            for (auto t : input) result.push_back(t + 1);
            return result;
        },
        [&](auto n) { removed += n; return true; },
        [](Token t) { return t == 4; }
    };
    const Tokens expected{1, 2, 3, 4};
    CHECK(controller.decode(models, 0, 8, 4, expected) == expected);
    CHECK(removed == 2);
    CHECK(controller.stats().drafted == 6);
    CHECK(controller.stats().accepted == 3);
    CHECK(controller.stats().acceptance_rate() == 0.5);
    CHECK(controller.enabled());
    CHECK_THROWS_AS(controller.decode(models, 0, 5, 17), std::invalid_argument);
    models.trim = [](auto) { return false; };
    CHECK_THROWS_AS(controller.decode(models, 0, 4, 4), std::runtime_error);
    models.verify = [](auto) { return Tokens{}; };
    CHECK_THROWS_AS(controller.decode(models, 0, 4, 4), std::runtime_error);
}

TEST_CASE("A single Pro mismatch latches standalone mode, including at position zero", "[slot819]") {
    DraftVerify gate;
    const Tokens reference{1, 2, 3};
    Decoders models{[](auto t) { return t + 1; }, [](auto in) { return Tokens(in.size(), 7); },
                    [](auto) { return true; }, [](auto) { return false; }};
    Tokens emitted;
    models.emit = [&](auto token) { emitted.push_back(token); };
    REQUIRE(gate.decode(models, 0, 3, 3, reference) == reference);
    CHECK(emitted == reference);
    CHECK(gate.stats().divergence == 0);
    CHECK_FALSE(gate.enabled());
    CHECK(gate.decode(models, 0, 3, 3) == Tokens{7, 7, 7});
    CHECK(gate.stats().drafted == 0);
    CHECK_FALSE(gate.check_parity(Tokens{1, 2}, reference));
    CHECK(gate.stats().divergence == 0);
    DraftVerify other;
    CHECK_FALSE(other.check_parity(Tokens{1, 2}, reference));
    CHECK(other.stats().divergence == 2);
    DraftVerify early;
    models.end = [](Token) { return true; };
    emitted.clear();
    const Tokens longer{7, 8};
    CHECK(early.decode(models, 0, 3, 3, longer) == longer);
    CHECK(early.stats().divergence == 1);
    CHECK(emitted == longer);
}

TEST_CASE_METHOD(Cache, "Foreground claims interrupt prefill and drain before admission", "[slot819]") {
    std::promise<void> started;
    std::atomic_int attempts = 0;
    backend.prewarm = [&](const auto& k, std::stop_token stop) {
        if (++attempts != 1) return backend.prefill(k);
        std::promise<void> interrupted;
        std::stop_callback notify(stop, [&] { interrupted.set_value(); });
        started.set_value();
        interrupted.get_future().wait();
        return false;
    };
    Slot0Manager slot(policy, backend);
    Arbiter arb(16, 0, 0ms, [&](auto budget) { return slot.yield_gpu(budget); });
    auto job = arb.project_open(slot, key, 8);
    started.get_future().wait();
    {
        auto route = arb.claim(Workload::Autoroute);
        CHECK(attempts == 1);
        std::thread render([&] { auto held = arb.claim(Workload::StudioGpuRender); });
        render.join();
        CHECK(arb.admission(Workload::AiBackgroundPrewarm).paused);
        CHECK_FALSE(arb.admission(Workload::AiInteractiveQuery).paused);
    }
    REQUIRE(job.get());
    CHECK(attempts == 2);
    CHECK(bytes == 8);
    {
        auto sweep = arb.claim(Workload::Em3dSpiceSweep);
        CHECK(slot.telemetry().residency == Residency::DiskOffloaded);
        CHECK(bytes == 0);
    }
    CHECK(arb.project_open(slot, key, 8).get());
    CHECK(restores == 1);
    CHECK_FALSE(arb.project_open(slot, key, 17).get());
    CHECK_FALSE(arb.project_open(slot, key, 4).get());
    CHECK(bytes == 0);
}

TEST_CASE_METHOD(Cache, "Cooldown, cancellation and failed drains are fail closed", "[slot819]") {
    CHECK_THROWS_AS(Arbiter(1, 2, 0ms, {}), std::invalid_argument);
    Arbiter arb(16, 0, 1h, [](auto) { return false; });
    CHECK_THROWS_AS(static_cast<void>(arb.claim(Workload::InteractivePanZoom)), std::runtime_error);
    CHECK_THROWS_AS(static_cast<void>(arb.claim(Workload::AiInteractiveQuery)), std::invalid_argument);
    CHECK_THROWS_AS(arb.admission(Workload::Autoroute), std::invalid_argument);
    CHECK(arb.admission(Workload::AiBackgroundPrewarm).paused);
    CHECK_FALSE(arb.admission(Workload::AiBackgroundPrewarm, Arbiter::Clock::now() + 2h).paused);
    Slot0Manager slot(policy, backend);
    std::stop_source cancel;
    auto job = arb.project_open(slot, key, 8, cancel.get_token());
    cancel.request_stop();
    CHECK_FALSE(job.get());
    CHECK(fills == 0);
    Arbiter other(16, 0, 0ms, [](auto) { return true; });
    key.board_sha256.clear();
    CHECK_THROWS_AS(other.project_open(slot, key, 8).get(), std::invalid_argument);
}

TEST_CASE("The same byte ceiling constrains Metal, Vulkan and expert placement", "[slot819]") {
    using namespace kr::ai_flm;
    HardwareProfile host;
    host.apple_metal = host.vulkan_igpu = host.xdna2 = host.flm_trusted = true;
    host.npu = host.metal = host.igpu = host.cpu = host.discrete = {100, 20, 1};
    PromptWorkload work{kr::ai_moe::Tier::Fast4B, 600, 32, 200, true, 4096};
    Arbiter arb(4ULL << 30, 0, 0ms, [](auto) { return true; });
    auto select = [&] { return select_local_ai_backend(host, work, arb.admission(Workload::AiInteractiveQuery)); };
    CHECK(select()->backend == kr::ai_flm::Backend::APPLE_METAL);
    {
        auto pan = arb.claim(Workload::InteractivePanZoom);
        CHECK_FALSE(select_local_ai_backend(host, work, arb.admission(Workload::AiBackgroundPrewarm)));
        CHECK(select()->backend == kr::ai_flm::Backend::XDNA2_NPU_FLM);
        host.flm_trusted = false;
        CHECK(select()->backend == kr::ai_flm::Backend::CPU);
    }
    host.apple_metal = false;
    CHECK(select()->backend == kr::ai_flm::Backend::VULKAN_IGPU);
    host.discrete_available_mib = 16384;
    CHECK(select()->backend == kr::ai_flm::Backend::DISCRETE_GPU);
    using namespace kr::ai_moe;
    Hardware hw{64, 24};
    hw.gpu_budget_bytes = arb.admission(Workload::AiInteractiveQuery).gpu_budget_bytes;
    const auto plan = plan_moe_offload(ProMoe_30B_A3B_Q4, hw);
    CHECK(plan.status == Status::Ok);
    CHECK(plan.gpu_vram_used <= hw.gpu_budget_bytes);
    CHECK(plan.n_cpu_moe > 0);
    hw.unified_memory = true;
    CHECK(plan_moe_offload(Pro8B_Dense_Q6, hw).status == Status::InsufficientVram);
}
} // namespace

TEST_CASE("Live headroom and admission apply before device calibration", "[slot819]") {
    using namespace kr::ai_flm;
    using kr::ai_moe::available_vram;
    constexpr auto gib = 1ULL << 30;
    CHECK(available_vram(2 * gib, 10 * gib, UINT64_MAX) == 0);
    CHECK(available_vram(6 * gib, 10 * gib, UINT64_MAX) == 4 * gib);
    CHECK(available_vram(9 * gib, 10 * gib, gib) == gib);
    CHECK(available_vram(2 * gib, gib, UINT64_MAX) == 0);
    HardwareProfile host;
    host.apple_metal = host.vulkan_igpu = host.xdna2 = host.flm_trusted = true;
    PromptWorkload work{kr::ai_moe::Tier::Fast4B, 600, 512, 0, false, 1024};
    CHECK_FALSE(admit_backend(host, work, {true, gib}));
    CHECK(admit_backend(host, work, {false, gib}) == kr::ai_flm::Backend::APPLE_METAL);
    host.apple_metal = false;
    CHECK(admit_backend(host, work, {false, gib}) == kr::ai_flm::Backend::XDNA2_NPU_FLM);
    host.flm_trusted = false;
    CHECK(admit_backend(host, work, {false, gib}) == kr::ai_flm::Backend::VULKAN_IGPU);
    CHECK(admit_backend(host, work, {false, gib - 1}) == kr::ai_flm::Backend::CPU);
    host.discrete_available_mib = 16384;
    work.tier = kr::ai_moe::Tier::Pro8B;
    CHECK(admit_backend(host, work, {false, gib}) == kr::ai_flm::Backend::DISCRETE_GPU);
}
