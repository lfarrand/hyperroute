// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_git_sidebar.hpp"
#include "kr/gui_document.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <fstream>
#include <iterator>
#ifdef KR_TEST_PROJECT_PANEL
#include "gui_project_files_panel.hpp"
#include "imgui_internal.h"
#endif

namespace {
namespace fs = std::filesystem;
using namespace kr;

struct Files {
    fs::path root = krtest::create_test_directory(fs::canonical(fs::temp_directory_path()) / "kr project 914");
    ProjectGitSidebar git{root};
    GuiDocument document;
    const std::string board = "layout.kicad_pcb";
    const std::string blank = "(kicad_pcb (version 20260206) (generator pcbnew))\n";

    ~Files() {
        std::error_code ec;
        fs::remove_all(root, ec);
        CHECK_FALSE(ec);
    }
    void put(const fs::path& file, const std::string& data = "content") {
        fs::create_directories((root / file).parent_path());
        std::ofstream out(root / file, std::ios::binary);
        out << data;
        out.close();
        REQUIRE(out.good());
    }
    std::string get(const fs::path& file) const {
        std::ifstream in(root / file, std::ios::binary);
        REQUIRE(in.good());
        return {std::istreambuf_iterator<char>(in), {}};
    }
    void setup(const std::string& args) const {
        auto command = "git -C \"" + root.string() + "\" " + args;
        REQUIRE(std::system(command.c_str()) == 0);
    }
    void init() {
        setup("init -q -b main");
        setup("config user.name Test");
        setup("config user.email test@example.invalid");
        setup("config core.autocrlf false");
        put(board, blank);
    }
    std::string run(std::string_view op, const std::string& arg = {}) const {
        auto result = git.run(op, arg);
        INFO(result.output);
        REQUIRE(result.ok());
        return result.output;
    }
};

TEST_CASE_METHOD(Files, "Project files filter and refresh in path order", "[project_git][914]") {
    using K = ProjectFileKind;
    const std::vector<ProjectEntry> files{{"a.kicad_sch", K::Schematic}, {"b.KICAD_PCB", K::Board},
        {"c.kicad_dru", K::Rules}, {"d.kicad_pro", K::Rules}, {"e.hrjob", K::Jobset},
        {"out/assembly.csv", K::Cpl}, {"out/fab.gbr", K::Gerber}, {"out/parts-BOM.csv", K::Bom},
        {"out/test.drl", K::Drill}, {"readme", K::Other}};
    CHECK(project_tree(root).empty());
    for (auto it = files.rbegin(); it != files.rend(); ++it) put(it->relative_path);
    put("build/hidden.hrjob");
    put(".git/hidden.hrjob");
    for (auto& f : files) {
        auto matching = project_tree(root, f.kind);
        REQUIRE(matching.size() == (f.kind == K::Rules ? 2 : 1));
        CHECK(matching[f.relative_path == "d.kicad_pro" ? 1 : 0].relative_path == f.relative_path);
    }
    Files outside;
    outside.put(board);
#ifdef _WIN32
    REQUIRE(std::system(("mklink /J \"" + (root / "link").string() + "\" \"" +
                         outside.root.string() + "\" >NUL").c_str()) == 0);
#else
    fs::create_directory_symlink(outside.root, root / "link");
#endif
    REQUIRE(project_tree(root).size() == files.size() + 1);
    CHECK_THROWS(project_tree(root / "link"));
    CHECK_FALSE(git.run("stage", "link/" + board).ok());
    fs::remove(root / "link");
    fs::remove(root / "b.KICAD_PCB");
    CHECK(project_tree(root, K::Board).empty());
}

TEST_CASE_METHOD(Files, "Only local Git operations can reach a project", "[project_git][914]") {
    for (auto op : {"push", "fetch", "pull", "ls-remote", "clone", "submodule", "submodule update",
                    "remote", "switch", "checkout", "-c", "add -A"}) {
        const auto denied = git.run(op, "origin");
        CHECK(denied.exit_code == -1);
        CHECK(denied.output.starts_with("Offline"));
    }
    CHECK_FALSE(git.run("status").ok());
    CHECK_FALSE(git.set_merge_driver(true).ok());
    for (const auto& file : std::vector<std::string>{"", ".", "../bad", ".git/config", "C:/bad",
                                                     std::string("file\0bad", 8)})
        CHECK_FALSE(git.run("stage", file).ok());
}

#if defined(_WIN32) || defined(__linux__)
TEST_CASE_METHOD(Files, "Git inspects disk changes and checks the editor at switch time", "[project_git][914]") {
    init();
    setup("remote add origin blocked::invalid");
    put(".git/objects/info/alternates", "external");
    CHECK_FALSE(git.run("status").ok());
    fs::remove(root / ".git/objects/info/alternates");
    const auto config = get(".git/config");
    put(".git/config", config + "[IncludeIf \"gitdir:*\"]\n path = ../external\n");
    CHECK(git.run("status").output.find("includes") != std::string::npos);
    CHECK_FALSE(git.set_merge_driver(true).ok());
    put(".git/config", config);
    setup("config core.fsmonitor \"echo helper > escaped\"");
    put(".git/hooks/pre-commit", "#!/bin/sh\necho hook > escaped\nexit 1\n");
    fs::permissions(root / ".git/hooks/pre-commit", fs::perms::owner_all);
    CHECK(run("status").find("head main") != std::string::npos);
    run("stage", board);
    CHECK(run("staged-diff").find(board) != std::string::npos);
    run("commit", "first \"board\" & echo unsafe > escaped \\");
    setup("branch design");
    CHECK(run("branch") == "design\nmain\n");
    CHECK(run("summary", board) == "Identical to HEAD.");
    document.open(root / board);
    GuiCommand edit;
    edit.base_revision = document.revision();
    edit.edits.upsert_properties.push_back({"Revision", "B"});
    document.stage(edit);
    CHECK_FALSE(git.switch_branch("design", document, false).ok());
    REQUIRE(document.preview());
    document.accept();
    REQUIRE(document.dirty());
    const auto snapshot = document.snapshot();
    CHECK(git.switch_branch("design", document, false).output.find("unsaved") != std::string::npos);
    CHECK(document.dirty());
    CHECK(document.snapshot().design->board == snapshot.design->board);
    CHECK(document.revision() == snapshot.revision);
    CHECK(get(board) == blank);
    CHECK(get(".git/HEAD") == "ref: refs/heads/main\n");
    document.undo();
    CHECK_FALSE(git.switch_branch("design", document, true).ok());
    CHECK_FALSE(git.switch_branch("--force", document, false).ok());
    CHECK_FALSE(git.switch_branch("origin/main", document, false).ok());
    auto result = git.switch_branch("design", document, false);
    INFO(result.output);
    REQUIRE(result.ok());
    CHECK(get(".git/HEAD") == "ref: refs/heads/design\n");
    put(board, "(kicad_pcb (version 20260206) (generator pcbnew) (net 1 \"CLK\"))\n");
    CHECK(run("diff").find(board) != std::string::npos);
    CHECK(run("summary", board).find("netlist") != std::string::npos);
    run("add", board);
    run("commit", "second");
    REQUIRE(git.switch_branch("main", document, false).ok());
    CHECK(get(board) == blank);
    CHECK_FALSE(fs::exists(root / "escaped"));
    CHECK_FALSE(fs::exists(root / ".git/FETCH_HEAD"));
#ifdef _WIN32
    // Even an external filter with a required side effect cannot start.
    put(".gitattributes", "*.check filter=probe\n");
    put("a.check");
    setup("config filter.probe.clean \"echo helper > escaped\"");
    setup("config filter.probe.required true");
    CHECK_FALSE(git.run("stage", "a.check").ok());
    CHECK_FALSE(fs::exists(root / "escaped"));
#endif
}

TEST_CASE_METHOD(Files, "Design summary identifies the comparison limits", "[project_git][914]") {
    init();
    put("a.kicad_sch", "(kicad_sch)");
    put("a.kicad_pro", "{}");
    put("a.kicad_dru", "(version 1)");
    put("a.hrjob");
    setup("add .");
    run("commit", "base");
    put("a.kicad_sch", "(kicad_sch (label \"CLK\" (at 1 2)))");
    put("a.kicad_pro", "{\"rules\":{}}");
    put("a.kicad_dru", "(version 1)\n(rule \"min\")");
    CHECK(run("summary", "a.kicad_sch").find("label") != std::string::npos);
    for (auto file : {"a.kicad_dru", "a.kicad_pro"})
        CHECK(run("summary", file).find("rules") != std::string::npos);
    put(board, blank + "\n");
    CHECK(run("summary", board).find("differs") != std::string::npos);
    put("a.hrjob", "new");
    CHECK_FALSE(git.run("summary", "a.hrjob").ok());
    CHECK_FALSE(git.run("summary", "missing").ok());
    fs::remove(root / board);
    CHECK_FALSE(git.run("summary", board).ok());
    run("stage", board);
    CHECK(run("staged-diff").find(board) != std::string::npos);
}

TEST_CASE_METHOD(Files, "Driver setup preserves local data and rolls back a failed write", "[project_git][914]") {
    init();
    const auto config = ".git/config";
    const auto attrs = ".gitattributes";
    CHECK_FALSE(git.set_merge_driver(true, "cmd; false").ok());
    auto result = git.set_merge_driver(true);
    INFO(result.output);
    REQUIRE(result.ok());
    CHECK(get(config).find("hyperroute-kicad") != std::string::npos);
    CHECK(get(config).find("hyperroute-merge %O %A %B") != std::string::npos);
    auto installed = get(attrs);
    CHECK(installed.find("*.kicad_pcb merge=hyperroute-kicad") != std::string::npos);
    CHECK(installed.find("*.kicad_sch merge=hyperroute-kicad") != std::string::npos);
    REQUIRE(git.set_merge_driver(true).ok());
    CHECK(get(attrs) == installed);
    CHECK_FALSE(git.set_merge_driver(true, "other").ok());
    put(attrs, installed + installed);
    CHECK_FALSE(git.set_merge_driver(false).ok());
    put(attrs, installed);
    REQUIRE(git.set_merge_driver(false).ok());
    CHECK_FALSE(fs::exists(root / attrs));
    REQUIRE(git.set_merge_driver(false).ok());
    const std::string prior = "*.csv text\r\n*.txt text";
    put(attrs, prior);
    put(".gitattributes.lock");
    CHECK_FALSE(git.set_merge_driver(true).ok());
    CHECK(get(config).find("hyperroute") == std::string::npos);
    fs::remove(root / ".gitattributes.lock");
    REQUIRE(git.set_merge_driver(true).ok());
    REQUIRE(git.set_merge_driver(false).ok());
    CHECK(get(attrs) == prior);
    CHECK(get(config).find("test@example.invalid") != std::string::npos);
    fs::remove(root / attrs);
    fs::create_directory(root / attrs);
    CHECK_FALSE(git.set_merge_driver(true).ok());
}
#ifdef KR_TEST_PROJECT_PANEL
TEST_CASE_METHOD(Files, "Project Files controls act on the visible local project", "[project_git][914][gui]") {
    struct Context {
        Context() { ImGui::CreateContext(); }
        ~Context() { ImGui::DestroyContext(); }
    } context;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {800, 1800};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    GuiProjectFilesPanel panel;
    auto frame = [&](const char* button = nullptr, const char* pane = nullptr, bool dirty = false) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({760, 1700});
        ImGui::Begin("Sidebar");
        if (button) {
            auto& ctx = *ImGui::GetCurrentContext();
            for (auto* w : ctx.Windows) {
                if (pane ? std::string_view(w->Name).find(pane) == std::string_view::npos :
                           std::string_view(w->Name) != "Sidebar") continue;
                ctx.NavActivateId = ctx.NavActivateDownId = ImHashStr(button, 0, w->ID);
                break;
            }
        }
        bool switched = panel.draw(document, dirty);
        ImGui::End();
        ImGui::Render();
        return switched;
    };
    frame();
    frame("Project Files");
    CHECK(panel.root.empty());
    init();
    document.open(root / board);
    put("fab/a.gbr");
    frame();
    CHECK(panel.root == root);
    CHECK(panel.status.find("main") != std::string::npos);
    frame("fab", "##Files");
    frame(board.c_str(), "##Files");
    REQUIRE(panel.selected == board);
    frame("Stage file");
    CHECK(panel.output == "File staged.");
    frame("Diff");
    CHECK(panel.output.find(board) != std::string::npos);
    panel.message = "Created a board";
    frame("Commit staged");
    REQUIRE(panel.message.empty());
    frame("Compare to HEAD");
    CHECK(panel.output == "Identical to HEAD.");
    frame("Install merge driver");
    REQUIRE(fs::exists(root / ".gitattributes"));
    frame("Remove merge driver");
    CHECK_FALSE(fs::exists(root / ".gitattributes"));
    setup("branch design");
    panel.category = static_cast<int>(ProjectFileKind::Schematic);
    frame("Refresh");
    CHECK(panel.branches.size() == 2);
    frame("##Branch", nullptr, true);
    CHECK(get(".git/HEAD") == "ref: refs/heads/main\n");
    frame("##Branch");
    frame();
    CHECK(frame("design", "##Combo"));
    CHECK(get(".git/HEAD") == "ref: refs/heads/design\n");
    Files other;
    other.put(board, blank);
    document.open(other.root / board);
    frame();
    CHECK(panel.root == other.root);
    CHECK(panel.selected.empty());
    CHECK(panel.branches.empty());
    panel.root = root / "missing";
    frame("Refresh");
    CHECK_FALSE(panel.output.empty());
}
#endif
#endif
} // namespace
