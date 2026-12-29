// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_device_select.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <utility>

#if defined(_WIN32) && defined(_MSC_VER)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>
#endif

namespace {
using namespace kr::ai;

struct Rig {
    Workload w{std::string(64, '1'), std::string(64, '2'), "rank", "fp32", 5, 1024, 7,
               "fixed public graph", {{"embedding", 0.25}}, 1};
    std::int64_t tick = 0;
    DeviceSelector selector{[this] { return tick; }};
    std::map<std::string, std::vector<int>> latency{{"cpu", {90, 110, 100}}, {"gpu", {60, 40, 50}}};
    std::map<std::string, std::size_t> calls;
    std::vector<std::string> trace;
    DeviceProfile profile{"RX 9070 XT", "v1", "Vulkan", std::string(64, '3'), false, false, 2048};
    std::function<void(Sample&, Phase)> change;
    std::vector<Runtime> devices{device("gpu"), device("cpu")};

    Runtime device(const std::string& id) {
        const bool cpu = id == "cpu";
        return {id, cpu, true,
                [this, cpu] {
                    if (!cpu) return profile;
                    return DeviceProfile{"CPU", "host", "portable", std::string(64, '4'), false, true, 4096};
                },
                [this, id, cpu](const Workload& task, std::string_view input, Phase phase) {
                    CHECK(task == w);
                    CHECK(input == (phase == Phase::Reply ? "private" : w.public_input));
                    Sample sample;
                    sample.observed_devices = {id, id};
                    sample.peak_bytes = cpu ? 128 : 256;
                    sample.transfer_ns = cpu ? 0 : 5;
                    auto& output = sample.output;
                    output.scores = {{3}, {0, 0.5, 0.5}};
                    output.ids = {"z", "b", "a"};
                    output.tensors["embedding"] = {{1, 2}, {1.0, -2.0}};
                    output.masks = {1, 1, 1};
                    output.actions = {"first", "second"};
                    output.verified_claims = {"checked"};
                    output.refusals = {"refused"};
                    if (phase == Phase::Warmup) {
                        trace.push_back("warm " + id);
                        tick += 9000;
                        sample.cold_load_ns = 8000;
                    } else if (phase == Phase::Measure) {
                        const auto& values = latency.at(id);
                        tick += values[calls[id]++ % values.size()];
                        trace.push_back(id);
                    } else {
                        trace.push_back("reply " + id);
                    }
                    if (!cpu && change) change(sample, phase);
                    return sample;
                }};
    }

    Selection select() { return selector.ai_device_select(w, devices); }
    Reply reply() { return selector.reply(w, devices, "private"); }
};

TEST_CASE("AI device calibration discards warmup and alternates outside routing", "[ai_device_select]") {
    Rig r;
    const auto result = r.select();
    REQUIRE(result.selected == "gpu");
    CHECK(r.trace == std::vector<std::string>{"warm cpu", "warm gpu", "cpu", "gpu", "gpu", "cpu", "cpu", "gpu"});
    REQUIRE(result.trials.size() == 2);
    const auto& gpu = result.trials.back();
    CHECK(gpu.cold_load_ns == 8000);
    CHECK(gpu.min_ns == 40);
    CHECK(gpu.median_ns == 50);
    CHECK(gpu.max_ns == 60);
    CHECK(gpu.units_per_second == 100000000);
    CHECK(gpu.transfer_ns == 5);
    CHECK(gpu.peak_bytes == 256);
    CHECK(r.tick == 18450);
    const auto before = r.tick;
    REQUIRE(r.reply().selection.cache_hit);
    CHECK(r.tick == before);
    CHECK(r.calls.at("cpu") == 3);
    CHECK(r.calls.at("gpu") == 3);
}

TEST_CASE("AI device selection prefers the CPU on touching ranges and stable IDs otherwise", "[ai_device_select]") {
    Rig r;
    SECTION("ranges overlap at one endpoint") {
        r.latency["gpu"] = {50, 90, 40};
        auto result = r.select();
        CHECK(result.selected == "cpu");
        CHECK(result.reason == "not resolved");
    }
    SECTION("CPU wins outright") {
        r.latency["gpu"] = {150, 130, 140};
        CHECK(r.select().selected == "cpu");
    }
    SECTION("even median and reversed enumeration") {
        r.w.rounds = 4;
        r.latency["gpu"] = {25, 65, 45, 55};
        r.latency["a"] = {35, 45, 55, 75};
        r.devices.push_back(r.device("a"));
        auto result = r.select();
        CHECK(result.selected == "a");
        CHECK(result.trials.at(1).median_ns == 50);
        CHECK(r.calls.at("a") == 4);
        std::reverse(r.devices.begin(), r.devices.end());
        CHECK(r.select().cache_hit);
    }
}

TEST_CASE("AI score bounds include equality and CPU replay resolves rank reversals", "[ai_device_select]") {
    Rig r;
    r.change = [](Sample& s, Phase) {
        s.output.scores.values = {0.0001, 0.5005, 0.4995};
        s.output.tensors.at("embedding").values[0] += 0.25;
    };
    SECTION("boundary and exact CPU tie") {
        auto reply = r.reply();
        CHECK(reply.selection.selected == "gpu");
        REQUIRE(reply.output);
        CHECK(reply.output->scores.values == std::vector<double>{0, 0.5, 0.5});
        CHECK(reply.ranked_ids == std::vector<std::string>{"a", "b", "z"});
    }
    SECTION("overlapping intervals with unequal CPU scores") {
        auto run = r.devices.back().run;
        r.devices.back().run = [run](const auto& w, auto input, auto phase) {
            auto sample = run(w, input, phase);
            sample.output.scores.values[2] += 0.00005;
            return sample;
        };
        auto reply = r.reply();
        CHECK(reply.selection.selected == "gpu");
        CHECK(reply.ranked_ids == std::vector<std::string>{"a", "b", "z"});
    }
    SECTION("one step above the absolute bound") {
        r.change = [](Sample& s, Phase) { s.output.scores.values[0] = std::nextafter(0.0001, 1.0); };
        CHECK(r.select().trials.back().rejection == "score outside bound");
    }
    SECTION("one step above the relative bound") {
        r.change = [](Sample& s, Phase) {
            s.output.scores.values[1] = std::nextafter(0.5 + 0.0001 + 0.001 * 0.5, 1.0);
        };
        CHECK(r.select().trials.back().rejection == "score outside bound");
    }
}

TEST_CASE("AI device rejects unverified outputs before measurement", "[ai_device_select]") {
    using Mutation = std::function<void(Output&)>;
    const std::vector<std::pair<std::string, Mutation>> cases{
        {"nonfinite value", [](auto& o) { o.scores.values[1] = std::numeric_limits<double>::quiet_NaN(); }},
        {"nonfinite value", [](auto& o) { o.tensors.begin()->second.values[0] = std::numeric_limits<double>::infinity(); }},
        {"shape mismatch", [](auto& o) { o.scores.shape = {1, 3}; }},
        {"shape mismatch", [](auto& o) { o.tensors.begin()->second.shape = {2, 1}; }},
        {"invalid shape", [](auto& o) { o.scores.values.pop_back(); }},
        {"tensor outside bound", [](auto& o) { o.tensors.begin()->second.values[0] += 0.26; }},
        {"tensor set mismatch", [](auto& o) { o.tensors["unknown"] = o.scores; }},
        {"missing tensor", [](auto& o) { o.tensors.clear(); o.tensors["other"] = o.scores; }},
        {"invalid stable ID", [](auto& o) { o.ids[0] = o.ids[2]; }},
        {"score ID count", [](auto& o) { o.ids.clear(); }},
        {"ID mismatch", [](auto& o) { o.ids[0] = "x"; }},
        {"mask mismatch", [](auto& o) { o.masks[0] = 0; }},
        {"claim mismatch", [](auto& o) { o.verified_claims.clear(); }},
        {"refusal mismatch", [](auto& o) { o.refusals.clear(); }},
        {"action order mismatch", [](auto& o) { std::swap(o.actions[0], o.actions[1]); }},
    };
    for (const auto& [reason, mutate] : cases) {
        CAPTURE(reason);
        Rig test;
        test.change = [&](Sample& s, Phase) { mutate(s.output); };
        const auto report = test.select();
        CHECK(report.selected == "cpu");
        CHECK(report.trials.back().rejection == reason);
        CHECK(test.calls.count("gpu") == 0);
    }
}

TEST_CASE("AI device records missing traces, software drivers and shared memory pressure", "[ai_device_select]") {
    Rig r;
    std::string expected;
    SECTION("partial CPU execution") {
        r.change = [](Sample& s, Phase) { s.observed_devices[1] = "cpu"; };
        expected = "undeclared device";
    }
    SECTION("unknown placement") {
        r.change = [](Sample& s, Phase) { s.observed_devices.clear(); };
        expected = "missing operation trace";
    }
    SECTION("software driver") {
        r.profile.software_driver = true;
        expected = "software driver";
    }
    SECTION("shared pages are in use") {
        r.profile.shared_memory = true;
        r.profile.available_bytes = 255;
        expected = "memory limit";
    }
    SECTION("memory spike after warmup") {
        r.change = [](Sample& s, Phase phase) { if (phase == Phase::Measure) s.peak_bytes = 1025; };
        expected = "memory limit";
    }
    SECTION("unapproved runtime cannot probe") {
        r.devices.front().approved = false;
        r.devices.front().probe = []() -> DeviceProfile { FAIL("probe ran"); return {}; };
        expected = "not approved";
    }
    SECTION("no driver") {
        r.profile.driver.clear();
        expected = "incomplete profile";
    }
    SECTION("probe exception") {
        r.devices.front().probe = []() -> DeviceProfile { throw std::runtime_error("unavailable"); };
        expected = "probe failed";
    }
    auto report = r.select();
    CHECK(report.selected == "cpu");
    CHECK(report.trials.back().rejection == expected);
}

TEST_CASE("AI device rechecks live replies and discards a lost device", "[ai_device_select]") {
    Rig r;
    REQUIRE(r.select().selected == "gpu");
    std::string expected;
    SECTION("device lost") {
        r.change = [](Sample& s, Phase phase) {
            if (phase == Phase::Reply) {
                s.failure = "device lost";
                s.output.actions.clear();
            }
        };
        expected = "device lost";
    }
    SECTION("bad reply after cache hit") {
        r.change = [](Sample& s, Phase phase) {
            if (phase == Phase::Reply) s.output.scores.values[0] = -1;
        };
        expected = "score outside bound";
    }
    SECTION("exception") {
        r.change = [](Sample&, Phase phase) {
            if (phase == Phase::Reply) throw std::runtime_error("lost");
        };
        expected = "runtime failed";
    }
    auto result = r.reply();
    REQUIRE(result.output);
    CHECK(result.output->actions == std::vector<std::string>{"first", "second"});
    CHECK(result.output->scores.values[0] == 0);
    CHECK(result.selection.selected == "cpu");
    CHECK(result.selection.trials.back().rejection == expected);
    CHECK(r.trace.back() == "reply cpu");
    CHECK_FALSE(r.select().cache_hit);
}

TEST_CASE("AI device returns evidence only without a valid CPU", "[ai_device_select]") {
    Rig r;
    SECTION("no CPU") { r.devices.pop_back(); }
    SECTION("approval withdrawn") { r.devices.back().approved = false; }
    SECTION("duplicate ID") { r.devices.front().id = "cpu"; }
    SECTION("invalid digest") { r.w.model_sha256 = "v2"; }
    SECTION("invalid tensor contract") { r.w.tensor_bounds["embedding"] = -1; }
    SECTION("CPU exceeds limit") { r.w.memory_limit_bytes = 127; }
    SECTION("CPU score is not finite") {
        auto run = r.devices.back().run;
        r.devices.back().run = [run](const auto& w, auto input, auto phase) {
            auto sample = run(w, input, phase);
            sample.output.scores.values[0] = -std::numeric_limits<double>::infinity();
            return sample;
        };
    }
    SECTION("CPU fails during timing") {
        auto run = r.devices.back().run;
        r.devices.back().run = [run](const auto& w, auto input, auto phase) {
            auto sample = run(w, input, phase);
            if (phase == Phase::Measure) sample.failure = "CPU failed";
            return sample;
        };
    }
    SECTION("CPU fails during replay") {
        auto run = r.devices.back().run;
        r.devices.back().run = [run](const auto& w, auto input, auto phase) {
            auto sample = run(w, input, phase);
            if (phase == Phase::Reply) sample.failure = "CPU unavailable";
            return sample;
        };
    }
    auto result = r.reply();
    CHECK_FALSE(result.output);
    CHECK(result.ranked_ids.empty());
    CHECK(result.selection.selected.empty());
    CHECK_FALSE(result.selection.reason.empty());
}

TEST_CASE("AI device probes each startup and invalidates the complete workload key", "[ai_device_select]") {
    Rig r;
    int probes = 0;
    r.devices.front().probe = [&] { ++probes; return r.profile; };
    REQUIRE_FALSE(r.select().cache_hit);
    REQUIRE(r.select().cache_hit);
    CHECK(probes == 2);
    CHECK(r.calls.at("gpu") == 3);
    SECTION("driver") { r.profile.driver = "v2"; }
    SECTION("hardware") { r.profile.hardware = "other card"; }
    SECTION("runtime") { r.profile.runtime = "other runtime"; }
    SECTION("runtime digest") { r.profile.runtime_sha256[0] = 'a'; }
    SECTION("model") { r.w.model_sha256[0] = 'a'; }
    SECTION("artifact") { r.w.manifest_sha256[0] = 'b'; }
    SECTION("task") { r.w.task = "classify"; }
    SECTION("precision") { r.w.precision = "fp16"; }
    SECTION("size") { ++r.w.input_size; }
    SECTION("memory limit") { r.w.memory_limit_bytes = 256; }
    SECTION("public case") { r.w.public_input += " changed"; }
    SECTION("bounds") { r.w.tensor_bounds["embedding"] = 0; }
    CHECK_FALSE(r.select().cache_hit);
    CHECK(probes == 3);
    CHECK(r.calls.at("gpu") == 6);
}

TEST_CASE("AI device drops the reply if the CPU retry fails", "[ai_device_select]") {
    Rig r;
    int attempts = 0;
    auto run = r.devices.back().run;
    r.devices.back().run = [&](const Workload& w, auto input, auto phase) {
        auto sample = run(w, input, phase);
        if (phase == Phase::Reply && ++attempts == 2) sample.failure = "CPU lost";
        return sample;
    };
    r.change = [](Sample& s, Phase phase) {
        if (phase == Phase::Reply) s.observed_devices[0] = "unknown";
    };
    const auto reply = r.reply();
    CHECK(attempts == 2);
    CHECK_FALSE(reply.output);
    CHECK(reply.ranked_ids.empty());
    CHECK(reply.selection.selected.empty());
    CHECK(reply.selection.trials.front().rejection == "CPU lost");
    CHECK(reply.selection.trials.back().rejection == "undeclared device");
}

TEST_CASE("AI device checks the CPU alone and refuses a stopped calibration clock", "[ai_device_select]") {
    Rig r;
    r.devices.erase(r.devices.begin());
    REQUIRE(r.reply().selection.selected == "cpu");
    r.selector = DeviceSelector{[] { return 0; }};
    const auto result = r.reply();
    CHECK_FALSE(result.output);
    CHECK(result.selection.trials.front().rejection == "invalid clock");
}

TEST_CASE("AI device profiles keep hardware and providers separate", "[ai_device_select]") {
    struct Case { const char* hardware; const char* runtime; bool shared; };
    for (auto c : {Case{"RX 9070 XT", "Vulkan", false}, Case{"RX 7900 XTX", "HIP", false},
                   Case{"780M", "DirectML", true}, Case{"M5 Max 128 GB", "Metal", true},
                   Case{"M5 Max 128 GB", "Core ML", true}, Case{"NVIDIA", "CUDA", false},
                   Case{"Intel", "Level Zero", true}}) {
        CAPTURE(c.hardware, c.runtime);
        kr::gpu::Device device;
        std::snprintf(device.name, sizeof(device.name), "%s", c.hardware);
        std::snprintf(device.driver, sizeof(device.driver), "%s", "v1");
        device.flags.unified_memory = kr::gpu::flag(c.shared);
        Rig r;
        r.profile = ai_device_profile(device, c.runtime, std::string(64, 'a'), 128ull << 30, false);
        const auto report = r.select();
        REQUIRE(report.selected == "gpu");
        const auto& p = report.trials.back().profile;
        CHECK(p.hardware == c.hardware);
        CHECK(p.runtime == c.runtime);
        CHECK(p.shared_memory == c.shared);
    }
}

TEST_CASE("AI device report is stable and records each rejection without input text", "[ai_device_select]") {
    Rig r;
    r.devices.push_back(r.device("other"));
    r.profile.driver = "v1\n\"driver\"\\";
    r.change = [](Sample& s, Phase) { s.observed_devices.back() = "unknown"; };
    auto report = r.select();
    const auto json = report.json(r.w);
    std::reverse(r.devices.begin(), r.devices.end());
    r.selector = DeviceSelector{[&] { return r.tick; }};
    CHECK(r.select().json(r.w) == json);
    CHECK(json.find(r.w.public_input) == std::string::npos);
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    const auto& trials = root.obj_val.at("trials").arr_val;
    REQUIRE(trials.size() == 3);
    for (std::size_t i : {1u, 2u}) {
        const auto& obj = trials.at(i).obj_val;
        CHECK(obj.at("requested").str_val == report.trials.at(i).requested);
        CHECK(obj.at("driver").str_val == r.profile.driver);
        CHECK(obj.at("observed_devices").arr_val.back().str_val == "unknown");
        CHECK(obj.at("rejection").str_val == "undeclared device");
    }
}

#if defined(_WIN32) && defined(_MSC_VER)
TEST_CASE("AI device reads local Windows adapters without granting runtime approval", "[ai_device_select]") {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory1> factory;
    const auto status = CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()));
    if (status == DXGI_ERROR_UNSUPPORTED) SKIP("DXGI is unavailable");
    REQUIRE(SUCCEEDED(status));
    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter1> adapter;
        const auto hr = factory->EnumAdapters1(index, adapter.GetAddressOf());
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        REQUIRE(SUCCEEDED(hr));
        DXGI_ADAPTER_DESC1 desc{};
        REQUIRE(SUCCEEDED(adapter->GetDesc1(&desc)));
        kr::gpu::Device device;
        REQUIRE(WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, device.name,
                                    static_cast<int>(sizeof(device.name)), nullptr, nullptr) > 0);
        LARGE_INTEGER version{};
        if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version)))
            std::snprintf(device.driver, sizeof(device.driver), "%lld", version.QuadPart);
        const bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        // A display adapter does not prove that a model can run. DXGI alone cannot
        // supply an approved runtime digest or its available inference memory.
        const auto profile = ai_device_profile(device, "DXGI", {}, 0, software);
        CAPTURE(profile.hardware, profile.driver);
        CHECK_FALSE(profile.hardware.empty());
        CHECK(profile.software_driver == software);
        Rig r;
        r.profile = profile;
        auto report = r.select();
        CHECK(report.selected == "cpu");
        CHECK(report.trials.back().rejection == "incomplete profile");
    }
}
#endif

}  // namespace
