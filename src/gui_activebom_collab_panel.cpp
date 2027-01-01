// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_activebom_collab.hpp"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>

namespace kr::workbench {
namespace {
using std::string;
using std::to_string;

void text(const string& value) { ImGui::TextUnformatted(value.c_str()); }
void number(const char* label, std::int64_t& value) { ImGui::InputScalar(label, ImGuiDataType_S64, &value); }

void parts(ActiveBomPanel& p) {
    ImGui::InputText("Local CSV, SQLite or .git", &p.source);
    ImGui::InputText("Parts commit (blank for latest)", &p.part_commit);
    if (ImGui::Button("Refresh local snapshot")) p.read_snapshot();
    ImGui::SameLine();
    if (ImGui::Button("Commit parts to local Git")) p.part_commit = p.bom.database().save_git(p.repository);
    ImGui::SeparatorText("Bind a design instance");
    ImGui::InputText("Local .kicad_sch for split view", &p.schematic);
    ImGui::InputText("Reference", &p.link.refdes);
    ImGui::InputText("Schematic ID", &p.link.schematic_id);
    ImGui::InputText("PCB ID", &p.link.pcb_id);
    ImGui::InputText("Part key", &p.link.key);
    ImGui::InputText("Design pinout SHA-256", &p.link.pinout_sha256);
    if (ImGui::Button("Bind")) p.bom.bind(p.link);

    ImGui::SeparatorText("Compliance evidence");
    ImGui::BeginDisabled(p.auditor.has_value());
    ImGui::InputText("Jurisdiction", &p.jurisdiction);
    ImGui::InputText("Audit date (YYYY-MM-DD)", &p.as_of);
    ImGui::EndDisabled();
    ImGui::InputTextMultiline("XML or JSON", &p.declaration);
    if (ImGui::Button("Add declaration")) {
        if (p.auditor) p.auditor->ingest(p.declaration);
        else {
            ComplianceAuditor auditor(p.as_of, p.jurisdiction);
            auditor.ingest(p.declaration);
            p.auditor = std::move(auditor);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear evidence")) p.auditor.reset();

    ImGui::SeparatorText("Order");
    number("Boards", p.boards);
    ImGui::InputText("Distributor", &p.channel);
    ImGui::InputText("Currency", &p.currency);
    const auto date = p.bom.date();
    const auto view = p.bom.view({p.boards, p.channel, p.currency, date, date},
                                 p.auditor ? &*p.auditor : nullptr);
    if (view.cost.total_micros) text("Total in millionths of " + p.currency + "  " + to_string(*view.cost.total_micros));
    else text(view.cost.refusal);
    for (const auto& row : view.rows) {
        const auto& c = row.part;
        ImGui::Separator();
        const auto color = row.light == Light::Red ? ImVec4{1, .35f, .3f, 1}
                         : row.light == Light::Amber ? ImVec4{1, .74f, .2f, 1}
                                                    : ImVec4{.3f, .9f, .5f, 1};
        ImGui::TextColored(color, "%s", row.light == Light::Red ? "Red" : row.light == Light::Amber ? "Amber" : "Green");
        ImGui::SameLine();
        text(row.probe.refdes + "    " + c.manufacturer + " " + c.mpn + "    " + c.lifecycle);
        text("Stock " + to_string(c.stock) + "    Unit " + to_string(row.unit_micros) +
             "    RoHS " + (c.rohs ? "Yes" : "No") + "    REACH " + (c.reach ? "Yes" : "No"));
        text("1+ " + to_string(c.prices[0]) + "    10+ " + to_string(c.prices[1]) +
             "    100+ " + to_string(c.prices[2]) + "    1000+ " + to_string(c.prices[3]));
        for (const auto& alert : row.alerts) text(alert);
        ImGui::PushID(row.probe.refdes.c_str());
        const bool probe = ImGui::Button("Cross-probe");
        ImGui::SameLine();
        text(row.probe.schematic_id + "  /  " + row.probe.pcb_id);
        for (const auto& key : row.alternates) {
            ImGui::PushID(key.c_str());
            const bool use = ImGui::SmallButton("Use alternate");
            ImGui::PopID();
            ImGui::SameLine();
            text(key);
            if (use) {
                ImGui::PopID();
                p.bom.substitute(row.probe.refdes, key, p.boards);
                p.selected = p.bom.probe(row.probe.refdes);
                return;
            }
        }
        ImGui::PopID();
        if (probe) p.cross_probe(row.probe);
    }
    for (const auto& item : view.audit.fitted)
        text(item.reference + "  RoHS " + item.assessment.rohs.reason + "  REACH " + item.assessment.reach.reason);
    if (p.selected) text("Selected  " + p.selected->schematic_id + "  /  " + p.selected->pcb_id);
}

void author(ActiveBomPanel& p) {
    for (const auto& [name, pattern] : p.bom.database().templates()) {
        ImGui::PushID(name.c_str());
        if (ImGui::SmallButton("Use template")) p.pattern = pattern;
        ImGui::PopID();
        ImGui::SameLine();
        text(name + "  revision " + to_string(pattern.version));
    }
    ImGui::InputText("Template", &p.pattern.name);
    number("Template version", p.pattern.version);
    ImGui::InputText("Symbol SHA-256", &p.pattern.symbol_sha256);
    ImGui::InputText("Footprint SHA-256", &p.pattern.footprint_sha256);
    auto& c = p.draft;
    ImGui::InputText("Part key", &c.key);
    number("Part revision", c.revision);
    ImGui::InputText("Manufacturer", &c.manufacturer);
    ImGui::InputText("MPN", &c.mpn);
    ImGui::InputText("Package", &c.package);
    ImGui::InputText("Voltage", &c.voltage);
    ImGui::InputText("Power", &c.power);
    ImGui::InputText("Temperature", &c.temperature);
    ImGui::InputText("Lifecycle (Active or Approved)", &c.lifecycle);
    ImGui::Checkbox("RoHS", &c.rohs);
    ImGui::SameLine();
    ImGui::Checkbox("REACH", &c.reach);
    number("Stock", c.stock);
    number("Unit price at 1", c.prices[0]);
    number("Unit price at 10", c.prices[1]);
    number("Unit price at 100", c.prices[2]);
    number("Unit price at 1000", c.prices[3]);
    ImGui::InputTextMultiline("Symbol bytes", &p.approval.symbol_bytes);
    ImGui::InputTextMultiline("Footprint bytes", &p.approval.footprint_bytes);
    ImGui::InputTextMultiline("Pin,signal CSV", &p.pin_table);
    number("Approved revision", p.approval.revision);
    ImGui::InputText("Reviewer", &p.approval.reviewer);
    ImGui::Checkbox("Lifecycle approved", &p.approval.lifecycle_approved);
    if (ImGui::Button("Validate and add part")) p.save_part();
}

void review(ActiveBomPanel& p) {
    auto& session = p.review;
    ImGui::InputText("Review commit (blank for latest)", &p.commit);
    if (ImGui::Button("Replay local Git")) {
        session.load_git(p.repository, p.commit);
        p.now = session.now();
    }
    ImGui::SameLine();
    if (ImGui::Button("Commit review")) p.commit = session.save_git(p.repository);
    text("Layout SHA-256  " + session.board().sha256);
    if (ImGui::CollapsingHeader("Causal history")) {
        auto ops = session.log().operations();
        std::sort(ops.begin(), ops.end(), [](const auto& a, const auto& b) { return a.op_id < b.op_id; });
        for (const auto& op : ops) {
            text(to_string(op.op_id.lamport_tick) + "  " + op.op_id.peer_id + "  " + op.edit.entity + "  " + op.hash);
            for (const auto& parent : op.parent_op_hashes) text("Parent  " + parent);
        }
    }
    ImGui::InputText("Entity", &p.entity);
    number("X (nm)", p.x);
    number("Y (nm)", p.y);
    const collab::Edit move{p.entity, collab::MoveComponent{{p.x, p.y}}};
    if (ImGui::Button("Record move")) session.edit(move);
    ImGui::SeparatorText("Region leases");
    ImGui::InputText("Group", &p.group);
    ImGui::InputText("Layer", &p.layer);
    ImGui::InputScalarN("Bounds (mm)", ImGuiDataType_Double, p.region.data(), 4);
    ImGui::InputScalar("Duration", ImGuiDataType_U64, &p.duration);
    const auto [l, t, r, b] = p.region;
    if (ImGui::Button("Acquire")) {
        const auto grant = session.acquire({session.peer(), collab::BBoxMm{l,t,r,b}, p.group, p.layer, p.duration});
        for (const auto& peer : grant.overlapping_peers) text("Lease overlap with " + peer);
    }
    ImGui::InputScalar("Logical tick", ImGuiDataType_U64, &p.now);
    if (ImGui::Button("Advance")) session.advance(p.now);
    for (const auto& [id, lease] : session.leases()) {
        const auto& req = lease.request;
        text(req.peer_id + "  " + req.layer + "  " + req.group + "  expires " + to_string(lease.expires));
        if (const auto& box = req.region_bbox_mm)
            ImGui::Text("%.3f, %.3f to %.3f, %.3f mm", box->left, box->top, box->right, box->bottom);
        if (req.peer_id == session.peer() && ImGui::SmallButton(("Release##" + to_string(id)).c_str())) {
            session.release(session.peer(), id);
            break;
        }
    }
    ImGui::SeparatorText("Conflict history");
    text("Keep both saves both proposals. The layout keeps the legal replay result.");
    for (const auto& [key, entry] : session.reviews()) {
        const auto& a = entry.conflict.winner;
        const auto& other = entry.conflict.displaced;
        text(entry.conflict.code);
        for (const auto* op : {&a, &other}) {
            text(op->op_id.peer_id + "  " + op->edit.entity + "  " + op->hash);
            if (const auto* m = std::get_if<collab::MoveComponent>(&op->edit.change))
                text("Move to " + to_string(m->position.x) + ", " + to_string(m->position.y) + " nm");
        }
        constexpr const char* labels[] = {"Accept local", "Accept remote", "Merge move", "Open", "Keep both", "Reject both"};
        if (entry.decision != Decision::Defer) {
            text(entry.reviewer + "  " + labels[static_cast<int>(entry.decision)]);
            continue;
        }
        ImGui::PushID(key.first.c_str());
        ImGui::PushID(key.second.c_str());
        auto choice = Decision::Defer;
        for (const auto d : {Decision::AcceptLocal, Decision::AcceptPeer, Decision::Merge,
                             Decision::KeepBoth, Decision::Reject}) {
            if (d != Decision::AcceptLocal) ImGui::SameLine();
            if (ImGui::Button(labels[static_cast<int>(d)])) choice = d;
        }
        ImGui::PopID();
        ImGui::PopID();
        if (choice != Decision::Defer) {
            session.resolve(entry.conflict, choice, move);
            return;
        }
    }
}
} // namespace

void ActiveBomPanel::draw() {
    text("Offline    " + review.peer());
    ImGui::InputText("Local Git repository", &repository);
    ImGui::InputText("Published UTC (YYYY-MM-DDThh:mm:ssZ)", &published);
    if (ImGui::Button("ActiveBOM")) page = Page::Parts;
    ImGui::SameLine();
    if (ImGui::Button("Managed templates")) page = Page::Templates;
    ImGui::SameLine();
    if (ImGui::Button("Collaborative review")) page = Page::Review;
    if (!message.empty()) {
        text(message);
        if (ImGui::SmallButton("Dismiss")) message.clear();
    }
    try {
        if (page == Page::Parts) parts(*this);
        if (page == Page::Templates) author(*this);
        if (page == Page::Review) workbench::review(*this);
    } catch (const std::exception& error) {
        message = error.what();
    }
}

void ActiveBomWindow::draw() {
    if (ImGui::IsKeyPressed(ImGuiKey_F8, false)) open = !open;
    if (!open) return;
    ImGui::SetNextWindowSize({820, 640}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("ActiveBOM and collaborative review", &open)) {
        if (panel) panel->draw();
        else {
            ImGui::InputText("Peer ID", &peer);
            ImGui::InputText("Base board ID", &genesis);
            if (!peer.empty() && peer.size() <= 1024 && !genesis.empty() && ImGui::Button("Start offline session"))
                panel.emplace(peer, genesis);
        }
    }
    ImGui::End();
}

} // namespace kr::workbench
