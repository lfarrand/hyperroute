// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/hazard_explorer_cockpit.hpp"

#include <array>
#include <future>

namespace kr {

struct GuiHazardExplorerPanel {
    bool open = false;
    void draw(const GuiDocument& document, float width, float height);

    hazard::Cockpit model;
    std::future<hazard::Revision> pending;
    std::uint64_t requested = 0, loaded = 0, serial = 0;
    bool supplemented = false, flagged_only = false;
    std::filesystem::path source;
    std::array<bool, 6> grouped{true, true};
    std::array<std::string, 6> filters;
    std::string selected, parent, author, note, error, report;

private:
    void controls();
    void rows();
    void details();
};

} // namespace kr
