// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <functional>
#include <future>
#include <optional>
#include <stop_token>
#include <string>

namespace kr::ai_progressive {

enum class Stage { Draft, Checking, Verified, Revised, Retracted, Cancelled, StaleBoard };
struct Draft {
    std::uint64_t revision = 0;
    std::string candidate; // Answer text or a serialized Ghost Diff on this revision.
    bool edit = false, uncertain = false, power = false, rf = false, high_speed = false;
};
struct Proof {
    int drc_violations = -1;
    std::optional<double> z0_ohm, drop_mv;
    bool passed = false; // Includes all applicable board-specific limits.
    double cost = 0;     // Lower is better on the same solver objective.
};
struct Review {
    bool accepted = false;
    std::optional<std::string> alternative;
};
struct Result {
    Stage stage = Stage::Draft;
    std::string candidate;
    std::optional<Proof> proof;
    bool apply_allowed = false;
    std::string reason;
};

// Queue posts to the host worker pool, never inline. Callbacks use immutable
// snapshots, never the live editor. Check the exact candidate on draft.revision.
using Queue = std::function<void(std::function<void()>)>;
using DeepReview = std::function<Review(const Draft&, std::stop_token)>;
using Check = std::function<Proof(const Draft&, std::stop_token)>;

// Single UI owner. Render result() immediately and poll on subsequent frames.
// Notify every edit via board_changed, including after completion before Apply.
class Verification {
public:
    Verification(Draft draft, const Queue& enqueue, DeepReview review, Check check);
    ~Verification();
    Verification(const Verification&) = delete;
    Verification& operator=(const Verification&) = delete;

    const Result& result() const { return result_; }
    // Check on the UI thread immediately before committing one editor transaction.
    bool can_apply(std::uint64_t revision) const { return revision == revision_ && result_.apply_allowed; }
    void poll(std::uint64_t revision);
    void board_changed(std::uint64_t revision);
    void cancel();

private:
    std::uint64_t revision_;
    std::stop_source stop_;
    std::future<Result> pending_;
    Result result_;
};

} // namespace kr::ai_progressive
