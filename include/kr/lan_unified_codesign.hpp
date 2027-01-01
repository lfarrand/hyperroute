// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/concurrent_lan_session.hpp"
#include "kr/gui_document.hpp"

namespace kr::lan {
// The host derives the affected nets from the project. A request cannot
// supply a patch, a file path to open, a waiver or an actor name.
enum class Change { Value, RenameNet, PinLabel, DeleteNet, SheetName, Rule, Place };

struct ProjectEdit {
    Change kind;
    std::string scope;   // Sheet file, net class or part reference.
    std::string target;  // Reference, label, pin (ref.number), sheet UUID or field.
    std::string value;
    std::uint64_t microns = 0;
    concurrent::Point position = {};  // Absolute board coordinates in nm.
};

struct Entry;
struct Seat;
struct View;

void check_project_start(const GuiDesign& design);
std::string project_digest(const GuiDesign& design);

// Build a private candidate. The caller checks the active paths and
// the complete digest before it publishes the revision.
GuiDesign project_base(const GuiDesign& initial, const View& current, const Entry& proposal,
                       bool replay);
void check_regions(const GuiDesign& candidate, unsigned workers);
std::string describe(const Entry&);
}  // namespace kr::lan
