// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_schematic.hpp"
#include "kr/gui_theme.hpp"

namespace kr {

class GuiSchematicView {
public:
    void render(const GuiThemeTokens& theme);

private:
    schematic::Viewer viewer_;
    std::string path_, loaded_, error_;
};

}  // namespace kr
