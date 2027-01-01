// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/ai_ghost_diff_preview.hpp"
#include "kr/gui_document.hpp"
#include "kr/gui_theme.hpp"

namespace kr {

class GuiEnclosureStudio;
class GuiSchematicEditor;
class GuiPcb;

// The three editors outlive this review. All actions run on the editor thread.
class GuiGhostReview {
public:
    GuiGhostReview(GuiDocument&, GuiSchematicEditor&, GuiEnclosureStudio&);
    ~GuiGhostReview();
    GuiGhostReview(GuiGhostReview&&) = delete;
    struct Inputs {
        GhostProject limits;
        std::array<std::string, 2> decks, loads;
        std::string paths;
    };
    Inputs& inputs() { return inputs_; }
    GhostDesign snapshot() const;
    void request(GhostDomain, std::string replacement);
    void check(const GhostEdit&, GhostProject, ai_provenance::ReviewTurn);
    const GhostDiffPreview* preview() const { return preview_.get(); }
    const std::string& message() const { return message_; }
    bool accept();
    bool reject();
    bool undo();
    // A canvas command owns only its pending review. Keep other reviews intact.
    bool available() const { return !busy_ && !edit_; }
    bool browsing() const { return browsing_; }
    void browse(const GhostEdit&);
    void configure();
    void sheet_overlay(Vec2 origin, double scale, GuiThemeId) const;
    bool sheet_active() const { return !browsing_ && edit_ && edit_->domain == GhostDomain::Schematic; }
    void draw(GuiThemeId, bool embedded = false);
    void overlay(const GuiPcb&, Vec2 origin, GuiThemeId) const;

private:
    GuiDocument& board_;
    GuiSchematicEditor& sheet_;
    GuiEnclosureStudio& studio_;
    ai_provenance::ReviewLedger ledger_;
    std::unique_ptr<GhostDiffPreview> preview_;
    std::optional<GhostEdit> edit_;
    std::unique_ptr<GuiEnclosureStudio> original_studio_;
    GhostProject project_;
    std::string message_;
    std::uint64_t board_revision_ = 0, sheet_revision_ = 0;
    Inputs inputs_;
    GhostProject canvas_project_;
    std::string canvas_base_;
    bool browsing_ = false, fixed_loads_ = false;
    double yaw_ = -.6;
    bool busy_ = false, show_before_ = true, show_after_ = true;
    bool same_source() const;
    bool current() const;
    void check_inputs();
    void evaluate(const GhostEdit&, GhostProject);
    void canvas(GuiThemeId);
};

} // namespace kr
