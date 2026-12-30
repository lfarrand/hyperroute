// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_pack_lifecycle_guard.hpp"

#include "kr/checkpoint.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <utility>

namespace kr::ai_lifecycle {
namespace fs = std::filesystem;
namespace packs = local_ai_manager;
using ai_hrpack::SignatureStatus;
using namespace std::chrono_literals;

std::string tier_label(const packs::Hardware& hardware) {
    static constexpr std::array labels{"No compatible local pack", "Instant 2 GB", "Daily 4 GB", "Deep 8 GB",
                                       "Workstation MoE"};
    return labels.at(static_cast<unsigned>(packs::recommend(hardware).tier));
}

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Scratch {
    fs::path path;
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

struct Slots {
    std::string active, previous;
};

Slots read_slots(const fs::path& file) {
    if (!fs::exists(fs::symlink_status(file))) return {};
    require(fs::is_regular_file(fs::symlink_status(file)) && fs::file_size(file) <= 129, "Invalid pack registry");
    std::ifstream in(file, std::ios::binary);
    Slots slots;
    std::getline(in, slots.active);
    std::getline(in, slots.previous);
    const auto valid = [](const std::string& s) {
        return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
    };
    require(in.eof() && valid(slots.active) && (slots.previous.empty() || valid(slots.previous)),
            "Invalid pack selection");
    return slots;
}

bool compatible(const ai_hrpack::Inspection& info, const packs::Hardware& hw) {
    const auto tier = packs::recommend(hw).tier;
    const auto& name = info.metadata.model_tier;
    if (name == "MicroOnnx") return tier >= packs::Tier::Tier1_OnnxMicro;
    if (name == "Fast4B") return tier >= packs::Tier::Tier2_Small4B_Q4;
    return tier >= packs::Tier::Tier3_Medium8B_Q4;
}
}  // namespace

Registry::Registry(fs::path root, packs::Hardware hw, ai_hrpack::Verify verify)
    : root_(std::move(root)), hardware_(std::move(hw)), verify_(std::move(verify)) {
    require(!root_.empty() && verify_, "Choose a private registry and trusted signing keys");
    fs::create_directories(root_);
}

PackStatus Registry::sideload(const fs::path& file) { return run(Action::Install, file); }
PackStatus Registry::rollback() { return run(Action::Restore, {}); }
PackStatus Registry::current() { return run(Action::Inspect, {}); }

PackStatus Registry::run(Action action, const fs::path& source) {
    PackStatus status;
    try {
        const auto selection = root_ / "selection";
        const auto slots = read_slots(selection);
        const auto& expected = action == Action::Restore ? slots.previous : slots.active;
        const bool install = action == Action::Install;
        require(install || !expected.empty(), "No saved pack for this action");
        const auto file = install ? source : root_ / (expected + ".hrpack");
        const auto path = file.generic_string();
        require(file.extension() == ".hrpack" && path.find(":/", 2) == path.npos && path.find('\0') == path.npos &&
                    file.root_name().native().size() <= 2 && fs::is_regular_file(fs::symlink_status(file)),
                "Choose a local .hrpack file");

        // Reject untrusted headers before copying potentially large payloads.
        // Bind the staged copy to that same signed header during extraction.
        const auto verify = [&](auto key, auto message, auto signature) {
            const auto digest = input_sha256(message);
            if (!status.digest.empty() && status.digest != digest) return false;
            status.digest = digest;
            return verify_(key, message, signature);
        };
        const auto info = ai_hrpack::inspect_hrpack(file, verify);
        status.ed25519 = info.signature;
        require(info.signature == SignatureStatus::Verified && (install || status.digest == expected),
                "The pack signature or identity is invalid");
        require(info.metadata.release_approved && info.metadata.item634_qualified,
                "This pack has not passed release checks");
        require(compatible(info, hardware_), "This pack needs a larger hardware tier");
        // Keep a private signed archive so rollback never needs the USB drive.
        // Always verify incoming bytes, even on a digest cache hit.
        const auto staging = root_ / "incoming";
        const auto archive = staging / "source.hrpack";
        std::optional<Scratch> scratch;
        if (install) {
            const auto space = fs::space(root_).available;
            const auto size = fs::file_size(file);
            require(size <= space && info.payload_bytes <= space - size, "Not enough space to stage this pack");
            require(fs::create_directory(staging), "Pack staging is busy");
            scratch.emplace(staging);
            std::ifstream in(file, std::ios::binary);
            std::ofstream out(archive, std::ios::binary);
            out << in.rdbuf();
            out.close();
            require(out.good() && fs::file_size(archive) == size, "Could not stage the local pack");
            ai_hrpack::extract_and_verify_hrpack(archive, staging / "payload", verify);
        }

        packs::Manifest manifest;
        for (const auto& f : info.files) manifest.files.push_back({f.path, f.sha256, f.size_bytes});
        packs::Manager manager(root_, hardware_, {}, {});
        status.directory = manager.install_bundle(status.digest, manifest, [&](const auto& dest) {
            if (install)
                fs::rename(staging / "payload", dest);
            else
                ai_hrpack::extract_and_verify_hrpack(file, dest, verify);
        });
        status.sha256_verified = true;
        if (install) fs::rename(archive, root_ / (status.digest + ".hrpack"));
        if (status.digest != slots.active) {
            bool replaced = false;
            if (!write_file_atomic(selection, status.digest + "\n" + slots.active, nullptr, &replaced)) {
                require(replaced, "Could not switch packs");
                status.message = "Active pack changed but storage sync failed";
            }
        }
        status.active = true;
        if (status.message.empty()) status.message = "Active pack verified with Ed25519 and SHA-256";
    } catch (const std::exception& e) {
        status.message = e.what();
    }
    return status;
}

Report check_setup(bool app_container, const Probe& probe, std::chrono::milliseconds budget) {
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::clamp(budget, 0ms, 3000ms);
    static const std::array checks{
        Fault{Check::Hardware, "Detect hardware and choose a compatible pack"},
        Fault{Check::Sandbox, "Restore the offline worker sandbox"},
        Fault{Check::AppContainerRx, "Restore AppContainer read and execute access without write access"},
        Fault{Check::Gnn, "Restore the verified GNN model"},
        Fault{Check::Llm, "Reload the verified language model"},
        Fault{Check::Mtmd, "Restore the matching vision projector"}};
    Report report;
    for (const auto& check : checks) {
        if (!app_container && check.check == Check::AppContainerRx) continue;
        // Never launch model probes if hardware or sandbox preflight failed.
        if (check.check == Check::Gnn && !report.faults.empty()) break;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
        if (left <= 0ms) {
            report.timed_out = true;
            break;
        }
        ProbeResult result;
        try {
            result = probe(check.check, left);
        } catch (const std::exception&) {
            result.passed = false;
        }
        if (Clock::now() >= deadline) {
            report.timed_out = true;
            break;
        }
        const bool rx = result.read && result.execute && !result.write;
        if (!result.passed || (check.check == Check::AppContainerRx && !rx)) report.faults.push_back(check);
    }
    return report;
}

Report repair_setup(const Report& plan, bool app_container, const Repair& repair, const Probe& probe) {
    for (const auto& fault : plan.faults)
        if (!repair(fault.check)) return plan;
    return check_setup(app_container, probe);
}

void Governor::update(Conditions c) {
    const bool constrained =
        c.power != Power::AC || c.thermal != Thermal::Normal || c.free_vram_bytes < c.required_headroom_bytes;
    watch_ = constrained ? Watch::CpuGnnRules : Watch::Full;
    if (!constrained)
        adaptation_ = Adaptation::Running;
    else if (adaptation_ == Adaptation::Running)
        adaptation_ = Adaptation::PauseAtCheckpoint;
}

bool Governor::checkpoint(const fs::path& file, std::string_view complete_state) {
    if (adaptation_ != Adaptation::PauseAtCheckpoint || complete_state.empty() ||
        !write_file_atomic(file, complete_state))
        return false;
    adaptation_ = Adaptation::Paused;
    return true;
}
}  // namespace kr::ai_lifecycle
