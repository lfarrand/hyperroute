// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/viewport_inspect_lock.hpp"

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::history {

using inspect::Point;
enum class Domain { All, Schematic, Pcb, Setup };
enum class Actor { Everyone, Human, LocalAI };
enum class Event { Git, Edit, Undo, Redo, Restore };
enum class Change { Added, Moved, Removed, Updated };

struct Box {
    Point min, max;
    bool operator==(const Box&) const = default;
};

// Empty optional means absent, distinct from an empty file. Board object keys
// survive edits of legacy objects that do not carry persistent IDs.
struct Project {
    std::optional<std::string> board, schematic, project, rules;
    std::map<std::size_t, std::string> object_keys;
    static Project capture(const GuiSnapshot&, std::optional<std::string> schematic);
    bool operator==(const Project&) const = default;
};

struct Attribution {
    Actor actor = Actor::Human;
    std::string author, turn;
    std::uint64_t elapsed_ms = 0;
    std::size_t edits = 1;
    std::optional<Point> cursor;
};

struct Object {
    Domain domain;
    // record is the structural comparison key. Project owns the source bytes.
    std::string kind, name, net, record;
    std::map<std::string, std::string> pad_nets;
    // SVG circular arc parameters for a three-point centerline.
    double arc_radius = 0;
    bool large_arc = false, sweep = false;
    std::optional<Point> anchor;
    std::optional<Box> bounds;
    std::vector<Point> path;
    std::int64_t width_nm = 0;
    bool part() const;
};

struct Revision {
    Project bytes;
    std::map<std::string, Object> objects;
    std::size_t copper_layers = 0;
    explicit Revision(Project);
};
using Snapshot = std::shared_ptr<const Revision>;

struct Overlay {
    Change change;
    Domain domain;
    std::string key, color;
    std::optional<Point> from, to;
    std::optional<Box> before, after;
    // Union used for matching the same region even on a pane missing the object.
    std::optional<Box> bounds;
};

struct Diff {
    std::vector<Overlay> overlays;
    std::set<Domain> domains;
    std::string summary, cursor_label;
    std::optional<Point> cursor;
    std::optional<Box> zoom_to_change(std::int64_t padding_nm, Domain = Domain::All) const;
};
Diff compare(const Revision&, const Revision&, const Attribution& = {}, Domain = Domain::All,
             bool include_setup = false);

struct Version {
    Snapshot snapshot;
    Attribution by;
    Event event = Event::Edit;
    std::string commit; // full object ID for Git entries
};

struct LocalGit {
    std::filesystem::path repository;
    // Local AI authors or "Actor: LocalAI" trailers identify assisted work.
    // Optional trailers: Turn, Edits, Elapsed-ms.
    // Repository-relative basename without extension (may include directories).
    std::string stem;
    Version read(const std::string& ref) const;
    std::vector<Version> first_parent(const std::string& ref = "HEAD", std::size_t limit = 100) const;
};

struct Filter {
    Domain domain = Domain::All;
    Actor actor = Actor::Everyone;
    bool include_undo_redo = true;
};
struct Card {
    Attribution by;
    std::vector<std::size_t> dots; // expand to inspect individual steps
    std::string summary;
};

// A read-only index can also show edits from independent editor stacks.
class Timeline {
public:
    const Version& version(std::size_t dot) const { return log_.at(dot); }
    std::vector<std::size_t> versions(Filter = {}) const;
    std::vector<Card> timeline(Filter = {}) const;
    std::size_t head() const { return log_.size() - 1; }
    void scrub(std::size_t dot);
    void back_to_now() { selected_.reset(); }
    bool earlier_version() const { return selected_.has_value(); }
    const Version& view() const { return version(selected_.value_or(head())); }
    Diff changes(Domain = Domain::All) const;
    std::size_t selected() const { return selected_.value_or(head()); }
    Diff step(std::size_t, Domain = Domain::All) const;

protected:
    explicit Timeline(std::vector<Version> entries);
    std::vector<Version> log_;
    std::optional<std::size_t> selected_;
};

// The document thread owns the controller. Workers can retain immutable Snapshots.
// Scrubbing never sends a command to the live document. On an accepted Restore,
// Undo or Redo, publish view().snapshot as one project replacement.
class TimeMachine : public Timeline {
public:
    // Oldest first. Supply a Git prefix followed by local events, or a
    // single live Edit. Only the local events participate in Undo and Redo.
    TimeMachine(inspect::ProjectLock&, std::vector<Version>);
    std::size_t undo_depth() const { return undo_.size(); }
    inspect::Decision checkpoint(Project, Attribution = {});
    inspect::Decision restore();
    inspect::Decision undo();
    inspect::Decision redo();

private:
    inspect::ProjectLock& lock_;
    std::vector<Snapshot> undo_, redo_;
    inspect::Decision apply(Event, inspect::Action, Version);
};

struct Comment {
    std::string key, text;
};
class Review {
public:
    Review(Version before, Version after, Domain);
    const std::array<Version, 2> panes;
    const Domain domain;
    const Diff diff;
    std::array<std::size_t, 2> part_counts() const;
    // One shared camera in pane-local coordinates for either input surface.
    inspect::Viewport camera;
    std::vector<Comment> comments;
    std::string html() const;
};

} // namespace kr::history
