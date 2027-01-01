// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::hazard {

enum class Domain { DRC, LiveDFx, IPC4761, DFSC, Electrical, Clearance3D, SI, PI, EMC, Insulation, DFM, DFA, DFT };
enum class Severity { Info, Warning, Error, Critical };
enum class Status { Open, Waived, Invalidated };
enum class Change { New, Fixed, Persisting, WaiverInvalidated };
enum class Dimension { Domain, Severity, Net, Component, Layer, Status };

// IDs must be stable across revisions and unique across checker domains.
// The footprint is the entire sensitivity area, including required clearance.
struct Finding {
    std::string id;
    Domain domain;
    Severity severity;
    std::string net, component, layer, rule;
    Box footprint;
    Vec2 from, to;
    double measured = 0, required = 0;
    std::string unit;
    std::string detail{};
    bool located = true, has_measurement = true, has_limit = true;
};
struct Diagram {
    Box zoom;
    Vec2 from, to;
    std::string label;
};

// Supply the complete board snapshot in um. Include the actual copper and
// placed envelopes, and canonical rule contents, even for unchanged findings.
// A rule without a region applies to findings naming that rule everywhere.
struct Copper {
    std::string net, layer;
    Shape shape;
};
struct Placement {
    std::string ref, footprint, side;
    Box bounds;
    double angle_deg = 0, height_um = 0;
};
struct Rule {
    std::string definition;
    std::optional<Box> region;
};
struct Revision {
    std::string name;
    std::vector<Finding> findings;
    std::map<std::string, Copper> copper;
    std::map<std::string, Placement> placements;
    std::map<std::string, Rule> rules;
    // Global constraints and board records with no reliable local bounds.
    std::string common_evidence{};
    bool continuity_lost = false;  // A skipped revision could hide a change followed by a revert.
};
struct Comment {
    std::string id, parent, reviewer, text;
    std::string timestamp{}, revision{};
};
struct Waiver {
    std::string reviewer, reason, fingerprint, revision;
    std::string timestamp{};
};
struct Review {
    std::vector<Comment> comments;
    std::optional<Waiver> waiver;
    Status status = Status::Open;
    bool flagged = false;
};
struct Row {
    Finding finding;
    std::string fingerprint;
    Review review;
    Diagram diagram(double margin_um = 100) const;
};

struct Filter {
    std::set<Domain> domains;
    std::set<Severity> severities;
    std::set<std::string> nets, components, layers;
    std::set<Status> statuses;
};
using Groups = std::map<std::vector<std::string>, std::vector<std::string>>;
using Diff = std::map<std::string, Change>;

std::string label(Domain domain);
std::string label(Severity severity);
std::string label(Status status);
std::string label(Change change);

class Explorer {
public:
    // A board refresh is a history boundary. Edits on the old board cannot
    // restore invalidated waivers. The audit log spans all revisions.
    Diff refresh(const Revision& revision);
    const Row& at(const std::string& id) const { return rows_.at(id); }
    Groups group(const std::vector<Dimension>& by, const Filter& filter = {}) const;
    void comment(const std::string& id, Comment entry);
    void waive(const std::set<std::string>& ids, std::string reviewer, std::string reason,
               std::string timestamp = {});
    void flag(const std::string& id, bool flagged);
    bool undo();
    bool redo();
    std::string audit_json() const;

private:
    struct Edit {
        std::map<std::string, Review> before, after;
        std::size_t event = 0;
    };
    void apply(Edit edit, std::string event);
    std::string revision_;
    std::map<std::string, Row> rows_;
    std::vector<Edit> history_;
    std::size_t cursor_ = 0;
    std::vector<std::string> events_;
};

} // namespace kr::hazard
