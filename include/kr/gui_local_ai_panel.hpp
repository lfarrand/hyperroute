// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_copilot_controller.hpp"
#include "kr/ai_autopilot_setup.hpp"
#include "kr/ai_datasheet_rag_bboxes.hpp"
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
namespace gui_ai { class VisualLasso; }
namespace ai_flm { class Provider; }

// Only the desktop host can supply trust roots and a confined worker.
// Neither project files nor a pack can authorize their own execution.
struct GuiPackPlan {
    ai_moe::Tier tier = ai_moe::Tier::MicroOnnx;
    ai_kv_quant::KvQuantType precision = ai_kv_quant::KvQuantType::FP16;
    bool flash = false;
    int cpu_layers = 0, minimum_cpu_layers = 0;
    ai_moe::OffloadPlan split{ai_moe::Status::InvalidHardware};
    std::optional<ai_kv_quant::KvFootprint> cache;
    void calculate(ai_moe::Hardware);
};

struct GuiLocalAiHost {
    std::shared_ptr<ai_kv_offload::Slot0Manager> slot;
    // Only the application can grant network access or confirm accelerator parity.
    bool network_enabled = false, flm_verified = false;
    // Set only for an active, supervised FastFlowLM session.
    std::shared_ptr<const ai_flm::Provider> flm;
    std::function<std::filesystem::path(bool public_key)> choose_file;
    std::function<std::string(std::string_view, std::uint64_t, std::size_t)> read_range;
    std::function<void(const GuiPackPlan&)> configure;
    local_ai_manager::VerifyEd25519 verify;
    local_ai_manager::Infer infer;
    std::filesystem::path worker_path, trusted_key;
    bool fixture_mode = false;
    std::function<std::vector<ai_coach::Prediction>(const ai_copilot::Board&)> predictions;
    std::function<ai_copilot::KvState(const ai_copilot::InferenceRequest&,
                       const std::function<void(std::string)>&)> stream;
};

struct GuiToolPill {
    std::string tool, arguments, phase;
    std::uint64_t start_ms = 0, elapsed_ms = 0;
    bool complete = false;
};

class GuiSchematicEditor;
class GuiGhostReview;
class GuiLocalAiPanel {
public:
    explicit GuiLocalAiPanel(GuiLocalAiHost host = {});
    ~GuiLocalAiPanel();
    void initialize(const std::filesystem::path& preferences, const std::filesystem::path& worker = {});
    void initialize_async(const std::filesystem::path& preferences, const std::filesystem::path& worker = {});
    void auto_setup();
    bool setup_busy() const;
    void import_async(const std::filesystem::path&);
    ai_autopilot::Gauges gauges() const;
    bool verified() const;
    bool has_warm_prefix() const;
    std::string selection_facts() const;
    std::string explain(const GuiPcb&, const GuiPcbObject&, const GuiPcbObject* peer = nullptr,
                        std::optional<double> load_a = {}) const;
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
    gui_ai::VisualLasso& lasso();
    void pins(const GuiPcb&, Vec2 origin);
    bool wants_board() const;
    void drop(std::filesystem::path path);
    std::shared_ptr<const datasheet_rag::Index> datasheet_index() const;
    bool open_citation(const datasheet_rag::CitationAnchor&);
    const datasheet_rag::CitationAnchor* citation_preview() const;

    // Same revision-bound actions as the visible cards.
    void invalidate_board();
    void sync(GuiDocument&, const GuiPcb&, const std::optional<BoardSearchHit>& = {});
    void index_project(const GuiDocument&, const GuiPcb&);
    void bind_review(GuiGhostReview&);
    bool widen(const GuiPcb&, std::size_t segment, double width_mm);
    void set_schematic(const GuiSchematicEditor&);
    const ai_copilot::Controller* transcript() const;
    const std::vector<GuiToolPill>& tools() const;
    bool follow(std::size_t citation, const GuiDocument&, GuiPcb&, std::optional<BoardSearchHit>&);
    std::size_t findings() const;
    bool hover(const GuiDocument&, std::optional<std::size_t> row);
    bool preview(GuiDocument&, const GuiPcb&, std::size_t row);
    bool apply(GuiDocument&);
    bool undo(GuiDocument&);
    std::string status() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace kr
