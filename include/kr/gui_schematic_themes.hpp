// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_theme.hpp"

namespace kr {

struct SchematicTheme {
    const char* name;
    GuiColor background, wire, pin, body, label, net, selection;
    GuiThemeTokens canvas() const;
};

const std::array<SchematicTheme, 8>& schematic_themes();

}  // namespace kr
