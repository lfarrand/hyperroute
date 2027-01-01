// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "gui_runner.hpp"
#include "imgui.h"
#include "kr/cascaded_tdr_correlator.hpp"
#include "kr/gui_pcb.hpp"
#include <algorithm>
#include <cmath>

namespace kr {
struct GuiTdr {
    std::optional<TdrInspector> view;
    std::string request, paths, error;
    int cursor = 0;

    void render(GuiPcb& pcb, const std::string& file, const std::string& xsignals) {
        if (file != request || paths != xsignals) {
            *this = {};
            request = file;
            paths = xsignals;
        }
        if (!ImGui::CollapsingHeader("TDR")) return;
        if (file.empty()) {
            ImGui::TextWrapped("Select a TDR request in Length & Delay Matching.");
            return;
        }
        if (ImGui::Button("Load TDR")) {
            view.reset();
            error.clear();
            cursor = 0;
            try {
                view = inspect_tdr(pcb.board(), gui_path(file), gui_path(xsignals));
            } catch (const std::exception& e) {
                error = e.what();
            }
        }
        if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
        if (!view) return;
        ImGui::SameLine();
        const bool center = ImGui::Button("Center on echo");
        const auto& edge = view->profile.edge;
        ImGui::TextWrapped("%s  %s  %g ps (%s%%)", view->name.c_str(),
                           edge.shape == TdrEdge::Shape::Gaussian ? "Gaussian" : "Raised cosine",
                           edge.rise_ps, edge.levels == TdrEdge::Levels::TenNinety ? "10-90" : "20-80");
        ImGui::Text("10-90%%  %g ps", view->profile.rise_10_90_ps);
        ImGui::Text("Velocity +/- %g%%", 100 * view->velocity_uncertainty_fraction);
        const auto& samples = view->profile.samples;
        const int last = static_cast<int>(samples.size()) - 1;
        double low = view->reference_ohm - 1, high = view->reference_ohm + 1;
        for (const auto& s : samples) {
            low = std::min({low, s.synthetic_ohm, s.measured_ohm.value_or(low)});
            high = std::max({high, s.synthetic_ohm, s.measured_ohm.value_or(high)});
        }
        const auto origin = ImGui::GetCursorScreenPos();
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const float height = ImGui::GetTextLineHeight() * 5;
        ImGui::InvisibleButton("##TDRPlot", {width, height}, ImGuiButtonFlags_EnableNav);
        if (ImGui::IsItemActive()) {
            const float u = std::clamp((ImGui::GetIO().MousePos.x - origin.x) / width, 0.f, 1.f);
            cursor = static_cast<int>(std::round(u * static_cast<float>(last)));
        }
        auto xy = [&](int i, double z) {
            return ImVec2(origin.x + width * static_cast<float>(i) / static_cast<float>(std::max(1, last)),
                          origin.y + height * static_cast<float>((high - z) / (high - low)));
        };
        auto* draw = ImGui::GetWindowDrawList();
        const auto design = ImGui::GetColorU32(ImGuiCol_PlotLines);
        const auto measured = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
        for (int i = 1; i <= last; ++i) {
            const auto& a = samples[i - 1];
            const auto& b = samples[i];
            draw->AddLine(xy(i - 1, a.synthetic_ohm), xy(i, b.synthetic_ohm), design);
            if (a.measured_ohm && b.measured_ohm)
                draw->AddLine(xy(i - 1, *a.measured_ohm), xy(i, *b.measured_ohm), measured);
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderInt("##TDRSample", &cursor, 0, last, "Sample %d", ImGuiSliderFlags_AlwaysClamp);
        draw->AddLine(xy(cursor, low), xy(cursor, high), ImGui::GetColorU32(ImGuiCol_Text));
        const auto& s = samples[cursor];
        const auto& loc = *s.location;
        const auto& p = loc.point;
        ImGui::Text("%.2f ps  %.3f +/- %.3f mm", s.time_ps, loc.distance_mm, loc.velocity_error_mm);
        ImGui::Text("Resolution  %.3f mm", loc.resolution_mm);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(design), "Synthetic  %.2f ohm", s.synthetic_ohm);
        if (s.measured_ohm)
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(measured), "Measured  %.2f ohm", *s.measured_ohm);
        else ImGui::TextDisabled("No measurement here");
        ImGui::TextWrapped("%s  (%.3f, %.3f) mm", p.layer.c_str(), p.x_mm, p.y_mm);
        ImGui::TextWrapped("%s", p.object_uuid.c_str());
        if (center) {
            for (std::size_t i = 0; i < pcb.layers().size(); ++i) {
                if (pcb.layers()[i] != p.layer) continue;
                pcb.show(i, true);
                pcb.activate(i);
                break;
            }
            const auto& camera = pcb.camera();
            pcb.pan((camera.center - Vec2{1000 * p.x_mm, 1000 * p.y_mm}) * camera.scale);
        }
    }
};
} // namespace kr
