// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once
#include "kr/ai_intent_watch.hpp"

#include "kr/ai_board_optimizer.hpp"
#include "kr/gui_document.hpp"
#include "kr/gui_theme.hpp"
#include "kr/net_stackup_preview.hpp"

namespace kr {

class GuiEnclosureStudio;
class GuiSchematicEditor;
class GuiPcb;
struct SpanWitness;
struct TeardropParityPreview;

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
    const SpanWitness* explanation() const;
    void explain(bool via, std::size_t index, std::uint64_t revision);
    void open_net(const std::string& net, std::optional<NetSweep> initial = {});
    bool review_net(const NetStackupPreview&);
    void request_optimization(pareto::Optimization = {});
    const auto& gallery() const { return gallery_; }
    void request(GhostDomain, std::string replacement, std::string requirement = {},
                 ai_design::MeasureIntent solver = {});
    std::uint64_t sheet_revision() const;
    std::string watch_sheet() const;
    const ai_design::IntentFix* verified_intent() const;
    void check(const GhostEdit&, GhostProject, ai_provenance::ReviewTurn);
    const GhostDiffPreview* preview() const { return preview_.get(); }
    const std::string& message() const { return message_; }
    const auto& replay() const { return replay_; }
    void scrub(int step);
    bool revise(const std::vector<std::string>& records);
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
    void teardrop_dialog();
    void preview_teardrops(std::string_view settings);
    void apply_teardrops();
    void clear_teardrops();
    const TeardropParityPreview* teardrop_preview() const { return drops_.get(); }
    void overlay(const GuiPcb&, Vec2 origin, GuiThemeId) const;

private:
    struct Explanation;
    std::unique_ptr<Explanation> explanation_;
    void draw_explanation();
    GuiDocument& board_;
    GuiSchematicEditor& sheet_;
    GuiEnclosureStudio& studio_;
    ai_provenance::ReviewLedger ledger_;
    std::unique_ptr<GhostDiffPreview> preview_;
    std::optional<GhostEdit> edit_;
    std::unique_ptr<GuiEnclosureStudio> original_studio_;
    GhostProject project_;
    std::string message_, intent_id_;
    ai_design::MeasureIntent solver_;
    std::optional<ai_design::IntentFix> intent_fix_;
    ai_design::IntentFix verify_intent() const;
    std::uint64_t board_revision_ = 0, sheet_revision_ = 0;
    Inputs inputs_;
    std::optional<NetStackupPreview> sweep_;
    NetSweep parameters_;
    void draw_net();
    std::unique_ptr<TeardropParityPreview> drops_;
    std::uint64_t drop_revision_ = 0;
    std::vector<std::vector<Vec2>> added_, removed_;
    std::string drop_settings_, drop_error_;
    bool drop_open_ = false;
    int drop_style_ = 0, drop_action_ = 0;
    GhostProject canvas_project_;
    std::string canvas_base_;
    bool browsing_ = false, fixed_loads_ = false;
    double yaw_ = -.6;
    bool busy_ = false, show_before_ = true, show_after_ = true;
    bool same_source() const;
    bool current() const;
    std::optional<pareto::Optimization> optimizer_;
    std::optional<pareto::Comparison> gallery_;
    std::optional<replay::NativeTimeline> replay_;
    int cursor_ = 0;
    bool dirty_ = false;
    std::vector<std::string> records_;
    bool ready() const;
    bool check_replay();
    void rebase_replay();
    void draw_replay(GuiThemeId);
    GhostProject limits() const;
    void compare();
    void draw_gallery();
    void check_inputs();
    void evaluate(const GhostEdit&, GhostProject);
    void canvas(GuiThemeId);
};

} // namespace kr
