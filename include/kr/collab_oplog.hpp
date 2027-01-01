// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr {
namespace collab {

using Tick = std::uint64_t;
using Clock = std::map<std::string, Tick>;
using exact::Point;

// All coordinates, radii and clearances in nm. Layer IDs are stable names.
// Tracks are capsules, vias span all layers and zones are solid rectangles.
struct AddTrack {
    std::string net, layer;
    Point a, b;
    std::int64_t radius, clearance;
};
struct RemoveTrack {};
struct AddVia {
    std::string net;
    Point centre;
    std::int64_t radius, clearance;
};
struct MoveComponent { Point position; };
struct RotateComponent { std::int64_t millidegrees; };
struct UpdateNetProperty { std::string key, value; };
struct EditZone {
    std::string net, layer;
    Point low, high;
    std::int64_t clearance;
};
struct LockEntity { bool locked; };
struct Undo { std::string target_hash; };

// Wire version one uses these alternatives in this exact order.
using Change = std::variant<AddTrack, RemoveTrack, AddVia, MoveComponent, RotateComponent,
                            UpdateNetProperty, EditZone, LockEntity, Undo>;
struct Edit {
    std::string entity;  // Stable ID, independent of displayed reference or net name.
    Change change;
};
struct OpId {
    Tick lamport_tick;
    std::string peer_id;
    Tick seq;
    auto operator<=>(const OpId&) const = default;
};
struct Operation {
    OpId op_id;
    std::vector<std::string> parent_op_hashes;
    Edit edit;
    std::string hash;
};
enum class Receipt { Accepted, Buffered, Duplicate, Invalid, Full };
struct Conflict {
    std::string code;
    Operation winner, displaced;
};
struct BoardState {
    std::vector<Edit> edits;  // Live layout fields, in canonical byte order.
    std::vector<Conflict> conflicts;
    std::string sha256;
};

struct BBoxMm { double left, top, right, bottom; };
struct RegionLease {
    std::string peer_id;
    std::optional<BBoxMm> region_bbox_mm;
    std::string group, layer;  // Empty layer covers all layers.
    Tick ttl_logical_ticks;
};
struct LeaseGrant {
    Tick id;
    std::set<std::string> overlapping_peers;
};

}  // namespace collab

class RegionLeaseManager {
public:
    collab::LeaseGrant acquire(const collab::RegionLease&);
    bool release(const std::string& peer_id, collab::Tick id);
    void advance(collab::Tick now);

private:
    struct Lease { collab::RegionLease request; collab::Tick expires; };
    collab::Tick now_ = 0, last_id_ = 0;
    std::map<collab::Tick, Lease> active_;
};

// One writer per peer ID. The same immutable base board bytes must be supplied on
// all hosts. The log owns its accepted copies. Returned operations are transport values.
class CausalOpLog {
public:
    static constexpr std::size_t max_pending = 512, max_peers = 128;
    explicit CausalOpLog(std::string_view genesis = {});
    collab::Operation append(const std::string& peer_id, collab::Edit);
    collab::Receipt receive(const collab::Operation&);
    std::string digest(const collab::Operation&) const;
    const collab::Clock& clock() const { return clock_; }
    const std::set<std::string>& frontier_hashes() const { return frontier_; }
    const std::vector<collab::Operation>& operations() const { return accepted_; }
    std::size_t pending() const { return pending_.size(); }
    std::size_t rejected_pending() const { return rejected_; }
    // Return concurrent pairs that involve at least one new operation.
    // Include pairs that a later edit or a third winner hides on the board.
    std::vector<collab::Conflict> concurrent_conflicts(std::size_t first) const;
    // Keep the causal history intact when a reviewer rejects a layout change.
    collab::BoardState replay(const std::set<std::string>& excluded = {}) const;

private:
    friend class CollabSessionEngine;
    struct Entry { std::size_t index; collab::Clock clock; };
    collab::Receipt integrate(const collab::Operation&);
    std::string genesis_;
    collab::Clock clock_;
    collab::Tick tick_ = 0;
    std::set<std::string> frontier_, retracted_;
    std::vector<collab::Operation> accepted_;
    std::map<std::string, Entry> by_hash_;
    std::map<std::string, collab::Operation> pending_;
    std::size_t rejected_ = 0;
};

// Transport is supplied by the caller. No sockets, discovery or wall clock.
// Malformed frames throw std::invalid_argument before committing any edits.
class CollabSessionEngine {
public:
    static constexpr std::size_t max_delta_ops = 64, max_frame_bytes = 1U << 20;
    explicit CollabSessionEngine(std::string peer_id, std::string_view genesis = {});
    const CausalOpLog& log() const { return log_; }
    collab::Operation edit(collab::Edit);
    collab::Operation undo(const std::string& own_hash);
    collab::Receipt receive(const collab::Operation& op) { return log_.receive(op); }
    collab::BoardState board() const { return log_.replay(); }

    // Repeat offer/delta until receive_delta returns zero. It reports page
    // size, including any duplicates delivered by the transport.
    std::string sync_offer(collab::Point cursor = {}) const;
    std::string sync_delta(std::string_view offer, std::size_t limit = max_delta_ops);
    std::size_t receive_delta(std::string_view delta);
    void advance(collab::Tick now);
    std::optional<collab::Point> cursor(const std::string& peer) const;
    bool partitioned(const std::string& peer, collab::Tick timeout) const;

    // Append complete frames since the last successful checkpoint. Caller owns
    // the binary stream and durability policy. Recovery requires a complete log.
    std::size_t checkpoint(std::ostream&, std::size_t since = 0) const;
    void recover(std::istream&);

private:
    struct Presence { collab::Point cursor; collab::Tick seen; };
    std::string peer_id_;
    CausalOpLog log_;
    collab::Tick now_ = 0;
    std::map<std::string, Presence> peers_;
};

}  // namespace kr
