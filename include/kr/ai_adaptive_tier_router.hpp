// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

namespace kr::ai::adaptive {

enum class Tier { Lite, Fast, Pro, MoE }; // 1.7B, 4B, 8B, 30B-A3B
enum class Quant { BF16, Q8_0, Q6_K, Q4_K_M };
struct ManualOverride {
    std::optional<Tier> pin;
};

struct BoardContext {
    unsigned sheets = 1, nets_in_scope = 0, tools = 0;
    bool safety_critical = false, digitization = false;
};

struct Triage {
    Tier target;
    unsigned task, scope, risk, total;
    std::string_view rationale;
    bool operator==(const Triage&) const = default;
};
Triage classify(std::string_view prompt, BoardContext context = {});

using Bytes = std::uint64_t;
inline constexpr Bytes MiB = 1ULL << 20;
struct Memory {
    // One pool. For discrete GPUs these are VRAM figures, for unified systems
    // available includes host pressure. working_set is a ceiling before usage.
    Bytes total = 0, available = 0, working_set = 0, allocated = 0;
    Bytes viewport = 0, kicad = 0;
    bool unified = false;
};
Memory probe_apple_memory(Bytes viewport, Bytes kicad);

struct Plan {
    Tier tier;
    Quant quant;
    unsigned context;
    Bytes peak, budget;
    unsigned slot, speculative_k;
    bool operator==(const Plan&) const = default;
    static constexpr bool cpu_required = true, kicad_required = true, ngspice_required = true;
};

// A verified local pack can replace the reference footprint with its full
// peak including weights, projector, KV, scratch and transient allocations.
// Zero means unavailable. Ties prefer context length, then precision.
using Peak = std::function<Bytes(Tier, Quant, unsigned)>;
Bytes reference_peak(Tier, Quant, unsigned context);
std::optional<Plan> select_plan(Tier target, Memory, unsigned desired_context = 65536, ManualOverride = {},
                                const Peak& = reference_peak);

class CancelToken {
    std::atomic_flag flag_{};

public:
    void cancel() noexcept { flag_.test_and_set(); }
    bool cancelled() const noexcept { return flag_.test(); }
};

class GpuArbiter {
    std::atomic_flag held_{};

public:
    class Lease {
        GpuArbiter* owner_;

    public:
        explicit Lease(GpuArbiter& a) : owner_(a.held_.test_and_set() ? nullptr : &a) {}
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        explicit operator bool() const { return owner_ != nullptr; }
        ~Lease() {
            if (owner_) owner_->held_.clear();
        }
    };
    bool busy() const noexcept { return held_.test(); }
};

enum class Stage { Started, LowConfidence, MultiTool, Safety };
struct Progress {
    Stage stage;
    Tier tier;
};

// One producer (session worker), one consumer (UI event loop). Each pass
// emits one event. There are at most three passes: Lite/Fast -> Pro -> MoE.
class ProgressQueue {
    std::array<Progress, 3> events_{};
    std::atomic<unsigned> written_{0};
    unsigned read_ = 0;

public:
    void post(Progress event) noexcept;
    void drain(const std::function<void(Progress)>& callback);
};

struct Feedback {
    unsigned confidence_permille = 0, tool_calls = 0;
    bool safety_escalation = false;
};
struct Host {
    std::function<Memory()> probe;
    Peak peak; // mandatory, from the approved local manifest
    // Must poll the token during load and decode, enforce the byte cap and
    // unload on return. Never publish speculative results to the editor.
    std::function<Feedback(const Plan&, const CancelToken&)> run;
    std::function<bool()> verify_cpu, verify_kicad, verify_ngspice;
};

enum class Outcome { Verified, Cancelled, Busy, MemoryRefused, VerificationFailed, WorkerFailed };
// Run on the inference worker. The UI only cancels and drains a fresh queue.
// A refusal or cancellation never authorizes a change.
Outcome run_session(Triage, const Host&, GpuArbiter&, const CancelToken&, ProgressQueue&, ManualOverride = {},
                    unsigned desired_context = 65536);

} // namespace kr::ai::adaptive
