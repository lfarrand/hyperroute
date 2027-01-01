// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_activebom_collab.hpp"

#include "assembly_csv.hpp"

#include <fstream>
#include <stdexcept>
#include <utility>

namespace kr::workbench {
namespace {
using std::string;

void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

std::chrono::year_month_day publication_date(const string& utc) {
    // Snapshot already checked the UTC format and calendar date.
    return std::chrono::year(std::stoi(utc.substr(0, 4))) / std::stoi(utc.substr(5, 2)) /
           std::stoi(utc.substr(8, 2));
}
} // namespace

void ManagedTemplate::validate(const Component& part, const TemplateApproval& proof) const {
    require(name.find_first_not_of(" \t\r\n") != name.npos && version > 0, "Select a template revision");
    require(symbol_sha256 == part.symbol_sha256 && footprint_sha256 == part.footprint_sha256,
            "Part does not match the template");
    // Verify the library bytes, pin map, ratings and lifecycle before publication.
    DbLib{}.commit(part, proof);
}

void ActiveBomWorkbench::author(const ManagedTemplate& pattern, Component part,
                                const TemplateApproval& proof, const string& utc) {
    pattern.validate(part, proof);
    auto next = db_;
    next.add_template(pattern);
    next.commit(std::move(part), proof);
    refresh(std::move(next), utc);
}

void ActiveBomWorkbench::refresh(DbLib incoming, const string& utc) {
    // A parts-only refresh must retain the template revision gate.
    auto catalog = db_;
    for (const auto& [name, pattern] : incoming.templates()) catalog.add_template(pattern);
    for (const auto& [name, pattern] : catalog.templates()) incoming.add_template(pattern);
    auto target = incoming.snapshot(utc);
    if (!published_.empty()) {
        auto pinned = db_.snapshot(published_);
        if (target.db_version() == pinned.db_version()) {
            require(utc >= published_, "Old publication time");
            db_ = std::move(incoming);
            published_ = utc;
            holds_.clear();
            return;
        }
        parts_db::Design design;
        for (const auto& [ref, link] : bom_.links()) {
            const auto& fields = *pinned.find(link.key);
            parts_db::Binding binding{pinned.db_id(), link.key, pinned.db_version(), {}, pinned.snapshot_sha256()};
            for (const auto& [field, value] : fields)
                binding.mappings[field] = {parts_db::Policy::AUTO_SYNC_FROM_DB};
            design.emplace(ref, parts_db::Instance{fields, std::move(binding)});
        }
        const auto preview = PartsDbBindingEngine(std::move(target), {pinned}).preview(design);
        std::set<string> blocked;
        for (const auto& [ref, audit] : preview.audit()) {
            using Status = parts_db::Status;
            const auto& old = db_.parts().at(audit.part_key);
            const auto found = incoming.parts().find(audit.part_key);
            // These ratings have no separate columns in the binding engine.
            if (audit.status == Status::BREAKING_CHANGE_HOLD || found == incoming.parts().end() ||
                old.package != found->second.package || old.voltage != found->second.voltage ||
                old.power != found->second.power || old.temperature != found->second.temperature ||
                found->second.revision < old.revision)
                blocked.insert(ref);
        }
        holds_ = std::move(blocked);
        require(holds_.empty(), "Breaking change. Check the held references.");
    }
    published_ = utc;
    db_ = std::move(incoming);
}

void ActiveBomWorkbench::bind(Probe link) {
    require(db_.parts().at(link.key).pinout_sha256 == link.pinout_sha256, "Design pinout mismatch");
    std::vector<Probe> links;
    for (const auto& [ref, bound] : bom_.links()) links.push_back(bound);
    links.push_back(std::move(link));
    bom_ = ActiveBom(std::move(links));
}

void ActiveBomWorkbench::substitute(const string& id, const string& key, std::int64_t boards) {
    const auto& ref = bom_.probe(id).refdes;
    require(!holds_.contains(ref), "Resolve the database hold first");
    bom_.substitute(db_, ref, key, boards);
}

BomView ActiveBomWorkbench::view(const VariantCostRequest& request, const ComplianceAuditor* evidence) const {
    if (published_.empty()) return {};
    ComplianceReport report;
    if (evidence) {
        for (const auto& [ref, link] : bom_.links()) {
            const auto& c = db_.parts().at(link.key);
            report.fitted.push_back({ref, link.pcb_id, evidence->assess(
                {c.manufacturer, c.mpn, c.package}, std::to_string(c.revision))});
        }
    }
    BomView view{bom_.rows(db_, request.boards, evidence ? &report : nullptr),
                 bom_.cost(db_, request, date()), std::move(report)};
    for (auto& row : view.rows) {
        if (holds_.contains(row.probe.refdes)) {
            row.light = Light::Red;
            row.alerts.emplace_back("Database hold");
            row.alternates.clear();
        }
    }
    return view;
}

std::chrono::year_month_day ActiveBomWorkbench::date() const {
    return published_.empty() ? std::chrono::year_month_day{} : publication_date(published_);
}

ActiveBomPanel::ActiveBomPanel(string peer, string genesis) : review(std::move(peer), std::move(genesis)) {}

namespace {
void local_file(const string& source) {
    require(!source.empty() && !source.starts_with("//") && !source.starts_with(R"(\\)") &&
            source.find("://") == string::npos && !source.starts_with("file:") &&
            source.find('\0') == string::npos, "Select a local snapshot");
}
} // namespace

void ActiveBomPanel::cross_probe(const Probe& target) {
    split.reset();
    selected = target;
    if (schematic.empty()) return;
    local_file(schematic);
    GuiCrossProbe view;
    view.open(schematic);
    const auto& pcb = view.pcb();
    // A repeated sheet can have the same reference on two footprints.
    // Match both object IDs before the viewer highlights either object.
    for (auto id : pcb.draw_order()) {
        const auto& object = pcb.object(id);
        if (object.kind != GuiPcbKind::Part) continue;
        const auto& part = pcb.board().footprints.at(object.index);
        if (part.reference != target.refdes || part.uuid != target.pcb_id) continue;
        view.from_board(object);
        if (!view.focus()) break;
        const auto [sheet, pin] = view.focus()->pin;
        const auto& symbol = view.viewer().sheets().at(sheet).pins.at(pin);
        if (symbol.symbol_id != target.schematic_id) break;
        split = std::move(view);
        return;
    }
    throw std::invalid_argument("Check the symbol and footprint IDs in the local design.");
}

void ActiveBomPanel::read_snapshot() {
    local_file(source);
    const std::filesystem::path path(source);
    DbLib incoming;
    if (path.extension() == ".csv") {
        std::ifstream file(path, std::ios::binary);
        require(file.good(), "Cannot open the CSV file");
        incoming.refresh_csv(string(std::istreambuf_iterator<char>(file), {}));
    } else if (path.extension() == ".git") {
        incoming.refresh_git(path, part_commit);
    } else {
        incoming.refresh_sqlite(path);
    }
    bom.refresh(std::move(incoming), published);
}

void ActiveBomPanel::save_part() {
    auto proof = approval;
    proof.pins.clear();
    for (const auto& row : detail::read_csv(pin_table, "pin map"))
        require(row.size() == 2 && proof.pins.emplace(row[0], row[1]).second, "Invalid pin map");
    auto part = draft;
    part.pinout_sha256 = pinout_digest(proof.pins);
    part.symbol_sha256 = pattern.symbol_sha256;
    part.footprint_sha256 = pattern.footprint_sha256;
    bom.author(pattern, std::move(part), proof, published);
}

} // namespace kr::workbench
