// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace kr::ai_kv_offload {

// Digests are lowercase SHA-256 hex. Quantization is an exact, case-sensitive identifier.
struct KvPrefixKey {
    std::string model_pack_sha256;
    std::string board_sha256;
    std::string rules_sha256;
    std::string datasheet_bundle_sha256;
    std::string kv_quant_type;
    bool operator==(const KvPrefixKey&) const = default;
};

enum class Consumer { CopilotDrawer, ExplainPopup, RedTeamReview, KiCadPlugin };
enum class Residency { Evicted, GpuResident, RamOffloaded, DiskOffloaded };
enum class Acquisition {
    FreshPrefill, HitGpu, RestoredFromRam, RestoredFromDisk, InvalidatedStale,
    CorruptSnapshotPurged, BackendFailure, PurgeFailed
};

using Snapshot = std::vector<char>;
using SaveSlotCallback = std::function<Snapshot()>;
using RestoreSlotCallback = std::function<bool(std::span<const char>)>;
using FreeGpuSlotCallback = std::function<void()>;

// Synchronous, non-throwing callbacks for the worker's prefix-only sequence 0.
// They run under the manager lock and must not re-enter it. Empty saves fail.
// gpu_bytes must query the backend's actual allocation, including after a free.
struct Backend {
    std::function<bool(const KvPrefixKey&)> prefill;
    SaveSlotCallback save;
    RestoreSlotCallback restore;
    FreeGpuSlotCallback free_gpu;
    std::function<std::uint64_t()> gpu_bytes;
    // Project-open workers must poll this token between bounded decode batches.
    std::function<bool(const KvPrefixKey&, std::stop_token)> prewarm = {};
};

struct Policy {
    std::uint64_t max_ram_cache_bytes;
    std::uint64_t idle_ms;
    // Existing, absolute, private local directory reserved for this manager.
    // Leave empty to disable disk. No untrusted concurrent directory writers.
    std::filesystem::path cache_directory;
    // Opt in with 32 random bytes from the host's private key store. The host
    // also owns payload encryption. Never store either key beside the cache.
    std::string persistence_key = {};
    std::uint64_t max_snapshot_bytes = 512ULL << 20;
};

struct Lease {
    Acquisition result;
    Consumer consumer;
    std::uint64_t id;  // Zero on failure. A new key revokes all previous leases.
};

struct Telemetry {
    Residency residency = Residency::Evicted;
    std::uint64_t gpu_kv_bytes = 0;
    std::uint64_t ram_kv_bytes = 0;
    std::uint64_t disk_kv_bytes = 0;
    std::uint64_t deduplicated_vram_saved_bytes = 0;
    std::uint64_t hit_gpu_count = 0;
    std::uint64_t restore_ram_count = 0;
    std::uint64_t restore_disk_count = 0;
    std::uint64_t stale_invalidations = 0;
    std::uint64_t corrupt_rejections = 0;
    std::uint64_t last_restore_us = 0;
    std::uint64_t restore_over_budget = 0;
    std::uint64_t snapshot_write_failures = 0;
};

std::string to_json(const Telemetry& stats);

// One manager per worker. Serialize inference with board changes on that worker.
// Each panel holds at most one lease. Reacquiring refreshes that panel's lease.
// Times come from one monotonic virtual clock. Invalid keys or times throw.
class Slot0Manager {
public:
    Slot0Manager(Policy policy, Backend backend);
    ~Slot0Manager();
    Slot0Manager(const Slot0Manager&) = delete;
    Slot0Manager& operator=(const Slot0Manager&) = delete;

    [[nodiscard]] Lease acquire_slot0(const KvPrefixKey& key, Consumer consumer, std::uint64_t now_ms);
    // Called by the arbiter on a background thread. Never occupies a panel lease.
    bool prewarm(const KvPrefixKey& key, std::stop_token stop);
    // Release only unleased memory. A persistent copy avoids a synchronous save.
    bool yield_gpu(std::uint64_t budget_bytes);
    bool release(const Lease& lease, std::uint64_t now_ms);
    bool offload_if_idle(std::uint64_t now_ms);
    bool offload_to_ram();
    bool offload_to_disk();  // Viewport pressure, including RAM to disk.
    Telemetry telemetry() const;

private:
    Lease acquire_locked(const KvPrefixKey&, Consumer, std::stop_token, bool background, std::uint64_t now_ms);
    Acquisition restore_persistent(const KvPrefixKey&, std::stop_token);
    bool persist(const KvPrefixKey&, const Snapshot&, std::stop_token stop = {});
    void advance(std::uint64_t now_ms);
    bool offload(bool disk);
    bool purge();
    bool free_gpu();
    bool active() const;

    mutable std::mutex mutex_;
    Policy policy_;
    Backend backend_;
    KvPrefixKey key_;
    Telemetry stats_;
    std::array<std::uint64_t, 4> leases_{};
    std::uint64_t sequence_ = 0;
    std::uint64_t now_ = 0;
    std::uint64_t idle_since_ = 0;
    Snapshot ram_;
    std::string digest_;
};

}  // namespace kr::ai_kv_offload
