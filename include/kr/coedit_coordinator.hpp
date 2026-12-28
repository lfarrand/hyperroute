// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <chrono>
#include <compare>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::coedit {

using Seq = std::uint64_t;
using Clock = std::chrono::steady_clock;
using Items = std::map<std::string, std::string>;
// Stable UUID -> opaque item bytes. A null value removes the item.
using Patch = std::map<std::string, std::optional<std::string>>;

struct Snapshot {
    Seq seq;
    Items items;
};

enum class Role { Human, Tool, Assistant };
struct Actor {
    std::string actor_id;
    Role role;
    auto operator<=>(const Actor&) const = default;
};

// Closed bounds in board nanometers. Include both old and new positions in a move.
struct Region {
    std::int64_t left, top, right, bottom;
    bool operator==(const Region&) const = default;
};

enum class Checkout { unspecified, worktree, main };
struct Target {
    std::filesystem::path root;
    Checkout confirmation = Checkout::unspecified;
};

struct Transaction {
    std::string batch_id;
    Actor actor;
    Seq base_seq;
    Patch items;
    std::optional<Region> region = {};
    // Non-rollbackable IPC operations follow the item group.
    std::optional<std::string> settings = {};
    bool refill = false;
    bool operator==(const Transaction&) const = default;
};

struct Conflict {
    Actor blocking_actor;
    Seq blocking_seq;  // Revision of the edit or of the lease grant.
    std::set<std::string> shared_uuids;
    std::optional<Region> intersection;
    std::uint64_t lease_id = 0;
    bool shared_settings = false;
};

enum class Status {
    ok, invalid, wrong_checkout, conflict, dependency, preempted, empty_history,
    batch_id_reused, prepared, rolled_back, unknown_outcome, partial
};

enum class Outcome { committed, rolled_back, unknown_outcome, settings_failed, refill_failed };

struct Result {
    Status status;
    Seq seq;  // Original commit on replay, current revision on refusal.
    std::vector<Conflict> conflicts = {};
    std::uint64_t lease_id = 0;
    bool replay = false;
    std::optional<Outcome> outcome = {};
};

// One local owner per workspace. All actors share this instance. Leases are ephemeral.
// The journal restores the UUID store, history and any unconfirmed IPC request.
// Supply the same initial items when reopening. I/O and corrupt journals raise exceptions.
class Coordinator {
public:
    using Now = std::function<Clock::time_point()>;
    static constexpr auto max_ttl = std::chrono::minutes(5);

    explicit Coordinator(const std::filesystem::path& root, Items initial = {}, Now now = Clock::now);
    ~Coordinator();
    // Build a transaction from one snapshot so base_seq matches the bytes read.
    Snapshot snapshot() const;
    Seq current_seq() const;
    Result claim_region(const Actor&, Region, Clock::duration ttl, bool active_selection = false);
    Result claim_items(const Actor&, std::set<std::string>, Clock::duration ttl, bool active_selection = false);
    Result release(const Actor&, std::uint64_t lease_id);
    std::vector<Conflict> take_preemptions(const Actor&);

    // Every write checks the target. Git checkouts require an explicit choice each time.
    Result commit(const Target&, const Transaction&);
    Result undo(const Target&, const Actor&, const std::string& batch_id);
    Result redo(const Target&, const Actor&, const std::string& batch_id);

    // Send an IPC batch only on 'prepared'. After a timeout, disconnect or restart,
    // reconcile pending() with the host before calling finish with a known outcome.
    Result prepare(const Target&, const Transaction&);
    std::optional<Transaction> pending() const;
    Result finish(const Target&, const std::string& batch_id, Outcome);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace kr::coedit
