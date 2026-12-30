// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
// UTF-8 route fragments in net-name order. Bind the same board, rules and
// deterministic router to recording and replay. Dry runs have no side effects.
using SessionRoutes = std::map<std::string, std::string>;
using SessionRouter = std::function<std::string(const SessionRoutes&, const std::string&, unsigned)>;

struct SessionRevision {
    std::size_t id, parent;
    SessionRoutes routes;
    std::string history_sha256;
};

using RevisionHandle = std::shared_ptr<const SessionRevision>;

class TransactionalSession {
public:
    explicit TransactionalSession(SessionRouter router, unsigned threads = 1, SessionRoutes initial = {});

    RevisionHandle revision() const { return history_[head_]; }

    // route stages one replacement. commit publishes it, undo cancels a
    // proposal or follows the current revision's parent. rip_net publishes
    // immediately. A restore never invalidates an older handle.
    void route(const std::string& net);
    void commit();
    void rip_net(const std::string& net);
    void undo();
    void restore(std::size_t id);
    std::string dry_run(const std::string& net) const;
    std::string save(); // canonical committed bytes, no filesystem side effects
    std::string state_sha256() const;

    // Write these exact bytes for --session-log. Dry runs are never recorded.
    const std::string& session_log() const { return log_; }

private:
    SessionRouter router_;
    unsigned threads_;
    std::vector<RevisionHandle> history_;
    std::size_t head_ = 0;
    std::string pending_net_, pending_route_, log_;
    void apply(std::string_view op, const std::string& arg = {}, std::size_t id = 0);
    friend TransactionalSession replay_session_log(std::string_view, SessionRouter, unsigned, SessionRoutes);
};

// --session-replay throws runtime_error with the first failing 1-based JSONL line. Swap in
// the returned session only after the entire stream verifies.
TransactionalSession replay_session_log(std::string_view jsonl, SessionRouter router, unsigned threads = 1,
                                        SessionRoutes initial = {});

namespace gpu {
enum class AdmissionDecision { AdmitGpu, SkipBackoffCpuFallback, RefuseInsufficientVramCpuFallback };

struct BackoffTelemetry {
    std::uint64_t gpu_refusals = 0, gpu_backoff_skips = 0, cpu_fallbacks = 0;
    std::string json() const;
};

class DeviceBackoff {
public:
    using Clock = std::chrono::steady_clock;
    using Seconds = std::chrono::seconds;
    explicit DeviceBackoff(std::function<Clock::time_point()> now = Clock::now);
    // Admission is provisional. Report the actual allocation outcome before
    // dispatch. A failed allocation also starts a cooldown.
    AdmissionDecision admit(std::uint64_t free_vram_bytes, std::uint64_t required_bytes,
                            std::uint64_t safety_margin_bytes);
    void allocation_result(bool accepted);
    Seconds cooldown() const;
    BackoffTelemetry telemetry() const;

private:
    void refuse(Clock::time_point now);
    mutable std::mutex lock_;
    std::function<Clock::time_point()> now_;
    Clock::time_point until_{};
    Seconds delay_{0};
    BackoffTelemetry counts_;
};
} // namespace gpu
} // namespace kr
