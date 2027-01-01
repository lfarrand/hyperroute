// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_hazard_explorer_panel.hpp"
#include "kr/input_sha256.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace kr {
namespace {
using namespace hazard;
using S = std::string;

S timestamp() {
    using namespace std::chrono;
    return std::to_string(duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

void diagram(const Cockpit& model, const S& id) {
    const auto w = model.witness(id);
    ImGui::TextWrapped("%s", w.diagram.label.c_str());
    if (!w.located) {
        ImGui::TextDisabled("No witness coordinates. Review the full board.");
        return;
    }
    const auto& d = w.diagram;
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), 135};
    ImGui::Dummy(size);
    const double scale = std::min(size.x / (d.zoom.x1 - d.zoom.x0), size.y / (d.zoom.y1 - d.zoom.y0));
    auto pixel = [&](Vec2 v) {
        return ImVec2{origin.x + size.x / 2 + float((v.x - (d.zoom.x0 + d.zoom.x1) / 2) * scale),
                      origin.y + size.y / 2 + float((v.y - (d.zoom.y0 + d.zoom.y1) / 2) * scale)};
    };
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end{origin.x + size.x, origin.y + size.y};
    draw->PushClipRect(origin, end, true);
    draw->AddRectFilled(origin, end, IM_COL32(20, 28, 38, 255));
    for (const auto& key : w.copper) {
        const auto& c = model.copper(key);
        const auto color = c.layer == w.layer ? IM_COL32(52, 202, 179, 190) : IM_COL32(122, 159, 204, 120);
        const auto& s = c.shape;
        if (s.kind == Shape::Kind::Polygon) {
            auto last = s.pts.back();
            for (auto p : s.pts) {
                draw->AddLine(pixel(last), pixel(p), color, 2);
                last = p;
            }
        } else {
            const float radius = std::max(1.f, float(s.r * scale));
            draw->AddCircleFilled(pixel(s.a), radius, color);
            if (s.kind == Shape::Kind::Capsule) {
                draw->AddLine(pixel(s.a), pixel(s.b), color, 2 * radius);
                draw->AddCircleFilled(pixel(s.b), radius, color);
            }
        }
    }
    constexpr auto gold = IM_COL32(255, 205, 74, 255);
    auto a = pixel(d.from), b = pixel(d.to);
    draw->AddCircle(a, 5, gold, 0, 2);
    if (w.arrow) {
        draw->AddLine(a, b, gold, 2);
        const auto axis = (d.to - d.from) * (1 / norm(d.to - d.from));
        for (auto tip : {a, b}) {
            const auto v = axis * (tip.x == a.x && tip.y == a.y ? 7 : -7);
            draw->AddTriangleFilled(tip, {tip.x + float(v.x - v.y / 2), tip.y + float(v.y + v.x / 2)},
                                    {tip.x + float(v.x + v.y / 2), tip.y + float(v.y - v.x / 2)}, gold);
        }
    }
    draw->PopClipRect();
    ImGui::TextWrapped("%s   (%.2f, %.2f) to (%.2f, %.2f) um", w.layer.c_str(), d.from.x, d.from.y, d.to.x, d.to.y);
}
} // namespace

void GuiHazardExplorerPanel::controls() {
    auto& e = model.review();
    if (ImGui::Button("Undo review")) { e.undo(); parent.clear(); }
    ImGui::SameLine();
    if (ImGui::Button("Redo review")) e.redo();
    ImGui::SameLine();
    if (ImGui::Button("Copy audit JSON")) ImGui::SetClipboardText(e.audit_json().c_str());
    ImGui::Checkbox("Flagged only", &flagged_only);
    if (ImGui::CollapsingHeader("Group and filter")) {
        constexpr std::array labels{"Domain", "Severity", "Net", "Component", "Layer", "Status"};
        ImGui::TextDisabled("Check to group. Enter an exact filter or leave it blank.");
        for (size_t i = 0; i < filters.size(); ++i) {
            ImGui::PushID(labels[i]);
            ImGui::Checkbox("##group", &grouped[i]);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##filter", labels[i], &filters[i]);
            ImGui::PopID();
        }
    }
}

void GuiHazardExplorerPanel::rows() {
    using namespace hazard;
    auto& e = model.review();
    std::vector<Dimension> dims;
    for (size_t i = 0; i < grouped.size(); ++i)
        if (grouped[i]) dims.push_back(static_cast<Dimension>(i));
    std::set<S> visible;
    const auto match = [&](size_t i, const S& value) { return filters[i].empty() || filters[i] == value; };
    for (const auto& [group, ids] : e.group(dims)) {
        S title;
        for (const auto& part : group) title += part + "  ";
        bool first = true;
        for (const auto& id : ids) {
            const auto& row = e.at(id);
            const auto& f = row.finding;
            if ((flagged_only && !row.review.flagged) || !match(0, label(f.domain)) || !match(1, label(f.severity)) ||
                !match(2, f.net) || !match(3, f.component) || !match(4, f.layer) || !match(5, label(row.review.status)))
                continue;
            if (first && !group.empty()) ImGui::SeparatorText(title.c_str());
            first = false;
            visible.insert(id);
            ImGui::PushID(id.c_str());
            const S line = (row.review.flagged ? "* " : "") + label(model.changes().at(id)) + "  " +
                           label(row.review.status) + "  " + f.rule + "  " + f.net + "  " + f.component;
            if (ImGui::Selectable(line.c_str(), selected == id)) {
                selected = id;
                parent.clear();
            }
            ImGui::PopID();
        }
    }
    if (!visible.contains(selected)) {
        selected = visible.empty() ? "" : *visible.begin();
        parent.clear();
    }
    for (const auto& [id, f] : model.fixed()) ImGui::TextDisabled("Fixed  %s  %s  %s", f.rule.c_str(), f.net.c_str(), f.component.c_str());
    ImGui::Text("%zu matches", visible.size());
    ImGui::BeginDisabled(visible.empty() || author.empty() || note.empty());
    if (ImGui::Button("Waive all matches")) {
        e.waive(visible, author, note, timestamp());
        note.clear();
    }
    ImGui::EndDisabled();
}

void GuiHazardExplorerPanel::details() {
    if (selected.empty()) return;
    auto& e = model.review();
    const auto& row = e.at(selected);
    const auto& f = row.finding;
    ImGui::TextWrapped("%s  %s  %s  %s", f.rule.c_str(), label(f.severity).c_str(), f.net.c_str(), f.component.c_str());
    ImGui::TextWrapped("%s", f.detail.c_str());
    diagram(model, selected);
    bool flagged = row.review.flagged;
    if (ImGui::Checkbox("Flag for review", &flagged)) e.flag(selected, flagged);
    if (const auto& waiver = row.review.waiver)
        ImGui::TextWrapped("%s by %s at %s (rev %s)  %s", label(row.review.status).c_str(), waiver->reviewer.c_str(),
                           waiver->timestamp.c_str(), waiver->revision.c_str(), waiver->reason.c_str());
    for (const auto& c : row.review.comments) {
        ImGui::PushID(c.id.c_str());
        if (ImGui::SmallButton("Reply")) parent = c.id;
        ImGui::SameLine();
        ImGui::TextWrapped("#%s %s %s %s (rev %s)  %s", c.id.c_str(), c.parent.empty() ? "" : ("to #" + c.parent).c_str(),
                           c.reviewer.c_str(), c.timestamp.c_str(), c.revision.c_str(), c.text.c_str());
        ImGui::PopID();
    }
    if (!parent.empty() && ImGui::Button(("Cancel reply to #" + parent).c_str())) parent.clear();
    ImGui::InputText("Author", &author);
    ImGui::InputText("Note or reason", &note);
    ImGui::BeginDisabled(author.empty() || note.empty());
    if (ImGui::Button("Post comment")) {
        e.comment(selected, {std::to_string(++serial), parent, author, note, timestamp()});
        note.clear();
        parent.clear();
    }
    ImGui::EndDisabled();
}

void GuiHazardExplorerPanel::draw(const GuiDocument& document, float width, float height) {
    ImGui::BeginChild("##HazardExplorer", {width, height}, ImGuiChildFlags_AlwaysUseWindowPadding);
    const auto revision = document.revision();
    if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            auto next = pending.get();
            if (revision == requested) {
                next.continuity_lost = loaded && (revision > loaded + 1 || source != document.path());
                model.load(std::move(next));
                source = document.path();
                loaded = revision;
                supplemented = !report.empty();
                parent.clear();
            }
        } catch (const std::exception& ex) { error = ex.what(); }
        report.clear();
    }
    ImGui::Text("Hazard Explorer   Rev %llu", static_cast<unsigned long long>(revision));
    ImGui::SameLine();
    ImGui::BeginDisabled(pending.valid() || document.preview());
    ImGui::BeginDisabled(supplemented || (loaded == revision && error.empty()));
    const bool run = ImGui::Button("Inspect board");
    ImGui::EndDisabled();
    const float reportWidth = ImGui::CalcTextSize("Inspect + clipboard report").x + 2 * ImGui::GetStyle().FramePadding.x;
    if (ImGui::GetContentRegionAvail().x - ImGui::GetItemRectSize().x > reportWidth) ImGui::SameLine();
    const bool paste = ImGui::Button("Inspect + clipboard report");
    // The first scan is opt-in. A new accepted edit refreshes native checks.
    // Do not infer that missing supplemental results are fixed violations.
    const bool refresh = loaded && requested != revision && !pending.valid() && !document.preview() && !supplemented;
    if (run || paste || refresh) {
        error.clear();
        if (paste) {
            const char* data = ImGui::GetClipboardText();
            if (data && *data) report = data;
            else error = "Copy the report JSON first.";
        }
        if (error.empty()) {
            requested = revision;
            pending = std::async(std::launch::async, [snapshot = document.snapshot(), extra = report] {
                auto result = hazard::inspect(*snapshot.design, std::to_string(snapshot.revision));
                if (!extra.empty()) hazard::attach(result, extra, input_sha256(snapshot.design->board));
                return result;
            });
        }
    }
    ImGui::EndDisabled();
    if (pending.valid()) ImGui::TextDisabled("Checking board...");
    else if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
    else if (document.preview() || loaded != revision)
        ImGui::TextWrapped("Inspect the accepted revision before review. Supply the full report if you used one before.");
    else {
        ImGui::BeginChild("##Triage", {width * 0.48f, 0}, ImGuiChildFlags_Borders);
        controls();
        rows();
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##Witness", {0, 0}, ImGuiChildFlags_Borders);
        details();
        ImGui::EndChild();
    }
    ImGui::EndChild();
}
} // namespace kr
