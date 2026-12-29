// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_device_select.hpp"
#include "kr/cli.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr::ai;
namespace fs = std::filesystem;

kr::detail::JsonValue parse(const std::string& json) {
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    return root;
}

struct Tree {
    fs::path root = fs::temp_directory_path() /
        ("kr-npu-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path sys = root / "sys", dev = root / "dev";

    Tree() { REQUIRE(fs::create_directory(root)); }
    ~Tree() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    fs::path add(const std::string& name, const std::string& vendor, const std::string& id,
                 const std::string& driver) const {
        const auto pci = sys / "class/accel" / name / "device";
        fs::create_directories(pci);
        fs::create_directories(dev / "accel");
        std::ofstream(pci / "vendor") << vendor << '\n';
        std::ofstream(pci / "device") << id << '\n';
        std::ofstream(pci / "driver") << driver << '\n';
        std::ofstream(dev / "accel" / name) << "";
        return pci;
    }
    std::vector<NpuDevice> probe() const { return linux_npus(sys, dev); }
};

TEST_CASE("Linux accelerator inventory is bounded, sorted and checks access", "[ai_npu]") {
    Tree tree;
    CHECK(tree.probe().empty());
    fs::create_directories(tree.sys / "class/accel");
    CHECK(tree.probe().empty());
    const auto intel = tree.add("accel2", "0x8086", "0x7D1D", "intel_vpu");
    std::ofstream(intel / "firmware_version") << "intel-firmware";
    const auto first = tree.add("accel0", "0x1022", "0x1502", "amdxdna");
    std::ofstream(first / "fw_version") << "1.5.5.391";
    std::ofstream(first / "driver_version") << "v1";
    const auto second = tree.add("accel1", "0x1022", "0x17f0", "amdxdna");
#ifndef _WIN32
    fs::remove(second / "driver");
    fs::create_directories(tree.sys / "amdxdna/module");
    fs::create_directory_symlink(tree.sys / "amdxdna", second / "driver");
    std::ofstream(tree.sys / "amdxdna/module/srcversion") << "src-id";
#else
    std::ofstream(second / "driver_version") << "src-id";
#endif
    tree.add("accel3", "0x8086", "0xffff", "intel_vpu");
    tree.add("accel4", "0xabcd", "0x1502", "amdxdna");
    tree.add("accel5", "0x1022", "0x1502junk", "amdxdna");
    tree.add("accel6", "0x1022", "0x1502", "other");
    tree.add("accel7", "0x1022", "0x1502", "amdxdna");
    fs::remove(tree.dev / "accel/accel7");
    tree.add("accelbad", "0x1022", "0x1502", "amdxdna");
    tree.add("accel", "0x1022", "0x1502", "amdxdna");
    tree.add("card0", "0x1022", "0x1502", "amdxdna");
    const auto devices = tree.probe();
    REQUIRE(devices.size() == 6);
    CHECK(devices == tree.probe());
    CHECK(devices[0].node == "accel/accel0");
    CHECK(devices[0].architecture == "xdna1");
    CHECK(devices[0].driver_version == "v1");
    CHECK(devices[0].firmware_version == "1.5.5.391");
    CHECK(devices[0].status == NpuStatus::Ready);
    CHECK(devices[1].architecture == "xdna2");
    CHECK(devices[1].driver == "amdxdna");
    CHECK(devices[1].driver_version == "src-id");
    CHECK(devices[2].vendor == NpuVendor::IntelNpu);
    CHECK(devices[2].architecture == "intel_npu_3720");
    CHECK(devices[2].firmware_version == "intel-firmware");
    CHECK(devices[3].architecture == "unknown");
    CHECK(devices[4].status == NpuStatus::DriverMissing);
    CHECK(devices[5].status == NpuStatus::DriverMissing);
    fs::permissions(tree.dev / "accel/accel0", fs::perms::owner_read);
    const auto denied = tree.probe();
    REQUIRE(denied.size() == devices.size());
    CHECK(denied.front().status == NpuStatus::PermissionDenied);
    fs::permissions(tree.dev / "accel/accel0", fs::perms::owner_all);
    const auto inventory = parse(npu_inventory_json(denied)).obj_val.at("npus").arr_val;
    CHECK(inventory.at(0).obj_val.at("status").str_val == "permission_denied");
    CHECK(inventory.at(1).obj_val.at("status").str_val == "runtime_unavailable");
    CHECK(inventory.at(4).obj_val.at("driver_status").str_val == "driver_missing");
}

TEST_CASE("ComputeAccelerator inventory uses PCI IDs and the live driver state", "[ai_npu]") {
    std::vector<ComputeAccelerator> adapters{
        {R"(PCI\VEN_8086&DEV_B03E\1)", "32.1", true},
        {R"(PCI\VEN_1022&DEV_17F0&SUBSYS_12345678\2)", "v2", true},
        {R"(pci\ven_8086&dev_643e)", "v1", false},
        {R"(PCI\VEN_8086&DEV_AD1D)", "v3", true},
        {R"(PCI\VEN_1002&DEV_1502)", "gpu", true},
        {R"(PCI\VEN_1022&DEV_1502bad)", "", true},
        {R"(PCI\VEN_1022&DEV_zzzz)", "", true},
        {"PCI", "", false}};
    const auto devices = windows_npus(adapters);
    std::reverse(adapters.begin(), adapters.end());
    CHECK(devices == windows_npus(adapters));
    REQUIRE(devices.size() == 4);
    CHECK(devices[0].vendor == NpuVendor::AmdXdna);
    CHECK(devices[0].pci_id == "1022:17f0");
    CHECK(devices[0].driver_version == "v2");
    CHECK(devices[1].status == NpuStatus::DriverMissing);
    CHECK(devices[1].architecture == "intel_npu_4000");
    CHECK(devices[2].architecture == "intel_npu_3720");
    CHECK(devices[3].architecture == "intel_npu_5000");
    CHECK(devices[3].status == NpuStatus::Ready);
}

TEST_CASE("Live NPU discovery is optional and diagnostic only", "[ai_npu]") {
    const auto inventory = discover_npus();
    const auto json = npu_inventory_json(inventory);
    CHECK(parse(json).obj_val.at("npus").arr_val.size() == inventory.size());
    CHECK(json == npu_inventory_json(inventory));
    CHECK(npu_inventory_json({}) == R"({"schema_version":1,"npus":[]})");
    std::ostringstream out, err;
    CHECK(kr::run_cli({"--ai-npus"}, out, err) == kr::kExitOk);
    CHECK(err.str().empty());
    CHECK(parse(out.str()).obj_val.contains("npus"));
    CHECK(kr::run_cli({"--ai-npus", "board.dsn"}, out, err) == kr::kExitUsage);
}

struct Calibration {
    Workload w{std::string(64, '1'), std::string(64, '2'), "rank", "fp32", 5, 1024, 7,
               "fixed public graph", {{"embedding", 0.25}}, 3, WorkloadClass::Embedding, ModelFormat::Onnx};
    std::int64_t tick = 0;
    DeviceSelector selector{[this] { return tick; }};
    NpuBackend backend{{NpuVendor::AmdXdna, "accel0", "1022:1502", "xdna1", "amdxdna", "v1", "fw"},
                       NpuProvider::OnnxVitisAi, "1.0", true};
    std::function<void(Sample&, Phase)> mutate;
    int runs = 0;
    std::int64_t latency = 50;

    Runtime runtime(const std::string& id) {
        return {id, id == "cpu", true,
                [this, id] {
                    if (id == "npu") return ai_device_profile(backend, "ORT", std::string(64, '3'), 512);
                    return DeviceProfile{id, "v1", "local", std::string(64, '4'), false, id == "igpu", 1024};
                },
                [this, id](const Workload&, std::string_view, Phase phase) {
                    Sample sample;
                    sample.observed_devices = {id};
                    sample.peak_bytes = 256;
                    sample.output.scores = {{2}, {0.5, 0.5}};
                    sample.output.ids = {"a", "b"};
                    sample.output.tensors["embedding"] = {{2}, {1.0, 0.0}};
                    if (id == "npu") {
                        ++runs;
                        tick += latency;
                        if (mutate) mutate(sample, phase);
                    } else tick += id == "cpu" ? 100 : id == "igpu" ? 40 : 30;
                    return sample;
                }};
    }

    std::vector<Runtime> devices{runtime("cpu"), runtime("npu")};

    Calibration() { backend.device.status = NpuStatus::Ready; }
    Selection select() { return selector.ai_device_select(w, devices); }
    Reply reply() { return selector.reply(w, devices, "private"); }
};

TEST_CASE("A qualified NPU takes small ONNX tasks with CPU replay", "[ai_npu]") {
    Calibration c;
    c.devices.push_back(c.runtime("igpu"));
    c.devices.push_back(c.runtime("gpu"));
    c.mutate = [](Sample& s, Phase) { s.output.tensors.at("embedding").values[0] += 0.01; };
    for (auto kind : {WorkloadClass::Embedding, WorkloadClass::Placement, WorkloadClass::Routability,
                      WorkloadClass::Repair, WorkloadClass::Portfolio}) {
        c.w.workload_class = kind;
        auto reply = c.reply();
        REQUIRE(reply.output);
        CHECK(reply.selection.selected == "npu");
        CHECK(reply.ranked_ids == std::vector<std::string>{"a", "b"});
        CHECK(reply.output->tensors.at("embedding").values[0] == 1.01);
        const auto trial = parse(reply.selection.json(c.w)).obj_val.at("trials").arr_val.back().obj_val;
        const auto& npu = trial.at("npu").obj_val;
        CHECK(npu.at("qualified").bool_val);
        CHECK(npu.at("provider").str_val == "onnx_vitis_ai");
        const auto& eligible = npu.at("eligible").obj_val;
        CHECK(eligible.at(npu.at("workload_class").str_val).bool_val);
        CHECK_FALSE(eligible.at("local_llm").bool_val);
    }
    c.backend.provider = NpuProvider::None;
    CHECK(c.select().selected == "gpu");
    c.devices.pop_back();
    CHECK(c.select().selected == "igpu");
    c.devices.pop_back();
    CHECK(c.select().selected == "cpu");
}

TEST_CASE("NPU verdicts depend on the hardware, provider and model", "[ai_npu]") {
    Calibration c;
    REQUIRE(c.select().selected == "npu");
    REQUIRE(c.select().cache_hit);
    CHECK(c.runs == 4);
    SECTION("driver") { c.backend.device.driver_version = "v2"; }
    SECTION("firmware") { c.backend.device.firmware_version = "next"; }
    SECTION("accelerator") { c.backend.device.hardware_id = "accel1"; }
    SECTION("runtime provider") { c.backend.provider_version = "2"; }
    SECTION("model digest") { c.w.model_sha256.front() = 'a'; }
    SECTION("probe") { c.w.public_input += " v2"; }
    SECTION("DirectML") { c.backend.provider = NpuProvider::OnnxDirectMlNpu; }
    SECTION("Intel") {
        const std::vector<ComputeAccelerator> intel{{R"(PCI\VEN_8086&DEV_643E)", "v1", true}};
        c.backend.device = windows_npus(intel).at(0);
        c.backend.provider = NpuProvider::OnnxOpenVinoNpu;
    }
    const auto report = c.select();
    CHECK_FALSE(report.cache_hit);
    CHECK(report.selected == "npu");
    CHECK(c.runs == 8);
    CHECK(parse(report.json(c.w)).obj_val.at("trials").arr_val.size() == 2);
}

TEST_CASE("A local LLM needs explicit ONNX support, opt-in and memory", "[ai_npu]") {
    Calibration c;
    c.w.workload_class = WorkloadClass::LocalLlm;
    c.w.required_bytes = 512;
    c.backend.supports_onnx_llm = true;
    std::string expected = "cpu";
    SECTION("default uses CPU") {}
    SECTION("default uses GPU") {
        c.devices.push_back(c.runtime("gpu"));
        expected = "gpu";
    }
    SECTION("opt in") {
        c.w.allow_npu_llm = true;
        SECTION("fits exactly") { expected = "npu"; }
        SECTION("GGUF") { c.w.format = ModelFormat::Gguf; }
        SECTION("provider cannot load it") { c.backend.supports_onnx_llm = false; }
        SECTION("unknown footprint") { c.w.required_bytes = 0; }
        SECTION("insufficient device memory") { ++c.w.required_bytes; }
        SECTION("project limit") { c.w.memory_limit_bytes = 511; }
    }
    const auto report = c.select();
    CHECK(report.selected == expected);
    CHECK(c.runs == (expected == "npu" ? 4 : 0));
    if (expected != "npu") CHECK(report.trials.back().npu_status == NpuStatus::UnsupportedModel);
}

TEST_CASE("Ineligible NPU candidates never run", "[ai_npu]") {
    Calibration c;
    std::string status = "runtime_unavailable";
    SECTION("missing provider") { c.backend.provider = NpuProvider::None; }
    SECTION("unversioned provider") { c.backend.provider_version.clear(); }
    SECTION("wrong vendor") { c.backend.provider = NpuProvider::OnnxOpenVinoNpu; }
    SECTION("QNN") { c.backend.provider = NpuProvider::OnnxQnn; }
    SECTION("Core ML") {
        c.backend.device.vendor = NpuVendor::AppleAne;
        c.backend.provider = NpuProvider::CoreMlAne;
    }
    SECTION("network enabled") { c.backend.offline = false; }
    SECTION("no device access") {
        c.backend.device.status = NpuStatus::PermissionDenied;
        status = "permission_denied";
    }
    SECTION("missing driver") {
        c.backend.device.status = NpuStatus::DriverMissing;
        status = "driver_missing";
    }
    SECTION("unrecognized driver status fails closed") {
        c.backend.device.status = static_cast<NpuStatus>(99);
        status = "unknown";
    }
    SECTION("unknown device") {
        c.backend.device.architecture = "unknown";
        status = "unsupported_model";
    }
    SECTION("unclassified") {
        c.w.workload_class = WorkloadClass::Generic;
        status = "unsupported_model";
    }
    const auto report = c.select();
    CHECK(report.selected == "cpu");
    CHECK(c.runs == 0);
    const auto trial = parse(report.json(c.w)).obj_val.at("trials").arr_val.back().obj_val;
    const auto& npu = trial.at("npu").obj_val;
    CHECK(npu.at("status").str_val == status);
    CHECK_FALSE(npu.at("qualified").bool_val);
    CHECK_FALSE(npu.at("fallback_reason").str_val.empty());
}

TEST_CASE("NPU parity, deterministic repeats and offline operation are mandatory", "[ai_npu]") {
    Calibration c;
    std::string reason;
    SECTION("max error") {
        c.mutate = [](Sample& s, Phase) { s.output.scores.values[0] += 0.01; };
        reason = "score outside bound";
    }
    SECTION("rank reversal inside score tolerance") {
        c.mutate = [](Sample& s, Phase) { s.output.scores.values[1] += 0.00001; };
        reason = "rank mismatch";
    }
    SECTION("cosine inside tensor tolerance") {
        c.mutate = [](Sample& s, Phase) { s.output.tensors.at("embedding").values[1] = 0.1; };
        reason = "cosine mismatch";
    }
    SECTION("zero vector has no direction") {
        c.w.tensor_bounds.at("embedding") = 1;
        c.mutate = [](Sample& s, Phase) { s.output.tensors.at("embedding").values[0] = 0; };
        reason = "cosine mismatch";
    }
    SECTION("one changed repeat") {
        c.mutate = [&](Sample& s, Phase) {
            if (c.runs == 4) s.output.scores.values[0] += 0.00001;
        };
        reason = "nondeterministic";
    }
    SECTION("timeout") {
        c.w.npu_timeout_ns = 49;
        reason = "timeout";
    }
    SECTION("network attempt") {
        c.mutate = [](Sample& s, Phase) { s.network_access = true; };
        reason = "network access";
    }
    SECTION("partial CPU execution") {
        c.mutate = [](Sample& s, Phase) { s.observed_devices.push_back("cpu"); };
        reason = "undeclared device";
    }
    SECTION("provider error") {
        c.mutate = [](Sample&, Phase) { throw std::runtime_error("failed"); };
        reason = "runtime failed";
    }
    const auto report = c.select();
    CHECK(report.selected == "cpu");
    CHECK(report.trials.back().rejection == reason);
    CHECK(c.select().cache_hit);
    const auto trial = parse(report.json(c.w)).obj_val.at("trials").arr_val.back().obj_val;
    CHECK(trial.at("npu").obj_val.at("fallback_reason").str_val == reason);
    if (reason == "cosine mismatch" || reason == "nondeterministic" || reason == "rank mismatch" ||
        reason == "score outside bound")
        CHECK(trial.at("npu").obj_val.at("status").str_val == "parity_failed");
}

TEST_CASE("Missing version and invalid CPU reference cannot produce a stale qualification", "[ai_npu]") {
    Calibration c;
    SECTION("unversioned driver") {
        c.backend.device.driver_version.clear();
        REQUIRE(c.select().selected == "npu");
        CHECK_FALSE(c.select().cache_hit);
        CHECK(c.runs == 8);
    }
    SECTION("CPU failed after warmup") {
        auto cpu = c.devices[0].run;
        c.devices[0].run = [cpu](const auto& w, auto input, auto phase) {
            auto sample = cpu(w, input, phase);
            if (phase == Phase::Measure) sample.failure = "failed";
            return sample;
        };
        const auto report = c.select();
        CHECK(report.selected.empty());
        CHECK(report.trials.back().npu_status != NpuStatus::Ready);
    }
    SECTION("networked CPU cannot qualify an NPU") {
        auto cpu = c.devices[0].run;
        c.devices[0].run = [cpu](const auto& w, auto input, auto phase) {
            auto sample = cpu(w, input, phase);
            sample.network_access = true;
            return sample;
        };
        CHECK(c.select().selected.empty());
        CHECK(c.runs == 0);
    }
    SECTION("NPU cannot replace the CPU reference") {
        c.devices.erase(c.devices.begin());
        c.devices.front().cpu = true;
        CHECK(c.select().selected.empty());
        CHECK(c.runs == 0);
    }
}

TEST_CASE("NPU timing overlap and errors on private inputs fall back safely", "[ai_npu]") {
    Calibration c;
    SECTION("no resolved advantage over CPU") {
        std::string reason;
        SECTION("overlap") {
            c.latency = 100;
            reason = "CPU timing overlap";
        }
        SECTION("CPU wins") {
            c.latency = 101;
            reason = "slower than CPU";
        }
        const auto report = c.select();
        CHECK(report.selected == "cpu");
        const auto trial = parse(report.json(c.w)).obj_val.at("trials").arr_val.back().obj_val;
        CHECK(trial.at("npu").obj_val.at("fallback_reason").str_val == reason);
    }
    SECTION("a faster GPU wins when the ONNX LLM opts in") {
        c.w.workload_class = WorkloadClass::LocalLlm;
        c.w.allow_npu_llm = true;
        c.w.required_bytes = 512;
        c.backend.supports_onnx_llm = true;
        c.devices.push_back(c.runtime("gpu"));
        const auto report = c.select();
        CHECK(report.selected == "gpu");
        const auto trial = parse(report.json(c.w)).obj_val.at("trials").arr_val.back().obj_val;
        CHECK(trial.at("npu").obj_val.at("fallback_reason").str_val == "another device selected");
    }
    SECTION("the model fails only on a reply") {
        c.mutate = [](Sample& s, Phase p) {
            if (p == Phase::Reply) s.failure = "timeout";
        };
        REQUIRE(c.select().selected == "npu");
        const auto reply = c.reply();
        REQUIRE(reply.output);
        CHECK(reply.selection.selected == "cpu");
        CHECK(reply.selection.trials.back().rejection == "timeout");
        CHECK_FALSE(c.select().cache_hit);
    }
}

}  // namespace
