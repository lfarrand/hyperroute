// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once
#include "kr/hrpad_library.hpp"

#include <filesystem>

namespace kr {

// Horizontal radial intervals in nm. Reflect around the drill axis to draw
// the longitudinal section. Rows follow copper order, with schematic spacing.
enum class SectionMaterial { Land, Hole, Barrel, Antipad, Thermal, Route, Via, Mask, Paste };
struct SectionSpan {
    SectionMaterial material;
    double inner_nm, outer_nm;
};
struct PadstackView {
    std::vector<PadSection> layers;
    std::vector<std::vector<SectionSpan>> spans;
    double radius_nm{};
};
PadstackView padstack_view(const HrPad&);

class GuiPadstackEditor {
  public:
    explicit GuiPadstackEditor(HrPad pad, HrPadBoards boards = {}, HrPadRules rules = {},
                               std::vector<HrPad> others = {});
    const HrPad& draft() const { return history_[cursor_]; }
    const HrPadLibrary& library() const { return library_; }
    const std::optional<HrPadReview>& review() const { return review_; }
    void edit(HrPad pad);
    bool undo();
    bool redo();
    void preview();
    bool approve();
    bool rollback();
    void export_snapshot(const std::filesystem::path& directory) const;

  private:
    HrPadLibrary library_;
    std::vector<HrPad> history_;
    std::size_t cursor_{};
    std::optional<HrPadReview> review_;
    std::string id_;
};

// Native view state. Invalid intermediate form values never enter history.
struct PadstackPanel {
    bool open{};
    HrPad form{"post", 1, 500000, 20000,         50000,
               0,      0, 0,      FabFace::Back, std::vector<HrPadLayer>(2, {false, 1200000, 200000})};
    GuiPadstackEditor model{form};
    std::string inputs, output, message, pin{"1"};
    HrPadRules rules;
    int layer{};
    bool governance{};
    std::string release_directory, project_directories, model_index, audit_result;
    int report_format{};
    void load();
    void draw();
};
} // namespace kr
