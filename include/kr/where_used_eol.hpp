// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct AssemblyVariantReport;

struct PartIdentity {
    std::string manufacturer, mpn, revision;
    auto operator<=>(const PartIdentity&) const = default;
};

// Limits required by a fitted location, or guaranteed by a candidate.
// Higher MSL numbers and larger tolerance values are less capable.
struct PartEnvelope {
    std::string package, footprint, courtyard;
    std::map<std::string, std::string> pin_signals;
    int voltage_mv = 0, current_ma = 0, power_mw = 0;
    int minimum_c = 0, maximum_c = 0, tolerance_ppm = 0;
    int msl = 0, peak_reflow_c = 0;
    bool rohs = false, reach = false, aec_q = false;
};

struct WhereUsedLine {
    std::string variant, reference, ipn, build_date;
    bool populated = true;
    std::int64_t annual_units = 0, build_units = 0;  // Extended component counts.
    PartIdentity primary;
    std::vector<PartIdentity> approved_alternates;
    PartEnvelope requirements;
};

enum class ProjectStage { Released, InDevelopment };

struct ProjectSnapshot {
    std::string id, board, revision, owner;
    ProjectStage stage = ProjectStage::InDevelopment;
    std::set<std::string> certifications;
    std::vector<WhereUsedLine> lines;
    // Variant to digest of the underlying board, project and BOM digests.
    std::map<std::string, std::string> source_digests{};

    // Import one audited assembly. Add the local package, IPN, component
    // revisions, approved alternates and design requirements before indexing.
    void add_variant(const AssemblyVariantReport& assembly, std::string_view build_date,
                     std::int64_t annual_boards, std::int64_t build_boards);
};

using Portfolio = std::vector<ProjectSnapshot>;

struct ComponentUse {
    std::string project, board, revision, variant, reference, ipn, footprint, package;
    ProjectStage stage;
    PartIdentity part;
    bool populated, approved_alternate;
};

class WhereUsedIndex {
public:
    explicit WhereUsedIndex(const Portfolio& projects);
    static std::string digest(const ProjectSnapshot& project);
    // Reject any missing, added or changed project before a sweep or ECO.
    void require_current(const Portfolio& projects) const;
    const std::map<std::string, std::string>& baselines() const { return baselines_; }

    // Queries describe the frozen snapshot, including unfitted positions.
    std::vector<ComponentUse> by_part(const PartIdentity& part) const; // Empty revision selects all.
    std::vector<ComponentUse> by_ipn(std::string_view ipn) const;
    std::vector<ComponentUse> by_footprint(std::string_view footprint) const;
    std::vector<ComponentUse> by_package(std::string_view package) const;
    std::vector<ComponentUse> by_variant(std::string_view variant) const;

private:
    using Lookup = std::map<std::string, std::vector<std::size_t>>;
    std::vector<ComponentUse> lookup(const Lookup& table, const std::string& key) const;
    std::map<std::string, std::string> baselines_;
    std::vector<ComponentUse> uses_;
    Lookup parts_, ipns_, footprints_, packages_, variants_;
};

enum class ImpactSeverity { Critical, High, Unassessed, Mitigated };
enum class ReplacementFit { DropIn, FootprintRespin, SchematicRespin };

struct NoticeEvidence {
    PartIdentity part;
    bool approved_alternate = false;
    std::string notice, issued, evidence, status;
    int version = 0;
    std::optional<int> days_to_ltb;
    std::string urgency;
    std::string from, through, last_time_buy_date, reported_status, unresolved_reason;
};

struct LineImpact {
    std::string project, board, revision, owner, variant, reference, build_date, baseline_sha256;
    ProjectStage stage;
    std::set<std::string> certifications;
    ImpactSeverity severity;
    std::int64_t annual_units = 0, build_units = 0;
    bool sole_source = false, all_alternates_at_risk = false;
    std::vector<PartIdentity> active_sources;
    std::vector<NoticeEvidence> findings;
};

struct PortfolioImpact {
    std::string as_of;
    std::set<std::string> affected_projects;
    std::int64_t annual_units = 0, build_units = 0;
    std::vector<LineImpact> lines; // Includes unresolved reviews, excluded from totals.
    std::string json() const;
    std::string markdown() const;
    std::string html() const;
};

class ObsolescenceImpactAnalyzer {
public:
    // ISO calendar dates. A higher issued version of the same ID replaces
    // the entire earlier scope. Conflicting copies of one version are invalid.
    static PortfolioImpact analyze(const WhereUsedIndex& index, const Portfolio& current,
                                   std::string_view notices_csv, std::string_view as_of);
};

struct ReplacementCandidate {
    PartIdentity part;
    PartEnvelope ratings;
};

struct ReplacementEdit {
    std::string variant, reference;
    bool approved_alternate;
    PartIdentity before, after;
    ReplacementFit fit;
    std::vector<std::string> blockers;
    // Promotion removes this exact approval. Undo restores it.
    std::optional<PartIdentity> promoted_alternate;
};

struct ProjectEco {
    std::string project, baseline_sha256, proposed_sha256; // Empty proposal means blocked.
    std::vector<ReplacementEdit> edits;
    // Return a review copy only. Verify both ends, including on rollback.
    ProjectSnapshot preview(const ProjectSnapshot& current, bool reverse = false) const;
    std::string json() const;
};

class ReplacementPropagationPlanner {
public:
    static std::vector<ProjectEco> stage(const WhereUsedIndex& index, const Portfolio& current,
                                         std::string_view notices_csv, std::string_view as_of,
                                         const PartIdentity& target, const ReplacementCandidate& candidate);
};

}  // namespace kr
