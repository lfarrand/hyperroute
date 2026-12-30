// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::ai_house_style {

// Empty identifiers and zero dimensions mean unspecified. Identifiers are
// bounded ASCII part/profile codes. Dimensions are integer micrometres.
struct Preferences {
    std::string fab_profile, layer_stack, passive_floor;
    std::string thermal_relief, regulator_family, mcu_family;
    int via_drill_um = 0, annular_ring_um = 0, refdes_height_um = 0, clearance_um = 0;
    bool operator==(const Preferences&) const = default;
};

// The host supplies authoritative project, fab and electrical values on
// every resolution. These constraints are never learned or imported.
struct ProjectRules {
    Preferences required;
};

struct Resolution {
    Preferences values;
    bool rule_override_blocked = false;
};

enum class FixStrategyKind { CleanReroute, FootprintMove, StitchingVia, ClearanceWaiver };
enum class Discipline { Routing, Placement, Fabrication, Electrical };
enum class Decision { Accepted, Rejected, Modified };
enum class Reason { None, Clearance, SignalIntegrity, Assembly, Readability };

struct Feedback {
    FixStrategyKind strategy;
    Discipline discipline;
    Decision decision;
    Reason reason = Reason::None;
};

struct Counts {
    int accepted = 0, rejected = 0, modified = 0;
    Reason last_reason = Reason::None;
    bool decayed = false;  // Counts represent integer weights after the first halving.
    int total() const { return accepted + rejected + modified; }
    bool operator==(const Counts&) const = default;
};

// Only the host's independent verifier can mark a particular fix Verified.
// A rejected or unchecked fix stays in input order at the end, without a score.
enum class Verification { Unverified, Rejected, Verified };

struct FixCandidate {
    FixStrategyKind strategy;
    Discipline discipline;
    Verification verification = Verification::Unverified;
};

struct RankedFix {
    std::size_t input_index;
    bool eligible;
    int score;
    std::string explanation;
    bool operator==(const RankedFix&) const = default;
};

// Stable inspector identity is (kind, key). Preference and Observed use
// Preferences field names and decimal micrometres. Feedback exposes legacy
// aggregates. AutoFix uses a stable pattern ID and accepted/tweaked/rejected.
// Part and Erratum hold local display text, never executable prompt context.
enum class EntryKind { Preference, Observed, Notes, Feedback, ApprovedPart, Erratum, AutoFix };

struct MemoryEntry {
    EntryKind kind;
    std::string key, value;
    Counts counts{};
    bool operator==(const MemoryEntry&) const = default;
};

struct AutoFixCandidate {
    FixCandidate fix;
    std::string pattern;
};

// One instance per workspace. The host controls consent independently of
// untrusted profile files. No automatic reads, writes or background tracking.
class Learner {
public:
    explicit Learner(const std::filesystem::path& workspace);
    // Inspector sessions use this overload. Opt in, then load before editing.
    // One writer per workspace. Mutations persist before returning success.
    Learner(const std::filesystem::path& workspace, const std::string& workspace_id);
    std::vector<MemoryEntry> list_entries() const;
    bool upsert_entry(const MemoryEntry& entry);
    bool delete_entry(EntryKind kind, std::string_view key);
    std::string export_json() const { return audit_json(); }
    bool reset_workspace() { return reset_all(); }
    std::vector<RankedFix> rerank_autofix_candidates(const std::vector<AutoFixCandidate>& candidates) const;

    void set_learning_opt_in(bool enabled) { learning_opt_in_ = enabled; }
    bool learning_opt_in() const { return learning_opt_in_; }

    // Free-form notes (up to 2048 UTF-8 bytes) stay in the local audit.
    bool set_preferences(const Preferences& preferences, std::string_view local_notes = {});
    // Remember only the last observed choice for each supplied field.
    bool observe_preferences(const Preferences& choices);
    bool record_feedback(Feedback event);
    Counts counts(FixStrategyKind strategy, Discipline discipline) const;

    // Invalid project values throw std::invalid_argument, never fall back to style.
    Resolution resolve(const ProjectRules& rules) const;
    std::string context_snippet(const ProjectRules& rules) const;
    std::vector<RankedFix> rank_fix_candidates(const std::vector<FixCandidate>& candidates) const;

    // Local audit includes observations and notes. Team exchange carries only
    // effective soft settings. Import replaces the explicit preferences.
    std::string audit_json() const;
    std::string export_profile() const;
    bool import_profile(std::string_view json);
    bool save() const;
    bool load();
    bool reset_all();  // Clear memory and remove the workspace file, retaining consent.

private:
    bool persist_edit(const MemoryEntry& entry, bool erase);
    bool edit(const MemoryEntry& entry, bool erase);
    std::filesystem::path file_;
    std::string binding_;
    std::map<std::pair<EntryKind, std::string>, std::string> records_;
    bool learning_opt_in_ = false;
    mutable bool profile_seen_ = false; // scoped writes replace only a profile we read or created
    Preferences explicit_, observed_;
    std::string notes_;
    std::map<std::pair<FixStrategyKind, Discipline>, Counts> feedback_;
};

}  // namespace kr::ai_house_style
