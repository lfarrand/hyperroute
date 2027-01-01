// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/visual_time_machine.hpp"
#include "kr/input_sha256.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <fstream>
#include <iterator>
#ifdef KR_TEST_PROJECT_PANEL
#include "gui_visual_time_machine.hpp"
#include "imgui_internal.h"
#endif

namespace {
using namespace kr::history;
namespace fs = std::filesystem;
using std::string;

string pcb(const string& x, const string& extra = {}) {
    return "(kicad_pcb (version 20260206) (generator pcbnew)"
           "(layers (0 F.Cu signal) (2 B.Cu signal) (25 Edge.Cuts user))"
           "(gr_rect (start 0 0)(end 60 30)(stroke(width 0.05)(type default))(fill no)(layer Edge.Cuts))"
           "(footprint Connector(layer F.Cu)(at " +
           x +
           " 5.000001)(uuid jack)(property Reference J1)"
           "(pad 1 smd rect(at 1 0)(size 2 4)(layers F.Cu)(net BUS)))" +
           extra + ")\n";
}

const string base_sheet = "(kicad_sch (version 20250114)(generator eeschema)(uuid ab)(paper "
                          "A4)(sheet_instances(path / (page 1)))(lib_symbols))\n";
const string moved_sheet = "(kicad_sch (version 20250114)(generator eeschema)(uuid ab)(paper "
                           "A4)(sheet_instances(path / (page 1)))(lib_symbols)"
                           "(wire(pts(xy 1 2)(xy 3 4))(uuid w))(label BUS(at 3 4 0)(uuid n)))\n";
const string route = "(segment(start 6 5)(end 9 5)(width 0.2)(layer F.Cu)(net BUS))";

struct Workspace {
    fs::path dir = krtest::create_test_directory(fs::canonical(fs::temp_directory_path()) / "review 918");
    fs::path board = dir / "unit.kicad_pcb";
    Project first{pcb("50"), base_sheet, "{}", {}, {}};
    Project second{pcb("6", route), moved_sheet, "{ }", "(version 1)\n", {}};
    kr::inspect::ProjectLock lock;

    ~Workspace() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        CHECK_FALSE(ec);
    }
    void write(const fs::path& file, const string& text) const {
        std::ofstream out(file, std::ios::binary);
        out << text;
        out.close();
        REQUIRE(out.good());
    }
    string read(const fs::path& file) const {
        std::ifstream in(file, std::ios::binary);
        REQUIRE(in.good());
        return {std::istreambuf_iterator<char>(in), {}};
    }
    void save(const Project& p) const {
        write(board, *p.board);
        write(dir / "unit.kicad_sch", *p.schematic);
        write(dir / "unit.kicad_pro", *p.project);
        if (p.rules) write(dir / "unit.kicad_dru", *p.rules);
    }
    void verify(const Project& p) const {
        CHECK(kr::input_sha256(read(board)) == kr::input_sha256(*p.board));
        CHECK(kr::input_sha256(read(dir / "unit.kicad_sch")) == kr::input_sha256(*p.schematic));
        CHECK(kr::input_sha256(read(dir / "unit.kicad_pro")) == kr::input_sha256(*p.project));
        CHECK(fs::exists(dir / "unit.kicad_dru") == p.rules.has_value());
        if (p.rules) CHECK(kr::input_sha256(read(dir / "unit.kicad_dru")) == kr::input_sha256(*p.rules));
    }
    void git(const string& args) const {
        const auto cmd = "git -C \"" + dir.string() +
                         "\" -c user.name=Test -c user.email=a@example.invalid "
                         "-c core.autocrlf=false -c commit.gpgsign=false -c core.hooksPath=.none " +
                         args;
        REQUIRE(std::system(cmd.c_str()) == 0);
    }
    void init() const {
        git("init -q -b main");
        save(first);
        git("add .");
        git("commit -qm start");
        git("branch start");
        write(board, pcb("6"));
        git("commit -qam move -m \"Actor: Autorouter\" -m \"Turn: layout\" -m \"Elapsed-ms: 7\"");
        save(second);
        git("add .");
        git("commit -qm route -m \"Actor: LocalAI\" -m \"Turn: layout\" -m \"Edits: 3\" -m \"Elapsed-ms: "
            "81\"");
    }
};

TEST_CASE_METHOD(Workspace, "918 Git trace and local editor branches retain actor and domain counts",
                 "[918]") {
    VisualTimeMachine h(board, second);
    CHECK_THROWS(h.resolve("main"));
    init();
    h.load_git();
    REQUIRE(h.head() == 3);
    if (krtest::environment("KR_TEST_GIT_TRACE")) {
        const auto output = krtest::create_test_directory(dir.parent_path() / "trace 918");
        const auto file = output / "trace.json";
        const auto cmd = "python3 -B \"" KR_SOURCE_DIR "/tools/git_history_trace.py\" \"" + dir.string() +
                         "\" start main~1 unit.kicad_sch --sheet /ab >\"" + file.string() + "\"";
        REQUIRE(std::system(cmd.c_str()) == 0);
        const auto data = read(file);
        fs::remove_all(output);
        h.load_git(data);
        CHECK(h.head() == 2);
        h.load_git();
    }
    CHECK(h.resolve("start").snapshot->bytes == first);
    CHECK(h.resolve(h.version(2).commit).snapshot->bytes == second);
    CHECK(h.step(1).summary == "Moved J1 44.0 mm left · 1 moved");
    CHECK(h.step(2, Domain::Pcb).summary == "Routed 1 net · 1 segment added");
    CHECK(h.step(2, Domain::Setup).summary == "Updated design rules");
    CHECK(h.step(2, Domain::Schematic).summary.find("wire") != string::npos);
    const auto ai = h.lanes({Domain::All, Actor::LocalAI});
    REQUIRE(ai.cards.size() == 1);
    CHECK(ai.cards.front().by.edits == 4);
    CHECK(ai.cards.front().by.elapsed_ms == 88);
    CHECK(ai.cards.front().dots == std::vector<std::size_t>{1, 2});
    CHECK(ai.dots[0] == std::vector<std::size_t>{2});
    CHECK(ai.dots[1] == std::vector<std::size_t>{1, 2});
    CHECK(ai.dots[2] == std::vector<std::size_t>{2});
    auto local = second;
    local.board = pcb("6.000001", route);
    h.observe(local, Event::Edit);
    h.observe(second, Event::Undo);
    h.observe(local, Event::Redo);
    h.observe(second, Event::Undo);
    h.observe(first, Event::Edit);
    CHECK(h.versions({Domain::Pcb, Actor::Human, false}) == std::vector<std::size_t>{0, 4, 8});
    CHECK(h.step(4).summary == "Moved J1 0.000001 mm right · 1 moved");
    CHECK(h.step(5).summary == "Moved J1 0.000001 mm left · 1 moved");
    const auto trace = "{\"commits\":[{\"commit\":\"" + h.version(1).commit + "\"},{\"commit\":\"" +
                       h.version(2).commit + "\"}]}";
    h.load_git(trace);
    REQUIRE(h.head() == 7);
    CHECK(h.version(2).snapshot->bytes == second);
    CHECK(h.version(7).snapshot->bytes == first);
    CHECK_THROWS(h.load_git("{\"commits\":[{\"commit\":\"" + h.version(1).commit + "\"},{\"commit\":\"" +
                            h.version(1).commit + "\"}]}"));
    CHECK_THROWS(h.load_git("x"));
    CHECK_THROWS(h.load_git(R"({"commits":[]})"));
    CHECK_THROWS(h.load_git(R"({"commits":[{"commit":"main"}]})"));
    CHECK(h.head() == 7);
    verify(second);
}

TEST_CASE_METHOD(Workspace, "918 Restore checks all bytes and appends a reversible project transaction",
                 "[918]") {
    save(second);
    VisualTimeMachine h(board, first);
    h.observe(second, Event::Edit);
    h.observe(second, Event::Edit);
    REQUIRE(h.head() == 1);
    CHECK_THROWS(h.publish(Event::Undo, lock));
    CHECK_THROWS(h.publish(Event::Restore, lock));
    h.scrub(0);
    CHECK(h.view().snapshot->bytes == first);
    verify(second);
    lock.set_view_only(true);
    CHECK_THROWS(h.publish(Event::Restore, lock));
    lock.set_view_only(false);
    write(dir / "unit.kicad_dru", "external");
    CHECK_THROWS(h.publish(Event::Restore, lock));
    CHECK(h.head() == 1);
    CHECK(read(board) == second.board);
    save(second);
    h.publish(Event::Restore, lock);
    verify(first);
    REQUIRE(h.can_undo());
    CHECK_FALSE(h.can_redo());
    CHECK(h.view().event == Event::Restore);
    h.publish(Event::Undo, lock);
    verify(second);
    CHECK(h.can_redo());
    h.publish(Event::Redo, lock);
    verify(first);
    h.publish(Event::Undo, lock);
    verify(second);
    CHECK(h.version(1).snapshot->bytes == second);
    CHECK(h.version(2).snapshot->bytes == first);
    CHECK(h.head() == 5);
    auto other = second;
    other.board = pcb("8");
    h.observe(other, Event::Edit);
    CHECK_FALSE(h.can_redo());
    CHECK(h.version(4).snapshot->bytes == first);
    VisualTimeMachine missing(board, {});
    missing.observe(second, Event::Edit);
    missing.scrub(0);
    CHECK_THROWS(missing.publish(Event::Restore, lock));
    verify(second);
}

TEST_CASE_METHOD(Workspace, "918 one camera keeps identical highlights and exports an isolated review",
                 "[918]") {
    VisualTimeMachine h(board, first);
    h.observe(second, Event::Edit);
    Review pcb_review(h.version(0), h.view(), Domain::Pcb);
    Review sheet_review(h.version(0), h.view(), Domain::Schematic);
    CHECK(pcb_review.part_counts() == std::array<std::size_t, 2>{1, 1});
    CHECK(sheet_review.part_counts() == std::array<std::size_t, 2>{0, 0});
    for (auto* review : {&pcb_review, &sheet_review}) {
        ReviewCamera camera;
        camera.resize({480, 370});
        camera.fit(extent(*review));
        const auto box = review->diff.zoom_to_change(0);
        REQUIRE(box);
        camera.fit(*box);
        CHECK(camera.region() == *box);
        const auto grip = camera.viewport().screen_to_world({40, 60});
        camera.navigate({50, 72}, {10, 12}, 2);
        const auto after = camera.viewport();
        const auto before = camera.viewport();
        CHECK(after.screen_to_world({50, 72}) == grip);
        for (auto pt : {box->min, box->max}) {
            CHECK(before.world_to_screen(pt).x == after.world_to_screen(pt).x);
            CHECK(before.world_to_screen(pt).y == after.world_to_screen(pt).y);
            CHECK(after.screen_to_world(before.world_to_screen(pt)) == pt);
        }
        review->comments.push_back({"J1", "</script><img src=https://invalid.invalid/>"});
        const auto output = dir / (review == &pcb_review ? "board.html" : "sheet.html");
        export_review(*review, output);
        const auto html = read(output);
        CHECK(html == review->html());
        CHECK(html.find("default-src 'none'") != string::npos);
        CHECK(html.find("Before: ") != string::npos);
        CHECK(html.find("onwheel") != string::npos);
        for (auto token : {"://", "<img", "fetch(", "XMLHttpRequest", "WebSocket", "<script src="})
            CHECK(html.find(token) == string::npos);
        CHECK_THROWS(export_review(*review, output));
        CHECK_THROWS(export_review(*review, board));
    }
}

TEST_CASE_METHOD(Workspace, "918 movement and route counts use exact nm and distinct nets", "[918]") {
    auto p = first;
    string tracks;
    for (int i = 0; i < 49; ++i)
        tracks += "(segment(start " + std::to_string(i) + " 4)(end 50 5)(width 0.25)(layer F.Cu)(net N" +
                  std::to_string(i % 40) + "))";
    p.board = pcb("5.999999", tracks);
    auto diff = compare(Revision(first), Revision(p));
    CHECK(diff.summary == "Moved J1 44.000001 mm left · 1 moved · Routed 40 nets · 49 segments added");
    const auto& move = diff.overlays.front();
    REQUIRE(move.change == Change::Moved);
    CHECK(move.to->x - move.from->x == -44000001);
    CHECK(move.to->y == move.from->y);
    CHECK(move.color == "#2563eb");
    CHECK(diff.overlays.back().color == "#16803c");
    CHECK(compare(Revision(p), Revision(first)).overlays.back().color == "#dc2626");
    p.board = pcb("50", "(setup(stackup(layer F.Cu)(layer In1.Cu)(layer In2.Cu)(layer B.Cu)))");
    CHECK(compare(Revision(first), Revision(p)).summary == "Updated 4-layer stackup");
}

#ifdef KR_TEST_PROJECT_PANEL
struct Desktop : Workspace {
    kr::GuiVisualTimeMachine panel;
    kr::GuiDocument doc;
    kr::GuiSchematicEditor sheet;
    Desktop() {
        init();
        doc.open(board);
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1500, 1080};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        panel.open = true;
    }
    ~Desktop() { ImGui::DestroyContext(); }
    bool frame(const char* button = nullptr, const char* child = nullptr, int scope = -1, bool ai = false) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        if (button) {
            // Release the previous control before keyboard activation.
            ImGui::ClearActiveID();
            auto& ctx = *ImGui::GetCurrentContext();
            bool found = false;
            for (auto* w : ctx.Windows) {
                if (child ? std::string_view(w->Name).find(child) == string::npos
                          : std::string_view(w->Name) != "Design history")
                    continue;
                const auto parent = scope < 0 ? w->ID : ImHashData(&scope, sizeof(scope), w->ID);
                ctx.NavActivateId = ctx.NavActivateDownId = ImHashStr(button, 0, parent);
                found = true;
                break;
            }
            CHECK(found);
        }
        bool reload = panel.draw(doc, sheet, ai);
        ImGui::Render();
        if (reload) doc.open(board);
        return reload;
    }
};

TEST_CASE_METHOD(Desktop, "918 desktop controls inspect, compare and restore without checkout",
                 "[918][gui]") {
    frame();
    frame("Load Git history");
    frame();
    const auto& h = *panel.history();
    REQUIRE(h.head() == 3);
    frame("Local AI", "History index");
    frame("Steps", "Cards", 2);
    frame("View", "Cards", 2);
    CHECK(h.selected() == 2);
    frame("Everyone", "History index");
    frame("Undo & redo", "History index");
    frame("PCB 3", "History index");
    frame("All", "History index");
    frame("View", "Cards", 0);
    REQUIRE(h.selected() == 0);
    frame("Changes", "Inspection");
    frame("Changes", "Inspection");
    frame("Zoom", "Inspection");
    frame("Fit all", "Inspection");
    frame("Back to now");
    CHECK_FALSE(h.earlier_version());
    frame("View", "Cards", 2);
    frame("Before / After", "Inspection");
    frame("Schematic view", "Inspection");
    frame("##Note", "Inspection");
    ImGui::GetIO().AddInputCharactersUTF8("Check J1");
    frame();
    frame("Add comment", "Inspection");
    frame("Export HTML", "Inspection");
    REQUIRE(fs::exists(dir / "unit.review.html"));
    const auto html = read(dir / "unit.review.html");
    CHECK(html.find("Schematic review") != string::npos);
    CHECK(html.find("Check J1") != string::npos);
    frame("Schematic view", "Inspection");
    frame("##Ref", "Inspection", 0);
    ImGui::GetIO().AddInputCharactersUTF8("start");
    frame();
    frame("Read Git", "Inspection", 0);
    frame("##Checkpoint", "Inspection", 1);
    frame();
    frame(("#0 Git " + h.version(0).commit.substr(0, 10)).c_str(), "##Combo");
    frame("Back to now");
    frame("View", "Cards", 0);
    verify(second);
    REQUIRE(frame("Restore this version"));
    verify(first);
    frame();
    REQUIRE(frame("Undo restore"));
    verify(second);
    frame();
    REQUIRE(frame("Redo restore"));
    verify(first);
    CHECK(h.head() == 6);
    frame("Load trace");
    frame("##Trace");
    const auto trace = dir / "trace.json";
    write(trace, "{\"commits\":[{\"commit\":\"" + h.version(0).commit + "\"}]}");
    ImGui::GetIO().AddInputCharactersUTF8(trace.string().c_str());
    frame();
    frame("Load trace");
    CHECK(h.head() == 4);
}

TEST_CASE_METHOD(Desktop, "918 drag across the PCB row then pan and zoom both panes", "[918][gui]") {
    frame();
    frame("Load Git history");
    frame();
    const auto window = [](std::string_view name) {
        for (auto* w : ImGui::GetCurrentContext()->Windows)
            if (std::string_view(w->Name).find(name) != string::npos) return w->Pos;
        return ImVec2{-1, -1};
    };
    const auto cards = window("Cards");
    REQUIRE(cards.y > 40);
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(cards.x + 94, cards.y - 37);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    CHECK(panel.history()->selected() == 0);
    io.AddMousePosEvent(cards.x + 278, cards.y - 37);
    frame();
    CHECK(panel.history()->selected() == 2);
    io.AddMouseButtonEvent(0, false);
    frame();
    frame("Before / After", "Inspection");
    io.AddMousePosEvent(580, 450);
    frame();
    io.AddMouseWheelEvent(0, 1);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMousePosEvent(630, 500);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    io.AddMousePosEvent(cards.x + 97, cards.y - 82);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    frame();
    CHECK(window("Revisions").x > 0);
    verify(second);
}

TEST_CASE_METHOD(Desktop, "918 editor revisions are visible even when history was closed", "[918][gui]") {
    panel.open = false;
    frame();
    kr::GuiCommand edit;
    edit.base_revision = doc.revision();
    edit.rules = "(version 1) (rule c)";
    doc.stage(edit);
    doc.accept();
    frame(nullptr, nullptr, -1, true);
    doc.undo();
    frame();
    doc.redo();
    frame();
    doc.undo();
    frame();
    const auto& h = *panel.history();
    REQUIRE(h.head() == 4);
    CHECK(h.version(1).by.actor == Actor::LocalAI);
    CHECK(h.version(2).event == Event::Undo);
    CHECK(h.version(3).event == Event::Redo);
    sheet.open(dir / "unit.kicad_sch");
    frame();
    sheet.choose("Device:R");
    sheet.click({40, 20});
    frame();
    sheet.undo();
    frame();
    CHECK(h.view().event == Event::Undo);
    sheet.redo();
    frame();
    CHECK(h.view().event == Event::Redo);
    CHECK(h.changes().domains.contains(Domain::Schematic));
    panel.open = true;
    frame();
    frame("Schematic view", "Inspection");
    frame("Before / After", "Inspection");
    doc.close();
    frame();
    CHECK_FALSE(panel.history());
    verify(second);
}
#endif
} // namespace
