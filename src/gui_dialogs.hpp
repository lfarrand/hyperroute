// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>

namespace kr {

enum class GuiDialogMode {
    OpenFile = 0,
    SaveFile = 1,
    PickFolder = 2,
};

// Opens a native OS file or folder dialog. Returns true if the user picked a path.
bool gui_pick_path_dialog(GuiDialogMode mode,
                          const std::string& title,
                          const std::string& filter_spec,
                          const std::string& initial_path,
                          std::string& out_selected);

// Opens a local file or loopback HTTP URL in the OS default handler (browser/viewer).
bool gui_open_external_target(const std::string& target);

}  // namespace kr
