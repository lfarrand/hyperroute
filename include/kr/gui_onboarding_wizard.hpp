// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_theme.hpp"
#include "kr/gui_tutorial_engine.hpp"
#include "kr/local_ai_model_manager.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef KR_HAS_IMGUI
struct ImFont;
#endif

namespace kr {

class GuiProcessRunner;

class GuiOnboardingWizard {
public:
    static constexpr int kKiCadMajor = 10;
    enum class Step { Tools = 1, Project, Agents };
    enum class Entry { Open, Import, Starter, Recent };
    enum class Status { Neutral, Ready, Attention };
    struct Check {
        Status status = Status::Neutral;
        std::string detail;
    };
    struct Devices {
        local_ai_manager::Hardware hardware;
        std::string npu;
    };

    // Supply local-only callbacks. Version probes return a bare version or an
    // empty string for a missing tool. Only probes run automatically.
    struct Host {
        std::function<std::string()> kicad_version, ngspice_version;
        std::function<void()> local_ai_setup;
        std::function<Devices()> devices;
        std::function<std::string()> installed_pack;
        std::function<local_ai_manager::SelfTestReport()> self_test;
        std::function<Check()> ipc_status, register_ipc;

        // Open/import/create locally and return the resulting absolute project
        // file path, or nullopt on cancel. Only Recent supplies an input path.
        std::function<std::optional<std::string>(Entry, std::string_view)> choose_project;
        std::vector<std::string> recent_projects;
        std::string workspace;
        std::filesystem::path tutorial_workspace;
        std::string server_script;  // Absolute path to the installed hyperroute_mcp_server.py
        std::string python;
        GuiProcessRunner* mcp_probe = nullptr;
    };

    bool visible() const { return !completed_ && !dismissed_; }
    bool completed() const { return completed_; }
    bool dismissed() const { return dismissed_; }
    Step step() const { return step_; }
    const std::string& project() const { return project_; }

    using Track = GuiTutorialEngine::Track;
    std::optional<Track> tutorial_track() const { return track_; }
    const GuiTutorialEngine* tutorial() const { return tutorial_ ? &*tutorial_ : nullptr; }
    void open_tutorial(const Host&, Track);
    void run_lesson(GuiTutorialEngine::Action, bool native = false);
    void leave_tutorial();

    void next();
    void back();
    void skip();
    void finish();
    void reopen_from_help();

    void probe(const Host&);
    void probe_versions(const Host&);
    void run_self_test(const Host&);
    bool choose(const Host&, Entry, std::string_view recent = {});
    void register_plugin(const Host&);

    struct Checks {
        Check kicad, ngspice, devices, pack, self_test, ipc;
    };
    const Checks& checks() const { return checks_; }
    const std::string& project_error() const { return project_error_; }

    std::string save_state_json() const;
    bool load_state_json(std::string_view json, std::string& error);
    // A selected project or a dedicated local workspace scopes the server.
    std::string mcp_config_json(const Host&) const;
    void start_mcp(const Host&);
    std::string poll_mcp(const Host&);
    const Check& mcp_status() const { return mcp_status_; }

private:
    Step step_ = Step::Tools;
    bool completed_ = false, dismissed_ = false, probed_ = false;
    std::string project_, project_error_;
    Checks checks_;
    Check mcp_status_;
    std::string pending_config_;
    std::optional<Track> track_;
    std::optional<GuiTutorialEngine> tutorial_;
};

#ifdef KR_HAS_IMGUI
// Call each frame with keyboard navigation enabled. Persist on state changes
// and dispatch routing on the transition to completed().
void draw_onboarding_wizard(GuiOnboardingWizard&, const GuiOnboardingWizard::Host&,
                            const GuiThemeTokens&, ImFont* title = nullptr, ImFont* bold = nullptr);
#endif

}  // namespace kr
