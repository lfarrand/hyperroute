// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::local_ai_manager {

enum class Backend { CPU_ONLY, CUDA, ROCM, METAL, VULKAN, DIRECTML };
enum class Tier {
    Tier0_Disabled, Tier1_OnnxMicro, Tier2_Small4B_Q4, Tier3_Medium8B_Q4,
    Tier4_Pro14BPlus_Q8_BF16
};
enum class Quantization { ONNX_INT8, Q4_K_M, Q8_0, BF16 };

struct Hardware {
    // Whole GiB, rounded down. Use available budgets on a busy host.
    std::uint64_t ram_gb = 0, vram_gb = 0, free_disk_gb = 0;
    Backend backend = Backend::CPU_ONLY;
    bool unified_memory = false, runtime_available = false, avx2 = false, neon = false;
    std::string gpu_vendor;
};

// Never initializes a driver. The app can supply its approved device snapshot.
Hardware probe_host(const std::filesystem::path& storage);

struct Recommendation {
    Tier tier = Tier::Tier0_Disabled;
    Backend backend = Backend::CPU_ONLY;
    std::optional<Quantization> quantization;
    unsigned context_tokens = 0, reserve_percent = 20;
    std::string pack_id, version, rationale;
    bool insufficient_disk = false, insufficient_ram = false, insufficient_vram = false;
    bool missing_runtime = false;
};
Recommendation recommend(const Hardware&);

struct PackFile {
    std::string path, sha256;
    std::uint64_t bytes = 0;
};
struct Manifest {
    std::string pack_id, version, license_spdx, key_id, signature;
    Tier tier = Tier::Tier0_Disabled;
    Backend backend = Backend::CPU_ONLY;
    Quantization quantization = Quantization::ONNX_INT8;
    std::uint64_t min_ram_gb = 0, min_vram_gb = 0, disk_bytes = 0;
    bool release_approved = false, evaluation_item634_passed = false;
    std::vector<PackFile> files;
    bool approved() const { return release_approved && evaluation_item634_passed; }
};

// The embedding app must verify Ed25519 against a pinned key selected by key_id.
// Arguments are key_id, canonical UTF-8 JSON and the 128 lowercase hex signature
// digits. No verifier means no trust. Schema 1 uses ASCII identifiers, sorted
// object keys, shortest decimal integers, no spaces and original array order.
// Only "signature" is excluded. "signature_algorithm" must be "Ed25519".
using VerifyEd25519 = std::function<bool(std::string_view, std::string_view, std::string_view)>;
// Throws on malformed or untrusted input. Approval is a separate activation gate.
Manifest parse_manifest(std::string_view json, const VerifyEd25519&);
// One signed JSON document per local catalog entry. A malformed catalog fails
// closed. Only approved compatible entries are offered for download or import.
Recommendation recommend(const Hardware&, std::span<const std::string> catalog, const VerifyEd25519&);

// Only for an explicit user request. Returns verified file metadata and never
// resolves a URL or starts a transfer. Throws on failure of any production gate.
Manifest plan_download(const Hardware&, std::string_view json, const VerifyEd25519&);

enum class Probe { Health, Grounding, Refusal };
enum class Outcome { Pass, Degraded, Fail };
struct Reply {
    std::string json;
    unsigned elapsed_ms = 0;
};
struct ProbeResult {
    Probe probe;
    Outcome outcome;
    unsigned elapsed_ms;
    std::string reason;
};
struct SelfTestReport {
    Outcome outcome = Outcome::Pass;
    std::vector<ProbeResult> probes;
};
// The local runtime must enforce the supplied remaining timeout (ms) and
// read only the supplied directory. No calls are made after budget exhaustion.
using Infer = std::function<Reply(const std::filesystem::path&, Probe, std::string_view, unsigned)>;
SelfTestReport self_test(const std::filesystem::path&, const Infer&);

struct Result {
    bool ok;
    std::string reason;
};

// Use a private registry on one local filesystem. Serialize calls, including
// across processes. Source files must remain local and stable during import.
class Manager {
public:
    using NativeTest = std::function<SelfTestReport(const std::filesystem::path&, const Manifest&)>;
    Manager(std::filesystem::path root, Hardware hardware, VerifyEd25519 verify, Infer infer,
            NativeTest native_test = {});
    Result install(const std::filesystem::path& source, std::string_view manifest_json,
                   bool allow_experimental_unapproved = false);
    // The caller supplies a verified HRPK0001 header digest, its validated manifest
    // and an atomic extractor. Recheck previously extracted payloads on reuse.
    std::filesystem::path install_bundle(std::string_view digest, const Manifest&,
                                        const std::function<void(const std::filesystem::path&)>& extract);
    // Rechecks all gates, including for a rollback to a previously installed version.
    Result activate(std::string_view pack_id, std::string_view version,
                    bool allow_experimental_unapproved = false);
    Result uninstall(std::string_view pack_id, std::string_view version);
    const std::optional<SelfTestReport>& latest_test() const { return latest_; }
    std::string to_json() const;
    std::string to_json(std::span<const std::string> catalog) const;

private:
    std::filesystem::path root_;
    Hardware hardware_;
    VerifyEd25519 verify_;
    Infer infer_;
    NativeTest native_test_;
    std::optional<SelfTestReport> latest_;

    std::string snapshot(const Recommendation&) const;
    Result promote(const std::filesystem::path&, const Manifest&, std::string_view json, bool staged);
};

}  // namespace kr::local_ai_manager
