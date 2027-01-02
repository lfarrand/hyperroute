// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "kr/ai_engineering_workflows.hpp"
#include "kr/ai_spatial_tools.hpp"
#include "kr/board_search.hpp"
#include "kr/gui_document.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/ai_watch_review_pack.hpp"
#include "kr/ai_routing_guidance.hpp"
#include <future>

namespace kr::gui_ai {

// Canonical digest of companion project/custom rules, distinguishing absent vs empty files.
std::string design_rules_sha256(const GuiDesign& design);
std::string design_rule_source(const GuiDesign& design);

// Run KiCad CLI refill and DRC on a private copy and return fault identities including
// rule type, item UUIDs, layer, and coordinates.
ai_workflows::RoutingState run_kicad_drc_check(const std::string& cli, const GuiDesign& design,
                                               const std::string& board_bytes);

struct CopperCheckReport {
    bool continuity_ok = false;
    bool exact_cpu_ok = false;
    std::string continuity_detail;
    std::string exact_cpu_detail;
};

// Verify copper_connected() preservation across all previously-connected nets and
// zero new exact CPU verify_routes() violations between before and after board bytes.
CopperCheckReport verify_exact_cpu_and_continuity(const GuiDesign& before_design,
                                                  const std::string& after_board_text);

// Compare before/after KiCad refill+DRC states by exact Fault identity (catching equal
// fault counts with different faults, missing refill, or rules-only changes).
bool compare_drc_by_fault_identity(const ai_repair::Evidence& before, const ai_repair::Evidence& after,
                                   std::string& detail);

struct PlacementCards {
    PlacerBoard board;
    std::vector<AiRoutingGuidance::GhostMove> moves;
    std::uint64_t revision = 0, committed = 0;
    std::string preview_hash, rules_hash;
    std::size_t selected = 0;
    void suggest(const GuiSnapshot&, AiRoutingGuidance::PlacementProgress* = nullptr);
    void preview(GuiDocument&, std::size_t);
    bool apply(GuiDocument&, bool view_only = false);
    bool undo(GuiDocument&);
    void draw(GuiDocument&, bool view_only = false);
};

struct LiveWatch {
    AiWatchController controller;
    std::future<AiWatchController::Pass> task;
    WatchReport report;
    bool expanded = false;
    void tick(const GuiDocument&, std::uint64_t);
    void draw(std::uint64_t);
};

std::filesystem::path write_review(const DesignReviewInput&, const std::filesystem::path&);

struct Engineering {
    ai_spatial::PowerStage stage;
    ai_spatial::Reference reference{{}, {}, 0, 1};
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
    std::string tool, result, detail, note, cli, focus, preview_hash, rules_hash, rule_source;
    std::string bound_signal_layer_name, bound_plane_layer_name, bound_endpoints;
    std::string ambiguity_prompt;
    std::vector<std::string> candidate_nets, candidate_planes;
    bool ambiguous = false, has_live_selection = false;
    std::optional<std::string> project, rules;
    int input_mv = 0;
    bool verified = false, editing = false;
    std::uint64_t revision = 0, committed = 0;
    void reset(const GuiSnapshot&, const KiCadPcb&);
    void bind_selection(const GuiPcb& view, const std::optional<BoardSearchHit>& hit,
                        const GuiDesign& current_design, const std::string& explicit_plane = {},
                        const std::string& explicit_net = {});
    static int action_for(std::string_view);
    void run(int action);
    void measure(int action);
    void describe(int action);
    void red_team();
    void unblock(const GuiSnapshot&);
    void preview_insert();
    bool stage_insert();
    void draw(GuiDocument&, const std::function<void(const std::string&, bool)>& jump,
              const std::function<void()>& live_review = {}, bool view_only = false);
};
}
