// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_onboarding_wizard.hpp"
#include "strict_json.hpp"
#include "gui_runner.hpp"

#include <catch2/catch_test_macros.hpp>
#include <random>
#include <stdexcept>

#ifdef KR_HAS_IMGUI
#include "imgui_internal.h"
#endif

namespace {
using Wizard = kr::GuiOnboardingWizard;
using Step = Wizard::Step;
using Entry = Wizard::Entry;
using Status = Wizard::Status;
namespace ai = kr::local_ai_manager;

TEST_CASE("First launch, resume, skip and Help obey the three step lifecycle", "[onboarding]") {
    Wizard w;
    CHECK(w.visible());
    w.back();
    w.finish();
    CHECK(w.step() == Step::Tools);
    CHECK_FALSE(w.completed());
    w.next();
    CHECK(w.step() == Step::Project);
    Wizard restored;
    std::string error;
    REQUIRE(restored.load_state_json(w.save_state_json(), error));
    CHECK(restored.visible());
    CHECK(restored.step() == Step::Project);
    restored.skip();
    restored.back();
    restored.next();
    restored.finish();
    REQUIRE(w.load_state_json(restored.save_state_json(), error));
    CHECK(w.step() == Step::Project);
    CHECK_FALSE(w.visible());
    CHECK(w.dismissed());
    w.reopen_from_help();
    CHECK(w.visible());
    CHECK(w.step() == Step::Tools);
    w.next();
    w.next();
    w.next();
    CHECK(w.step() == Step::Agents);
    w.back();
    CHECK(w.step() == Step::Project);
    w.next();
    w.finish();
    w.skip();
    CHECK_FALSE(w.dismissed());
    REQUIRE(restored.load_state_json(w.save_state_json(), error));
    CHECK(restored.completed());
    CHECK_FALSE(restored.visible());
    restored.reopen_from_help();
    CHECK(restored.visible());
    CHECK(restored.step() == Step::Tools);
}

TEST_CASE("Onboarding rejects malformed state atomically", "[onboarding]") {
    Wizard w;
    const auto initial = w.save_state_json();
    w.next();
    w.skip();
    const auto before = w.save_state_json();
    std::string error;
    const auto reject = [&](std::string state) {
        CAPTURE(state);
        CHECK_FALSE(w.load_state_json(state, error));
        CHECK_FALSE(error.empty());
        CHECK(w.save_state_json() == before);
    };
    reject("{}");
    reject(initial + "x");
    reject(std::string(256 * 1024 + 1, ' '));
    const auto replace = [&](std::string key, const std::string& replacement) {
        auto state = initial;
        reject(state.replace(state.find(key), key.size(), replacement));
    };
    replace("version\":1", "version\":2");
    replace("version\":1", "version\":1.0");
    replace("false", "true");
    replace("false", "0");
    replace("false", "false,\"completed\":false");
    replace("false", "false,\"extra\":null");
    replace("step\":1", "step\":0");
    replace("step\":1", "step\":4");
    replace("step\":1", "step\":1.5");
    replace("dismissed", "other");
    replace("\"\"", "null");
    replace("\"\"", R"("/p/)" "\\" R"(u0000.kicad_pcb")");
    replace("\"\"", R"("/p/)" "\\" R"(ud800.kicad_pcb")");
    replace("\"\"", "\"/p/\xc0\x80.kicad_pcb\"");
    replace("\"\"", R"("//server/share/p.kicad_pro")");
    Wizard done;
    done.next();
    done.next();
    done.finish();
    auto conflict = done.save_state_json();
    reject(conflict.replace(conflict.find("false"), 5, "true"));
}

TEST_CASE("Local probes are independent and side effects require an explicit action", "[onboarding]") {
    Wizard w;
    Wizard::Host host;
    int probes = 0, runs = 0, registrations = 0;
    host.kicad_version = [&] { ++probes; return "10.0.9"; };
    host.ngspice_version = []() -> std::string { throw std::runtime_error("Executable unavailable"); };
    host.devices = [] {
        Wizard::Devices d;
        d.hardware.ram_gb = 32;
        d.hardware.free_disk_gb = 100;
        d.hardware.avx2 = true;
        d.hardware.gpu_vendor = "integrated";
        d.npu = "available";
        return d;
    };
    host.installed_pack = [] { return "Bundled pack"; };
    host.self_test = [&] {
        ++runs;
        return ai::SelfTestReport{ai::Outcome::Pass, {{ai::Probe::Health, ai::Outcome::Pass, 1, {}}}};
    };
    host.ipc_status = [] { return Wizard::Check{Status::Attention, "Enable API"}; };
    host.register_ipc = [&] { ++registrations; return Wizard::Check{Status::Ready, "Registered"}; };
    w.probe(host);
    w.probe(host);
    w.register_plugin(host);
    CHECK(probes == 1);
    CHECK(runs == 0);
    CHECK(registrations == 0);
    const auto& c = w.checks();
    CHECK(c.kicad.status == Status::Ready);
    CHECK(c.ngspice.status == Status::Attention);
    CHECK(c.ngspice.detail == "Executable unavailable");
    CHECK(c.devices.detail.find("GPU integrated") != std::string::npos);
    CHECK(c.devices.detail.find("NPU available") != std::string::npos);
    CHECK(c.devices.detail.find("Fast") != std::string::npos);
    CHECK(c.pack.status == Status::Neutral);
    CHECK(c.ipc.status == Status::Attention);
    w.run_self_test(host);
    CHECK(c.self_test.status == Status::Attention);
    host.self_test = [] {
        return ai::SelfTestReport{ai::Outcome::Pass, {{ai::Probe::Health, ai::Outcome::Pass, 1, {}},
            {ai::Probe::Grounding, ai::Outcome::Pass, 1, {}}, {ai::Probe::Refusal, ai::Outcome::Pass, 1, {}}}};
    };
    w.run_self_test(host);
    CHECK(c.self_test.status == Status::Ready);
    w.next();
    w.next();
    w.run_self_test(host);
    CHECK(runs == 1);
    w.register_plugin(host);
    CHECK(registrations == 1);
    CHECK(c.ipc.status == Status::Ready);
    w.reopen_from_help();
    w.probe(host);
    CHECK(probes == 2);
    CHECK(c.self_test.status == Status::Neutral);
}

TEST_CASE("Missing tools, degraded inference and IPC failure never block offline routing", "[onboarding]") {
    Wizard w;
    Wizard::Host host;
    w.probe(host);
    CHECK(w.checks().kicad.status == Status::Neutral);
    CHECK(w.checks().devices.status == Status::Neutral);
    w.reopen_from_help();
    host.kicad_version = [] { return "9.0.8"; };
    host.ngspice_version = [] { return ""; };
    host.installed_pack = [] { return ""; };
    host.devices = [] { return Wizard::Devices{}; };
    host.self_test = [] {
        return ai::SelfTestReport{ai::Outcome::Degraded, {{ai::Probe::Health, ai::Outcome::Fail, 0, "No worker"}}};
    };
    host.register_ipc = []() -> Wizard::Check { throw std::runtime_error("Access denied"); };
    w.probe(host);
    CHECK(w.checks().kicad.status == Status::Attention);
    CHECK(w.checks().ngspice.status == Status::Neutral);
    CHECK(w.checks().pack.detail.find(".hrpack") != std::string::npos);
    CHECK(w.checks().devices.status == Status::Neutral);
    w.run_self_test(host);
    CHECK(w.checks().self_test.status == Status::Attention);
    host.self_test = [] { return ai::SelfTestReport{}; };
    w.run_self_test(host);
    CHECK(w.checks().self_test.status == Status::Attention);
    host.self_test = [] {
        return ai::SelfTestReport{ai::Outcome::Pass, {{ai::Probe::Health, ai::Outcome::Fail, 0, {}}}};
    };
    w.run_self_test(host);
    CHECK(w.checks().self_test.status == Status::Attention);
    w.next();
    CHECK_FALSE(w.choose(host, Entry::Open));
    w.next();
    w.register_plugin(host);
    CHECK(w.checks().ipc.detail == "Access denied");
    CHECK(w.mcp_config_json(host).empty());
    w.finish();
    CHECK(w.completed());
}

TEST_CASE("All project entries preserve the last valid selection on error or cancellation", "[onboarding]") {
    Wizard w;
    Wizard::Host host;
    const std::string path = "/projects/audio/filter.kicad_pcb";
    Entry received = Entry::Recent;
    host.choose_project = [&](Entry entry, std::string_view recent) {
        received = entry;
        CHECK(recent == (entry == Entry::Recent ? path : ""));
        return path;
    };
    CHECK_FALSE(w.choose(host, Entry::Open));
    w.next();
    for (auto entry : {Entry::Open, Entry::Import, Entry::Starter, Entry::Recent}) {
        CHECK(w.choose(host, entry, path));
        CHECK(received == entry);
    }
    CHECK_FALSE(w.choose(host, Entry::Recent, "//files/in.kicad_pro"));
    host.choose_project = [](Entry, std::string_view) { return std::nullopt; };
    CHECK_FALSE(w.choose(host, Entry::Open));
    CHECK(w.project_error().empty());
    host.choose_project = [](Entry, std::string_view) -> std::string { throw std::runtime_error("Import failed"); };
    CHECK_FALSE(w.choose(host, Entry::Import));
    CHECK(w.project_error() == "Import failed");
    for (auto invalid : {"file.kicad_pro", "https://host/p.kicad_pro", "/bad.txt", "/.kicad_pcb",
                         "/bad\n.kicad_pcb", R"(\\server\share\file.kicad_pro)"}) {
        host.choose_project = [invalid](Entry, std::string_view) { return invalid; };
        CHECK_FALSE(w.choose(host, Entry::Open));
        CHECK_FALSE(w.project_error().empty());
    }
    CHECK(w.project() == path);
    w.reopen_from_help();
    CHECK(w.project() == path);
}

TEST_CASE("MCP client config quotes each local argv value and retains compact read-only defaults", "[onboarding]") {
    Wizard w;
    Wizard::Host host;
    host.server_script = R"(D:\App Suite\tools\hyperroute_mcp_server.py)";
    host.python = R"(D:\App Suite\python.exe)";
    CHECK(w.mcp_config_json(host).empty());
    w.next();
    for (const std::string dir : {R"(D:\Boards & sensors\µ)", R"(/projects/a "quoted" β)"}) {
        const auto file = dir + (dir.front() == '/' ? "/" : "\\") + "Rx.KICAD_PRO";
        host.choose_project = [&](Entry, std::string_view) { return file; };
        REQUIRE(w.choose(host, Entry::Open));
        std::string error;
        Wizard restored;
        REQUIRE(restored.load_state_json(w.save_state_json(), error));
        CHECK(restored.project() == file);
        CHECK(restored.save_state_json() == w.save_state_json());
        kr::detail::JsonValue json;
        auto config = restored.mcp_config_json(host);
        REQUIRE(kr::detail::StrictJsonParser(config).parse(json, error));
        const auto& server = json.obj_val.at("mcpServers").obj_val.at("hyperroute").obj_val;
        REQUIRE(server.size() == 2);
        CHECK(server.at("command").str_val == host.python);
        const auto& args = server.at("args").arr_val;
        REQUIRE(args.size() == 8);
        CHECK(args[0].str_val == "-I");
        CHECK(args[1].str_val == "-S");
        CHECK(args[2].str_val == "-B");
        CHECK(args[3].str_val == host.server_script);
        CHECK(args[4].str_val == "--project");
        CHECK(args[5].str_val == dir);
        CHECK(args[6].str_val == "--compact");
        CHECK(args[7].str_val == "--read-only");
    }
    host.python = R"(\\remote\python.exe)";
    CHECK(w.mcp_config_json(host).empty());
    host.python = "python3";
    host.server_script = "/app/other.py";
    CHECK(w.mcp_config_json(host).empty());
    host.server_script = "relative.py";
    CHECK(w.mcp_config_json(host).empty());
}

TEST_CASE("Setup can copy a scoped read-only configuration before opening a board", "[onboarding]") {
    Wizard w;
    Wizard::Host host;
    host.server_script = "/app/tools/hyperroute_mcp_server.py";
    host.workspace = "/private/projects";
    CHECK(w.mcp_config_json(host).empty());
    host.python = "/usr/bin/python3";
    CHECK(w.mcp_config_json(host).find("\"--project\",\"/private/projects\"") != std::string::npos);
    for (const auto* dir : {"/", "/boards/..", "/./projects", "C:\\", "relative", "//share", "/a/https://site", "/a/$USER", "/a/%HOME%"}) {
        host.workspace = dir;
        CHECK(w.mcp_config_json(host).empty());
    }
}

TEST_CASE("A board at filesystem root cannot grant an agent the entire drive", "[onboarding]") {
    Wizard w;
    Wizard::Host host;
    host.server_script = "/app/tools/hyperroute_mcp_server.py";
    host.python = "/usr/bin/python3";
    w.next();
    for (auto file : {"/pcb.kicad_pcb", R"(D:\pcb.kicad_pro)", "/boards/../pcb.kicad_pcb",
                      R"(C:\design\..\pcb.kicad_pro)"}) {
        host.choose_project = [file](Entry, std::string_view) { return file; };
        REQUIRE(w.choose(host, Entry::Open));
        CHECK(w.mcp_config_json(host).empty());
    }
}

void set_probe(Wizard::Host& host, kr::GuiProcessRunner& probe) {
    const auto root = std::filesystem::path(KR_SOURCE_DIR);
    host.server_script = kr::gui_path_text(root / "tools/hyperroute_mcp_server.py");
    host.workspace = kr::gui_path_text(root / "tests/fixtures/release_jobset");
#ifdef _WIN32
    host.python = kr::gui_path_text(kr::gui_resolve_command("python.exe"));
#else
    host.python = kr::gui_path_text(kr::gui_resolve_command("python3"));
#endif
    host.mcp_probe = &probe;
}

void wait_for_probe(kr::GuiProcessRunner& probe) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (probe.is_running() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    REQUIRE_FALSE(probe.is_running());
}

TEST_CASE("CF-009 Step 3 requires a live read-only probe for this project", "[onboarding][CF-009]") {
    Wizard w;
    Wizard::Host host;
    kr::GuiProcessRunner probe;
    set_probe(host, probe);
    w.start_mcp(host);
    REQUIRE(probe.snapshot().status == kr::GuiRunStatus::Idle);
    w.next();
    w.next();
    w.start_mcp(host);
    wait_for_probe(probe);
    INFO(probe.snapshot().status_detail);
    REQUIRE_FALSE(w.mcp_config_json(host).empty());
    CHECK(w.poll_mcp(host) == w.mcp_config_json(host));
    CHECK(w.mcp_status().status == Status::Ready);
    CHECK(w.poll_mcp(host).empty());
    w.start_mcp(host);
    host.workspace += "/missing";
    wait_for_probe(probe);
    CHECK(w.poll_mcp(host).empty());
    CHECK(w.mcp_status().status == Status::Attention);
    w.start_mcp(host);
    wait_for_probe(probe);
    CHECK(w.poll_mcp(host).empty());
    CHECK(w.mcp_status().status == Status::Attention);
    host.python = host.workspace + "/missing-python";
    w.start_mcp(host);
    wait_for_probe(probe);
    CHECK(w.poll_mcp(host).empty());
    CHECK(w.mcp_status().status == Status::Attention);
    w.back();
    CHECK(w.mcp_status().detail.empty());
}

TEST_CASE("Both onboarding palettes meet AA contrast for normal text", "[onboarding]") {
    for (auto id : {kr::GuiThemeId::Dark, kr::GuiThemeId::Light}) {
        const auto t = kr::gui_theme_tokens(id);
        for (auto surface : {t.canvas_bg, t.card_bg, t.button_bg}) {
            CHECK(kr::gui_contrast_ratio(t.text_primary, surface) >= 4.5);
            CHECK(kr::gui_contrast_ratio(t.text_secondary, surface) >= 4.5);
        }
        CHECK(kr::gui_contrast_ratio(t.status_ok_fg, t.status_ok_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.status_warn_fg, t.status_warn_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.text_code, t.card_bg) >= 4.5);
        CHECK(kr::gui_contrast_ratio(t.accent_subtle_fg, t.canvas_bg) >= 4.5);
        for (auto accent : {t.accent_primary, t.accent_primary_hover, t.accent_primary_active})
            CHECK(kr::gui_contrast_ratio(t.text_on_accent, accent) >= 4.5);
    }
}

#ifdef KR_HAS_IMGUI
struct Frames {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    Wizard w;
    Wizard::Host host;
    kr::GuiThemeTokens theme = kr::gui_theme_tokens(kr::GuiThemeId::Dark);
    std::string clipboard;

    Frames() {
        ImGui::SetCurrentContext(context);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DisplaySize = {1024, 720};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        io.UserData = this;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext* ctx, const char* text) {
            static_cast<Frames*>(ctx->IO.UserData)->clipboard = text;
        };
    }

    ~Frames() {
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previous);
    }

    void frame() {
        ImGui::NewFrame();
        kr::draw_onboarding_wizard(w, host, theme);
        ImGui::Render();
    }
    void key(ImGuiKey k) {
        ImGui::GetIO().AddKeyEvent(k, true);
        frame();
        ImGui::GetIO().AddKeyEvent(k, false);
        frame();
        frame();
    }
    void click(ImVec2 p) {
        ImGui::GetIO().AddMousePosEvent(p.x, p.y);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    ImGuiWindow* modal() {
        auto* window = ImGui::FindWindowByName("HyperRoute setup###kr_onboarding");
        REQUIRE(window);
        REQUIRE(window->Active);
        return window;
    }
    ImGuiWindow* card() {
        auto* window = modal();
        REQUIRE(window->DC.ChildWindows.Size == 1);
        return window->DC.ChildWindows[0];
    }
    bool focused(const char* item) const {
        return context->NavWindow && context->NavId == context->NavWindow->GetID(item);
    }
    void tab_to(const char* item) {
        for (int i = 0; i < 10 && !focused(item); ++i) key(ImGuiKey_Tab);
        CAPTURE(item);
        REQUIRE(focused(item));
    }
};

TEST_CASE("913 setup opens both practice projects and resumes with the keyboard", "[onboarding][tutorial]") {
    Frames f;
    const auto root = std::filesystem::temp_directory_path() /
                      ("practice-" + std::to_string(std::random_device{}()));
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    f.host.tutorial_workspace = root;
    f.w.next();
    f.frame();
    f.frame();
    const auto press = [&](const char* button) {
        f.tab_to(button);
        f.key(ImGuiKey_Enter);
    };
    press("Build Your First Board");
    REQUIRE(f.w.tutorial());
    f.w.next();
    CHECK(f.w.step() == Step::Project);
    f.w.run_lesson(kr::GuiTutorialEngine::Action::Export);
    CHECK_FALSE(f.w.project_error().empty());
    CHECK(f.w.tutorial()->completed() == 0);
    for (int i = 0; i < 9; ++i) {
        REQUIRE(f.w.tutorial()->lesson());
        press(f.w.tutorial()->lesson()->button);
        CHECK(f.w.tutorial()->completed() == static_cast<std::size_t>(i + 1));
        if (i == 4) {
            const auto prefs = f.w.save_state_json();
            f.w = Wizard{};
            std::string error;
            REQUIRE(f.w.load_state_json(prefs, error));
            f.frame();
            REQUIRE(f.w.tutorial());
            CHECK(f.w.tutorial()->completed() == 5);
        }
    }
    CHECK_FALSE(f.w.tutorial()->lesson());
    press("Return to setup");
    REQUIRE_FALSE(f.w.tutorial());
    press("Offline SPICE Quick-Start");
    REQUIRE(f.w.tutorial());
    press("Load RC filter");
    press("Use native SPICE");
    press("Probe transient");
    CHECK(f.w.tutorial()->completed() == 3);
    const auto prefs = f.w.save_state_json();
    f.w.back();
    REQUIRE_FALSE(f.w.tutorial());
    std::string error;
    REQUIRE(f.w.load_state_json(prefs, error));
    f.frame();
    REQUIRE(f.w.tutorial());
    CHECK(f.w.tutorial()->completed() == 3);
    f.key(ImGuiKey_Escape);
    CHECK(f.w.dismissed());
    CHECK_FALSE(f.w.tutorial());
}

TEST_CASE("ImGui Tab crosses the card, Enter activates once and Escape dismisses", "[onboarding]") {
    Frames f;
    int tests = 0, probes = 0;
    f.host.kicad_version = [&] { ++probes; return "10.0.9"; };
    f.host.self_test = [&] { ++tests; return ai::SelfTestReport{}; };
    f.frame();
    f.frame();
    REQUIRE(f.focused("Next"));
    f.tab_to("Run local self-test");
    f.key(ImGuiKey_Enter);
    CHECK(tests == 1);
    f.tab_to("Next");
    f.key(ImGuiKey_Enter);
    REQUIRE(f.w.step() == Step::Project);
    f.tab_to("Back");
    f.key(ImGuiKey_Enter);
    CHECK(f.w.step() == Step::Tools);
    CHECK(probes == 1);
    f.key(ImGuiKey_Escape);
    CHECK(f.w.dismissed());
    CHECK(f.context->OpenPopupStack.empty());
    f.w.reopen_from_help();
    f.frame();
    f.frame();
    CHECK(probes == 2);
    f.tab_to("Skip");
    f.key(ImGuiKey_Enter);
    CHECK(f.w.dismissed());
}

TEST_CASE("ImGui opens a recent project, registers IPC, copies JSON and finishes", "[onboarding]") {
    Frames f;
    kr::GuiProcessRunner probe;
    set_probe(f.host, probe);
    const auto board = f.host.workspace + "/test.kicad_pcb";
    f.host.recent_projects = {board};
    f.host.choose_project = [&](Entry entry, std::string_view recent) {
        CHECK(entry == Entry::Recent);
        auto result = std::string(recent);
        f.host.recent_projects.clear();
        return result;
    };
    f.host.register_ipc = [] { return Wizard::Check{Status::Ready, "Registered"}; };
    f.frame();
    f.frame();
    f.key(ImGuiKey_Enter);
    REQUIRE(f.w.step() == Step::Project);
    f.tab_to("Start a design");
    f.key(ImGuiKey_Tab);
    f.key(ImGuiKey_Enter);
    REQUIRE(f.w.project() == board);
    REQUIRE(f.w.visible());
    f.tab_to("Next");
    f.key(ImGuiKey_Enter);
    REQUIRE(f.w.step() == Step::Agents);
    f.tab_to("Register plugin");
    f.key(ImGuiKey_Enter);
    CHECK(f.w.checks().ipc.status == Status::Ready);
    f.tab_to("Verify and copy configuration");
    f.key(ImGuiKey_Enter);
    wait_for_probe(probe);
    f.frame();
    CHECK_FALSE(f.clipboard.empty());
    CHECK(f.clipboard == f.w.mcp_config_json(f.host));
    f.tab_to("Open workspace");
    f.key(ImGuiKey_Enter);
    CHECK(f.w.completed());
    CHECK(f.context->OpenPopupStack.empty());
}

TEST_CASE("Modal and card stay inside both viewports and mouse clicks advance empty setup", "[onboarding]") {
    for (auto mode : {kr::GuiThemeId::Dark, kr::GuiThemeId::Light}) {
        for (auto size : {ImVec2(1024, 720), ImVec2(360, 320)}) {
            Frames f;
            f.theme = kr::gui_theme_tokens(mode);
            ImGui::GetIO().DisplaySize = size;
            for (int n = 1; n <= 3; ++n) {
                CAPTURE(n, size.x, size.y);
                f.frame();
                f.frame();
                REQUIRE(static_cast<int>(f.w.step()) == n);
                REQUIRE(ImGui::GetDrawData()->TotalVtxCount > 0);
                auto* modal = f.modal();
                auto* card = f.card();
                const auto bounds = modal->Rect();
                CHECK(bounds.Min.x >= f.theme.spacing_sm);
                CHECK(bounds.Min.y >= f.theme.spacing_sm);
                CHECK(bounds.Max.x <= size.x - f.theme.spacing_sm);
                CHECK(bounds.Max.y <= size.y - f.theme.spacing_sm);
                CHECK(card->Pos.x - bounds.Min.x >= f.theme.spacing_md);
                CHECK(card->WindowPadding.x >= f.theme.spacing_md);
                CHECK(card->WindowPadding.y >= f.theme.spacing_md);
                CHECK(card->Rect().Max.y + 40 <= bounds.Max.y);
                CHECK(modal->ScrollMax.y == 0);
                if (size.y > 600) CHECK(card->ScrollMax.y == 0);
                else CHECK(card->ScrollMax.y > 0);
                f.click({bounds.Max.x - 42, bounds.Max.y - 32});
            }
            CHECK(f.w.completed());
        }
    }
}
#endif

}  // namespace
