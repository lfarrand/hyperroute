// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_copilot_controller.hpp"
#include "kr/ai_native_worker_protocol.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace kr::ai_stream {
// Keep the latch until the host loads another model pair.
bool greedy_match(ai_worker_proto::Response&, bool& disabled, std::int32_t batch, std::int32_t standalone);

enum class Tool { ReadingDatasheet, CheckingDrc, RunningSpice, ComputingGhostDiff };
struct Evidence {
    std::string output;
    std::vector<ai_copilot::Citation> citations;
};
struct Completed {
    Tool tool;
    std::uint64_t sequence;
    Evidence evidence;
};
struct TurnCard {
    std::string id, text, ndjson;
    std::vector<Completed> completed;
    ai_copilot::TurnState state = ai_copilot::TurnState::Idle;
};

// One HUD thread serializes commands and marshalled worker events. Send enqueues
// without blocking or re-entering. Only the host's verified tool runner calls
// progress with evidence. Its sequence joins the pill to the local turn card.
class Stream {
public:
    using Send = std::function<void(const ai_worker_proto::Request&)>;
    explicit Stream(Send send);
    std::string start(ai_worker_proto::Request request);
    bool receive(const ai_worker_proto::Response&);
    bool progress(std::string_view id, Tool, std::uint64_t elapsed_ms, std::optional<Evidence> completed = {});
    bool cancel(std::string_view id);
    const TurnCard& card() const { return card_; }

private:
    Send send_;
    TurnCard card_;
    std::uint64_t turn_ = 0, sequence_ = 0;
    std::string draining_;
    int wire_sequence_ = 0;
    bool numbered_ = false;
    std::optional<ai_worker_proto::Request> waiting_;
    void append(std::string frame);
};

struct Admission {
    bool gpu_available = false;
    std::uint64_t free_bytes = 0, reserve_bytes = 0, required_bytes = 0;
};

// One running job, one replaceable pending snapshot and one consumable result.
// UI methods run on the editor thread. Compute must poll stop at bounded
// intervals. Commit must compare the editor revision atomically as well.
class Hover {
public:
    using Snapshot = ai_copilot::BoardSnapshot;
    using Patch = ai_copilot::CopilotPatchCard;
    using Compute = std::function<Patch(const Snapshot&, std::string_view, std::stop_token)>;
    using Commit = std::function<bool(std::uint64_t, const Patch&)>;
    explicit Hover(Compute = {});
    // A read-only preview cannot supply an edit to apply().
    using Preview = std::function<std::string(std::stop_token)>;
    std::string take_preview(const Snapshot&, std::uint64_t revision, std::string_view hazard);
    ~Hover();
    bool select(const Snapshot&, std::uint64_t revision, std::string hazard, Admission, Preview = {});
    void leave();
    void edited(std::uint64_t revision);
    bool busy() const;
    bool wait_ready(std::chrono::milliseconds timeout) const;
    bool apply(const Snapshot& live, std::uint64_t revision, std::string_view hazard, const Commit&);

private:
    struct State;
    std::unique_ptr<State> state_;
};
}  // namespace kr::ai_stream
