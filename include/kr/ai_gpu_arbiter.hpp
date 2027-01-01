// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_kv_offload_manager.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace kr::ai_gpu {

enum class Workload {
    Autoroute, StudioGpuRender, Em3dSpiceSweep, InteractivePanZoom,
    AiBackgroundPrewarm, AiInteractiveQuery
};

struct Admission {
    bool paused;
    std::uint64_t gpu_budget_bytes;
};

// One arbiter per device. Keep it and the worker alive until all claims and
// project futures finish. Only the worker may dispatch prewarm GPU commands.
class Arbiter {
public:
    using Clock = std::chrono::steady_clock;
    using Drain = std::function<bool(std::uint64_t)>;
    // Drain returns true only after the backend reports residency <= budget.
    // It runs outside the arbiter lock and must not re-enter claim().
    Arbiter(std::uint64_t idle_bytes, std::uint64_t foreground_bytes,
            std::chrono::milliseconds hysteresis, Drain drain);

    class Claim {
    public:
        Claim(const Claim&) = delete;
        Claim& operator=(const Claim&) = delete;
        ~Claim();
    private:
        friend class Arbiter;
        explicit Claim(Arbiter& owner) : owner_(owner) {}
        Arbiter& owner_;
    };

    // Immediately revoke background admission. Wait for the in-flight batch
    // and memory drain before granting foreground ownership. Fail closed.
    [[nodiscard]] Claim claim(Workload foreground);
    // Revoke on the UI thread. Keep the claim until the foreground job ends.
    // Call drain on the job thread before the first device submission.
    [[nodiscard]] std::shared_ptr<Claim> revoke(Workload foreground);
    void drain();
    using Warm = std::function<bool(std::stop_token)>;
    [[nodiscard]] std::future<bool> project_open(Warm warm, std::uint64_t required_bytes,
                                                 std::stop_token cancel = {});
    Admission admission(Workload ai, Clock::time_point now = Clock::now()) const;

    // Submit on project open. Cancel and join before switching projects.
    // A foreground interruption retries only after the last claim and cooldown.
    [[nodiscard]] std::future<bool> project_open(ai_kv_offload::Slot0Manager& slot,
        ai_kv_offload::KvPrefixKey key, std::uint64_t required_bytes, std::stop_token cancel = {});

private:
    void interrupt(Workload);
    const std::uint64_t idle_bytes_, foreground_bytes_;
    const std::chrono::milliseconds hysteresis_;
    Drain drain_;
    mutable std::mutex mutex_;
    std::mutex drain_mutex_;
    std::condition_variable_any changed_;
    std::size_t foreground_ = 0;
    Clock::time_point resume_{};
    bool running_ = false;
    std::stop_source interrupt_;
};

Arbiter& shared_device();

using Token = std::int32_t;
using Tokens = std::vector<Token>;
struct SpeculativeStats {
    std::uint64_t drafted = 0, accepted = 0;
    std::optional<std::size_t> divergence;
    double acceptance_rate() const;
};

// Single inference thread, one controller per model pair. Both contexts
// start at the same prefix with the last input still pending. A draft step
// consumes one token. verify consumes the batch and returns one Pro argmax
// per input. trim removes uncommitted inputs in both models.
struct Decoders {
    std::function<Token(Token)> draft;
    std::function<Tokens(std::span<const Token>)> verify;
    std::function<bool(std::size_t discard)> trim;
    std::function<bool(Token)> end;
    // A streaming consumer sees only committed Pro tokens, including the
    // standalone suffix on a failed parity check.
    std::function<void(Token)> emit = {};
};

class DraftVerify {
public:
    // A supplied standalone trace gates each output before commitment. On
    // divergence return the standalone trace. The host must then reset both contexts.
    Tokens decode(const Decoders&, Token pending, std::size_t limit, unsigned width,
                  std::optional<std::span<const Token>> standalone = {});
    bool check_parity(std::span<const Token> actual, std::span<const Token> standalone);
    bool enabled() const { return !stats_.divergence.has_value(); }
    const SpeculativeStats& stats() const { return stats_; }
private:
    SpeculativeStats stats_;
};

} // namespace kr::ai_gpu
