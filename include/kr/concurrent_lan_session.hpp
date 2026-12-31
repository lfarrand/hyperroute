// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/concurrent_project_reconciler.hpp"

#include <array>
#include <memory>

namespace kr::concurrent {

using Secret = std::array<unsigned char, 32>;
Secret random_secret();
bool allowed_address(const std::string&);

// One direction of one ordered stream. Never reuse a key on a new stream.
// Authentication failures leave the expected sequence number unchanged.
class Frames {
  public:
    explicit Frames(Secret);
    ~Frames();
    Frames(const Frames&) = delete;
    Frames& operator=(const Frames&) = delete;
    std::string seal(std::string_view);
    std::string open(std::string_view);

  private:
    Secret key_;
    std::uint64_t sequence_ = 0;
};

struct Presence {
    Point cursor;
    std::vector<std::string> selection;
    bool operator==(const Presence&) const = default;
};

struct Locks {
    std::vector<std::string> nets, components;
    std::vector<Polygon> regions;
};

// Single-writer table. The host serializes acquisition, validation and commit.
class LockTable {
  public:
    bool acquire(const std::string& peer, const Locks&);
    void release(const std::string& peer) { held_.erase(peer); }
    bool permits(const std::string& peer, const Edit&) const;

  private:
    std::map<std::string, Locks> held_;
};

// No sockets or background workers on construction. Call listen once, then
// serve_one per connection on caller-owned threads. Join before destruction.
// Distribute a fresh random session key out of band to mutually trusted seats.
class LanSession {
  public:
    explicit LanSession(std::string_view genesis = {}, unsigned workers = 1);
    ~LanSession();
    std::uint16_t listen(const std::string& address, Secret, std::uint16_t port = 0);
    bool serve_one();
    Snapshot snapshot() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};

// Single editor thread per client. Operations pump broadcasts until their
// acknowledgement. Call next for a blocking push or sync to drain to a barrier.
// Transport errors throw. Discard the connection and reconnect for full replay.
class LanPeer {
  public:
    explicit LanPeer(std::string peer, std::string_view genesis = {}, unsigned workers = 1);
    ~LanPeer();
    void connect(const std::string& address, std::uint16_t port, Secret);
    void disconnect();
    bool announce(const Presence&);
    bool acquire(const Locks&);
    bool release();
    bool publish(const Revision&);
    bool sync();
    void next();
    const ProjectReconciler& project() const { return project_; }
    const std::map<std::string, Presence>& presence() const { return peers_; }

  private:
    struct Connection;
    bool request(std::string);
    void apply(std::string_view);
    std::unique_ptr<Connection> connection_;
    std::string peer_, genesis_;
    unsigned workers_;
    ProjectReconciler project_;
    std::map<std::string, Presence> peers_;
};
} // namespace kr::concurrent
