// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_hrpack_bundle.hpp"
#include "kr/local_ai_model_manager.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace kr::ai_lifecycle {
std::string tier_label(const local_ai_manager::Hardware&);

struct PackStatus {
    bool active = false;
    ai_hrpack::SignatureStatus ed25519 = ai_hrpack::SignatureStatus::Unchecked;
    bool sha256_verified = false;
    std::string digest, message;
    std::filesystem::path directory;
};

// Single writer, private local registry. Only pass regular files from a
// selected local folder, USB device or already mounted share. The host
// supplies the pinned Ed25519 keyring, never a key from the archive.
class Registry {
public:
    Registry(std::filesystem::path root, local_ai_manager::Hardware hardware, ai_hrpack::Verify);
    PackStatus sideload(const std::filesystem::path&);
    PackStatus rollback();
    PackStatus current();

private:
    std::filesystem::path root_;
    local_ai_manager::Hardware hardware_;
    ai_hrpack::Verify verify_;
    enum class Action { Install, Restore, Inspect };
    PackStatus run(Action, const std::filesystem::path&);
};

enum class Check { Hardware, Sandbox, AppContainerRx, Gnn, Llm, Mtmd };
struct ProbeResult {
    bool passed = false;
    // Effective access for the worker AppContainer on the runtime tree.
    bool read = false, execute = false, write = false;
};
struct Fault {
    Check check;
    std::string repair;
    bool operator==(const Fault&) const = default;
};
struct Report {
    std::vector<Fault> faults;
    bool timed_out = false;
    bool healthy() const { return !timed_out && faults.empty(); }
};
// Local probes must enforce the remaining timeout on any worker I/O.
using Probe = std::function<ProbeResult(Check, std::chrono::milliseconds)>;
using Repair = std::function<bool(Check)>;
Report check_setup(bool app_container, const Probe&, std::chrono::milliseconds budget = std::chrono::seconds(3));
Report repair_setup(const Report&, bool app_container, const Repair&, const Probe&);

enum class Power { AC, Battery };
enum class Thermal { Normal, High };
enum class Watch { Full, CpuGnnRules };
enum class Adaptation { Running, PauseAtCheckpoint, Paused };
struct Conditions {
    Power power;
    Thermal thermal;
    std::uint64_t free_vram_bytes, required_headroom_bytes;
};

// Serialize power notifications and training boundaries on the scheduler.
// A failed checkpoint never acknowledges a pause. Retry before another step.
class Governor {
public:
    void update(Conditions);
    bool checkpoint(const std::filesystem::path&, std::string_view complete_state);
    Watch watch() const { return watch_; }
    Adaptation adaptation() const { return adaptation_; }

private:
    Watch watch_ = Watch::Full;
    Adaptation adaptation_ = Adaptation::Running;
};
}  // namespace kr::ai_lifecycle
