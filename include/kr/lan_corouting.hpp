// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/concurrent_lan_session.hpp"
#include "kr/lan_unified_codesign.hpp"

#include <chrono>
#include <functional>

namespace kr::lan {
using concurrent::Point;
using concurrent::Secret;
using Clock = std::chrono::steady_clock;
using Revision = std::uint64_t;

struct Route {
    std::string net, layer;
    std::vector<Point> path;  // Native KiCad coordinates in nm.
    auto operator<=>(const Route&) const = default;
};

struct Lease {
    std::string net, component;
    std::optional<std::pair<Point, Point>> region;  // Closed rectangle on all layers.
    std::string sheet = {}, net_class = {};
};

struct Seat {
    Point cursor;
    std::string selection;
    Lease lease;
};

struct Entry {
    Revision revision;
    std::string actor;
    Route route;
    Revision undo;  // Zero for an addition.
    std::string sha256;
    std::optional<ProjectEdit> change = {};
    std::string project_sha256 = {};
};

struct View {
    std::string board, sha256;
    std::shared_ptr<const GuiDesign> project;
    std::string project_sha256;
    std::vector<Entry> log;
    std::map<std::string, Seat> seats;
    Revision revision() const { return log.size(); }
};

// Construction does not open a socket. Give each engineer a separate key.
class Host {
public:
    explicit Host(GuiSnapshot initial, int threads = 1,
                  std::function<Clock::time_point()> now = Clock::now);
    ~Host();
    Secret invite(const std::string& actor, std::chrono::seconds lifetime);
    std::uint16_t listen(const std::string& address = "127.0.0.1");
    View view() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Use one thread per seat. Each call obtains the missing log entries.
// Call sync after a lost reply. Check the log before you repeat an edit.
class Peer {
public:
    Peer(GuiSnapshot initial, Secret key, std::uint16_t port,
         std::string address = "127.0.0.1", int threads = 1);
    ~Peer();
    void sync(Point cursor = {}, std::string selection = {});
    bool acquire(const Lease&, std::chrono::seconds lifetime);
    void release();
    bool submit(Revision if_revision, const Route&);
    bool edit(Revision if_revision, const ProjectEdit&);
    const std::string& conflict() const;
    bool undo(Revision if_revision, Revision target);
    const View& view() const;
    // Apply the checked board only if the local document still matches.
    bool apply(GuiDocument& document);

private:
    struct State;
    std::unique_ptr<State> state_;
};
}  // namespace kr::lan
