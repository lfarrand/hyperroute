// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/daily_edit_ergonomics.hpp"
#include "kr/schematic_writer.hpp"

namespace kr {

struct QuickPlacement {
    enum class Kind { Resistor, Capacitor, Inductor };
    Kind kind;
    QuickPart part;          // Keep the entered text and the SI value.
    SchematicSymbol symbol;  // Set the final reference and position on placement.
};

// Report an invalid field with std::invalid_argument. The optional quick_place
// interface uses the same grammar.
QuickPlacement parse_quick_place(std::string_view specification);

// Keep the document open while the card exists. Each angle is relative to the
// original pose. Each arrow moves to the next grid line on the selected axis.
class GuiRotationCard {
public:
    enum class Arrow { Left, Right, Up, Down };

    GuiRotationCard(GuiDocument& document, std::string reference, double grid_um,
                    EditClearance clear, double clearance_um = 0);
    ~GuiRotationCard();
    GuiRotationCard(const GuiRotationCard&) = delete;
    GuiRotationCard& operator=(const GuiRotationCard&) = delete;

    void rotate(double theta_deg);
    void nudge(Arrow arrow);
    // Clear invalid input without losing the grid position or closing the card.
    void discard_preview();
    void cancel();
    void commit();

private:
    struct Source;
    void update(double theta_deg, Vec2 position);

    GuiDocument& document_;
    std::unique_ptr<Source> source_;
    std::weak_ptr<const GuiDesign> preview_;
    std::string reference_;
    double grid_um_;
    EditClearance clear_;
    double clearance_um_;
    double theta_deg_ = 0;
    Vec2 position_;
};

}  // namespace kr
