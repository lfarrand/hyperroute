// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kr::replay {

using Nm = std::int64_t;
struct Rect {
    Nm x0{}, y0{}, x1{}, y1{};
};
enum class Kind { PlacementBlock, PowerPour, CriticalBusRoute, DecouplingMove, ConstraintUpdate };
enum class Role { Pad, Track, Pour, Via, Body };

// Closed axis-aligned copper primitives. A via spans its inclusive layer range.
// Coordinates are in [-1.5 m, 1.5 m] for exact integer distance comparisons.
// Bodies are nonconductive placement obstacles and checked against other bodies.
struct Entity {
    std::string id, net;
    Role role{};
    Rect box;
    int first_layer{}, last_layer{};
};
struct Connection {
    std::string first, second, net;
};
struct Board {
    Nm clearance_nm{};
    std::map<std::string, Entity> entities;
    std::vector<Connection> required;
    std::string bytes() const;
};
struct Decision {
    Kind kind{};
    Nm x_nm{}, y_nm{};
    Rect region;
    std::string rationale, actor, phase;
    std::vector<Entity> put;
    std::vector<std::string> erase;
    std::vector<Connection> require_connected;
    std::optional<Nm> clearance_nm;
};
struct Callout {
    std::size_t number{};
    Decision decision;
    std::string label() const;
};
struct Snapshot {
    Board board;
    std::string board_sha256, timeline_sha256;
    std::optional<Callout> callout;
};
struct Conflict {
    std::size_t step_index{};
    std::string reason, first, second;
    Nm required_nm{};
    double actual_nm{};
};
using Conflicts = std::vector<Conflict>;
Conflicts verify(const Board &, std::size_t step_index = 0);

class Timeline {
  public:
    using Preview = std::shared_ptr<const Snapshot>;
    explicit Timeline(Board initial = {});
    std::size_t size() const { return live_.size() - 1; }
    // Snapshot 0 is the starting board. Decision i produces snapshot i+1.
    Preview scrub(std::size_t count) const { return live_.at(count); }
    Preview live() const { return live_.back(); }
    Conflicts append(Decision);
    Conflicts revise(std::size_t index, Decision replacement);
    void apply(std::size_t count);
    bool undo();
    bool redo();

  private:
    using History = std::vector<Preview>;
    History live_;
    std::vector<History> undo_, redo_;
    Conflicts rebuild(std::size_t, Decision);
    void commit(History);
};
} // namespace kr::replay
