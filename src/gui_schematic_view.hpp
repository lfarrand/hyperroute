// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>
#include "gui_command_bar.hpp"
#include "kr/gui_ghost_review.hpp"
#include "kr/gui_schematic_view.hpp"
#include "gui_daily_ergonomics_panel.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/gui_schematic_subsheet_nav.hpp"
#include "kr/gui_theme.hpp"
#include "kr/ai_schematic_copilot.hpp"

namespace kr {

namespace gui_ai { class VisualLasso; }
class GuiMatrixPanel;
void draw_cross_probe(GuiCrossProbe& probe, const GuiThemeTokens& theme,
                      gui_ai::VisualLasso* lasso = nullptr, const GuiSchematicEditor* editor = nullptr,
                      const GuiMatrixPanel* matrix = nullptr);

struct GuiSchematicCoach {
    SchematicIntent intent;
    SchematicAdvice advice;
    std::string question, answer, sheet, error, ref, pin, bus, rail, output;
    MeasurementFields measurements;
    PinIntent limits;
    PullUpIntent pull;
    double reference_v = 0;
    std::uint64_t revision = 0;
    void update(const GuiSchematicEditor&, bool ask = false);
    void draw(GuiSchematicEditor&, const std::function<void(std::string)>&);
};

class GuiSchematicView {
public:
    gui_ai::VisualLasso* lasso = nullptr;
    void render(const GuiThemeTokens& theme, bool docked = false);
    void open_file(const std::filesystem::path& path);
    void dock_properties() { if (!split_) inspector(); }
    std::function<void(std::string)> review_sheet;
    GuiCommandBar commands;
    GuiGhostReview* review = nullptr;
    bool review_visible = false;
    void set_matrix(GuiMatrixPanel* matrix) { matrix_ = matrix; }
    void open() { visible_ = focus_ = true; }
    void set_board(const GuiDocument* board) {
        board_ = board;
        editor_.set_project(board ? board->path() : std::filesystem::path{});
        split_ = false;
    }
    bool dirty() const { return editor_.dirty(); }
    void reload_after_checkout() {
        if (dirty() || editor_.path().empty()) return;
        request_ = Request::Reload;
        replace_document();
    }
    void request_close() { closing_ = true; }
    auto& editor() { return editor_; }
    const auto& editor() const { return editor_; }

private:
    using Tool = GuiSchematicEditor::Tool;
    enum class Request { None, New, Open, Reload, Discard };
    void activate(Tool tool);
    void toolbar();
    void drawer();
    void inspector();
    void edit_canvas(const GuiThemeTokens& theme);
    void dialogs();
    void save_document(bool save_as);
    void replace_document();
    void reset_view();
    bool docked_ = false;
    template<class F> void attempt(F action) {
        try {
            error_.clear();
            action();
        } catch (const std::exception& e) {
            error_ = e.what();
        }
    }

    GuiMatrixPanel* matrix_ = nullptr;
    bool visible_ = false;
    bool focus_ = false;
    int drawn_frame_ = -1;
    GuiSchematicEditor editor_;
    DailyEdits daily_;
    MeasurementFields geometry_;
    schematic::SubSheetNavigation subsheet_nav_;
    schematic::SubSheetDialog subsheet_dialog_;
    GuiSchematicCoach coach_;
    const GuiDocument* board_ = nullptr;
    GuiCrossProbe probe_;
    GuiSchematicEditor::Snap snap_;
    std::optional<schematic::Point> drag_;
    std::string search_, error_, sync_;
    Request request_ = Request::None;
    bool closing_ = false, split_ = false, drawer_open_ = true, inspect_ = true;
    bool box_ = false;
    GuiSchematicEditor::Object draft_;
    std::uint64_t revision_ = 0;
    int tab_ = -1;
};

}  // namespace kr
