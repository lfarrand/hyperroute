// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_activebom_dblib_collab.hpp"

namespace kr::workbench {

// The template revision is independent of the part revision.
struct ManagedTemplate {
    std::string name;
    std::int64_t version = 1;
    std::string symbol_sha256, footprint_sha256;
    void validate(const Component&, const TemplateApproval&) const;
};

struct BomView {
    std::vector<BomRow> rows;
    VariantCostReport cost;
    ComplianceReport audit;
};

class ActiveBomWorkbench {
public:
    // The caller supplies the publication time. No timer reads the source.
    void refresh(DbLib incoming, const std::string& utc);
    void bind(Probe);
    void author(const ManagedTemplate&, Component, const TemplateApproval&, const std::string& utc);
    void substitute(const std::string& id, const std::string& key, std::int64_t boards);
    BomView view(const VariantCostRequest&, const ComplianceAuditor* evidence = nullptr) const;
    std::chrono::year_month_day date() const;
    const auto& database() const { return db_; }
    const auto& holds() const { return holds_; }
    const auto& probe(const std::string& id) const { return bom_.probe(id); }

private:
    DbLib db_;
    ActiveBom bom_{std::vector<Probe>{}};
    std::map<std::string, ManagedTemplate> templates_;
    std::string published_;
    std::set<std::string> holds_;
};

// One panel per open design. The host can use the selected IDs in either editor.
struct ActiveBomPanel {
    ActiveBomWorkbench bom;
    ReviewSession review;
    std::optional<Probe> selected;
    enum class Page { Parts, Templates, Review };
    Page page = Page::Parts;
    std::string source, published, repository, commit, part_commit, message;
    std::string declaration, jurisdiction = "EU", as_of;
    std::optional<ComplianceAuditor> auditor;
    std::int64_t boards = 1;
    std::string channel = "Local", currency = "USD";
    Probe link;
    ManagedTemplate pattern;
    Component draft{};
    TemplateApproval approval{};
    std::string pin_table;
    std::string entity, group, layer;
    std::int64_t x = 0, y = 0;
    collab::Tick now = 0, duration = 1;
    std::array<double, 4> region{};

    ActiveBomPanel(std::string peer, std::string genesis);
    void read_snapshot();
    void save_part();
    void draw();
};
struct ActiveBomWindow {
    bool open = false;
    std::string peer, genesis;
    std::optional<ActiveBomPanel> panel;
    void draw();
};
} // namespace kr::workbench
