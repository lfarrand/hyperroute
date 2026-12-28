// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#ifndef KR_GUI_ICON_HPP
#define KR_GUI_ICON_HPP

#define IDI_HYPERROUTE_ICON 101

#ifndef RC_INVOKED

#include <cstdint>
#include <vector>

namespace kr {

struct GuiIconRgba {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;  // tightly packed top-down RGBA8888
};

// Render the HyperRoute copper-trace and two-via-pads icon at size x size RGBA8888 pixels.
// Matches tools/gui_icon.py and GuiApp::draw_brand_icon.
GuiIconRgba gui_render_app_icon_rgba(int size);

}  // namespace kr

#endif  // RC_INVOKED

#endif  // KR_GUI_ICON_HPP
