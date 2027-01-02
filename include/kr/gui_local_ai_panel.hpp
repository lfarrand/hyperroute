// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_copilot_controller.hpp"
#include "kr/ai_engineering_workflows.hpp"
#include "kr/ai_kv_offload_manager.hpp"
#include "kr/ai_kv_quant_planner.hpp"
#include "kr/ai_moe_offload_planner.hpp"
#include "kr/ai_ambient_coach.hpp"
#include "kr/ai_native_runtime.hpp"
#include "kr/ai_vlm_board_critique.hpp"
#include "kr/board_search.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_theme.hpp"
#include "kr/local_ai_model_manager.hpp"

namespace kr {

// Only the desktop host can supply trust roots and a confined worker.
// Neither project files nor a pack can authorize their own execution.
struct GuiPackPlan {
    ai_moe::Tier tier = ai_moe::Tier::MicroOnnx;
    ai_kv_quant::KvQuantType precision = ai_kv_quant::KvQuantType::FP16;
    bool flash = false;
    int cpu_layers = 0, minimum_cpu_layers = 0;
    ai_moe::OffloadPlan split{ai_moe::Status::InvalidHardware};
    std::optional<ai_kv_quant::KvFootprint> cache;
    void calculate(ai_moe::Hardware, bool parity);
};

struct GuiLocalAiProbe {
    std::string name;    // "isolation", "runtime", "pack_load", "known_answer", "missing_fact_refusal"
    std::string status;  // "pass", "fail", "unavailable", "fixture_only", "not_run"
    std::string detail;
};

struct GuiLocalAiRoleStatus {
    std::string role;    // "chat", "scorer", "vision"
    bool ready = false;
    bool fixture_only = false;
    std::string status;
    std::string detail;
};

struct GuiLocalAiReadiness {
    bool installed_host_evidence = false;
    bool fixture_only = false;
    bool chat_ready = false;
    bool scorer_ready = false;
    bool vision_ready = false;
    GuiLocalAiProbe isolation;
    GuiLocalAiProbe runtime;
    GuiLocalAiProbe pack_load;
    GuiLocalAiProbe known_answer;
    GuiLocalAiProbe missing_fact_refusal;
    GuiLocalAiRoleStatus chat_role;
    GuiLocalAiRoleStatus scorer_role;
    GuiLocalAiRoleStatus vision_role;
    std::vector<std::string> unavailable_features;  // Unbuilt Item 1025 pairs accounted for explicitly.
};

struct GuiRepairObject {
    std::string kind;
    std::size_t record_index = 0;
    std::string net;
    std::string layer;
    double x_mm = 0.0;
    double y_mm = 0.0;
};

struct GuiRepairCheckStatus {
    std::string name;    // "continuity", "exact_cpu", "kicad_drc", "dfm_hygiene", "erc", "si"
    std::string status;  // "pass", "fail", "unavailable", "inapplicable"
    std::string detail;
};

struct GuiRepairScope {
    std::string repair_name;
    bool supported = false;
    bool board_wide = false;
    bool consent_required = false;
    std::vector<GuiRepairObject> affected_objects;
    std::string explanation;
};

using GuiDrcVerifyCallback =
    std::function<ai_workflows::RoutingState(const GuiDesign&, const std::string& board_bytes)>;

struct GuiLocalAiHost {
    std::shared_ptr<ai_kv_offload::Slot0Manager> slot;
    std::function<bool(ai_moe::Tier)> q4_parity;
    std::function<void(const GuiPackPlan&)> configure;
    local_ai_manager::VerifyEd25519 verify;
    local_ai_manager::Infer infer;
    std::filesystem::path worker_path, trusted_key;
    bool fixture_mode = false;
    ai_vlm::VlmCritiqueCallback critique;
    std::function<std::vector<ai_coach::Prediction>(const ai_copilot::Board&)> predictions;
    std::function<ai_copilot::KvState(const ai_copilot::InferenceRequest&,
                       const std::function<void(std::string)>&)> stream;
    std::string kicad_cli;
    GuiDrcVerifyCallback drc_verify;
    std::function<bool()> recovery_available;
};

class GuiSchematicEditor;
class GuiLocalAiPanel {
public:
    explicit GuiLocalAiPanel(GuiLocalAiHost host = {});
    ~GuiLocalAiPanel();
    void initialize(const std::filesystem::path& preferences, const std::filesystem::path& worker = {});
    bool verified() const;
    GuiLocalAiReadiness readiness() const;
    void set_view_only(bool enabled);
    bool view_only() const;
    void invalidate(std::string reason = {});
    std::string active_pack() const;
    local_ai_manager::Hardware detected_hardware() const;
    std::string npu_summary() const;
    local_ai_manager::SelfTestReport self_test();
    bool install(const std::filesystem::path& file, bool experimental = false);
    void ask(std::string question);
    void stop();
    bool regenerate();
    void poll();
    void toggle();
    bool open() const;
    float header_width() const;
    void header(float x, float y, GuiThemeId theme, bool compact = false);
    void render(GuiDocument&, GuiPcb&, std::optional<BoardSearchHit>&, GuiThemeId,
                float header_height, bool board_visible);
    void focus_after_resize(GuiPcb&);
    bool canvas(GuiPcb&, Vec2 origin);
    void pins(const GuiPcb&, Vec2 origin);
    bool wants_board() const;
    void drop(std::filesystem::path path);

    // Same revision-bound actions as the visible cards.
    void sync(GuiDocument&, const GuiPcb&);
    void index_project(const GuiDocument&, const GuiPcb&);
    void set_schematic(const GuiSchematicEditor&);
    const ai_copilot::Controller* transcript() const;
    bool follow(std::size_t citation, const GuiDocument&, GuiPcb&, std::optional<BoardSearchHit>&);
    std::size_t findings() const;
    std::optional<GuiRepairScope> inspect_repair_scope(const GuiDocument&, const GuiPcb&, std::size_t row) const;
    bool preview(GuiDocument&, const GuiPcb&, std::size_t row, bool allow_board_wide = false);
    bool apply(GuiDocument&);
    bool undo(GuiDocument&);
    std::vector<GuiRepairCheckStatus> last_repair_checks() const;
    std::optional<std::string> last_repair_summary() const;
    bool run_engineering_tool(int action, const GuiDocument&, const GuiPcb&,
                              const std::optional<BoardSearchHit>&,
                              const std::string& explicit_plane = {},
                              const std::string& explicit_net = {});
    std::string engineering_result() const;
    bool engineering_ambiguous() const;
    std::string engineering_prompt() const;
    std::string status() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace kr
