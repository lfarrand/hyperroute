// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "kr/ai_engineering_workflows.hpp"
#include "kr/ai_spatial_tools.hpp"
#include "kr/gui_document.hpp"

namespace kr::gui_ai {
struct Engineering {
    ai_spatial::PowerStage stage;
    ai_spatial::Reference reference{{}, {}, 0, 1};
    ai_workflows::Design design;
    ai_workflows::Insertion insert;
    std::map<std::string, ai_workflows::Part> parts;
    std::optional<ai_workflows::InsertionPlan> plan;
    std::optional<ai_workflows::Review> review;
    std::optional<ai_workflows::RepairReport> repairs;
    std::map<std::string, GuiCommand> changes;
    std::string tool, result, detail, note, cli, focus, preview_hash;
    std::optional<std::string> project, rules;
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
    void draw(GuiDocument&, const std::function<void(const std::string&, bool)>& jump);
};
}
