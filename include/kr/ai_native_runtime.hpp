// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_runtime {

enum class Engine { LlamaGguf, OnnxRuntime };
enum class Backend { Vulkan, Metal, ROCm, CUDA, DirectML, CPU_AVX2, CPU_NEON, CPU_SCALAR };
enum class RuntimeStatus { Ready, BackendUnavailable, SandboxRefused };
enum class SchemaKind { ToolCallEnvelope, CopilotResponseWithCitations, AutoFixPatchCard };

enum class Isolation { AppContainer, Seatbelt, SeccompNetns, Unsupported };

struct SandboxPolicy {
#if defined(_WIN32)
    Isolation isolation = Isolation::AppContainer;
#elif defined(__APPLE__)
    Isolation isolation = Isolation::Seatbelt;
#elif defined(__linux__)
    Isolation isolation = Isolation::SeccompNetns;
#else
    Isolation isolation = Isolation::Unsupported;
#endif
    bool require_network_isolation = true;
    std::uint64_t memory_bytes = 1024ULL * 1024 * 1024;
    std::uint32_t timeout_ms = 30000;
    // The supervisor must start with an empty environment and grant only read
    // access to the approved model directory. Neither permission is optional.
    static constexpr std::array<std::string_view, 0> environment{};
    static constexpr bool read_only_models = true;
};

struct SandboxAttestation {
    bool sandbox_enforced = false;
    bool app_container = false, seatbelt = false, seccomp = false, netns = false;
    bool empty_environment = false, read_only_models = false;
    std::uint64_t memory_bytes = 0;
    std::uint32_t timeout_ms = 0;
};

struct WorkerConfig {
    static constexpr std::string_view executable = "hyperroute-ai-worker";
    Engine engine = Engine::LlamaGguf;
    SchemaKind schema = SchemaKind::ToolCallEnvelope;
    SandboxPolicy sandbox;
};

// Trusted process boundary. prepare creates a confined worker with NO inherited
// environment (including proxies, LD_PRELOAD and DYLD_*), or returns nullopt
// for an absent binary. Only the supervisor supplies the attestation. Probe
// exports inside that worker. start must check device/ISA and model support,
// releasing partial state on failure. The host owns the worker and watchdog.
class WorkerHost {
public:
    virtual ~WorkerHost() = default;
    virtual std::optional<SandboxAttestation> prepare(const WorkerConfig& config) = 0;
    virtual bool has_export(Engine engine, std::string_view symbol) = 0;
    virtual bool start(Engine engine, Backend backend, std::string_view gbnf) = 0;
};

struct Handshake {
    WorkerConfig config;
    SandboxAttestation observed;
    RuntimeStatus status = RuntimeStatus::BackendUnavailable;
    std::optional<Backend> backend;
    std::vector<Backend> attempted;
    std::string grammar_sha256;
};

Handshake launch_worker(const WorkerConfig& config, WorkerHost& host);

// Canonical field order. The closed tool registry pairs each name with its
// argument production. A patch is a proposal, never authorization to edit.
std::string generate_gbnf_grammar(SchemaKind schema);

class IncrementalGrammarGuard {
public:
    explicit IncrementalGrammarGuard(SchemaKind schema);
    bool allows(std::string_view token) const;
    std::vector<bool> mask(std::span<const std::string_view> candidates) const;
    bool accept(std::string_view token);  // transactional, even across UTF-8 splits
    bool complete() const;  // only here may the sampler emit end of sequence

private:
    SchemaKind schema_;
    std::vector<std::size_t> states_;
    unsigned remaining_ = 0, low_ = 0x80, high_ = 0xbf;
    bool advance(std::string_view token);
};

struct KvPrefixKey {
    std::string model_pack_sha256, board_sha256, rules_sha256, datasheet_bundle_sha256;
    std::string stackup_sha256;  // may be empty when included in board_sha256
    bool operator==(const KvPrefixKey&) const = default;
};

enum class KvLookup { Miss, Hit, InvalidatedStale };

struct KvResult {
    KvLookup lookup = KvLookup::Miss;
    std::size_t reused_tokens = 0;
    std::span<const std::byte> state;  // borrowed until the next manager operation
};

struct KvStats {
    std::size_t hits = 0, misses = 0, invalidations = 0, evictions = 0;
    std::size_t reused_tokens = 0, slots = 0, bytes = 0;
};

// One resident manager per project. lookup announces the current revision,
// invalidating ALL models on a context change. store only publishes snapshots
// for that revision. Serialize calls on the worker thread, including restores.
class KvPrefixSlotManager {
public:
    KvPrefixSlotManager(std::size_t max_slots, std::size_t max_kv_bytes);
    KvResult lookup(const KvPrefixKey& key);
    bool store(const KvPrefixKey& key, std::size_t tokens, std::span<const std::byte> state);
    KvStats stats() const { return stats_; }

private:
    struct Slot {
        KvPrefixKey key;
        std::size_t tokens;
        std::vector<std::byte> state;
    };
    std::size_t max_slots_, max_bytes_;
    std::optional<KvPrefixKey> current_;
    std::list<Slot> slots_;  // most recently used first
    KvStats stats_;
};

using Token = std::int32_t;
struct DraftVerification {
    std::vector<Token> output;
    std::size_t proposed = 0, accepted = 0, target_passes = 0;
    double acceptance_rate = 0, effective_speedup = 0;
};

// batch holds the greedy target IDs along the speculative path, plus a bonus
// ID if space remains. After the first mismatch, replay must restore the
// accepted prefix and score the next token on that path. Speedup counts
// target passes only, excluding draft cost and wall-clock time.
using GreedyReplay = std::function<Token(std::span<const Token> prefix)>;
DraftVerification verify_draft_tokens(std::span<const Token> draft, std::span<const Token> batch,
                                      std::size_t output_tokens, const GreedyReplay& replay);

// For accounting from a complete, authoritative target-only greedy trace.
DraftVerification verify_draft_tokens(std::span<const Token> draft, std::span<const Token> target);
std::string telemetry_json(const Handshake& worker, const KvStats& kv, const DraftVerification& draft);

}  // namespace kr::ai_runtime
