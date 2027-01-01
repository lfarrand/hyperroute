// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_pcb.hpp"
#include "kr/library_repair.hpp"

#include <functional>

namespace kr {

struct GuiHistoryPanel {
    using Run = std::function<void(const std::function<void()>&)>;
    void controls(GuiDocument& document, bool sheet_dirty, const Run& run);
    void toast(const GuiDocument& document, GuiPcb& pcb);

    std::map<LibraryKey, std::string> choices;
    std::optional<LibraryRepair> scan;
    std::uint64_t scan_revision = 0, toast_revision = 0;
    double until = 0;
};

}  // namespace kr
