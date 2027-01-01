// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"

#include <functional>
#include <string_view>

namespace kr {

enum class EditDimension { length, angle, time, resistance, capacitance, inductance, voltage, current, power, percent };

// The whole token must match. Results are in um, degrees, ps or unscaled electrical units.
std::optional<double> edit_measurement(std::string_view token, EditDimension dimension);

struct QuickPart {
    std::string value, unit, package;
    double magnitude = 0;
    std::optional<double> volts, tolerance_percent;
    std::string dielectric;
    std::optional<double> watts;
};
std::optional<QuickPart> quick_place(std::string_view specification);

// Tab changes only the draft. Commit all fields in one history entry.
class ValueTabs {
public:
    ValueTabs(const GuiSnapshot& snapshot, std::vector<std::string> references);
    std::string_view current() const;
    std::string_view current_value() const;
    void tab(std::string_view value);
    void previous();
    GuiCommand finish() const;
    void commit(GuiDocument& document) const;

private:
    struct Field {
        std::string reference, value, raw;
        std::size_t index, offset, length;
    };
    std::shared_ptr<const GuiDesign> source_;
    std::vector<Field> fields_;
    GuiCommand command_;
};

// Use the board parsed from the same revision. Check foreign pads, straight
// segments and vias locally. The required host check covers project-specific
// rules, curves, pours, keepouts and the board edge before returning a command.
using EditClearance = std::function<bool(const KiCadFootprint&, const std::vector<KiCadSegment>&)>;
GuiCommand preview_pose(const KiCadPcb& board, std::uint64_t revision, std::string_view reference,
                        double delta_deg, Vec2 nudge_um, const EditClearance& clear, double clearance_um = 0);

}  // namespace kr
