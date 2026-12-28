// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_xray_view.hpp"
#include "imgui.h"

namespace kr {

struct XrayCanvas {
    XrayView view;
    std::string error, input, output, picked, export_path, search;
    ImVec2 last_size{};
    int export_frame = 0;
    bool ready_to_export() const { return !export_path.empty() && ImGui::GetFrameCount() > export_frame; }

    void sync(const GuiQuickBoardScene& scene, const std::string& pcb_out);
    void controls(float scale);
    void draw(float width, float height);
};

}  // namespace kr
