// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/schematic_editor.hpp"

#include <set>

namespace kr {

struct SchematicArrangement {
    using Files = SchematicEditor::Files;

    // UUIDs refer to the selected file. Dimensions override the default A-series
    // title reservation for a custom drawing sheet. All distances are in mm.
    struct Selection {
        std::string file;
        std::set<std::string> symbols;
        std::set<std::string> fixed;
        double title_width = 190;
        double title_height = 50;
    };

    // A pin is identified by the full sheet and symbol UUID path and pin number.
    using PinGroups = std::map<std::string, std::set<std::pair<std::string, std::string>>>;
    static PinGroups pin_groups(const std::string& root, const Files& files);

    // Pass a KiCad executable for an additional project ERC on both snapshots.
    // The offline contact, group and clearance checks always run.
    SchematicArrangement(const std::string& root, const Files& files, const Selection& selection,
                         const std::string& cli = {}, const std::string& settings = {});

    const SheetImpact& impact() const { return impact_; }
    const std::string& preview() const { return after_; }
    const auto& skipped() const { return skipped_; }
    bool changed() const { return before_.at(file_) != after_; }

    // Confirm the displayed instances. Reject stale previews, including changes
    // to a parent or sibling sheet. Undo restores the original bytes.
    bool apply(Files& files, const SheetImpact& confirmed) const;
    bool undo(Files& files) const;

private:
    Files before_;
    std::string file_, after_;
    SheetImpact impact_;
    std::map<std::string, std::string> skipped_;
};

}  // namespace kr
