// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/collab_oplog.hpp"

namespace kr::concurrent {

using exact::Point;
using Polygon = std::vector<Point>;
enum class Kind {
    Symbol,
    Move,
    Value,
    Pin,
    Wire,
    Label,
    Net,
    ECSet,
    PCSet,
    SCSet,
    Placement,
    Track,
    Arc,
    Via,
    Pour
};

// Stable field IDs are independent of display names. Scope is a sheet, rule
// row (class) or copper layer. A rule cell carries its resolved member nets.
// Geometry and dimensions are in nm. Arc points are start, middle, end.
// Set text on a Net to rename it. Erase is a tombstone for the addressed field.
struct Edit {
    Kind kind{};
    std::string id, scope, text;
    std::vector<std::string> nets;
    Polygon points;
    std::int64_t radius = 0, clearance = 0, min_width = 0;
    bool erase = false;
    bool operator==(const Edit&) const = default;
};

struct Revision {
    collab::OpId id;
    std::vector<std::string> parents;
    std::vector<Edit> edits;
    std::string hash;
    std::string encode() const;
    static Revision decode(std::string_view);
};

struct Conflict {
    std::string first, second, reason; // Revision hashes for both proposals.
    auto operator<=>(const Conflict&) const = default;
};

struct Hazard {
    std::string code, first, second, first_peer, second_peer;
    std::int64_t limit_nm;
    auto operator<=>(const Hazard&) const = default;
};

struct Field {
    Edit edit;
    std::string peer, revision;
    bool operator==(const Field&) const = default;
};

struct Snapshot {
    std::map<std::pair<Kind, std::string>, Field> fields;
    // Oriented rings, including holes. Preview only until electrical checks.
    std::map<std::string, std::vector<Polygon>> pours;
    std::vector<Conflict> conflicts;
    std::vector<Hazard> hazards;
    std::string board_sha256, poured_sha256, project_sha256;
};

// Single writer per peer. Supply the same immutable genesis on all seats.
// An atomic revision in conflict is held for review. Both original payloads
// remain in history. Submit the reviewed fields after observing both parents.
class ProjectReconciler {
  public:
    explicit ProjectReconciler(std::string_view genesis = {}, unsigned workers = 1);
    Revision propose(const std::string& peer, std::vector<Edit>) const;
    collab::Receipt receive(const Revision&);
    const Snapshot& snapshot() const { return state_; }
    std::vector<Revision> history() const;

  private:
    void reconcile();
    CausalOpLog log_;
    std::map<std::string, Revision> revisions_;
    std::string base_;
    unsigned workers_;
    Snapshot state_;
};

bool valid_region(const Polygon&);
bool touches(const Edit&, const Polygon&);

namespace wire {
struct Writer {
    std::string data;
    void number(std::uint64_t);
    void text(std::string_view);
    void points(const Polygon&);
};
struct Reader {
    std::string_view data;
    std::uint64_t number();
    std::size_t count(std::size_t limit);
    std::string text();
    Polygon points();
    void finish() const;
};
} // namespace wire
} // namespace kr::concurrent
