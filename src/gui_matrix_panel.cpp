// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_matrix_panel.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include <chrono>

namespace kr {
namespace {
std::string object_id(const GuiPcb &pcb, const GuiPcbObject &o) {
    const auto &b = pcb.board();
    const auto key = [](const auto &item) {
        return item.uuid.empty() ? "@" + std::to_string(item.byte_start) : item.uuid;
    };
    if (o.kind == GuiPcbKind::Edge) return {};
    if (o.kind == GuiPcbKind::Part) return key(b.footprints.at(o.index));
    if (o.kind == GuiPcbKind::Pad) return key(b.footprints.at(o.index).pads.at(o.pad));
    if (o.kind == GuiPcbKind::Via) return key(b.vias.at(o.index));
    if (o.kind == GuiPcbKind::Zone) return key(b.zones.at(o.index));
    if (o.kind == GuiPcbKind::Arc) return key(b.arcs.at(o.index));
    return key(b.segments.at(o.index));
}
std::string message(const MatrixDiagnostic &d) {
    return std::to_string(d.line) + ":" + std::to_string(d.column) + "  " + d.message + "  Expected " + d.expected;
}
} // namespace

bool GuiMatrixPanel::highlights(const GuiPcb &pcb, const GuiPcbObject &o) const {
    return open_ && result_.matches.ids.contains(object_id(pcb, o));
}
bool GuiMatrixPanel::highlights(const std::string &reference, const std::string &number) const {
    const auto &m = result_.matches;
    return open_ && (m.references.contains(reference) || m.pins.contains({reference, number}));
}
bool GuiMatrixPanel::violation(const GuiPcb &pcb, const GuiPcbObject &o) const {
    return result_.base && !result_.base->violations().empty() && result_.base->flagged(object_id(pcb, o));
}

void GuiMatrixPanel::refresh() {
    ++generation_;
    pending_ = true;
    result_.next.reset();
    result_.change = {};
    result_.matches = {};
    result_.error.clear();
    detail_.clear();
    selected_.clear();
}

void GuiMatrixPanel::open(MatrixView source) {
    open_ = focus_ = true;
    draft_.view = source;
    refresh();
}

void GuiMatrixPanel::sync(const GuiDocument &document) {
    const auto design = document.path().empty() ? nullptr : document.current_design();
    if (design == design_) return;
    design_ = design;
    draft_.data.clear();
    result_ = {};
    draft_.kind = Draft::None;
    refresh();
    std::erase_if(history_, [](const auto &entry) { return entry.first.expired(); });
    if (design_) {
        if (const auto it = history_.find(design_); it != history_.end()) result_.base = it->second;
    }
    pending_ = design_ && !result_.base && (open_ ||
        (design_->rules && design_->rules->find("\n# HyperRoute matrix ") != std::string::npos));
    if (!design_) open_ = false;
}

GuiMatrixPanel::Result GuiMatrixPanel::evaluate(Model base, const GuiSnapshot &snapshot, const Draft &draft) {
    Result r;
    try {
        r.base = base ? base : std::make_shared<GuiConstraintMatrix>(GuiConstraintMatrix::load(snapshot));
        const auto &m = *r.base;
        if (draft.kind == Draft::None) return r;
        if (draft.kind == Draft::Query) {
            r.matches = m.highlight(draft.rule.query);
            if (r.matches.error) {
                r.error = message(*r.matches.error);
                return r;
            }
            // Project net matches onto the corresponding symbol pins.
            for (const auto &[key, o] : m.objects())
                if (o.kind == "pad" && r.matches.nets.contains(o.net)) r.matches.pins.emplace(o.footprint, o.pad);
            r.change = m.preview_rule(draft.rule);
        } else if (draft.kind == Draft::Remove) {
            r.change = m.preview_rule({draft.rule.id, "", "", ""});
        } else if (draft.kind == Draft::Sets) {
            r.change = m.preview_sets(CSetDocument::from_json(draft.data));
        } else if (draft.kind == Draft::Reset) {
            r.change = m.reset_to_template(draft.target, draft.field);
        } else if (draft.kind == Draft::Paste) {
            r.change = m.paste(draft.data, draft.data.find('\t') == std::string::npos ? ',' : '\t', draft.layer);
        } else {
            r.change = m.preview({draft.edit});
        }
        if (!r.change.ok()) {
            r.error = message(*r.change.error);
            return r;
        }
        auto next = std::make_shared<GuiConstraintMatrix>(m);
        if (!next->commit(draft.view, r.change)) throw std::logic_error("Check the document revision.");
        r.deck = next->deck();
        r.next = std::move(next);
    } catch (const std::exception &e) {
        r.error = e.what();
    }
    return r;
}

void GuiMatrixPanel::grid() {
    const auto &m = *result_.base;
    const auto &engine = m.workbook().engine();
    if (ImGui::BeginCombo("Layer", draft_.layer.empty() ? "All copper" : draft_.layer.c_str())) {
        for (int i = -1; i < engine.num_layers(); ++i) {
            const std::string layer = i < 0 ? "" : engine.layer_name(i);
            if (ImGui::Selectable(i < 0 ? "All copper" : layer.c_str(), draft_.layer == layer)) {
                draft_.layer = layer;
                draft_.kind = Draft::None;
                refresh();
            }
        }
        ImGui::EndCombo();
    }
    const std::vector<std::string> names(m.classes().begin(), m.classes().end());
    const auto &cols = pairs_ ? names : m.columns();
    const float em = ImGui::GetFontSize();
    if (cols.size() >= 512) ImGui::TextWrapped("Use CSV for more than 511 classes.");
    else if (ImGui::BeginTable("##Matrix", static_cast<int>(cols.size() + 1),
                               ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                               ImGuiTableFlags_SizingFixedFit, {0, 10 * em})) {
        ImGui::TableSetupScrollFreeze(1, 1);
        ImGui::TableSetupColumn("Class");
        for (const auto &col : cols) ImGui::TableSetupColumn(col.c_str(), ImGuiTableColumnFlags_WidthFixed, 10 * em);
        ImGui::TableHeadersRow();
        ImGuiListClipper rows;
        rows.Begin(static_cast<int>(names.size()));
        while (rows.Step()) for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(names[i].c_str());
            for (const auto &col : cols) {
                if (!ImGui::TableNextColumn()) continue;
                WorkbookCell c{names[i], pairs_ ? "clearance" : col, pairs_ ? col : "", draft_.layer};
                const auto value = (result_.next ? *result_.next : m).cell(c);
                ImGui::PushID(names[i].c_str());
                ImGui::PushID(col.c_str());
                if (ImGui::Selectable(value.empty() ? "-##value" : (value + "##value").c_str(),
                                      draft_.kind == Draft::Cell && draft_.edit.cell == c)) {
                    draft_.edit = {c, m.cell(c)};
                    draft_.kind = Draft::Cell;
                    refresh();
                }
                ImGui::PopID();
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    if (draft_.kind == Draft::Cell && ImGui::InputText("Limit", &draft_.edit.expression)) refresh();
    if (ImGui::Button("Copy CSV")) ImGui::SetClipboardText(m.table(pairs_, ',', draft_.layer).c_str());
    ImGui::SameLine();
    if (ImGui::Button("Copy TSV")) ImGui::SetClipboardText(m.table(pairs_, '\t', draft_.layer).c_str());
    ImGui::SameLine();
    if (ImGui::Button("Paste table")) {
        const char *text = ImGui::GetClipboardText();
        draft_.data = text ? text : "";
        draft_.kind = Draft::Paste;
        refresh();
    }
    if (draft_.kind == Draft::Paste &&
        ImGui::InputTextMultiline("##Table", &draft_.data, {-1, 5 * em})) refresh();
    ImGui::TextDisabled("Use units. A blank table cell keeps the limit. A dash clears it.");
}

void GuiMatrixPanel::query() {
    auto &r = draft_.rule;
    bool changed = false;
    if (ImGui::BeginCombo("Saved rules", r.id.c_str())) {
        for (const auto &rule : result_.base->rules())
            if (ImGui::Selectable(rule.id.c_str())) { r = rule; changed = true; }
        ImGui::EndCombo();
    }
    changed |= ImGui::InputText("Name", &r.id);
    changed |= ImGui::InputTextMultiline("Expression", &r.query, {0, 4 * ImGui::GetFontSize()});
    ImGui::TextDisabled("NetClass = 'Bus' AND (IsPad OR IsVia) AND Layer = 'F.Cu'");
    if (ImGui::BeginCombo("Field", r.field.c_str())) {
        for (const auto &field : GuiConstraintMatrix::columns())
            if (ImGui::Selectable(field.c_str())) { r.field = field; changed = true; }
        ImGui::EndCombo();
    }
    changed |= ImGui::InputText("Limit", &r.literal);
    changed |= ImGui::InputInt("Priority", &r.priority);
    if (changed || draft_.kind == Draft::None) {
        draft_.kind = Draft::Query;
        refresh();
    }
    if (ImGui::Button("Preview removal")) { draft_.kind = Draft::Remove; refresh(); }
    ImGui::SameLine();
    ImGui::Text("%zu objects on %zu layer instances", result_.matches.ids.size(), result_.matches.instances.size());
}

void GuiMatrixPanel::trace() {
    const auto &m = result_.next ? *result_.next : *result_.base;
    const auto &matches = result_.matches.instances;
    if (matches.empty()) return;
    if (selected_.empty()) std::tie(selected_, layer_) = *matches.begin();
    if (ImGui::BeginCombo("Match", (selected_ + " " + layer_).c_str())) {
        for (const auto &[id, layer] : matches)
            if (ImGui::Selectable((id + " " + layer).c_str())) {
                selected_ = id;
                layer_ = layer;
                detail_.clear();
            }
        ImGui::EndCombo();
    }
    const auto explanation = m.explain(draft_.rule.field, selected_, {}, layer_);
    ImGui::TextWrapped("Winner  %s", explanation.winner.empty() ? "No rule" : explanation.winner.c_str());
    for (const auto &[name, why] : explanation.decisions) {
        const auto label = name + "  " + (name == explanation.winner ? "winner" : why == "scope mismatch" ? why : "overridden");
        if (ImGui::Selectable(label.c_str())) {
            detail_ = name + "  " + why;
            for (const auto &rule : m.rules())
                if (rule.id == name) detail_ += "  " + rule.query + "  " + rule.literal;
        }
    }
    if (explanation.native) for (const auto &c : explanation.native->candidates) {
        const auto status = c.status == "winner" && explanation.winner != explanation.native->effective.source_name ?
                            "overridden" : c.status;
        if (ImGui::Selectable((c.name + "  " + status + "##native").c_str()))
            detail_ = c.source_file + ":" + std::to_string(c.line) + "  " + c.condition;
    }
    ImGui::TextWrapped("%s", detail_.c_str());
}

void GuiMatrixPanel::sets(ImFont *bold) {
    const auto &saved = result_.base->workbook().sets().document();
    if (draft_.kind == Draft::None && draft_.data.empty()) draft_.data = saved.to_json();
    if (ImGui::Button("Copy sets")) ImGui::SetClipboardText(draft_.data.c_str());
    ImGui::SameLine();
    bool changed = false;
    if (ImGui::Button("Paste sets")) {
        if (auto data = ImGui::GetClipboardText()) {
            draft_.data = data;
            changed = true;
        }
    }
    if (saved.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Start with a class")) {
            CSetDocument example;
            example.templates["Trace"] = {CSetKind::PCSet, "", {{CSetField::MinWidthUm, 200.}}};
            example.bindings[{CSetScope::NetClass, "Default", CSetKind::PCSet}] = {"Trace", {}};
            draft_.data = example.to_json();
            changed = true;
        }
    }
    ImGui::TextWrapped("Edit templates, bindings and approved pin pairs in JSON. Use fields in a binding for local values.");
    if (ImGui::InputTextMultiline("##Sets", &draft_.data, {-1, 7 * ImGui::GetFontSize()}) || changed) {
        draft_.kind = Draft::Sets;
        refresh();
    }
    const auto model = result_.next ? result_.next : result_.base;
    const auto &library = model->workbook().sets();
    ImGui::BeginChild("##SetDiff", {0, 12 * ImGui::GetFontSize()});
    int index = 0;
    for (const auto &[target, binding] : library.document().bindings) {
        ImGui::Text("%s %s  /  %s", cset_scope_name(target.scope).c_str(), target.name.c_str(), binding.name.c_str());
        for (const auto &[field, cell] : library.resolve(target)) {
            ImGui::PushID(index++);
            if (cell.blue()) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.25f, 0.65f, 1.f, 1.f));
            if (cell.bold() && bold) ImGui::PushFont(bold);
            ImGui::Text("%s  %s  |  %s  %s", cset_field_name(field).c_str(), cset_value_text(cell.effective).c_str(),
                        cell.baseline ? cell.source.c_str() : "No template value",
                        cell.baseline ? cset_value_text(*cell.baseline).c_str() : "");
            if (cell.bold() && bold) ImGui::PopFont();
            if (cell.blue()) ImGui::PopStyleColor();
            if (cell.overridden) {
                ImGui::SameLine();
                ImGui::BeginDisabled(draft_.kind != Draft::None || busy());
                if (ImGui::SmallButton("Reset to template")) {
                    draft_.target = target;
                    draft_.field = field;
                    draft_.kind = Draft::Reset;
                    refresh();
                }
                ImGui::EndDisabled();
            }
            ImGui::PopID();
        }
    }
    const auto &found = model->workbook().xnets();
    for (const auto &path : found.paths) {
        ImGui::Text("XNet %s", path.name().c_str());
        for (size_t i = 0; i < path.hops.size(); ++i) {
            const auto &hop = path.hops[i];
            ImGui::TextWrapped("%s  %s %s-%s  %s  SHA-256 %s", path.nets[i].c_str(), hop.ref.c_str(),
                               hop.in_pin.c_str(), hop.out_pin.c_str(), path.nets[i + 1].c_str(),
                               path.mapping_sha256[i].c_str());
        }
    }
    for (const auto &[ref, reason] : found.refused) ImGui::TextWrapped("Refused %s  %s", ref.c_str(), reason.c_str());
    ImGui::EndChild();
}

void GuiMatrixPanel::render(GuiDocument &document, ImFont *bold) {
    sync(document);
    if (worker_.valid() && worker_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto ready = worker_.get();
        if (running_ == generation_) {
            result_ = std::move(ready);
            if (result_.base) history_[design_] = result_.base;
        }
    }
    if (pending_ && !worker_.valid() && design_) {
        running_ = generation_;
        pending_ = false;
        worker_ = std::async(std::launch::async, evaluate, result_.base, GuiSnapshot{document.revision(), design_}, draft_);
    }
    if (!open_) return;
    const auto area = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowSize({std::min(720.0f, area.x * 0.9f), std::min(840.0f, area.y * 0.9f)}, ImGuiCond_FirstUseEver);
    if (std::exchange(focus_, false)) ImGui::SetNextWindowFocus();
    if (ImGui::Begin("Constraint Matrix", &open_)) {
        ImGui::Text("Revision %llu  |  %s", static_cast<unsigned long long>(document.revision()),
                    draft_.view == MatrixView::PCB ? "PCB" : "Schematic");
        ImGui::SameLine();
        ImGui::BeginDisabled(document.preview() || !document.can_undo());
        if (ImGui::Button("Undo")) document.undo();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(document.preview() || !document.can_redo());
        if (ImGui::Button("Redo")) document.redo();
        ImGui::EndDisabled();
        sync(document);
        if (result_.base) {
            constexpr std::string_view clearance = "Clearance", query_page = "Custom Query Expression", set_page = "Constraint Sets";
            for (const auto *page : {clearance.data(), "Physical and pairs", query_page.data(), set_page.data()}) {
                if (ImGui::Button(page)) {
                    query_ = page == query_page;
                    sets_ = page == set_page;
                    draft_.data.clear();
                    pairs_ = page == clearance;
                    draft_.kind = Draft::None;
                    refresh();
                }
                ImGui::SameLine();
            }
            ImGui::NewLine();
            if (sets_) sets(bold);
            else if (query_) query();
            else grid();
            ImGui::BeginDisabled(!result_.next || document.preview() || result_.deck == design_->rules);
            const bool reset = draft_.kind == Draft::Reset && result_.next && !document.preview();
            if (ImGui::Button("Apply") || reset) {
                if (reset) draft_.kind = Draft::None;
                GuiCommand command;
                command.base_revision = document.revision();
                command.rules = result_.deck;
                try {
                    document.stage(command);
                    document.accept();
                    history_[document.current_design()] = result_.next;
                    sync(document);
                } catch (const std::exception &e) {
                    document.cancel();
                    result_.error = e.what();
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            const auto &p = result_.change;
            ImGui::Text("%zu affected nets  |  +%zu / -%zu violations", p.affected_nets.size(),
                        p.introduced.size(), p.resolved.size());
            if (result_.next && result_.deck.find("# HyperRoute only ") != std::string::npos)
                ImGui::TextWrapped("KiCad cannot apply all limits. See the HyperRoute only lines in the rule file.");
            if (ImGui::TreeNode("Changes")) {
                for (const auto &net : p.affected_nets) ImGui::BulletText("%s", net.c_str());
                for (const auto *issues : {&p.introduced, &p.resolved})
                    for (const auto &v : *issues)
                        ImGui::TextWrapped("%s %s %s %s %s", issues == &p.introduced ? "+" : "-", v.field.c_str(),
                                           v.a.c_str(), v.b.c_str(), v.layer.c_str());
                ImGui::TreePop();
            }
            ImGui::Text("Online DRC  %zu violations", result_.base->violations().size());
            if (query_) trace();
            if (result_.next && ImGui::Button("Copy rule file")) ImGui::SetClipboardText(result_.deck.c_str());
        }
        if (busy()) ImGui::TextDisabled("Check in progress...");
        ImGui::TextWrapped("%s", result_.error.c_str());
    }
    ImGui::End();
}
} // namespace kr
