// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace kr {

enum class ResourceKind {
    board, sheet, settings, rules, symbol_table, footprint_table, symbol, footprint,
    model, worksheet, font, simulation, embedded, output
};

struct ResourceSource {
    std::string file;    // Relative to the project directory.
    std::string member;  // Empty for a file. Otherwise the embedded name in this file.
    std::string object = {};  // Set for a payload stored inside a symbol or footprint.
    auto operator<=>(const ResourceSource&) const = default;
};

struct ResourceUse {
    std::string owner;  // Document and object ID, or the selected output name.
    ResourceKind kind;
    std::string reference;  // As written by the owner.
    auto operator<=>(const ResourceUse&) const = default;
};

struct ProjectResourceRequest {
    std::string board;
    std::string root_sheet;  // Empty selects the sheet with the board's base name.
    // List each input of a selected output. Paths start at the project directory.
    // For an embedded input, use the owning document as the output's owner.
    std::vector<ResourceUse> outputs;
    // Map (document, font face) to an owner-relative file or embedded reference.
    std::map<std::pair<std::string, std::string>, std::string> fonts;
    // Give permission for these exact bytes only. Include embedded assets separately.
    std::map<ResourceSource, std::string> redistribution;
};

enum class ResourceStatus { verified, missing, external, unresolved, changed, limit };

struct ProjectResource {
    ResourceSource source;
    std::string sha256;
    bool may_redistribute = false;
    ResourceStatus status = ResourceStatus::verified;
    bool operator==(const ProjectResource&) const = default;
};

struct ProjectResourceAudit {
    std::map<ResourceUse, ProjectResource> resources;
    bool complete() const;
    bool may_redistribute() const;
    bool operator==(const ProjectResourceAudit&) const = default;
};

// Supply a trusted local directory. Neither check writes files or reads global settings.
ProjectResourceAudit audit_project_resources(const std::filesystem::path& root,
                                             const ProjectResourceRequest& request);
ProjectResourceAudit verify_project_transfer(const std::filesystem::path& copy,
                                             const ProjectResourceRequest& request,
                                             const ProjectResourceAudit& expected);

// Create a new directory under a trusted local parent. Refuse incomplete or unapproved
// projects before writing. Check may_redistribute() for success. I/O errors throw.
ProjectResourceAudit transfer_project_resources(const std::filesystem::path& root,
                                               const std::filesystem::path& copy,
                                               const ProjectResourceRequest& request);

}  // namespace kr
