// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::ai_memory {

// Use the canonical project directory and the host's stable, nonempty ID.
// No identifier is interpreted as a path. The same ID in a copied project
// deliberately resolves to a different file and binding.
struct WorkspaceProfile {
    std::filesystem::path file;
    std::string binding;
};
WorkspaceProfile workspace_profile(const std::filesystem::path& project_root,
                                   const std::string& workspace_id);

struct Part {
    std::string mpn, manufacturer, package;
    // Include connectivity and any other revision-sensitive properties.
    std::string fingerprint;
    bool fitted = true, ic = true, verified = true;
};

struct BoardSnapshot {
    std::string board_sha256;
    std::map<std::string, Part> parts;       // RefDes -> fitted or DNP part
    std::map<std::string, std::string> nets; // name -> connectivity fingerprint
};

// Keep the extractor's exact value, units and qualifiers together.
struct Fact {
    std::string text;
    int page = 0;
    std::string section;
};

struct DatasheetSpec {
    std::string filename, pdf_sha256; // UTF-8 path relative to the project root
    int page_count = 0;
    std::string mpn, manufacturer, package;
    std::vector<Fact> pin_table, abs_max_ratings, recommended_operating;
    std::optional<Fact> thermal_theta_ja;
    std::vector<Fact> notes;
};

enum class Category { DatasheetSpec, DesignDecision, EcoHistory, ConstraintNote };

struct Note {
    std::string id;
    Category category = Category::ConstraintNote;
    std::string text;
    std::set<std::string> refs, nets;
    bool approved = false;
    std::string before, after, verification; // required for EcoHistory
};

struct Query {
    std::set<std::string> refs, nets, mpns;
    std::string keywords;
    std::size_t max_tokens = 2048;
};

struct Citation {
    std::string source_sha256;
    int page;
    std::string section;
    bool operator==(const Citation&) const = default;
};

struct Hit {
    std::string id, snippet;
    Category category;
    bool stale;
    std::string recorded_sha256, active_sha256;
    std::optional<Citation> citation;
    std::string fact_text = {}; // exact, unformatted source row for the viewer
    bool operator==(const Hit&) const = default;
};

struct Result {
    std::vector<Hit> hits;
    // One byte per token is a conservative bound for byte-based tokenizers.
    // Includes a newline after each snippet. Never truncate a citation.
    std::size_t tokens = 0;
    std::vector<std::string> missing_datasheets, ambiguous_refs, unverified_refs;
    // Neither unbound nor quarantined sheets supply citations.
    std::vector<std::string> unbound_datasheets, quarantined_ids;
    std::map<std::string, std::vector<std::string>> bindings; // entry ID -> refs
    std::size_t active_ics = 0, bound_ics = 0, stale_entries = 0, quarantined_entries = 0;
    bool operator==(const Result&) const = default;
};

class ProjectMemoryStore {
public:
    explicit ProjectMemoryStore(const std::filesystem::path& project_root);

    // Insert or edit by stable ID. Unsafe facts are omitted and their field
    // names returned. Invalid identity, source or citation throws before edit.
    // Accept a lowercase SHA-256 with or without the extractor's sha256: prefix.
    std::vector<std::string> ingest(std::string id, DatasheetSpec sheet);
    // Return a copy so that a reviewed region can extend a sheet in one transaction.
    std::optional<DatasheetSpec> datasheet(const std::string& id) const {
        const auto it = entries_.find(id);
        if (it == entries_.end() || it->second.note.category != Category::DatasheetSpec) return {};
        return it->second.sheet;
    }
    void put(Note note, const BoardSnapshot& board);
    bool erase(const std::string& id);
    void supersede(const std::string& id, const std::string& replacement);

    Result query(const BoardSnapshot& board, const Query& request) const;
    std::string coverage_json(const BoardSnapshot& board) const;
    std::string json() const;
    void save() const;
    void reload(); // transactional, throws on invalid schema or corrupt data

private:
    struct Entry {
        Note note;
        std::string board_sha256, superseded_by;
        std::map<std::string, std::string> ref_hashes, net_hashes;
        DatasheetSpec sheet;
        std::vector<std::string> sanitized_fields;
    };
    void upsert(Entry entry);
    std::filesystem::path root_;
    std::map<std::string, Entry> entries_;
};

} // namespace kr::ai_memory
