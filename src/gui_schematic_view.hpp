// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_schematic_view.hpp"
#include "kr/gui_theme.hpp"

namespace kr {

void draw_cross_probe(GuiCrossProbe& probe, const GuiThemeTokens& theme);

class GuiSchematicView {
public:
    void render(const GuiThemeTokens& theme);

private:
    GuiCrossProbe probe_;
    std::string path_, loaded_, error_;
};

}  // namespace kr
