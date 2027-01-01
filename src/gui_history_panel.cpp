// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_history_panel.hpp"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

namespace kr {

void GuiHistoryPanel::controls(GuiDocument& document, bool sheet_dirty, const Run& run) {
    const auto& io = ImGui::GetIO();
    const bool shortcut = (io.KeyCtrl || io.KeySuper) && !io.WantTextInput && !ImGui::IsAnyItemActive();
    const bool z = shortcut && ImGui::IsKeyPressed(ImGuiKey_Z, false);
    const bool undo = !document.preview() && document.can_undo() && !(sheet_dirty && document.can_restore());
    const bool redo = !document.preview() && document.can_redo() && !(sheet_dirty && document.redo_repair());
    ImGui::BeginDisabled(!undo);
    const bool back = ImGui::Button("Undo") || (z && !io.KeyShift);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!redo);
    const bool forward = ImGui::Button("Redo") || (z && io.KeyShift) ||
                         (shortcut && ImGui::IsKeyPressed(ImGuiKey_Y, false));
    ImGui::EndDisabled();
    if (undo && back) run([&] { document.undo(); });
    else if (redo && forward) run([&] { document.redo(); });

    if (scan_revision != document.revision()) scan.reset();
    if (document.preview() || document.dirty() || document.path().extension() != ".kicad_pcb") return;
    if (sheet_dirty) {
        ImGui::TextWrapped("Save schematic edits before library repair.");
        return;
    }
    if (document.can_restore() && ImGui::Button("Restore")) {
        run([&] { document.restore(); });
        return;
    }
    if (ImGui::Button("Scan libraries")) run([&] {
        scan.emplace(document.path());
        scan_revision = document.revision();
        choices.clear();
    });
    if (!scan) return;
    if (scan->missing().empty()) {
        ImGui::TextUnformatted("No missing bindings.");
        return;
    }
    ImGui::TextWrapped("Unresolved local bindings. Leave a target empty to skip its group.");
    int index = 0;
    bool changed = false;
    for (const auto& [key, count] : scan->missing()) {
        const char* kind = key.kind == LibraryKind::symbol ? "Symbol" :
                           key.kind == LibraryKind::footprint ? "Footprint" : "3D model";
        ImGui::TextWrapped("%s (%zu) %s", kind, count, library_reference(key).c_str());
        ImGui::PushID(index++);
        ImGui::SetNextItemWidth(-1);
        const auto hint = key.kind == LibraryKind::model ? "Local model path" : "Library:Entry";
        const bool edited = ImGui::InputTextWithHint("##target", hint, &choices[key]);
        ImGui::PopID();
        changed |= edited;
    }
    if (changed) scan->discard_preview();
    if (ImGui::Button("Preview repair")) run([&] {
        LibraryReplacements targets;
        for (const auto& [key, text] : choices)
            if (!text.empty()) targets.emplace(key, library_key(key.kind, text));
        scan->prepare(targets);
    });
    if (!scan->count()) return;
    ImGui::TextWrapped("Update %zu bindings on disk.", scan->count());
    for (const auto& [path, bytes] : scan->preview()) ImGui::TextWrapped("%s", path.c_str());
    if (ImGui::Button("Repair all selected")) run([&] { document.apply_repair(*scan); });
}

void GuiHistoryPanel::toast(const GuiDocument& document, GuiPcb& pcb) {
    const auto& camera = pcb.camera();
    if (camera.size.x <= 0 || camera.size.y <= 0) return;
    if (toast_revision != document.revision()) {
        toast_revision = document.revision();
        until = ImGui::GetTime() + 5;
    }
    if (ImGui::GetTime() >= until) return;
    const auto notice = document.history_toast(camera.viewport(), 500);
    if (!notice) return;
    const auto* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({vp->WorkPos.x + vp->WorkSize.x - 16, vp->WorkPos.y + vp->WorkSize.y * .65f},
                            ImGuiCond_Always, {1, 0});
    ImGui::Begin("##HistoryToast", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + vp->WorkSize.x * .45f);
    ImGui::TextUnformatted(notice->text.c_str());
    ImGui::PopTextWrapPos();
    if (notice->show && ImGui::Button("Show")) pcb.show_history(*notice->show);
    ImGui::End();
}

}  // namespace kr
