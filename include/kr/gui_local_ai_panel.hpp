// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_copilot_controller.hpp"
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
struct GuiLocalAiHost {
    local_ai_manager::VerifyEd25519 verify;
    local_ai_manager::Infer infer;
    std::filesystem::path worker_path, trusted_key;
    bool fixture_mode = false;
    ai_vlm::VlmCritiqueCallback critique;
    std::function<std::vector<ai_coach::Prediction>(const ai_copilot::Board&)> predictions;
    std::function<ai_copilot::KvState(const ai_copilot::InferenceRequest&,
                       const std::function<void(std::string)>&)> stream;
};

class GuiLocalAiPanel {
public:
    explicit GuiLocalAiPanel(GuiLocalAiHost host = {});
    ~GuiLocalAiPanel();
    void initialize(const std::filesystem::path& preferences, const std::filesystem::path& worker = {});
    bool verified() const;
    local_ai_manager::SelfTestReport self_test();
    bool install(const std::filesystem::path& file, bool experimental = false);
    void ask(std::string question);
    void stop();
    void poll();
    void toggle();
    bool open() const;
    float header_width() const;
    void header(float x, float y, GuiThemeId theme, bool compact = false);
    void render(GuiDocument&, GuiPcb&, std::optional<BoardSearchHit>&, GuiThemeId,
                float header_height, bool board_visible);
    bool canvas(GuiPcb&, Vec2 origin);
    void pins(const GuiPcb&, Vec2 origin);
    bool wants_board() const;
    void drop(std::filesystem::path path);

    // Same revision-bound actions as the visible cards.
    void sync(GuiDocument&, const GuiPcb&);
    const ai_copilot::Controller* transcript() const;
    bool follow(std::size_t citation, const GuiDocument&, GuiPcb&, std::optional<BoardSearchHit>&);
    std::size_t findings() const;
    bool preview(GuiDocument&, const GuiPcb&, std::size_t row);
    bool apply(GuiDocument&);
    bool undo(GuiDocument&);
    std::string status() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace kr
