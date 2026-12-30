// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_order_check_panel.hpp"

#include <utility>
#ifdef KR_HAS_IMGUI
#include "imgui.h"

#include <algorithm>
#include <ctime>
#include <stdexcept>
#include <exception>
#endif

namespace kr {

GuiOrderCheckPanel::GuiOrderCheckPanel(const std::filesystem::path& root, OrderScanOptions options)
    : scan(std::move(options)), gate(root, scan) {
    output.require_complete_fab_set = true;
    if (!gate.files().empty()) selected = gate.files().front().path;
}

#ifdef KR_HAS_IMGUI
namespace {
ImVec4 color(GuiColor c) { return {c.r, c.g, c.b, c.a}; }

void badge(const char* text, GuiColor fg, GuiColor bg, float radius) {
    const auto pos = ImGui::GetCursorScreenPos();
    const auto size = ImGui::CalcTextSize(text);
    const auto width = size.x + 14;
    const auto height = size.y + 4;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, {pos.x + width, pos.y + height}, ImGui::GetColorU32(color(bg)), radius);
    draw->AddText({pos.x + 7, pos.y + 2}, ImGui::GetColorU32(color(fg)), text);
    ImGui::Dummy({width, height});
}

void preview(const OrderFile& file, const GuiThemeTokens& theme) {
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(color(theme.accent_primary), "%s", file.path.c_str());
    ImGui::TextUnformatted(file.sha256.c_str());
    if (file.drifted) ImGui::TextColored(color(theme.status_error_fg), "Changed on disk. Showing reviewed bytes.");
    ImGui::SeparatorText("Header (first 1024 bytes)");
    ImGui::TextUnformatted(file.preview.c_str());
    if (!file.diff.empty()) {
        ImGui::SeparatorText("Changes since approval");
        ImGui::TextUnformatted(file.diff.c_str());
    }
    ImGui::SeparatorText("Approval history");
    auto history = [](const char* label, const std::optional<OrderApproval>& review) {
        if (review) ImGui::Text("%s  %s\n%s\n%s", label, review->timestamp.c_str(),
                                review->note.c_str(), review->sha256.c_str());
        else ImGui::TextDisabled("%s  None", label);
    };
    history("Current", file.approval);
    history("Previous", file.previous);
    ImGui::PopTextWrapPos();
}

template<class Action>
void attempt(GuiOrderCheckPanel& panel, Action action) {
    panel.message.clear();
    panel.exported_manifest.clear();
    try {
        action();
    } catch (const std::exception& e) {
        panel.message = e.what();
    }
}

std::string review_time() {
    const auto now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    const bool ok = gmtime_s(&utc, &now) == 0;
#else
    const bool ok = gmtime_r(&now, &utc) != nullptr;
#endif
    char buffer[32];
    if (!ok || !std::strftime(buffer, sizeof buffer, "%Y-%m-%dT%H:%M:%SZ", &utc))
        throw std::runtime_error("Cannot timestamp this review");
    return buffer;
}

void file_table(GuiOrderCheckPanel& panel, const GuiThemeTokens& theme) {
    using namespace ImGui;
    const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
                       ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (!BeginTable("Order files", 7, flags)) return;
    TableSetupScrollFreeze(1, 1);
    for (auto column : {"Approve", "File", "Category", "Change", "Bytes", "SHA-256", "Inspect"})
        TableSetupColumn(column);
    TableHeadersRow();
    for (const auto& file : panel.gate.files()) {
        const char* category = order_category_label(file.category);
        const char* status = file.drifted ? "Drifted" : order_change_label(file.change);
        if (panel.filter[0]) {
            auto text = file.path + " " + category + " " + status;
            auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? c + 32 : int(c); };
            std::string_view term(panel.filter.data());
            if (std::search(text.begin(), text.end(), term.begin(), term.end(),
                            [&](char a, char b) { return fold(a) == fold(b); }) == text.end()) continue;
        }
        PushID(file.path.c_str());
        TableNextRow();
        TableNextColumn();
        bool approved = file.approval.has_value();
        BeginDisabled(!file.eligible());
        if (Checkbox("##approve", &approved)) {
            attempt(panel, [&] {
                panel.selected = file.path;
                if (approved) panel.gate.approve(file.path, panel.note.data(), review_time());
                else panel.gate.revoke(file.path);
            });
        }
        EndDisabled();
        TableNextColumn();
        TextUnformatted(file.path.c_str());
        TableNextColumn();
        badge(category, theme.accent_subtle_fg, theme.accent_subtle_bg, theme.radius_control);
        TableNextColumn();
        const bool warning = file.change == OrderChange::Modified || file.change == OrderChange::Removed;
        badge(status, file.drifted ? theme.status_error_fg : warning ? theme.status_warn_fg : theme.status_info_fg,
              file.drifted ? theme.status_error_bg : warning ? theme.status_warn_bg : theme.status_info_bg,
              theme.radius_pill);
        TableNextColumn();
        Text("%llu", static_cast<unsigned long long>(file.bytes));
        TableNextColumn();
        Text("%.12s", file.sha256.c_str());
        TableNextColumn();
        if (SmallButton("Preview")) panel.selected = file.path;
        PopID();
    }
    EndTable();
}
}  // namespace

void draw_order_check_panel(GuiOrderCheckPanel& panel, const GuiThemeTokens& theme,
                            const std::function<void()>& browse) {
    using namespace ImGui;
    PushID(&panel);
    if (GetTime() >= panel.next_check) {
        panel.gate.refresh();
        panel.next_check = GetTime() + 1;
    }
    int approved = 0, total = 0, drift = 0;
    for (const auto& file : panel.gate.files()) {
        total += file.change != OrderChange::Removed;
        approved += file.approval.has_value();
        drift += file.drifted;
    }
    Text("%d of %d files approved    %d excluded", approved, total, total - approved);
    SameLine();
    TextColored(color(drift ? theme.status_error_fg : theme.status_ok_fg), "Hash drift: %d", drift);
    SameLine();
    if (Button("Rescan and clear approvals")) {
        attempt(panel, [&] {
            panel.gate = OrderFileGate(panel.gate.root(), panel.scan);
            panel.selected = panel.gate.files().empty() ? "" : panel.gate.files().front().path;
        });
    }
    InputText("Filter files", panel.filter.data(), panel.filter.size());
    InputText("Note for next approvals", panel.note.data(), panel.note.size());
    TextUnformatted("New directory or .zip");
    if (browse) SetNextItemWidth(-CalcTextSize("Browse ZIP...").x - GetStyle().FramePadding.x * 2 - GetStyle().ItemSpacing.x);
    InputText("##destination", panel.destination.data(), panel.destination.size());
    if (browse) {
        SameLine();
        if (Button("Browse ZIP...")) browse();
    }
    Checkbox("Require complete fabrication set", &panel.output.require_complete_fab_set);
    SameLine();
    TextDisabled("%s", panel.output.sign ? "Ed25519" : "Unsigned");
    const auto reason = panel.gate.blocker(panel.output.require_complete_fab_set);
    BeginDisabled(!reason.empty() || !panel.destination[0]);
    if (Button("Export Approved Package")) {
        attempt(panel, [&] {
            panel.exported_manifest = panel.gate.export_approved_package(panel.destination.data(), panel.output);
            panel.message = "Exported to " + std::string(panel.destination.data());
        });
    }
    EndDisabled();
    if (!panel.destination[0]) TextWrapped("Enter a new destination or browse for a ZIP file.");
    if (!reason.empty()) {
        SameLine();
        TextWrapped("%s", reason.c_str());
    }
    if (!panel.message.empty()) TextWrapped("%s", panel.message.c_str());
    Separator();
    const float width = GetContentRegionAvail().x;
    if (BeginChild("Files", {width * 0.66f, 0})) file_table(panel, theme);
    EndChild();
    SameLine();
    if (BeginChild("Preview", {}, ImGuiChildFlags_Borders)) {
        for (const auto& file : panel.gate.files())
            if (file.path == panel.selected) preview(file, theme);
    }
    EndChild();
    PopID();
}
#else
void draw_order_check_panel(GuiOrderCheckPanel&, const GuiThemeTokens&, const std::function<void()>&) {}
#endif

}  // namespace kr
