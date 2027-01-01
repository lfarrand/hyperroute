// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/eco_reqif_governance.hpp"
#include "kr/fab_padstack.hpp"
#include "kr/schematic_writer.hpp"

#include <chrono>
#include <filesystem>

namespace kr::mbe {
struct Revision {
    std::string board_sha256, variant_sha256;
    bool operator==(const Revision &) const = default;
};
struct Evidence {
    std::string requirement, requirement_sha256, variant, check;
    Revision revision;
    bool passed{};
    std::string report_bytes;
};
struct Suite {
    // ReqIF checks are DRC, DFM, SI, Thermal, Solver and SPICE. Empty variants means all.
    std::vector<ReqIfRequirement> requirements;
    std::map<std::string, Revision> builds;
    std::chrono::sys_seconds recorded_at;
};
// The checks and variant filters come from the linked ReqIF SPEC-OBJECTs.
Suite instantiate(const ReqIfTraceabilityEngine &, std::map<std::string, Revision>, std::chrono::sys_seconds);
enum class Missing { Reject, Unassessed };
struct Record {
    std::string requirement, requirement_sha256, variant, check;
    Revision revision;
    std::string status, report_sha256, previous_sha256, sha256;
    bool operator==(const Record &) const = default;
};
struct Records {
    std::string xml, head_sha256;
    bool passed{};
    std::vector<Record> rows{};
    bool operator==(const Records &) const = default;
};
// Only an absent report can give an unassessed result. Reject all stale reports.
// Persist the returned head separately. Verification replays canonical records.
Records populate(const Suite &, const std::vector<Evidence> &, Missing = Missing::Reject);
// Import the canonical exchange against the current suite and an independent head.
Records import_records(const Suite &, std::string_view xml, std::string_view trusted_head);
bool verify(const Suite &, const std::vector<Evidence> &, const Records &, std::string_view trusted_head);

enum class Standard { IEEE315, IEC60617 };
enum class Group { Power, Clock, BankA, BankB, Debug, Ground, Bank, Interface };
enum class Role { Input, Output, Bidirectional, Supply, PowerOutput, Passive, NoConnect };
struct Pin {
    std::string number, name;
    Group group;
    Role role;
    bool inverted{};
    std::string partition{}; // Required for a named bank or interface.
};
struct Contact {
    Pin pin;
    Vec2 connection;
    std::string mark;
};
struct Unit {
    Group group;
    Vec2 body_size;
    std::vector<Contact> contacts;
    std::string partition{};
};
std::vector<Unit> synthesize(std::vector<Pin>, Standard, unsigned pins_per_unit = 64);

// Each package pin must have exactly one declaration, including no-connect pins.
SchematicLibSymbol symbol(std::string lib_id, std::vector<Pin>, Standard, std::set<std::string> package_pins,
                          unsigned pins_per_unit = 64);

// Local registry entries are supplied by UUID, independent of path. Always
// hash the current bytes, including when a previous path is reused.
struct Asset {
    std::string uuid, content_sha256;
};
using Registry = std::map<std::string, std::filesystem::path>;
// When a registered path disappears, an optional library root permits a
// unique content match. A changed file at the original path always fails.
std::filesystem::path resolve(const Asset &, const Registry &, const std::filesystem::path &search_root = {});

// Micrometres. A 45 degree chamfer on all four corners on all copper layers.
FabPadstack chamfered(double width, double height, double chamfer, double drill, double plating, int layers);

enum class Kind { Symbol, Footprint, Padstack, Model };
struct Binding {
    Kind kind;
    std::filesystem::path relative;
    std::string sha256;
    std::string uuid{};                 // Only indexed models can move.
    std::set<std::string> superseded{}; // Digests of known older releases.
};
enum class Issue { Missing, Stale, Modified, Orphan, ModelMismatch, Ambiguous };
struct Drift {
    std::filesystem::path project;
    Binding expected;
    std::string actual_sha256; // Empty for absent files.
    Issue issue = Issue::Modified;
};
// Check only the supplied paths, including paths without a standard extension.
std::vector<Drift> audit(const std::vector<std::filesystem::path> &projects,
                         const std::vector<Binding> &released);

// Scan whole local libraries. Registry paths are relative to the release directory.
std::vector<Binding> baseline(const std::filesystem::path &, const Registry &models = {});
struct Audit {
    std::vector<Drift> findings;
    std::string json, html, text;
};
Audit scan(const std::vector<std::filesystem::path> &projects, const std::vector<Binding> &released);

} // namespace kr::mbe
