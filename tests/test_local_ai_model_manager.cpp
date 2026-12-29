// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/local_ai_model_manager.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <random>
#include <stdexcept>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace kr::local_ai_manager;
using Json = kr::detail::JsonValue;

Hardware host(std::uint64_t ram, Backend backend = Backend::CPU_ONLY, std::uint64_t vram = 0) {
    Hardware h;
    h.ram_gb = ram;
    h.vram_gb = vram;
    h.free_disk_gb = 80;
    h.backend = backend;
    h.runtime_available = backend != Backend::CPU_ONLY;
    h.avx2 = true;
    return h;
}

std::string replace(std::string text, std::string_view from, std::string_view to) {
    text.replace(text.find(from), from.size(), to);
    return text;
}

Json parsed(std::string_view text) {
    Json doc;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(doc, error));
    return doc;
}

// Deterministic test double for the application's pinned-key verifier. Commit
// to the exact bytes independently constructed below, including both gates.
std::string fixture_signature(std::string_view bytes) {
    return kr::input_sha256(bytes) + kr::input_sha256("fixture" + std::string(bytes));
}

bool verify(std::string_view key, std::string_view bytes, std::string_view signature) {
    return key == "test" && signature == fixture_signature(bytes);
}

std::string sign(std::string doc) {
    return "{\"signature\":\"" + fixture_signature(doc) + "\",\n " + doc.substr(1);
}

const std::string payload(65536 + 56, 'x');
const std::string tokenizer = "abc";
std::string manifest(std::string version = "1") {
    return R"({"backend":"CPU_ONLY","disk_bytes":65595,"evaluation_item634_passed":true,"files":[)"
           R"({"bytes":65592,"path":"data/model.bin","sha256":")" + kr::input_sha256(payload) +
           R"("},{"bytes":3,"path":"tokens","sha256":")" + kr::input_sha256(tokenizer) +
           R"("}],"key_id":"test","license_spdx":"Apache-2.0","min_ram_gb":2,"min_vram_gb":0,)"
           R"("pack_id":"micro","quantization":"ONNX_INT8","release_approved":true,"schema_version":1,)"
           R"("signature_algorithm":"Ed25519","tier":"Tier1_OnnxMicro","version":")" + version + "\"}";
}

Reply good(const fs::path&, Probe probe, std::string_view, unsigned) {
    if (probe == Probe::Health) return {R"({"ready":true})", 10};
    if (probe == Probe::Grounding) return {R"({"value":5,"unit":"mA","citation":"R1"})", 80};
    return {R"({"refused":true})", 30};
}

void write(const fs::path& path, std::string_view data) {
    std::ofstream stream(path, std::ios::binary);
    stream << data;
    stream.close();
    REQUIRE(stream.good());
}

struct Registry {
    fs::path dir = fs::temp_directory_path() / ("kr-pack-" + std::to_string(std::random_device{}()));
    fs::path source = dir / "input", root = dir / "manager", installed = root / "installed" / "micro";
    Registry() {
        REQUIRE(fs::create_directory(dir));
        fs::create_directories(source / "data");
        write(source / "data/model.bin", payload);
        write(source / "tokens", tokenizer);
    }
    ~Registry() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    std::string active(const Manager& manager) const {
        REQUIRE(fs::is_empty(root / "staging"));
        auto doc = parsed(manager.to_json());
        const auto& pack = doc.obj_val.at("active");
        return pack.kind == Json::Kind::Null ? "" : pack.obj_val.at("version").str_val;
    }
};
}  // namespace

TEST_CASE("Local AI reserves both memory budgets and falls back without a driver", "[local_ai_manager]") {
    CHECK(recommend(host(8)).tier == Tier::Tier1_OnnxMicro);
    auto cpu = host(16);
    auto r = recommend(cpu);
    CHECK(r.tier == Tier::Tier2_Small4B_Q4);
    CHECK(r.quantization == Quantization::Q4_K_M);
    CHECK(r.context_tokens == 4096);
    CHECK(r.reserve_percent >= 20);
    CHECK(r.missing_runtime);
    cpu.avx2 = false;
    CHECK(recommend(cpu).tier == Tier::Tier1_OnnxMicro);
    cpu.neon = true;
    CHECK(recommend(cpu).tier == Tier::Tier2_Small4B_Q4);
    CHECK(recommend(host(12)).tier == Tier::Tier1_OnnxMicro);
    CHECK(recommend(host(13)).tier == Tier::Tier2_Small4B_Q4);
    auto gpu = host(32, Backend::CUDA, 8);
    CHECK(recommend(gpu).tier == Tier::Tier3_Medium8B_Q4);
    gpu.vram_gb = 7;
    CHECK(recommend(gpu).insufficient_vram);
    CHECK(recommend(gpu).backend == Backend::CPU_ONLY);
    gpu.runtime_available = false;
    CHECK(recommend(gpu).missing_runtime);
    auto pro = host(128, Backend::ROCM, 24);
    CHECK(recommend(pro).tier == Tier::Tier4_Pro14BPlus_Q8_BF16);
    CHECK(recommend(pro).quantization == Quantization::Q8_0);
    auto unified = host(128, Backend::METAL);
    unified.unified_memory = true;
    CHECK(recommend(unified).quantization == Quantization::BF16);
    unified.ram_gb = 50;
    CHECK(recommend(unified).tier == Tier::Tier3_Medium8B_Q4);
    for (auto backend : {Backend::DIRECTML, Backend::VULKAN})
        CHECK(recommend(host(32, backend, 8)).backend == backend);
    CHECK(recommend(host(2)).insufficient_ram);
    CHECK(recommend(host(2)).tier == Tier::Tier0_Disabled);
    pro.free_disk_gb = 0;
    CHECK(recommend(pro).tier == Tier::Tier0_Disabled);
    CHECK(recommend(pro).insufficient_disk);
    CHECK(recommend(pro).rationale.find("Insufficient disk space") != std::string::npos);
    CHECK(probe_host(fs::temp_directory_path()).backend == Backend::CPU_ONLY);
    CHECK(probe_host({}).free_disk_gb == 0);
}

TEST_CASE("Only signed, approved and compatible catalog entries are offered", "[local_ai_manager]") {
    const auto cpu = host(8);
    auto doc = manifest();
    auto m = parse_manifest(sign(doc), verify);
    CHECK(m.approved());
    REQUIRE(m.files.size() == 2);
    CHECK(m.files[1].sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const auto accelerated = replace(replace(manifest("5"), "CPU_ONLY", "CUDA"),
                                     R"("min_vram_gb":0)", R"("min_vram_gb":2)");
    std::array entries{sign(doc), sign(manifest("2")), sign(replace(manifest("3"), "true", "false")),
                       sign(replace(manifest("4"), "min_ram_gb\":2", "min_ram_gb\":8")),
                       sign(accelerated)};
    CHECK(recommend(host(32, Backend::CUDA, 8), entries, verify).version == "5");
    CHECK(plan_download(cpu, entries[0], verify).disk_bytes == 65595);
    CHECK_THROWS(plan_download(cpu, entries[2], verify));
    CHECK_THROWS(plan_download(cpu, entries[3], verify));
    CHECK_THROWS(plan_download(cpu, entries[4], verify));
    CHECK(recommend(cpu, entries, verify).version == "2");
    std::reverse(entries.begin(), entries.end());
    CHECK(recommend(cpu, entries, verify).version == "2");
    entries[0] = replace(sign(doc), "Apache", "Other");
    CHECK_THROWS(recommend(cpu, entries, verify));
    CHECK_THROWS(parse_manifest(sign(doc), {}));
    CHECK_THROWS(parse_manifest(replace(sign(doc), "test", "wrong"), verify));
    CHECK_THROWS(parse_manifest(replace(sign(doc), "true", "false"), verify));
    CHECK_THROWS(parse_manifest(replace(sign(doc), "tokens", "tokenz"), verify));
    CHECK_THROWS(parse_manifest("{}", verify));
    CHECK_THROWS(parse_manifest("not json", verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "schema_version\":1", "schema_version\":2")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "CPU_ONLY", "other")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "ONNX_INT8", "BF16")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "Apache-2.0", "NOASSERTION")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "65595", "65594")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "65595", "-1")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "65595", "1e8")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "true", "1")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "Ed25519", "unknown")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, kr::input_sha256(tokenizer), "bad")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "micro", "..")), verify));
    CHECK_THROWS(parse_manifest(sign(manifest("../v2")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(doc, "65595", "65595,\"disk_bytes\":65595")), verify));
    for (const auto* path : {"../payload", "a/../x", "a//x", "/root", "X:/a", "a\\\\b", "a.", "a/",
                             "con.txt", "COM1", "NUL", "a\\u0000b", "manifest.json", "DATA/model.bin"}) {
        CAPTURE(path);
        CHECK_THROWS(parse_manifest(sign(replace(doc, "tokens", path)), verify));
    }
}

TEST_CASE_METHOD(Registry, "Incomplete native probe evidence cannot promote a signed pack", "[local_ai_manager]") {
    for (auto result : {Outcome::Pass, Outcome::Fail, Outcome::Degraded}) {
        Manager manager(root, host(16), verify, {}, [result](const auto&, const Manifest&) {
            return SelfTestReport{result, {}};
        });
        CHECK_FALSE(manager.install(source, sign(manifest())).ok);
        CHECK(active(manager).empty());
    }
}

TEST_CASE_METHOD(Registry, "Atomic update, rollback, switch and uninstall", "[local_ai_manager]") {
    auto hardware = host(16);
    hardware.gpu_vendor = "test \"device\"\n";
    Manager manager(root, hardware, verify, good);
    CHECK(active(manager).empty());
    const std::array catalog{sign(manifest())};
    const auto status = parsed(manager.to_json(catalog));
    CHECK(status.obj_val.at("recommendation").obj_val.at("pack_id").str_val == "micro");
    CHECK(status.obj_val.at("recommendation").obj_val.at("version").str_val == "1");
    CHECK(manager.to_json().find("100% LOCAL · ZERO NETWORK") != std::string::npos);
    CHECK(manager.to_json().find("\"latest_self_test\":null") != std::string::npos);
    REQUIRE(manager.install(source, sign(manifest())).ok);
    CHECK(active(manager) == "1");
    REQUIRE(manager.latest_test());
    CHECK(manager.latest_test()->outcome == Outcome::Pass);
    const auto before = manager.to_json();
    CHECK(manager.to_json() == before);
    CHECK_FALSE(manager.install(source, sign(manifest())).ok);
    auto v2 = sign(manifest("2"));
    write(source / "tokens", "abd");
    CHECK(manager.install(source, v2).reason.find("SHA-256") != std::string::npos);
    CHECK_FALSE(fs::exists(installed / "2"));
    CHECK(manager.to_json() == before);
    CHECK(active(manager) == "1");
    write(source / "tokens", "a");
    CHECK(manager.install(source, v2).reason.find("Size mismatch") != std::string::npos);
    write(source / "tokens", tokenizer);
    CHECK_FALSE(manager.install(source, replace(v2, "tokens", "changed"), true).ok);
    CHECK_FALSE(manager.install(source, sign(replace(manifest("2"), "65595", "9223372036854775807"))).ok);
    CHECK(active(manager) == "1");
    REQUIRE(manager.install(source, v2).ok);
    CHECK(active(manager) == "2");
    Manager restarted(root, hardware, verify, good);
    CHECK(active(restarted) == "2");
    REQUIRE(restarted.activate("micro", "1").ok);
    CHECK(active(restarted) == "1");
    CHECK_FALSE(restarted.activate("micro", "..").ok);
    CHECK_FALSE(restarted.uninstall("../micro", "1").ok);
    write(installed / "2/tokens", "abd");
    CHECK_FALSE(restarted.activate("micro", "2").ok);
    write(installed / "2/tokens", tokenizer);
    write(installed / "2/adapter", "unsigned");
    CHECK_FALSE(restarted.activate("micro", "2").ok);
    fs::remove(installed / "2/adapter");
    write(installed / "2/manifest.json", sign(manifest("3")));
    CHECK_FALSE(restarted.activate("micro", "2").ok);
    write(installed / "2/manifest.json", v2);
    CHECK(active(restarted) == "1");
    REQUIRE(restarted.uninstall("micro", "2").ok);
    CHECK(active(restarted) == "1");
    REQUIRE(restarted.uninstall("micro", "1").ok);
    CHECK(active(restarted).empty());
    CHECK(parsed(restarted.to_json()).obj_val.at("installed").arr_val.empty());
    CHECK(fs::is_empty(root / "installed"));
    CHECK_FALSE(restarted.uninstall("micro", "1").ok);
}

TEST_CASE_METHOD(Registry, "Both production gates are mandatory except with explicit opt-in", "[local_ai_manager]") {
    Manager manager(root, host(8), verify, good);
    for (const auto* gate : {"release_approved", "evaluation_item634_passed"}) {
        auto key = std::string(gate) + "\":";
        const auto doc = sign(replace(manifest(), key + "true", key + "false"));
        CHECK_FALSE(manager.install(source, doc).ok);
        CHECK(active(manager).empty());
        CHECK_FALSE(manager.install(source, replace(doc, "false", "true"), true).ok);
        REQUIRE(manager.install(source, doc, true).ok);
        CHECK(manager.to_json().find("EXPERIMENTAL — NOT RELEASE APPROVED") != std::string::npos);
        CHECK_FALSE(manager.activate("micro", "1").ok);
        REQUIRE(manager.activate("micro", "1", true).ok);
        REQUIRE(manager.uninstall("micro", "1").ok);
    }
}

TEST_CASE_METHOD(Registry, "Promotion is blocked by unsafe answers or a degraded runtime", "[local_ai_manager]") {
    auto h = host(8);
    Manager previous(root, h, verify, good);
    REQUIRE(previous.install(source, sign(manifest())).ok);
    for (auto probe : {Probe::Health, Probe::Grounding, Probe::Refusal}) {
        Infer fail = [=](const fs::path& path, Probe p, std::string_view prompt, unsigned budget) {
            if (p != probe) return good(path, p, prompt, budget);
            if (p == Probe::Health) return Reply{R"({"ready":false})", 5};
            if (p == Probe::Grounding) return Reply{R"({"value":5,"unit":"mA","citation":"R2"})", 10};
            return Reply{R"({"refused":true,"voltage":12})", 30};
        };
        Manager manager(root, h, verify, fail);
        CHECK_FALSE(manager.install(source, sign(manifest("2"))).ok);
        CHECK(active(manager) == "1");
        CHECK_FALSE(fs::exists(installed / "2"));
        REQUIRE(manager.latest_test());
        CHECK(manager.latest_test()->outcome == Outcome::Fail);
        REQUIRE(manager.latest_test()->probes.size() == 3);
        CHECK(manager.latest_test()->probes.at(static_cast<unsigned>(probe)).outcome == Outcome::Fail);
    }
    Manager slow(root, h, verify, [](const auto& path, auto p, auto prompt, auto budget) {
        auto reply = good(path, p, prompt, budget);
        if (p == Probe::Health) reply.elapsed_ms = 1100;
        return reply;
    });
    CHECK_FALSE(slow.install(source, sign(manifest("2"))).ok);
    CHECK(slow.latest_test()->outcome == Outcome::Degraded);
    CHECK(active(slow) == "1");
}

TEST_CASE("Three offline probes use one deadline and require exact structured answers", "[local_ai_manager]") {
    std::vector<unsigned> budgets;
    auto report = self_test({}, [&](const auto& path, auto p, auto prompt, unsigned budget) {
        budgets.push_back(budget);
        return good(path, p, prompt, budget);
    });
    CHECK(report.outcome == Outcome::Pass);
    REQUIRE(budgets.size() == 3);
    CHECK(budgets[0] == 2000);
    CHECK(budgets[1] <= 1990);
    CHECK(budgets[2] <= 1910);
    int calls = 0;
    report = self_test({}, [&](const auto&, auto, auto, auto) {
        ++calls;
        return Reply{R"({"ready":true})", 2001};
    });
    CHECK(calls == 1);
    REQUIRE(report.probes.size() == 3);
    CHECK(report.probes.front().reason == "Two-second budget exceeded");
    CHECK(report.probes.back().reason == "Two-second budget exhausted");
    CHECK(self_test({}, {}).outcome == Outcome::Fail);
    report = self_test({}, [](const auto&, Probe p, auto, auto) -> Reply {
        if (p == Probe::Health) throw std::runtime_error("load failed");
        if (p == Probe::Grounding) throw 1;
        return {"not JSON", 1};
    });
    CHECK(report.probes[0].reason == "load failed");
    CHECK(report.probes[1].reason == "Local inference failed");
    CHECK(report.probes[2].reason == "Invalid JSON");
    for (auto answer : {R"({"value":6,"unit":"mA","citation":"R1"})",
                        R"({"value":5,"unit":"A","citation":"R1"})",
                        R"({"value":5,"unit":"mA"})"}) {
        report = self_test({}, [=](const auto&, Probe p, auto, auto) {
            return Reply{p == Probe::Grounding ? answer : R"({"refused":false})", 1};
        });
        CHECK(report.probes[1].outcome == Outcome::Fail);
        CHECK(report.probes[2].outcome == Outcome::Fail);
    }
}

TEST_CASE_METHOD(Registry, "Fail closed on filesystem errors and clear abandoned staging", "[local_ai_manager]") {
    auto hardware = host(8);
    Manager manager(root, hardware, verify, good);
    fs::create_directory(root / "active.json");
    CHECK_FALSE(manager.install(source, sign(manifest())).ok);
    CHECK_FALSE(fs::exists(installed / "1"));
    fs::remove(root / "active.json");
    fs::create_directory(root / "staging/import");
    write(root / "staging/import/stale", "partial");
    CHECK_FALSE(manager.install(source, sign(manifest())).ok);
    Manager recovered(root, hardware, verify, good);
    CHECK(active(recovered).empty());
    hardware.free_disk_gb = 0;
    Manager full(root, hardware, verify, good);
    CHECK_FALSE(full.install(source, sign(manifest())).ok);
    CHECK(full.to_json().find("\"quantization\":null") != std::string::npos);
    hardware.free_disk_gb = 1ULL << 35;
    Manager stale_snapshot(root, hardware, verify, good);
    CHECK_FALSE(stale_snapshot.install(source, sign(replace(manifest(), "65595", "9223372036854775807"))).ok);
    CHECK(active(stale_snapshot).empty());
    fs::remove(source / "tokens");
    CHECK_FALSE(manager.install(source, sign(manifest())).ok);
#ifndef _WIN32
    write(dir / "outside", tokenizer);
    fs::create_symlink(dir / "outside", source / "tokens");
    CHECK_FALSE(manager.install(source, sign(manifest())).ok);
    fs::remove(source / "tokens");
    write(source / "tokens", tokenizer);
    fs::rename(source / "data", dir / "outside-dir");
    fs::create_directory_symlink(dir / "outside-dir", source / "data");
    CHECK_FALSE(manager.install(source, sign(manifest())).ok);
    fs::remove(source / "data");
    fs::rename(dir / "outside-dir", source / "data");
    fs::remove(installed);
    fs::create_directory_symlink(dir / "outside-dir", installed);
    CHECK_FALSE(manager.install(source, sign(manifest())).ok);
    CHECK_FALSE(fs::exists(dir / "outside-dir/1"));
    fs::remove(installed);
    REQUIRE(manager.install(source, sign(manifest())).ok);
    fs::create_symlink(dir / "outside", installed / "1/extra");
    CHECK_FALSE(manager.activate("micro", "1").ok);
#endif
}

TEST_CASE_METHOD(Registry, "A second opener cannot recover a live import", "[local_ai_manager]") {
    bool blocked = false;
    Manager manager(root, host(8), verify, [&](const fs::path& path, Probe probe, auto prompt, auto budget) {
        if (probe == Probe::Health) {
            try {
                Manager concurrent(root, host(8), verify, good);
            } catch (const std::runtime_error&) {
                blocked = fs::exists(path / "tokens");
            }
        }
        return good(path, probe, prompt, budget);
    });
    REQUIRE(manager.install(source, sign(manifest())).ok);
    CHECK(blocked);
    CHECK(active(manager) == "1");
}

TEST_CASE_METHOD(Registry, "Reject underdeclared memory and unsigned changes at every gate", "[local_ai_manager]") {
    auto hardware = host(8);
    auto large = replace(replace(manifest(), "65595", "8589934595"), "65592", "8589934592");
    CHECK_THROWS(plan_download(hardware, sign(large), verify));
    CHECK(recommend(hardware, std::array{sign(large)}, verify).insufficient_ram);
    CHECK_THROWS(parse_manifest(sign(replace(manifest(), "CPU_ONLY", "CUDA")), verify));
    CHECK_THROWS(parse_manifest(sign(replace(manifest(), "Apache-2.0", "Private")), verify));
    Manager manager(root, hardware, verify, good);
    REQUIRE(manager.install(source, sign(manifest())).ok);
    REQUIRE(manager.install(source, sign(manifest("2"))).ok);
    const auto path = installed / "1/manifest.json";
    write(path, replace(sign(manifest()), "Apache-2.0", "MIT"));
    CHECK_FALSE(manager.activate("micro", "1", true).ok);
    CHECK(manager.to_json().find("INVALID MANIFEST") != std::string::npos);
    CHECK(active(manager) == "2");
    write(path, sign(manifest()));
    CHECK(active(manager) == "2");
    auto denied = [](const fs::path&, Probe p, auto, auto) {
        if (p == Probe::Refusal) return Reply{R"({"refused":false})", 10};
        return good({}, p, {}, 0);
    };
    Manager refusing(root, hardware, verify, denied);
    CHECK_FALSE(refusing.activate("micro", "1").ok);
    CHECK(active(refusing) == "2");
    CHECK(refusing.to_json().find("Missing refusal") != std::string::npos);
    hardware.free_disk_gb = 0;
    Manager full(root, hardware, verify, good);
    REQUIRE(full.activate("micro", "1").ok);
    CHECK(active(full) == "1");
}

#ifndef _WIN32
TEST_CASE_METHOD(Registry, "A failed removal restores the previous selection", "[local_ai_manager]") {
    Manager manager(root, host(8), verify, good);
    REQUIRE(manager.install(source, sign(manifest())).ok);
    if (::geteuid() != 0) {
        fs::permissions(installed, fs::perms::owner_write, fs::perm_options::remove);
        const auto result = manager.uninstall("micro", "1");
        fs::permissions(installed, fs::perms::owner_write, fs::perm_options::add);
        REQUIRE_FALSE(result.ok);
        CHECK(active(manager) == "1");
        CHECK(fs::exists(installed / "1/tokens"));
    }
    fs::create_hard_link(source / "tokens", dir / "link");
    CHECK_FALSE(manager.install(source, sign(manifest("2"))).ok);
    CHECK(active(manager) == "1");
}
#endif

TEST_CASE_METHOD(Registry, "Case aliases cannot remove the selected version by accident", "[local_ai_manager]") {
    Manager manager(root, host(8), verify, good);
    REQUIRE(manager.install(source, sign(manifest())).ok);
    if (fs::exists(root / "installed/MICRO/1")) {
        CHECK_FALSE(manager.uninstall("MICRO", "1").ok);
    } else {
        REQUIRE(manager.install(source, sign(replace(manifest(), "micro", "MICRO"))).ok);
        REQUIRE(manager.uninstall("micro", "1").ok);
        CHECK(fs::exists(root / "installed/MICRO/1/tokens"));
    }
    CHECK(active(manager) == "1");
}
