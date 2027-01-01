// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_daily_ergonomics.hpp"

namespace kr {

struct GuiOptionSpec;
class GuiPcb;
class GuiSchematicEditor;

// Keep incomplete input separate from the last accepted value.
struct MeasurementFields {
    std::map<std::string, std::string> drafts;
    bool input(const char* label, double& value, std::string_view unit,
               const std::string& key = {}, bool whole = false);
    void integer(const char* label, int& value, std::string_view unit, const std::string& key = {});
    bool option(const GuiOptionSpec& spec, double& value);
    bool valid() const { return drafts.empty(); }
};

class DailyEdits {
public:
    void board(GuiDocument& document, GuiPcb& pcb);
    void schematic(GuiSchematicEditor& editor);
    bool rotating() const { return rotation_ != nullptr; }

private:
    void quick_place(GuiDocument* document, const GuiPcb* pcb, GuiSchematicEditor* editor);
    void edit_values(GuiDocument& document, const GuiPcb& pcb);
    void rotate(GuiDocument& document, GuiPcb& pcb);

    std::string input_, error_;
    double x_ = 0, y_ = 0;
    MeasurementFields coordinates_;
    std::vector<std::string> selection_;
    std::optional<ValueTabs> tabs_;
    std::unique_ptr<GuiRotationCard> rotation_;
    std::function<void(const GuiDesign&)> verify_;
    bool focus_ = false;
};

}  // namespace kr
