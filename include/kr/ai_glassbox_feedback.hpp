// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace kr::ai_glassbox {

enum class Check { Netlist, KiCadDrc, Ngspice, DatasheetPage, ZeroNetwork, Sandbox, ConstraintCheck };
enum class Status { Unrun, Passed, Failed };
enum class Badge { Amber, Red, Green };
struct Json {
    bool operator==(const Json&) const = default;
    std::string pointer;
};
struct Waveform {
    bool operator==(const Waveform&) const = default;
    std::string node;
};
struct Location {
    bool operator==(const Location&) const = default;
    std::string uuid;
    exact::Point nm;
};
struct Crop {
    bool operator==(const Crop&) const = default;
    int page, left, top, right, bottom;
}; // one-based page, PDF points
using Target = std::variant<Json, Waveform, Location, Crop>;
struct Jump {
    std::string artifact; // relative key in the host's local, read-only inventory
    Target target;
};
struct ToolEvidenceRef {
    std::string tool, output_sha256, board_sha256;
    Jump jump;
    Status status = Status::Unrun;
};
// Populated only by the local tool runner. A model cannot supply the witness.
// The inventory and its borrowed bytes need only live for a render or click.
struct Witness {
    Check check;
    std::string tool, board_sha256;
    std::string_view bytes;
    Status status = Status::Unrun;
    Target target; // independently resolved by the reader of the local artifact
};
using Inventory = std::map<std::string, Witness>;
struct Pill {
    Check check;
    Badge badge = Badge::Amber;
    bool stale = false;
    std::optional<Jump> jump{};
};
class ProofStrip {
public:
    std::string answer;
    std::map<Check, ToolEvidenceRef> evidence;
    bool expanded = false;
    Pill resolve(Check, std::string_view live_sha256, const Inventory&) const;
    std::array<Pill, 7> pills(std::string_view live_sha256, const Inventory&) const;
    std::string one_line(std::string_view live_sha256, const Inventory&) const;
    std::vector<Pill> details(std::string_view live_sha256, const Inventory&) const;
};

struct Scope {
    std::string project, board_sha256;
    std::int64_t revision;
};
struct Correction {
    Scope scope;
    std::string subject, payload, rationale;
    std::int64_t timestamp;
};
struct Advice {
    std::string subject, payload;
    std::optional<Correction> pin{};
    std::string integrity_sha256{};
};

// One host owns this private local file. Calls are serialized. Invalid input,
// unavailable storage, failed compaction and integrity failures throw.
// Deletions commit before VACUUM. Retrying a purge always compacts again.
class Vault {
public:
    explicit Vault(const std::filesystem::path& path);
    ~Vault();
    Vault(const Vault&) = delete;
    Vault& operator=(const Vault&) = delete;
    std::string pin_verified(const Correction&);
    std::vector<Advice>
    retrieve_pinned_for_prompt(const Scope&,
                               const std::vector<std::pair<std::string, std::string>>& generic = {}) const;
    std::size_t erase(std::string_view integrity_sha256);
    // SQLite GLOB over subject, payload and rationale in this project.
    std::size_t purge_excluded(std::string_view project, std::string_view pattern);
    std::size_t wipe();

private:
    struct Impl;
    std::unique_ptr<Impl> db_;
};

// Scan the logical file after closing writers. Fail closed on I/O errors or
// sidecars. This cannot inspect filesystem snapshots, backups or flash blocks.
bool verify_zero_residual_markers(const std::filesystem::path& db_path,
                                  const std::vector<std::string>& forbidden_markers);

} // namespace kr::ai_glassbox
