// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#ifdef KR_TEST_RUNNER_BUTTONS
#include "gui_app.hpp"
#include "imgui_internal.h"
#include <fstream>
#include <random>

TEST_CASE("All Options runs a structured job and a saved request", "[gui_runner][job_spec]") {
    struct Context {
        ImGuiContext* ctx = ImGui::CreateContext();
        ~Context() { ImGui::DestroyContext(ctx); }
    } context;
    ImGui::GetIO().IniFilename = nullptr;
    kr::GuiApp app;
    app.initialize({}, {}, false);
    app.set_router_binary(KR_RUNNER_CLI);
    app.set_app_mode(kr::GuiAppMode::AllOptions);
    auto run = [&] {
        REQUIRE(app.trigger_run());
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (app.runner().is_running() && std::chrono::steady_clock::now() < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const auto snap = app.runner().snapshot();
        INFO(snap.status_detail);
        REQUIRE(snap.status == kr::GuiRunStatus::Finished);
        CHECK(snap.exit_code == kr::kExitOk);
        CHECK_FALSE(snap.lines.empty());
        return snap.job_result;
    };
    CHECK_FALSE(app.trigger_run());
    app.state().set_bool("version", true);
    REQUIRE(run());
    app.state().set_bool("view_only", true);
    CHECK_FALSE(run());  // The query must not add a job result file.
    CHECK(app.runner().snapshot().launch_args == app.runner().snapshot().executed_args);
    app.state().set_bool("view_only", false);
    app.state().set_bool("version", false);
    struct RequestFile {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
            ("kr-gui-request-" + std::to_string(std::random_device{}()) + ".json");
        ~RequestFile() {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    } file;
    kr::JobRequest job;
    job.args = {"--version"};
    REQUIRE((std::ofstream(file.path) << kr::serialize_job_request(job)).good());
    app.state().set_string("job_file", kr::gui_path_text(file.path));
    CHECK_FALSE(run());
    CHECK(std::filesystem::exists(file.path));
}

TEST_CASE("Quick Start exposes launch errors from both board buttons", "[gui_runner][gui_workspace]") {
    struct Context {
        ImGuiContext* ctx = ImGui::CreateContext();
        ~Context() { ImGui::DestroyContext(ctx); }
    } context;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1440, 920};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    kr::GuiApp app;
    app.initialize({}, {}, false);
    app.set_router_binary("missing-runner/does-not-exist");
    const auto frame = [&] {
        app.sync_theme();
        ImGui::NewFrame();
        app.render_frame();
        ImGui::Render();
    };
    frame();
    for (const char* label : {"Route Board", "Open WebGL 3D"}) {
        REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
        frame();
        frame();  // Let the toolbar auto-size before measuring its buttons.
        frame();
        ImGuiWindow* bar = nullptr;
        for (auto* child : context.ctx->Windows)
            if (child->Active && std::string_view(child->Name).find("##QuickBoardBar") != std::string_view::npos)
                bar = child;
        REQUIRE(bar);
        context.ctx->NavWindow = bar;
        context.ctx->NavId = bar->GetID(label);
        frame();
        REQUIRE(context.ctx->NavIdIsAlive);
        const auto pos = ImGui::WindowRectRelToAbs(bar, bar->NavRectRel[ImGuiNavLayer_Main]).GetCenter();
        io.AddMousePosEvent(pos.x, pos.y);
        frame();
        CAPTURE(label, pos.x, pos.y, bar->Pos.x, bar->Pos.y);
        REQUIRE(context.ctx->HoveredId == bar->GetID(label));
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        const auto run = app.runner().snapshot();
        CHECK(run.status == kr::GuiRunStatus::SpawnFailed);
        CHECK(run.status_detail.find("missing-runner") != std::string::npos);
        app.runner().clear_log();
    }
}
#else
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

#include "gui_runner.hpp"
#include "kr/cli.hpp"
#include "kr/gui_quick_view.hpp"

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using kr::GuiProcessRunner;
using kr::GuiRunStatus;
using kr::gui_path_text;

int runner_test_pid() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

struct Workspace {
    static fs::path unique_dir() {
        static std::atomic<std::uint64_t> seq{0};
        return fs::temp_directory_path() /
               ("kr runner " + std::to_string(runner_test_pid()) + "-" + std::to_string(++seq) + "-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    }
    fs::path dir = unique_dir();
    Workspace() { REQUIRE(fs::create_directory(dir)); }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

template<class Ready>
void await_runner(GuiProcessRunner& runner, Ready ready) {
    const auto limit = std::chrono::steady_clock::now() + 15s;
    while (runner.is_running() && !ready() && std::chrono::steady_clock::now() < limit)
        std::this_thread::sleep_for(10ms);
    INFO(runner.snapshot().status_detail);
    REQUIRE(ready());
}

kr::GuiRunSnapshot finish(GuiProcessRunner& runner) {
    await_runner(runner, [&] { return !runner.is_running(); });
    return runner.snapshot();
}

TEST_CASE("Runner resolves the CLI next to the executable", "[gui_runner]") {
    const fs::path cli(KR_RUNNER_CLI);
    CHECK(kr::gui_sibling_binary(cli.parent_path() / "hyperroute-gui") == cli);
    const auto bundle = fs::path("Test App.app") / "Contents" / "MacOS";
    CHECK(kr::gui_sibling_binary(bundle / "gui") == bundle / cli.filename());
    CHECK(kr::gui_find_hyperroute_binary(KR_RUNNER_CLI) == KR_RUNNER_CLI);
    CHECK(!kr::gui_find_hyperroute_binary().empty());
}

#ifndef _WIN32
template<std::errc Error>
void fail_link(const fs::path&, const fs::path&, std::error_code& ec) {
    ec = std::make_error_code(Error);
}

TEST_CASE("Quick Start copies every byte when the volume cannot make a hard link", "[gui_runner][publish]") {
    Workspace work;
    const auto staged = work.dir / "staged";
    const auto target = work.dir / "board";
    const auto data = std::string(70000, '\0') + "\xff\r\n";
    REQUIRE((std::ofstream(staged, std::ios::binary) << data).good());
    using enum std::errc;
    for (auto link : {fail_link<operation_not_permitted>, fail_link<operation_not_supported>,
                      fail_link<not_supported>, fail_link<cross_device_link>, fail_link<function_not_supported>}) {
        kr::detail::publish_routed_board(staged, target, *link);
        CHECK_FALSE(fs::equivalent(staged, target));
        CHECK(kr::read_job_file(target) == data);
        REQUIRE(fs::remove(target));
    }
}

TEST_CASE("Quick Start keeps existing files and removes failed copies", "[gui_runner][publish]") {
    Workspace work;
    const auto staged = work.dir / "staged";
    const auto target = work.dir / "board";
    const auto copy = [&](const fs::path& source) {
        kr::detail::publish_routed_board(source, target, fail_link<std::errc::operation_not_permitted>);
    };
    CHECK_THROWS_AS(copy(staged), fs::filesystem_error);
    CHECK_FALSE(fs::exists(target));
    CHECK_THROWS_AS(copy(work.dir), fs::filesystem_error);
    CHECK_FALSE(fs::exists(target));
    REQUIRE((std::ofstream(staged) << "new").good());
    CHECK_THROWS_AS(kr::detail::publish_routed_board(staged, target, fail_link<std::errc::file_exists>),
                    fs::filesystem_error);
    CHECK_FALSE(fs::exists(target));
    REQUIRE((std::ofstream(target) << "original").good());
    CHECK_THROWS_AS(copy(staged), fs::filesystem_error);
    CHECK(kr::read_job_file(target) == "original");
}

TEST_CASE("Quick Start uses a hard link when the volume supports it", "[gui_runner][publish]") {
    Workspace work;
    const auto staged = work.dir / "staged";
    const auto target = work.dir / "board";
    REQUIRE((std::ofstream(staged) << "routed").good());
    std::error_code ec;
    fs::create_hard_link(staged, work.dir / "probe", ec);
    if (ec) SKIP("The test directory does not permit hard links.");
    kr::detail::publish_routed_board(staged, target);
    CHECK(fs::equivalent(staged, target));
    CHECK_THROWS_AS(kr::detail::publish_routed_board(staged, target), fs::filesystem_error);
    CHECK(kr::read_job_file(target) == "routed");
}
#endif

TEST_CASE("Quick Start publishes once and never replaces a concurrent output", "[gui_runner][job_spec]") {
    Workspace work;
    const auto source = work.dir / u8"\u677f.DSN";
    const auto target = work.dir / u8"\u677f.ses";
    fs::copy_file(fs::path(KR_SOURCE_DIR) / "tests/fixtures/bypass/alternate.dsn", source);
    GuiProcessRunner runner;
    kr::JobRequest job;
    job.args = {"--input", gui_path_text(source), "--report", gui_path_text(target)};
    REQUIRE_FALSE(runner.start_job(KR_RUNNER_CLI, job, true));
    CHECK_FALSE(fs::exists(target));
    job.args = {"--input", gui_path_text(source), "--output", gui_path_text(target), "--threads", "1"};
    REQUIRE(runner.start_job(KR_RUNNER_CLI, job, true));
    const auto run = finish(runner);
    INFO(run.status_detail);
    REQUIRE(run.exit_code == kr::kExitOk);
    CHECK(run.route_input == job.args[1]);
    REQUIRE(run.launch_args.size() == 2);
    CHECK(run.launch_args.front() == "--job-file");
    CHECK(run.published_output == job.args[3]);
    REQUIRE(run.executed_args.size() == job.args.size());
    CHECK(run.executed_args[3] != job.args[3]);
    CHECK_FALSE(fs::exists(kr::gui_path(run.executed_args[3]).parent_path()));
    kr::GuiQuickBoardScene scene;
    std::string error;
    REQUIRE(kr::gui_load_quick_board_file(job.args[1], scene, error));
    REQUIRE(kr::gui_preview_session(scene, run.published_output, error));
    CHECK(scene.track_count > 0);

    // A file appeared after the name was selected. Even a successful CLI
    // must not clobber it at publication time.
    REQUIRE((std::ofstream(target) << "preserve").good());
    REQUIRE(runner.start_job(KR_RUNNER_CLI, job, true));
    auto blocked = finish(runner);
    CHECK(blocked.exit_code != kr::kExitOk);
    CHECK(blocked.published_output.empty());
    CHECK(kr::read_job_file(target) == "preserve");
    job.args[1] = gui_path_text(work.dir / "missing.dsn");
    REQUIRE(runner.start_job(KR_RUNNER_CLI, job, true));
    const auto failed = finish(runner);
    CHECK(failed.exit_code != kr::kExitOk);
    CHECK(failed.published_output.empty());
    CHECK(kr::read_job_file(target) == "preserve");
}

TEST_CASE("Runner passes Unicode input and output names to the CLI", "[gui_runner][unicode]") {
    Workspace work;
    const auto source = work.dir / u8"\u677f input.dsn";
    const auto session = work.dir / u8"\u7d50\u679c output.ses";
    const auto report = work.dir / u8"\u5831\u544a.json";
    fs::copy_file(fs::path(KR_SOURCE_DIR) / "tests/fixtures/bypass/alternate.dsn", source);
    GuiProcessRunner runner;
    CHECK(runner.snapshot().status == GuiRunStatus::Idle);
    REQUIRE(runner.start(KR_RUNNER_CLI, {"--input", gui_path_text(source.filename()),
        "--output", gui_path_text(session.filename()), "--report", gui_path_text(report.filename()),
        "--threads", "1"}, gui_path_text(work.dir)));
    const auto result = finish(runner);
    INFO(result.status_detail);
    CHECK(result.status == GuiRunStatus::Finished);
    REQUIRE(result.exit_code == kr::kExitOk);
    CHECK(fs::file_size(session) > 0);
    CHECK(fs::file_size(report) > 0);
}

TEST_CASE("Runner routes more than 40000 bytes of net names via a job file", "[gui_runner][job_spec]") {
    Workspace work;
    std::string nets = "/SIG";
    for (int i = 0; i < 1500; ++i) nets += ",unselected_long_signal_name_" + std::to_string(i);
    REQUIRE(nets.size() > 40000);
    GuiProcessRunner runner;
    REQUIRE(runner.start(KR_RUNNER_CLI, {"--input", KR_SOURCE_DIR "/tests/fixtures/bypass/alternate.dsn",
        "--only-nets", nets, "--output", "large.ses", "--threads", "1"}, gui_path_text(work.dir)));
    const auto run = finish(runner);
    INFO(run.status_detail);
    REQUIRE(run.status == GuiRunStatus::Finished);
    REQUIRE(run.exit_code == kr::kExitOk);
    REQUIRE(run.job_result);
    CHECK(run.job_result->status == kr::JobStatus::Ok);
    CHECK(run.job_result->exit_code == kr::kExitOk);
    CHECK(run.job_result->artifacts.at("session") == "large.ses");
    CHECK(kr::read_job_file(work.dir / "large.ses").find("/SIG") != std::string::npos);
    CHECK_FALSE(run.lines.empty());
    runner.clear_log();
    CHECK_FALSE(runner.snapshot().job_result);
}

TEST_CASE("Runner reads Unicode job and result paths and keeps caller files", "[gui_runner][job_spec][unicode]") {
    Workspace work;
    const auto dir = work.dir / u8"\u677f space";
    REQUIRE(fs::create_directory(dir));
    const auto file = work.dir / u8"\u4f5c\u696d.json";
    const auto source = dir / u8"\u677f.dsn";
    const auto session = dir / u8"\u7d50\u679c.ses";
    const auto report = dir / u8"\u5831\u544a.json";
    const auto result = dir / u8"\u5b8c\u4e86.json";
    fs::copy_file(fs::path(KR_SOURCE_DIR) / "tests/fixtures/bypass/alternate.dsn", source);
    kr::JobRequest job;
    job.request_id = gui_path_text(file.filename());
    job.revision = 17;
    job.working_dir = gui_path_text(dir.filename());
    job.result_path = gui_path_text(result.filename());
    job.args = {"--input", gui_path_text(source.filename()), "--output", gui_path_text(session.filename()),
                "--report", gui_path_text(report.filename()), "--threads", "1"};
    const auto bytes = kr::serialize_job_request(job);
    REQUIRE((std::ofstream(file, std::ios::binary) << bytes).good());
    GuiProcessRunner runner;
    REQUIRE(runner.start(KR_RUNNER_CLI, {"--job-file", gui_path_text(file.filename())}, gui_path_text(work.dir)));
    const auto run = finish(runner);
    INFO(run.status_detail);
    REQUIRE(run.exit_code == kr::kExitOk);
    REQUIRE(run.job_result);
    CHECK(*run.job_result == kr::parse_job_result(kr::read_job_file(result)));
    CHECK(run.job_result->request_id == job.request_id);
    CHECK(run.job_result->revision == job.revision);
    CHECK(run.job_result->artifacts.at("session") == gui_path_text(session.filename()));
    CHECK(run.job_result->artifacts.at("report") == gui_path_text(report.filename()));
    CHECK(fs::file_size(session) > 0);
    CHECK(fs::file_size(report) > 0);
    CHECK(kr::read_job_file(file) == bytes);
    CHECK_FALSE(runner.start(KR_RUNNER_CLI, {"--job-file", gui_path_text(file)}, gui_path_text(work.dir)));
    CHECK_FALSE(runner.snapshot().job_result);
}

TEST_CASE("Runner preserves structured failures and detects missing results", "[gui_runner][job_spec]") {
    GuiProcessRunner runner;
    kr::JobRequest job;
    job.args = {"--invalid-option-for-job"};
    REQUIRE(runner.start_job(KR_RUNNER_CLI, job));
    const auto run = finish(runner);
    REQUIRE(run.job_result);
    CHECK(run.exit_code == kr::kExitUsage);
    CHECK(run.job_result->status == kr::JobStatus::UsageError);
    CHECK_FALSE(run.lines.empty());
    job.args = {"--version"};
    REQUIRE(runner.start_job(KR_RUNNER_CLI, job));
    CHECK(finish(runner).exit_code == kr::kExitOk);
    job.args = {"--job-file", "other.json"};
    CHECK_FALSE(runner.start_job(KR_RUNNER_CLI, job));
    CHECK(runner.snapshot().status == GuiRunStatus::SpawnFailed);
#ifdef KR_RUNNER_PYTHON
    job.args = {"--version"};
    REQUIRE(runner.start_job(KR_RUNNER_PYTHON, job));
    const auto missing = finish(runner);
    CHECK_FALSE(missing.job_result);
    CHECK(missing.status_detail.starts_with("Invalid job result"));
#endif
}

TEST_CASE("Quick Route runs the native command and protects its input", "[gui_runner][gui_quick_view][unicode]") {
    Workspace work;
    const auto board = work.dir / u8"\u677f \U0001f4a1.kicad_pcb";
    const auto output = work.dir / u8"\u677f \U0001f4a1.routed.kicad_pcb";
    const std::string pcb = R"pcb((kicad_pcb (version 20240108) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
 (net 0 "") (net 1 "N")
 (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
 (footprint "R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "N"))
  (pad "2" smd rect (at 6 0) (size 1 1) (layers "F.Cu") (net 1 "N")))))pcb";
    std::ofstream(board, std::ios::binary) << pcb;
    kr::GuiOptionState state;
    kr::GuiQuickBoardScene scene;
    kr::GuiLayerFilter filter;
    kr::GuiQuickBoardSync sync;
    REQUIRE(kr::gui_quick_open_board(gui_path_text(board), state, scene, filter, sync));
    CHECK(scene.file_name == gui_path_text(board.filename()));
    std::vector<std::string> args;
    std::string error;
    REQUIRE(kr::gui_quick_build_route_args(state, scene, sync, args, error));
    CHECK(args == std::vector<std::string>{"--pcb-in", gui_path_text(board),
        "--pcb-out", gui_path_text(output), "--autoroute", "--progress"});

    GuiProcessRunner runner;
    REQUIRE(runner.start(KR_RUNNER_CLI, {"--board-facts", gui_path_text(board)}));
    const auto facts = finish(runner);
    REQUIRE(facts.exit_code == kr::kExitOk);
    REQUIRE_FALSE(facts.lines.empty());
    CHECK(facts.lines.front().starts_with("outline items=1 "));
    REQUIRE(runner.start(KR_RUNNER_CLI, args));
    const auto run = finish(runner);
    INFO(run.status_detail);
    REQUIRE(run.status == GuiRunStatus::Finished);
    REQUIRE(run.exit_code == kr::kExitOk);
    REQUIRE(kr::gui_load_quick_board_file(gui_path_text(output), scene, error));
    REQUIRE(kr::gui_quick_open_board(gui_path_text(board), state, scene, filter, sync));
    std::ifstream original(board, std::ios::binary);
    CHECK(std::string(std::istreambuf_iterator<char>(original), {}) == pcb);
    original.close();
    for (const auto& alias : {work.dir / "." / board.filename(), work.dir}) {
        state.set_string("pcb_out", gui_path_text(alias));
        CHECK_FALSE(kr::gui_quick_build_route_args(state, scene, sync, args, error));
        CHECK(args.empty());
        CHECK_FALSE(error.empty());
    }
    fs::remove(board);
    CHECK_FALSE(kr::gui_quick_build_route_args(state, scene, sync, args, error));
    CHECK(error.find("displayed board") != std::string::npos);
}

TEST_CASE("Runner distinguishes launch errors from CLI errors and can restart", "[gui_runner]") {
    Workspace work;
    GuiProcessRunner runner;
    for (const auto& path : {work.dir / "missing", work.dir / "missing directory"}) {
        const bool bad_dir = path.filename() == "missing directory";
        CHECK_FALSE(runner.start(bad_dir ? KR_RUNNER_CLI : gui_path_text(path), {"--version"},
                                 bad_dir ? gui_path_text(path) : ""));
        const auto failed = runner.snapshot();
        CHECK(failed.status == GuiRunStatus::SpawnFailed);
        CHECK_FALSE(runner.is_running());
        CHECK(failed.status_detail.find("Cannot start") != std::string::npos);
        REQUIRE_FALSE(failed.lines.empty());
        CHECK(failed.lines.back() == failed.status_detail);
    }
    REQUIRE(runner.start(KR_RUNNER_CLI, {"--unknown-runner-option"}));
    const auto result = finish(runner);
    CHECK(result.exit_code == kr::kExitUsage);
    CHECK(result.status == GuiRunStatus::Finished);
    CHECK(result.status_detail.find("unknown option '--unknown-runner-option'") != std::string::npos);
    runner.clear_log();
    CHECK(runner.snapshot().lines.empty());
    CHECK(runner.snapshot().status == GuiRunStatus::Idle);

    // A bare tool name must still use PATH with an explicit application path.
#ifdef _WIN32
    REQUIRE(runner.start("cmd.exe", {"/d", "/c", "exit 7"}));
#else
    REQUIRE(runner.start("sh", {"-c", "exit 7"}));
#endif
    const auto quiet = finish(runner);
    CHECK(quiet.exit_code == 7);
    CHECK(quiet.status_detail == "Exited with code 7");
}

#ifdef KR_RUNNER_PYTHON
#ifdef __linux__
TEST_CASE("Runner drains a late writer and ignores stop after the child exits", "[gui_runner]") {
    Workspace work;
    GuiProcessRunner runner;
    REQUIRE(runner.start(KR_RUNNER_PYTHON, {"-c", R"py(import os, time
print(os.getpid(), flush=True)
while not os.path.exists('exit'):
    time.sleep(0.01)
)py"}, gui_path_text(work.dir)));
    await_runner(runner, [&] { return !runner.snapshot().lines.empty(); });
    const auto pid = runner.snapshot().lines.front();
    REQUIRE(pid.find_first_not_of("0123456789") == std::string::npos);
    const auto proc = fs::path("/proc") / pid;
    // Keep an extra pipe reference outside the process group. The direct
    // child's /proc entry disappears only after the worker reaps it.
    std::fstream writer(proc / "fd/1", std::ios::in | std::ios::out);
    REQUIRE(writer.good());
    std::ofstream(work.dir / "exit").close();
    await_runner(runner, [&] { return !fs::exists(proc); });
    REQUIRE(runner.is_running());
    runner.stop();
    writer << "final output";
    writer.close();
    REQUIRE(writer.good());
    const auto result = finish(runner);
    CHECK(result.status == GuiRunStatus::Finished);
    CHECK(result.exit_code == 0);
    CHECK(result.lines == std::vector<std::string>{pid, "final output"});
}
#endif

TEST_CASE("Runner redirects stdin and preserves argument boundaries", "[gui_runner]") {
    GuiProcessRunner runner;
    REQUIRE(runner.start(KR_RUNNER_PYTHON, {"-c",
        "import sys; print(sys.stdin.read() == ''); print(len(sys.argv)); print(*sys.argv[1:], sep='|')",
        "", "two words\\", "a\\\"b"}));
    const auto result = finish(runner);
    CHECK(result.exit_code == 0);
    CHECK(result.lines == std::vector<std::string>{"True", "4", "|two words\\|a\\\"b"});
}

#ifdef _WIN32
TEST_CASE("Runner excludes unrelated inheritable handles", "[gui_runner]") {
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const std::unique_ptr<void, decltype(&CloseHandle)> event(
        CreateEventW(&sa, TRUE, FALSE, nullptr), CloseHandle);
    REQUIRE(event != nullptr);
    GuiProcessRunner runner;
    REQUIRE(runner.start(KR_RUNNER_PYTHON, {"-c",
        "import ctypes,sys; ctypes.windll.kernel32.SetEvent(ctypes.c_void_p(int(sys.argv[1])))",
        std::to_string(reinterpret_cast<std::uintptr_t>(event.get()))}));
    CHECK(finish(runner).exit_code == 0);
    CHECK(WaitForSingleObject(event.get(), 0) == WAIT_TIMEOUT);
}
#endif

TEST_CASE("Runner bounds complete lines and unterminated output", "[gui_runner]") {
    GuiProcessRunner runner;
    REQUIRE(runner.start(KR_RUNNER_PYTHON, {"-c", "for i in range(5000): print(i)"}));
    const auto short_lines = finish(runner);
    REQUIRE(short_lines.lines.size() == 4000);
    CHECK(short_lines.lines.front() == "1000");
    CHECK(short_lines.lines.back() == "4999");

    REQUIRE(runner.start(KR_RUNNER_PYTHON, {"-c", R"py(import sys
for i in range(200): print('x' * 8192)
print('http://127.0.0.1:1234/ (ready)')
sys.stdout.write('y' * 2000000)
)py"}));
    const auto result = finish(runner);
    REQUIRE(result.exit_code == 0);
    REQUIRE_FALSE(result.lines.empty());
    CHECK(result.live_viewer_url == "http://127.0.0.1:1234/");
    std::size_t bytes = 0;
    for (const auto& line : result.lines) bytes += line.size();
    CHECK(bytes <= 1024 * 1024);
    CHECK(result.lines.back().size() == 16 * 1024);
    CHECK(result.lines.back().ends_with(" [truncated]"));
}

TEST_CASE("Runner stops the entire process tree on cancel and shutdown", "[gui_runner]") {
    Workspace work;
    // The grandchild holds an exclusive file lock, ignores TERM and retains
    // stdout. Reacquiring the lock proves that closing the pipe alone cannot pass.
    const std::string lock = R"py(import os, signal, time
f = open('held', 'a+b')
if os.name == 'nt':
    import msvcrt
    msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
else:
    import fcntl
    fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
)py";
    const auto grandchild = lock + "signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
                                   "print('ready', flush=True)\ntime.sleep(30)";
    const auto cwd = gui_path_text(work.dir);
    const auto exercise = [&](bool cancel) {
        GuiProcessRunner runner;
        REQUIRE(runner.start(KR_RUNNER_PYTHON, {"-c",
            "import subprocess,sys; subprocess.run([sys.executable,'-c',sys.argv[1]],check=True)",
            grandchild}, cwd));
        await_runner(runner, [&] { return runner.snapshot().lines == std::vector<std::string>{"ready"}; });
        CHECK_FALSE(runner.start(KR_RUNNER_CLI, {"--version"}));
        runner.clear_log();
        CHECK(runner.snapshot().status == GuiRunStatus::Running);
        if (cancel) {
            runner.stop();
            CHECK(finish(runner).status == GuiRunStatus::Cancelled);
        }
    };
    for (const bool cancel : {true, false}) {
        exercise(cancel);
        GuiProcessRunner probe;
        REQUIRE(probe.start(KR_RUNNER_PYTHON, {"-c", lock}, cwd));
        CHECK(finish(probe).exit_code == 0);
    }
#ifdef _WIN32
    // The launcher exits normally. Its child holds the file but neither
    // output handle, so EOF alone cannot prove the job is empty.
    GuiProcessRunner launcher;
    REQUIRE(launcher.start(KR_RUNNER_PYTHON, {"-c", R"py(import os, subprocess, sys
p = subprocess.Popen([sys.executable, '-c', sys.argv[1]], stdout=subprocess.PIPE,
                     stderr=subprocess.DEVNULL, text=True)
print(p.stdout.readline().strip(), flush=True)
os._exit(0)
)py", grandchild}, cwd));
    const auto result = finish(launcher);
    HANDLE file = INVALID_HANDLE_VALUE;
    DWORD last_error = ERROR_SUCCESS;
    const auto unlock_limit = std::chrono::steady_clock::now() + 500ms;
    for (;;) {
        file = CreateFileW((work.dir / "held").c_str(), GENERIC_WRITE, 0,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) break;
        last_error = GetLastError();
        if ((last_error != ERROR_SHARING_VIOLATION && last_error != ERROR_ACCESS_DENIED) ||
            std::chrono::steady_clock::now() >= unlock_limit) {
            break;
        }
        std::this_thread::sleep_for(10ms);
    }
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    INFO("CreateFileW last_error=" << last_error);
    CHECK(file != INVALID_HANDLE_VALUE);
    CHECK(result.lines == std::vector<std::string>{"ready"});
    CHECK(result.exit_code == 0);
    CHECK(result.status == GuiRunStatus::Finished);
#endif
}
#endif
}  // namespace
#endif
