// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_schematic_view.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/gui_theme.hpp"

namespace kr {

void draw_cross_probe(GuiCrossProbe& probe, const GuiThemeTokens& theme);

class GuiSchematicView {
public:
    void render(const GuiThemeTokens& theme);
    bool dirty() const { return editor_.dirty(); }
    void request_close() { closing_ = true; }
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
    template<class F> void attempt(F action) {
        try {
            error_.clear();
            action();
        } catch (const std::exception& e) {
            error_ = e.what();
        }
    }

    GuiSchematicEditor editor_;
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
