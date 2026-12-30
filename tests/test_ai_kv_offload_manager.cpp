// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_kv_offload_manager.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <future>
#include <random>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace kr::ai_kv_offload;
using enum Consumer;
using enum Acquisition;

const KvPrefixKey key{kr::input_sha256("model"), kr::input_sha256("board"), kr::input_sha256("rules"),
                      kr::input_sha256("datasheets"), "Q8_0"};
const Snapshot prefix{'k', '\0', 'v', '\n', static_cast<char>(0xff)};

struct Worker {
    fs::path root = fs::canonical(fs::temp_directory_path()) / ("kr-kv-" + std::to_string(std::random_device{}()));
    fs::path file = root / "slot0.kv";
    std::uint64_t gpu = 0;
    int fills = 0;
    int saves = 0;
    int restores = 0;
    bool free_ok = true;
    bool fill_ok = true;
    bool save_ok = true;
    bool restore_ok = true;
    char* saved = nullptr;
    Snapshot restored;
    KvPrefixKey last_key;

    Worker() { REQUIRE(fs::create_directory(root)); }
    ~Worker() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    Backend callbacks() {
        return {
            [this](const KvPrefixKey& value) {
                ++fills;
                last_key = value;
                gpu = 1024;
                return fill_ok;
            },
            [this] {
                ++saves;
                Snapshot bytes = prefix;
                saved = bytes.data();  // Inject a fault only while the manager owns this RAM buffer.
                if (!save_ok) return Snapshot{};
                return bytes;
            },
            [this](std::span<const char> bytes) {
                ++restores;
                gpu = 1024;
                restored.assign(bytes.begin(), bytes.end());
                return restore_ok;
            },
            [this] { if (free_ok) gpu = 0; },
            [this] { return gpu; }
        };
    }
};

void idle(Slot0Manager& slot) {
    const auto lease = slot.acquire_slot0(key, CopilotDrawer, 1);
    REQUIRE(lease.result == FreshPrefill);
    REQUIRE(slot.release(lease, 5));
}

TEST_CASE_METHOD(Worker, "Four panels share one slot and release only their own lease", "[ai-kv]") {
    Slot0Manager slot({128, 10, root}, callbacks());
    std::vector<std::future<Lease>> requests;
    for (auto panel : {CopilotDrawer, ExplainPopup, RedTeamReview, KiCadPlugin})
        requests.push_back(std::async(std::launch::async, [&, panel] { return slot.acquire_slot0(key, panel, 1); }));
    std::vector<Lease> leases;
    for (auto& request : requests) leases.push_back(request.get());
    REQUIRE(fills == 1);
    REQUIRE(gpu == 1024);
    REQUIRE(to_json(slot.telemetry()) ==
            R"({"schema_version":1,"residency":"GpuResident","gpu_kv_bytes":1024,"ram_kv_bytes":0,)"
            R"("disk_kv_bytes":0,"deduplicated_vram_saved_bytes":3072,"hit_gpu_count":3,)"
            R"("restore_ram_count":0,"restore_disk_count":0,"stale_invalidations":0,"corrupt_rejections":0})");
    const auto renewed = slot.acquire_slot0(key, CopilotDrawer, 2);
    REQUIRE(renewed.result == HitGpu);
    REQUIRE_FALSE(slot.release(leases[0], 3));
    REQUIRE(slot.release(renewed, 3));
    REQUIRE_FALSE(slot.release(renewed, 3));
    REQUIRE(slot.telemetry().deduplicated_vram_saved_bytes == 2048);
    REQUIRE(slot.release(leases[1], 4));
    REQUIRE(slot.release(leases[2], 4));
    REQUIRE_FALSE(slot.offload_if_idle(100));
    REQUIRE_FALSE(slot.offload_to_disk());
    REQUIRE(slot.release(leases[3], 101));
    REQUIRE_FALSE(slot.offload_if_idle(110));
    REQUIRE(saves == 0);
    REQUIRE(slot.offload_if_idle(111));
    REQUIRE_FALSE(slot.offload_if_idle(111));
    REQUIRE(gpu == 0);
    REQUIRE(slot.telemetry().gpu_kv_bytes == 0);
    REQUIRE(slot.telemetry().ram_kv_bytes == prefix.size());
    REQUIRE(slot.telemetry().residency == Residency::RamOffloaded);
    REQUIRE(slot.acquire_slot0(key, KiCadPlugin, 112).result == RestoredFromRam);
    REQUIRE(restored == prefix);
    REQUIRE(slot.telemetry().ram_kv_bytes == 0);
    REQUIRE(slot.telemetry().restore_ram_count == 1);
    REQUIRE(fills == 1);
}

TEST_CASE_METHOD(Worker, "Viewport pressure and the one-entry LRU spill only verified bytes", "[ai-kv]") {
    Slot0Manager slot({prefix.size(), 0, root}, callbacks());
    idle(slot);
    SECTION("direct from GPU") { REQUIRE(slot.offload_to_disk()); }
    SECTION("via RAM at the cap") {
        REQUIRE(slot.offload_to_ram());
        REQUIRE(slot.telemetry().ram_kv_bytes == prefix.size());
        REQUIRE(slot.offload_to_disk());
    }
    REQUIRE(saves == 1);
    REQUIRE(gpu == 0);
    REQUIRE(slot.telemetry().gpu_kv_bytes == 0);
    REQUIRE(slot.telemetry().ram_kv_bytes == 0);
    REQUIRE(slot.telemetry().disk_kv_bytes == prefix.size());
    REQUIRE(slot.telemetry().residency == Residency::DiskOffloaded);
    REQUIRE(fs::file_size(file) == 64 + prefix.size());
    REQUIRE_FALSE(fs::exists(root / "slot0.tmp"));
    REQUIRE(slot.acquire_slot0(key, ExplainPopup, 6).result == RestoredFromDisk);
    REQUIRE(restored == prefix);
    REQUIRE(slot.telemetry().restore_disk_count == 1);
    REQUIRE(slot.telemetry().disk_kv_bytes == 0);
    REQUIRE_FALSE(fs::exists(file));
}

TEST_CASE_METHOD(Worker, "An oversize prefix never stays in RAM", "[ai-kv]") {
    SECTION("spill") {
        Slot0Manager slot({prefix.size() - 1, 0, root}, callbacks());
        idle(slot);
        REQUIRE(slot.offload_if_idle(5));
        REQUIRE(slot.telemetry().ram_kv_bytes == 0);
        REQUIRE(slot.telemetry().residency == Residency::DiskOffloaded);
    }
    SECTION("evict when disk is disabled") {
        Slot0Manager slot({0, 0, {}}, callbacks());
        idle(slot);
        REQUIRE(slot.offload_to_ram());
        REQUIRE(gpu == 0);
        REQUIRE(slot.telemetry().residency == Residency::Evicted);
        REQUIRE(slot.acquire_slot0(key, ExplainPopup, 6).result == FreshPrefill);
    }
    REQUIRE_FALSE(fs::exists(file));
}

TEST_CASE_METHOD(Worker, "All five key fields revoke stale context before fresh prefill", "[ai-kv]") {
    Slot0Manager slot({64, 0, root}, callbacks());
    auto changed = key;
    const auto old = slot.acquire_slot0(key, CopilotDrawer, 0);
    SECTION("active GPU, model") { changed.model_pack_sha256 = kr::input_sha256("other"); }
    SECTION("RAM, rules") {
        REQUIRE(slot.release(old, 1));
        REQUIRE(slot.offload_to_ram());
        changed.rules_sha256 = kr::input_sha256("other");
    }
    SECTION("disk") {
        REQUIRE(slot.release(old, 1));
        REQUIRE(slot.offload_to_disk());
        SECTION("board") { changed.board_sha256 = kr::input_sha256("other"); }
        SECTION("datasheets") { changed.datasheet_bundle_sha256 = kr::input_sha256("other"); }
        SECTION("quantization") { changed.kv_quant_type = "Q4_0"; }
    }
    const auto fresh = slot.acquire_slot0(changed, CopilotDrawer, 2);
    REQUIRE(fresh.result == InvalidatedStale);
    REQUIRE_FALSE(slot.release(old, 2));
    REQUIRE(slot.telemetry().stale_invalidations == 1);
    REQUIRE(slot.telemetry().ram_kv_bytes == 0);
    REQUIRE(slot.telemetry().disk_kv_bytes == 0);
    REQUIRE_FALSE(fs::exists(file));
    REQUIRE(fills == 2);
    REQUIRE(last_key == changed);
    REQUIRE(restores == 0);
    REQUIRE(slot.release(fresh, 2));
}

TEST_CASE_METHOD(Worker, "A corrupt snapshot cannot reach the restore callback", "[ai-kv]") {
    Slot0Manager slot({64, 0, root}, callbacks());
    idle(slot);
    SECTION("RAM") {
        REQUIRE(slot.offload_to_ram());
        saved[0] ^= 1;
    }
    SECTION("disk") {
        REQUIRE(slot.offload_to_disk());
        SECTION("one payload byte") {
            std::fstream stream(file, std::ios::in | std::ios::out | std::ios::binary);
            REQUIRE(stream.seekp(64).put(static_cast<char>(prefix.front() ^ 1)).good());
        }
        SECTION("digest header") {
            std::fstream stream(file, std::ios::in | std::ios::out | std::ios::binary);
            REQUIRE(stream.put('!').good());
        }
        SECTION("replacement with a matching forged header") {
            const std::string replacement(prefix.size(), 'x');
            std::ofstream(file, std::ios::binary) << kr::input_sha256(replacement) << replacement;
        }
        SECTION("extra byte") { std::ofstream(file, std::ios::app | std::ios::binary).put('!'); }
        SECTION("truncated") { fs::resize_file(file, 64); }
        SECTION("unexpected hard link") { fs::create_hard_link(file, root / "alias"); }
        SECTION("missing") { REQUIRE(fs::remove(file)); }
#ifndef _WIN32
        SECTION("leaf replaced by a symlink") {
            fs::rename(file, root / "original");
            fs::create_symlink(root / "original", file);
        }
#endif
    }
    REQUIRE(slot.acquire_slot0(key, RedTeamReview, 6).result == CorruptSnapshotPurged);
    REQUIRE(restores == 0);
    REQUIRE(fills == 2);
    REQUIRE(slot.telemetry().corrupt_rejections == 1);
    REQUIRE_FALSE(fs::exists(file));
    REQUIRE(slot.telemetry().residency == Residency::GpuResident);
}

TEST_CASE_METHOD(Worker, "Unsafe cache paths and existing files never receive slot data", "[ai-kv]") {
    auto path = root;
    SECTION("traversal") { path /= "../" + root.filename().string(); }
    SECTION("relative") { path = "cache"; }
    SECTION("absent directory") { path /= "missing"; }
    SECTION("existing destination") { std::ofstream(file) << "keep"; }
    SECTION("existing temp") { std::ofstream(root / "slot0.tmp") << "keep"; }
#ifndef _WIN32
    SECTION("parent link") {
        fs::create_directory_symlink(root, root / "link");
        path /= "link";
    }
    SECTION("temp link") { fs::create_symlink(root / "outside", root / "slot0.tmp"); }
    SECTION("destination link") { fs::create_symlink(root / "outside", file); }
#endif
    Slot0Manager slot({64, 0, path}, callbacks());
    idle(slot);
    REQUIRE_FALSE(slot.offload_to_disk());
    REQUIRE(gpu == 1024);
    REQUIRE(slot.offload_to_ram());
    REQUIRE_FALSE(slot.offload_to_disk());
    REQUIRE(slot.telemetry().residency == Residency::RamOffloaded);
    REQUIRE_FALSE(fs::exists(root / "outside"));
    for (const auto& entry : fs::directory_iterator(root)) {
        if (fs::is_regular_file(entry.symlink_status())) REQUIRE(entry.file_size() == 4);
    }
}

TEST_CASE_METHOD(Worker, "Backend failures never grant a false hit or claim a successful free", "[ai-kv]") {
    Slot0Manager slot({64, 0, root}, callbacks());
    SECTION("partial prefill") {
        fill_ok = false;
        REQUIRE(slot.acquire_slot0(key, ExplainPopup, 0).result == BackendFailure);
        REQUIRE(gpu == 0);
    }
    SECTION("save failure") {
        idle(slot);
        save_ok = false;
        REQUIRE_FALSE(slot.offload_to_ram());
        REQUIRE(slot.telemetry().gpu_kv_bytes == 1024);
    }
    SECTION("partial restore") {
        idle(slot);
        REQUIRE(slot.offload_to_ram());
        restore_ok = false;
        REQUIRE(slot.acquire_slot0(key, ExplainPopup, 6).result == BackendFailure);
        REQUIRE(slot.telemetry().restore_ram_count == 0);
        REQUIRE(gpu == 0);
    }
    SECTION("free failure") {
        idle(slot);
        free_ok = false;
        REQUIRE_FALSE(slot.offload_to_disk());
        REQUIRE(slot.telemetry().gpu_kv_bytes == 1024);
        REQUIRE(slot.acquire_slot0(key, ExplainPopup, 6).result == PurgeFailed);
        free_ok = true;
        REQUIRE(slot.acquire_slot0(key, ExplainPopup, 7).result == FreshPrefill);
        REQUIRE_FALSE(fs::exists(file));
    }
    SECTION("failed invalidation") {
        idle(slot);
        free_ok = false;
        auto next = key;
        next.kv_quant_type = "Q4";
        REQUIRE(slot.acquire_slot0(next, ExplainPopup, 6).result == PurgeFailed);
        REQUIRE(fills == 1);
        free_ok = true;
    }
    SECTION("RAM integrity failure before spill") {
        idle(slot);
        REQUIRE(slot.offload_to_ram());
        saved[1] ^= 1;
        REQUIRE_FALSE(slot.offload_to_disk());
        REQUIRE_FALSE(fs::exists(file));
        REQUIRE(slot.telemetry().corrupt_rejections == 1);
        REQUIRE(slot.telemetry().residency == Residency::Evicted);
    }
    SECTION("unsafe cleanup blocks reuse") {
        idle(slot);
        REQUIRE(slot.offload_to_disk());
        REQUIRE(fs::remove(file));
        REQUIRE(fs::create_directory(file));
        REQUIRE(slot.acquire_slot0(key, KiCadPlugin, 6).result == PurgeFailed);
        REQUIRE(restores == 0);
        REQUIRE(fs::remove(file));
        REQUIRE(slot.acquire_slot0(key, KiCadPlugin, 7).result == FreshPrefill);
    }
}

TEST_CASE_METHOD(Worker, "Invalid requests leave deterministic slot telemetry intact", "[ai-kv]") {
    REQUIRE_THROWS_AS(Slot0Manager(Policy{}, Backend{}), std::invalid_argument);
    Slot0Manager slot({64, 10, root}, callbacks());
    idle(slot);
    const auto before = to_json(slot.telemetry());
    auto invalid = key;
    invalid.board_sha256[0] = 'Z';
    REQUIRE_THROWS_AS(static_cast<void>(slot.acquire_slot0(invalid, ExplainPopup, 6)), std::invalid_argument);
    REQUIRE_THROWS_AS(slot.offload_if_idle(4), std::invalid_argument);
    REQUIRE(to_json(slot.telemetry()) == before);
}
}  // namespace
