// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "gui_daily_ergonomics_panel.hpp"
#include "kr/ai_engineering_workflows.hpp"
#include "kr/ai_spatial_tools.hpp"
#include "kr/gui_document.hpp"
#include "kr/ai_watch_review_pack.hpp"
#include "kr/ai_routing_guidance.hpp"
#include <future>
#include "kr/gui_ghost_review.hpp"

namespace kr::gui_ai {
struct PlacementCards {
    PlacerBoard board;
    std::vector<AiRoutingGuidance::GhostMove> moves;
    std::uint64_t revision = 0;
    void suggest(const GuiSnapshot&, AiRoutingGuidance::PlacementProgress* = nullptr);
    std::string preview(const GuiDocument&, std::size_t) const;
    void draw(const GuiDocument&, GuiGhostReview&);
};

struct LiveWatch {
    AiWatchController controller;
    std::future<AiWatchController::Pass> task;
    WatchReport report;
    bool expanded = false, discard_pending = false;
    struct Check {
        ai_design::Revision revision;
        ai_design::IntentReport results;
        std::string error;
    };
    std::shared_ptr<Check> pending, checked, previous;
    std::filesystem::path board_path;
    std::uint64_t board_revision = 0, sheet_revision = 0, generation = 0;
    std::filesystem::file_time_type contract_time{}, firmware_time{}, sheet_time{}, safety_time{};
    GuiGhostReview* review = nullptr;
    ai_design::MeasureIntent solver;
    std::string id, sentence, object, value, status;
    int metric = 0;
    void tick(const GuiDocument&, std::uint64_t, GuiGhostReview* = nullptr);
    void card();
    void overlay(std::uint64_t now, float header_height) const;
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
    std::string tool, result, detail, note, cli;
    std::optional<std::string> project, rules;
    MeasurementFields measurements;
    int input_mv = 0;
    bool verified = false, editing = false;
    std::uint64_t revision = 0;
    void reset(const GuiSnapshot&, const KiCadPcb&);
    static int action_for(std::string_view);
    static const char* name(int action);
    void run(int action, const std::atomic_bool* cancel = nullptr);
    void measure(int action, const std::atomic_bool* cancel);
    void describe(int action);
    void red_team();
    void unblock(const GuiSnapshot&);
    void preview_insert();
    bool stage_insert();
    void draw(GuiDocument&, GuiGhostReview*, const std::function<void(const std::string&, bool)>& jump,
              const std::function<void()>& live_review = {}, const std::function<void(int)>& submit = {});
};
}
