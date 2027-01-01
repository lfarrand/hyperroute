// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_padstack_editor.hpp"
#include "gui_runner.hpp"
#include "kr/mbe_reqif_library_gov.hpp"
#include <sstream>

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <array>

namespace kr {
namespace {
void governance_view(PadstackPanel& panel) {
    bool changed = ImGui::InputText("Release folder", &panel.release_directory);
    ImGui::TextWrapped("Enter one model UUID and relative path per line. Separate them with a space.");
    changed |= ImGui::InputTextMultiline("Model index", &panel.model_index);
    ImGui::TextWrapped("Enter one project folder per line. The scan includes all subfolders.");
    changed |= ImGui::InputTextMultiline("Projects", &panel.project_directories);
    changed |= ImGui::Combo("Report format", &panel.report_format, "Text\0JSON\0HTML\0");
    if (changed) {
        panel.audit_result.clear();
        panel.message.clear();
    }
    if (ImGui::Button("Check project libraries")) {
        try {
            mbe::Registry models;
            std::vector<std::filesystem::path> projects;
            std::istringstream index(panel.model_index), dirs(panel.project_directories);
            std::string line;
            while (std::getline(index, line)) {
                if (line.empty()) continue;
                if (line.size() <= 37 || line[36] != ' ' ||
                    !models.emplace(line.substr(0, 36), gui_path(line.substr(37))).second)
                    throw std::invalid_argument("Check the model UUID and path. Use each UUID once.");
            }
            while (std::getline(dirs, line))
                if (!line.empty()) projects.push_back(gui_path(line));
            auto release = mbe::baseline(gui_path(panel.release_directory), models);
            auto report = mbe::scan(projects, release);
            panel.audit_result = panel.report_format == 0   ? std::move(report.text)
                                 : panel.report_format == 1 ? std::move(report.json)
                                                            : std::move(report.html);
            panel.message = "Library findings: " + std::to_string(report.findings.size());
        } catch (const std::exception& e) {
            panel.audit_result.clear();
            panel.message = e.what();
        }
    }
    if (!panel.audit_result.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Copy report")) ImGui::SetClipboardText(panel.audit_result.c_str());
        ImGui::InputTextMultiline("Findings", &panel.audit_result, {-1, 180}, ImGuiInputTextFlags_ReadOnly);
    }
    ImGui::TextWrapped("%s", panel.message.c_str());
}

void section(const PadstackView& view) {
    static constexpr std::array colors{
        IM_COL32(221, 151, 66, 255),  IM_COL32(60, 68, 83, 255),   IM_COL32(255, 220, 117, 255),
        IM_COL32(130, 136, 154, 255), IM_COL32(255, 111, 74, 255), IM_COL32(234, 86, 107, 255),
        IM_COL32(177, 124, 255, 255), IM_COL32(30, 189, 148, 255), IM_COL32(90, 185, 255, 255)};
    static constexpr std::array names{"Land",  "Hole", "Plating", "Antipad", "Thermal",
                                      "Route", "Via",  "Mask",    "Paste"};
    const auto line = ImGui::GetTextLineHeight();
    for (std::size_t i = 0; i < colors.size(); ++i) {
        if (i && i % 5) ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(colors[i]), "%s", names[i]);
    }
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    auto* draw = ImGui::GetWindowDrawList();
    for (std::size_t i = 0; i < view.layers.size(); ++i) {
        const auto& row = view.layers[i];
        ImGui::Text("%s   Cut %d   Ring %.1f nm   Spokes %d x %d at %d deg", row.layer.c_str(), row.hole_nm,
                    row.annular_nm, row.land.spokes, row.land.spoke_width_nm, row.land.angle_deg);
        auto origin = ImGui::GetCursorScreenPos();
        origin.x += width / 2;
        for (auto span : view.spans[i]) {
            const auto index = static_cast<std::size_t>(span.material);
            constexpr std::array band{2, 2, 2, 2, 3, 4, 5, 0, 1};
            float y = origin.y + band[index] * line * 0.45f;
            for (float side : {-1.f, 1.f}) {
                auto x = [&](double r) {
                    return origin.x + side * width * 0.49f * static_cast<float>(r / view.radius_nm);
                };
                auto a = x(span.inner_nm), b = x(span.outer_nm);
                draw->AddRectFilled({std::min(a, b), y}, {std::max(a, b), y + line * 0.38f}, colors[index]);
            }
        }
        ImGui::Dummy({width, line * 2.8f});
    }
}

void fields(HrPad& pad, int& selected) {
    ImGui::InputText("ID", &pad.id);
    ImGui::InputInt("Revision", &pad.revision);
    ImGui::InputInt("Drill (nm)", &pad.drill_nm);
    ImGui::InputInt("Plating (nm)", &pad.plating_nm);
    ImGui::InputInt("Mask expansion (nm)", &pad.mask_expansion_nm);
    ImGui::InputInt("Paste ratio (ppm)", &pad.paste_ppm);
    ImGui::InputInt("Backdrill (nm)", &pad.backdrill_nm);
    ImGui::InputInt("Stop layer (zero based)", &pad.stop_layer);
    bool front = pad.entry == FabFace::Front;
    if (ImGui::Checkbox("Drill from front", &front)) pad.entry = front ? FabFace::Front : FabFace::Back;
    int count = static_cast<int>(pad.layers.size());
    if (ImGui::SliderInt("Copper layers", &count, 2, 32)) {
        auto back = pad.layers.back();
        pad.layers.pop_back();
        pad.layers.resize(static_cast<std::size_t>(count / 2 * 2 - 1), {false, 1200000, 200000});
        pad.layers.push_back(back);
    }
    const auto last = static_cast<int>(pad.layers.size()) - 1;
    selected = std::clamp(selected, 0, last);
    ImGui::SliderInt("Layer", &selected, 0, last);
    auto& l = pad.layers[selected];
    if (selected && selected != last)
        ImGui::Checkbox("Plane", &l.plane);
    else {
        auto override_value = [](const char* label, std::optional<int>& value, int initial) {
            bool enabled = value.has_value();
            ImGui::PushID(label);
            if (ImGui::Checkbox(label, &enabled))
                value = enabled ? std::optional<int>(initial) : std::nullopt;
            if (value) ImGui::InputInt("Value", &*value);
            ImGui::PopID();
        };
        override_value("Override mask", l.mask_expansion_nm, pad.mask_expansion_nm);
        override_value("Override paste", l.paste_ppm, pad.paste_ppm);
    }
    ImGui::InputInt("Diameter or width (nm)", &l.diameter_nm);
    ImGui::InputInt("Height (nm, 0 for circle)", &l.height_nm);
    ImGui::InputInt("Corner bevel (nm, 0 for circle)", &l.chamfer_nm);
    ImGui::InputInt("Antipad gap (nm)", &l.antipad_nm);
    ImGui::InputInt("Spokes", &l.spokes);
    ImGui::InputInt("Spoke width (nm)", &l.spoke_width_nm);
    ImGui::InputInt("Angle (deg)", &l.angle_deg);
    ImGui::InputInt("Inner radius (nm)", &l.ring_inner_nm);
    ImGui::InputInt("Route radius (nm)", &l.route_outer_nm);
    ImGui::InputInt("Via radius (nm)", &l.via_outer_nm);
}

void diff(const HrPadReview& review) {
    ImGui::Text("Minimum ring %d nm, clearance %d nm", review.rules.min_ring_nm,
                review.rules.min_clearance_nm);
    ImGui::TextWrapped("Old SHA-256 %s", review.before.sha256().c_str());
    ImGui::TextWrapped("New SHA-256 %s", review.after.sha256().c_str());
    ImGui::TextWrapped("Old: %s", review.before.json().c_str());
    ImGui::TextWrapped("New: %s", review.after.json().c_str());
    for (std::size_t i = 0; i < review.new_layers.size(); ++i) {
        const auto& a = review.old_layers[i];
        const auto& b = review.new_layers[i];
        ImGui::TextWrapped("%s (nm) Land %d -> %d, cut %d -> %d, clearance %d -> %d, ring %.1f -> %.1f",
                           a.layer.c_str(), a.land.diameter_nm, b.land.diameter_nm, a.hole_nm, b.hole_nm,
                           a.land.antipad_nm, b.land.antipad_nm, a.annular_nm, b.annular_nm);
    }
    for (const auto& c : review.changes) {
        ImGui::Separator();
        ImGui::TextWrapped("%s / %s pin %s at (%d, %d) nm", c.board.c_str(), c.before.footprint.c_str(),
                           c.before.location.pin.c_str(), c.before.location.x_nm, c.before.location.y_nm);
        ImGui::TextWrapped("- %s", c.original_pad.c_str());
        ImGui::TextWrapped("+ %s", c.proposed_pad.c_str());
    }
    for (const auto& hold : review.holds) ImGui::TextWrapped("HOLD: %s", hold.c_str());
}
} // namespace

void PadstackPanel::draw() {
    if (!open) return;
    ImGui::SetNextWindowSize({760, 760}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Padstack editor", &open)) {
        if (ImGui::Checkbox("Central Library Governance", &governance)) {
            message.clear();
            audit_result.clear();
        }
        if (governance) {
            governance_view(*this);
            ImGui::End();
            return;
        }
        auto action = [&](const char* label, auto fn) {
            if (!ImGui::Button(label)) return;
            try {
                message.clear();
                fn();
                form = model.draft();
            } catch (const std::exception& e) {
                message = e.what();
            }
        };
        ImGui::TextWrapped("Enter the .hrpad path first. Add one definition or KiCad board per line.");
        ImGui::InputTextMultiline("Inputs", &inputs);
        ImGui::InputInt("Minimum ring (nm)", &rules.min_ring_nm);
        ImGui::InputInt("Minimum clearance (nm)", &rules.min_clearance_nm);
        action("Load inputs and limits", [&] { load(); });
        ImGui::SameLine();
        action("New library", [&] { model = GuiPadstackEditor(form, {}, rules); });
        ImGui::Text("%zu boards loaded", model.library().boards().size());
        ImGui::BeginDisabled(model.library().boards().empty());
        if (ImGui::Button("Verify current boards")) {
            const auto holds = model.library().verify();
            message = holds.empty() ? "No padstack violations in the loaded boards." : "";
            for (const auto& hold : holds) message += hold + "\n";
        }
        ImGui::EndDisabled();
        fields(form, layer);
        action("Update section", [&] { model.edit(form); });
        ImGui::SameLine();
        action("Undo edit", [&] { model.undo(); });
        ImGui::SameLine();
        action("Redo edit", [&] { model.redo(); });
        if (form != model.draft()) ImGui::TextUnformatted("Update the section to check these edits.");
        section(padstack_view(model.draft()));
        action("Preview all changes", [&] {
            model.edit(form);
            model.preview();
        });
        if (model.review() && form == model.draft()) {
            diff(*model.review());
            if (model.review()->holds.empty())
                action("Approve this diff", [&] {
                    if (model.approve()) message = "Applied in memory.";
                });
        }
        action("Roll back update", [&] {
            if (model.rollback()) message = "Restored all boards.";
        });
        ImGui::BeginDisabled(form != model.draft());
        ImGui::InputText("Pin for KiCad template", &pin);
        action("Copy KiCad binding and geometry", [&] {
            auto text = hrpad_property(form, pin) + "\n" + hrpad_geometry(form);
            ImGui::SetClipboardText(text.c_str());
            message = "Copied the footprint property and pad fields. Use thru_hole " +
                      form.layers.front().shape() + ".";
        });
        ImGui::InputText("New output folder", &output);
        action("Export snapshot", [&] {
            model.export_snapshot(gui_path(output));
            message = "Saved a new copy.";
        });
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", message.c_str());
    }
    ImGui::End();
}
} // namespace kr
