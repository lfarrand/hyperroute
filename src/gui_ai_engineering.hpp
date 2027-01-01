// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "gui_daily_ergonomics_panel.hpp"
#include "kr/ai_engineering_workflows.hpp"
#include "kr/ai_spatial_tools.hpp"
#include "kr/gui_document.hpp"
#include "kr/ai_watch_review_pack.hpp"
#include "kr/ai_routing_guidance.hpp"
#include <future>

namespace kr::gui_ai {
struct PlacementCards {
    PlacerBoard board;
    std::vector<AiRoutingGuidance::GhostMove> moves;
    std::uint64_t revision = 0, committed = 0;
    std::string preview_hash;
    std::size_t selected = 0;
    void suggest(const GuiSnapshot&, AiRoutingGuidance::PlacementProgress* = nullptr);
    void preview(GuiDocument&, std::size_t);
    bool apply(GuiDocument&);
    bool undo(GuiDocument&);
    void draw(GuiDocument&);
};

struct LiveWatch {
    AiWatchController controller;
    std::future<AiWatchController::Pass> task;
    WatchReport report;
    bool expanded = false, discard_pending = false;
    void tick(const GuiDocument&, std::uint64_t);
    void draw(std::uint64_t);
};

std::filesystem::path write_review(const DesignReviewInput&, const std::filesystem::path&);

struct Engineering {
    ai_spatial::PowerStage stage;
    ai_spatial::Reference reference{{}, {}, -1, -1};
    void select(const std::string& ref, const std::string& net, int layer, std::optional<Vec2> pad = {});
    std::optional<Vec2> selected_pad;
    std::string selected_ref, selected_net;
    ai_workflows::Design design;
    ai_workflows::Insertion insert;
    std::map<std::string, ai_workflows::Part> parts;
    std::optional<ai_workflows::InsertionPlan> plan;
    std::optional<ai_workflows::Review> review;
    // Geometry and coverage checks cannot certify electrical margins or lifecycle.
    struct BoardCheck {
        ai_workflows::Location at;
        std::string label, detail;
    };
    std::map<ai_workflows::Discipline, BoardCheck> checks;
    std::optional<ai_workflows::RepairReport> repairs;
    std::map<std::string, GuiCommand> changes;
    std::string tool, result, detail, note, cli, focus, preview_hash;
    std::optional<std::string> project, rules;
    MeasurementFields measurements;
    int input_mv = 0;
    bool verified = false, editing = false;
    std::uint64_t revision = 0, committed = 0;
    void reset(const GuiSnapshot&, const KiCadPcb&);
    static int action_for(std::string_view);
    void run(int action);
    void measure(int action);
    void describe(int action);
    void red_team();
    void unblock(const GuiSnapshot&);
    void preview_insert();
    bool stage_insert();
    void draw(GuiDocument&, const std::function<void(const std::string&, bool)>& jump,
              const std::function<void()>& live_review = {});
};
}
