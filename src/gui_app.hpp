// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "gui_board_search.hpp"
#include "gui_desktop.hpp"
#include "gui_history_panel.hpp"
#include "gui_project_files_panel.hpp"
#include "gui_visual_time_machine.hpp"
#include "gui_hazard_explorer_panel.hpp"
#include "gui_padstack_editor.hpp"
#include "gui_daily_ergonomics_panel.hpp"
#include "gui_matrix_panel.hpp"
#include "gui_quick_canvas.hpp"
#include "gui_runner.hpp"
#include "gui_tdr.hpp"
#include "gui_thermal_figure_panel.hpp"
#include "gui_studio.hpp"
#include "gui_schematic_view.hpp"
#include "imgui.h"
#include "kr/gui_pcb.hpp"
#include "kr/keymap_presets.hpp"
#include "kr/gui_rule_lens.hpp"
#include "kr/gui_inspector.hpp"
#include "kr/gui_interactive_router.hpp"
#include "kr/scribble_trunk_router.hpp"
#include <future>
#ifdef KR_HAS_CONCURRENT_LAN
#include "kr/lan_corouting.hpp"
#endif
#include "kr/gui_enclosure_studio.hpp"
#include "kr/gui_fast_placement_panel.hpp"
#include "kr/gui_local_ai_panel.hpp"
#include "kr/gui_ghost_review.hpp"
#include "kr/gui_multiboard_systems_page.hpp"
#include "kr/gui_onboarding_wizard.hpp"
#include "kr/gui_order_check_panel.hpp"
#include "gui_output_job_panel.hpp"
#include "kr/gui_options.hpp"
#include "kr/gui_theme.hpp"

namespace kr {

namespace detail {
void draw_route_timing(ImDrawList& draw, ImVec2 origin, const GuiThemeTokens& tokens, const RouteTimingHud& hud);
GuiOnboardingWizard::Check ipc_check(bool install, const std::filesystem::path& resources,
                                     const std::filesystem::path& command, const std::filesystem::path& dest);
}

enum class GuiAppMode {
    QuickStart = 0,
    AllOptions = 1,
};

struct GuiFonts {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
    ImFont* title = nullptr;
    ImFont* mono = nullptr;
};

class GuiApp {
public:
    GuiApp();

    void initialize(const GuiFonts& fonts,
                    const std::string& prefs_path_override = {},
                    bool persist_prefs = true);

    // Apply current theme tokens and scale to ImGui style and invoke OS titlebar callback.
    void sync_theme(const std::function<void(GuiThemeId)>& on_theme_applied = nullptr);
    void set_fonts(const GuiFonts& fonts);
    void set_theme_mode(GuiThemeMode mode);
    void set_dpi_scale(float scale);
    void set_ui_zoom(float zoom, bool show_toast = false, bool persist = true);
    void step_ui_zoom(int steps, bool show_toast = true);
    void reset_ui_zoom(bool show_toast = true);
    float dpi_scale() const { return dpi_scale_; }
    float ui_zoom() const { return ui_zoom_; }
    float ui_scale() const { return dpi_scale_ * ui_zoom_; }
    GuiThemeId active_theme_id() const { return active_theme_id_; }
    const GuiThemeTokens& tokens() const { return tokens_; }

    // Programmatic helpers for automated self-test and screenshot capture.
    std::string font_paths() const {
        auto paths = quick_view_.scene.file_path + board_path_input_ + gui_path_text(schematic_.editor().path());
        for (const auto& path : prefs_.recent_inputs) paths += path;
        for (const auto& path : prefs_.recent_presets) paths += path;
        // Typing ASCII into a path field must not rebuild the font atlas.
        std::erase_if(paths, [](unsigned char c) { return c < 128; });
        return paths;
    }
    Keymap& keymap() { return keymap_; }
    GuiOptionState& state() { return state_; }
    const GuiTdr& tdr() const { return tdr_; }
    GuiThermalFigurePanel& thermal_figure() { return thermal_figure_; }
    const GuiThermalFigurePanel& thermal_figure() const { return thermal_figure_; }
    void show_local_board() { app_mode_ = GuiAppMode::AllOptions; board_view_ = true; }
    GuiCommandBar& commands() { return commands_; }
    GuiGhostReview& ghost() { return ghost_; }
    GuiLocalAiPanel& copilot() { return local_ai_; }
    GuiSchematicEditor& sheet() { return schematic_.editor(); }
    GuiEnclosureStudio& enclosure() { return enclosure_studio_; }
    const GuiMatrixPanel& matrix() const { return matrix_; }
    const GuiDocument& board_document() const { return document_; }
    const GuiPcb& pcb() const { return pcb_; }
    const GuiRulePreview* rule_preview() const { return rule_preview_.get(); }
    bool checking_rule() const { return rule_check_.valid(); }
    const std::string& document_error() const { return document_error_; }
    const auto& board_hit() const { return board_hit_; }
    GuiProcessRunner& runner() { return runner_; }
    GuiAppMode app_mode() const { return app_mode_; }
    void set_app_mode(GuiAppMode mode) { app_mode_ = mode; }
    void show_options() { app_mode_ = GuiAppMode::AllOptions; board_view_ = false; }
    void set_quick_split_mode(GuiQuickSplitMode mode) {
        quick_view_.split_mode = mode;
        quick_view_.needs_fit = true;
        quick_view_.layer_grid.needs_fit = true;
    }
    bool open_quick_board(const std::string& path);
    const std::string& board_error() const { return quick_view_.sync.load_error; }
    const std::string& layer_error() const { return layer_error_; }
    bool show_xray(const std::string& net);
    XrayCanvas& xray() { return quick_view_.xray; }
    std::string take_pending_export_png();
    void notify_export_png_result(bool ok, const std::string& path, const std::string& error);
    void set_category(GuiCategory cat) { active_category_ = cat; }
    void set_search_query(const std::string& q) { search_query_ = q; }
    void set_show_advanced(bool adv) { show_advanced_ = adv; }
    void set_modified_only(bool mod) { modified_only_ = mod; }
    void set_router_binary(const std::string& bin) { router_binary_ = bin; }
    bool trigger_run();
    void open_order_check(const std::filesystem::path& folder = {});
    bool order_check_open() const { return show_order_check_; }
    void open_systems_page(const std::filesystem::path& folder = {});
    bool systems_page_open() const { return show_systems_page_; }
    void suppress_setup() { onboarding_wizard_.skip(); }
    void open_setup_wizard() { onboarding_wizard_.reopen_from_help(); }
    bool setup_wizard_open() const { return onboarding_wizard_.visible(); }
    void open_studio() { show_studio_ = true; }
    GuiStudio& studio() { return studio_; }
    void open_enclosure_studio() { show_enclosure_studio_ = true; }
    bool enclosure_studio_open() const { return show_enclosure_studio_; }
    void open_fast_placement();
    bool fast_placement_open() const { return show_fast_placement_; }

    // Render full window frame; fills the entire main viewport.
    void render_frame();
    void enable_desktop();
    void save_desktop();
    void open_desktop_file(const std::filesystem::path& path);
    GuiDesktop& desktop() { return desktop_; }
    bool confirm_close() {
        if (desktop_.enabled && (document_.dirty() || document_.preview())) {
            show_local_board();
            desktop_.focus = "Inspector";
            document_error_ = "Save or discard the board changes before you close the window.";
            return false;
        }
        if (!schematic_.dirty()) return true;
        if (desktop_.enabled) show_local_board();
        schematic_.request_close();
        return false;
    }

private:
    GuiDesktop desktop_;
    void desktop_menu();
    void desktop_windows();
    void desktop_explorer();
    void desktop_inspector();
    void desktop_projects();
    void desktop_list(bool nets);
    void save_prefs_if_enabled();
    float compute_quick_header_height(float width, int& rows) const;
    float compute_header_height(float width, float sidebar_w, bool& two_row) const;
    void render_quick_header_bar(float width, float header_h, int rows);
    void render_header_bar(float width, float header_h, float sidebar_w, bool two_row);
    bool keymap_blocked() const;
    void render_keymap_settings();
    void render_keymap(bool blocked);
    void run_keymap_command(std::string_view command);
    void render_sidebar(float width, float height);
    void sync_document_view(bool reset);
    void render_document();
    void render_board_search();
    void focus_board_hit(const BoardSearchIndex& index);
    bool matches_board_hit(const GuiPcbObject& obj) const;
    void render_pcb(float width, float height);
    void render_canvas(float width, float height);
    void render_layers(float width, float height);
    void render_inspector(float width, float height);
    void document_action(const std::function<void()>& action, bool reset = false);
    void render_workspace(float width, float height);
    void render_execution_dock(float width, float height);
    void render_option_row(const GuiOptionSpec& spec, bool has_error, const std::string& error_text);
    void render_import_cli_modal();
    struct StudioWindow {
        ImVec2 position{}, size{};
        bool begin(const char* title, bool& visible, ImVec2 initial, ImVec2 fraction);
    };
    StudioWindow order_window_, systems_window_, enclosure_window_, placement_window_;
    void render_order_check_window();
    void render_systems_window();
    void render_onboarding_wizard();
    void render_enclosure_window();
    void render_fast_placement_window();
    void draw_brand_icon(ImDrawList* dl, ImVec2 pos, float size) const;
    void draw_category_icon(ImDrawList* dl, GuiCategory cat, ImVec2 center, float radius, ImU32 color) const;
    bool draw_toggle_switch(const char* id, bool* value) const;

    Keymap keymap_{KeymapPreset::HyperRouteDefault, 1200,
#ifdef __APPLE__
                   true
#else
                   false
#endif
    };
    int previous_mods_ = 0;
    std::string keymap_message_;
    GuiFonts fonts_{};
    GuiAppMode app_mode_ = GuiAppMode::QuickStart;
    GuiQuickViewState quick_view_;
    bool thermal_lasso_ = false;
    std::string layer_error_;
    GuiOptionState state_;
    GuiDocument document_;
    GuiHistoryPanel history_panel_;
    GuiProjectFilesPanel project_files_;
    GuiVisualTimeMachine history_;
    DailyEdits daily_;
    MeasurementFields measurements_;
    GuiInspector inspector_{document_};
    std::string inspector_context_;
    void inspector_fields();
    void select_canvas_object(bool extend);
    void sync_tool_layer();
#ifdef KR_HAS_CONCURRENT_LAN
    void render_lan();
    void publish_route(const KiCadEditSet& edit);
    std::unique_ptr<lan::Host> lan_host_;
    std::unique_ptr<lan::Peer> lan_peer_;
    std::string lan_address_ = "127.0.0.1", lan_name_, lan_token_, lan_net_, lan_part_, lan_error_;
    int lan_port_ = 0, lan_undo_ = 1, lan_corners_[4] = {};
    bool lan_panel_ = false, lan_paused_ = false, lan_area_ = false;
    double lan_next_ = 0;
    lan::Point lan_cursor_;
    bool lan_unified_ = false, lan_inspect_ = false;
    GuiCrossProbe lan_probe_;
    std::string lan_digest_, lan_table_;
    int lan_action_ = 0, lan_um_ = 300, lan_xy_[2] = {};
    std::string lan_scope_, lan_target_, lan_value_;
#endif
    bool sync_quick_document(const std::string& path);
    bool opening_quick_board_ = false;
    GuiLocalAiPanel local_ai_;
    GuiOutputJobPanel output_job_;
    PadstackPanel padstack_panel_;
    std::unique_ptr<GuiOrderCheckPanel> order_check_;
    bool show_order_check_ = false;
    std::string order_check_error_;
    GuiMultiboardSystemsPage systems_page_;
    bool show_systems_page_ = false;
    std::string systems_page_error_;
    GuiOnboardingWizard onboarding_wizard_;
    GuiProcessRunner kicad_probe_, ngspice_probe_, mcp_probe_;
    double probe_deadline_ = 0;
    bool probing_tools_ = false;
    GuiStudio studio_;
    StudioWindow studio_window_;
    bool show_studio_ = false;
    GuiEnclosureStudio enclosure_studio_;
    bool show_enclosure_studio_ = false;
    GuiFastPlacementController fast_placement_;
    FastPlacementPanelState fast_placement_state_;
    std::uint64_t placement_revision_ = 0;
    bool show_fast_placement_ = false;
    std::string fast_placement_error_;
    GuiBoardSearch board_search_;
    GuiHazardExplorerPanel hazards_;
    std::string board_query_;
    std::uint64_t board_results_generation_ = 0;
    std::optional<BoardSearchHit> board_hit_;
    GuiMatrixPanel matrix_;
    GuiSchematicView schematic_;
    GuiGhostReview ghost_{document_, schematic_.editor(), enclosure_studio_};
    GuiCommandBar commands_;
    GuiPcb pcb_;
    GuiTdr tdr_;
    GuiThermalFigurePanel thermal_figure_;
    std::string rule_prompt_;
    std::future<GuiRulePreview> rule_check_;
    std::unique_ptr<GuiRulePreview> rule_preview_;
    std::optional<double> trace_load_;
    const GuiPcbObject* load_item_ = nullptr;
    void render_rules();
    bool routing_ = false, route_pair_ = false;
    bool trunk_mode_ = false;
    struct TrunkTool {
        GuiTrunkRouter router;
        bool sketch = false;
        double width_mm = 0;
        std::vector<CanvasTrunk> trunks;
        std::vector<RouteAnchor> starts;
        std::vector<Vec2> stroke;
        std::string layer, error;
    } trunk_;
    int route_mode_ = 0;
    int hdi_mode_ = 0;
    std::size_t hdi_to_ = 1;
    struct HdiPreview {
        std::size_t from, to;
        ViaStamp stamp;
    };
    std::optional<HdiPreview> hdi_preview_;
    CanvasRoute route_request_;
    std::optional<GuiInteractiveRouter> route_;
    std::string route_status_;
    bool board_view_ = false;
    std::string part_value_;
    std::string board_path_input_;
    std::string property_name_;
    std::string property_value_;
    std::string document_error_;
    GuiUserPrefs prefs_;
    std::string prefs_path_;
    bool persist_prefs_ = true;

    GuiThemeMode theme_mode_ = GuiThemeMode::Dark;
    GuiThemeId system_theme_ = GuiThemeId::Dark;
    GuiThemeId active_theme_id_ = GuiThemeId::Dark;
    GuiThemeTokens tokens_;
    float dpi_scale_ = 1.0f;
    float ui_zoom_ = kGuiZoomDefault;
    bool theme_dirty_ = true;

    GuiCategory active_category_ = GuiCategory::QuickStart;
    std::string search_query_;
    bool show_advanced_ = false;
    bool modified_only_ = false;
    bool focus_search_next_frame_ = false;
    std::string highlight_option_id_;

    std::string router_binary_;
    GuiShellStyle shell_style_ =
#ifdef _WIN32
        GuiShellStyle::PowerShell;
#else
        GuiShellStyle::Posix;
#endif
    float dock_height_ = 232.0f;
    bool auto_scroll_log_ = true;
    std::size_t last_log_count_ = 0;

    std::map<std::string, std::string> list_draft_inputs_;
    bool open_import_modal_ = false;
    std::string import_cli_buf_;
    std::vector<std::string> import_cli_errors_;

    std::string toast_message_;
    double toast_until_time_ = 0.0;
    std::string pending_export_png_path_;

    GuiProcessRunner runner_;
};

}  // namespace kr
