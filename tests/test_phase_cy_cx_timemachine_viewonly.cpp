// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/design_time_machine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr::history;
using namespace kr::inspect;
using std::string;
namespace fs = std::filesystem;

const string first = R"((kicad_pcb
 (net 1 "signal")
 (footprint "connector" (at 50 5) (uuid jack) (property "Reference" "J1")
   (pad "1" smd rect (at 1 0) (size 2 4) (net 1 "signal")))
 (via (at 30 5) (size 1) (net 1) (uuid v))))";
const string second = R"((kicad_pcb
 (net 1 "signal")
 (footprint "connector" (at 6 5) (uuid jack) (property "Reference" "J1")
   (pad "1" smd rect (at 1 0) (size 2 4) (net 1 "signal")))
 (via (at 30 5) (size 1) (net 1) (uuid v))))";
const string sch = R"((kicad_sch
 (symbol (lib_id "R") (at 1 2 90) (uuid r) (property "Reference" "R1"))
 (wire (pts (xy 1 2) (xy 1 3)) (uuid w))))";
const string revised = R"((kicad_sch
 (symbol (at 1.000001 3.1 0) (uuid r) (property "Reference" "R1"))
 (symbol (at 4 3) (uuid c) (property "Reference" "C1"))
 (label "EN" (at 1 2) (uuid l))))";

Project design(string pcb = first, string sheet = sch) {
    return {std::move(pcb), std::move(sheet), "{}", "(rule \"clearance\")", {}};
}
Version version_of(Project p) {
    return {std::make_shared<Revision>(std::move(p)), {}, Event::Edit, {}};
}

struct Folder {
    fs::path dir =
        fs::temp_directory_path() /
        ("review test " + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder() { REQUIRE(fs::create_directory(dir)); }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void write(const string& file, const string& bytes) const {
        std::ofstream stream(dir / file, std::ios::binary);
        stream << bytes;
        stream.close();
        REQUIRE(stream.good());
    }
    string read(const string& file) const {
        std::ifstream stream(dir / file, std::ios::binary);
        REQUIRE(stream.good());
        return {std::istreambuf_iterator<char>(stream), {}};
    }
    void git(const string& args) const {
        // Only fixed fixture commands. Isolate hooks, signing and line endings.
        string cmd = "git -C \"" + dir.string() +
                     "\" -c user.name=Editor -c user.email=editor@example.invalid "
                     "-c commit.gpgsign=false -c core.autocrlf=false -c core.hooksPath=.no-hooks " +
                     args;
        INFO(args);
        REQUIRE(std::system(cmd.c_str()) == 0);
    }
};

TEST_CASE("View Only guards the write itself for each project entry point") {
    Folder folder;
    ProjectLock lock;
    const std::array files{"x.kicad_pcb", "x.kicad_sch", "x.kicad_pro", "x.kicad_dru"};
    for (auto file : files)
        folder.write(file, string("abc\0\r\n", 6));
    lock.set_view_only(true);
    for (auto src : {Source::Gui, Source::LocalMcp, Source::Cli}) {
        for (auto a : {Action::Pan, Action::Zoom, Action::Probe, Action::Measure, Action::InspectDrc,
                       Action::ViewHistory, Action::Rotate})
            REQUIRE(lock.check(src, a));
        for (auto a : {Action::Edit, Action::Save, Action::Restore, Action::Undo, Action::Redo, Action(85)}) {
            REQUIRE(lock.check(src, a).code == Code::ReadOnlyLocked);
            auto d = lock.mutate(src, a, [&] {
                for (auto file : files)
                    folder.write(file, "changed");
            });
            REQUIRE_FALSE(d);
            REQUIRE(d.source == src);
            REQUIRE(d.action == a);
            REQUIRE(d.code == Code::ReadOnlyLocked);
            for (auto file : files)
                REQUIRE(folder.read(file) == string("abc\0\r\n", 6));
        }
    }
    lock.set_view_only(false);
    REQUIRE(lock.check(Source::Cli, Action::Save));
    REQUIRE_FALSE(lock.check(Source::Gui, Action(85)));
    REQUIRE_FALSE(lock.mutate(Source::Cli, Action::Pan, [] { FAIL("read cannot dispatch a write"); }));
    REQUIRE(lock.mutate(Source::Cli, Action::Save, [&] { folder.write(files[0], "saved"); }));
    REQUIRE(folder.read(files[0]) == "saved");
}

TEST_CASE("Arbitrary camera angles preserve nm picks, grid, distance and board bytes") {
    auto live = design();
    const Revision pcb(live);
    const auto point = pcb.objects.at("pcb/footprint/jack").anchor.value();
    const std::array<Target, 3> targets{{{point, point}, {{0, 0}, {0, 8'000'000}, 500}, {point, point}}};
    Viewport base({-17000, 550000}, {900.75, 750.25}, 31.2);
    auto rotated = base;
    for (double angle : {0., 15., 37.5, 90., 180., 243.25, -116.75}) {
        rotated.rotate_to(angle);
        REQUIRE(rotated.theta_deg() == (angle < 0 ? angle + 360 : angle));
        for (Point p : {point, Point{500, 3400000}, Point{-110000001, 156000007}, Point{1, 1}}) {
            auto pixel = rotated.world_to_screen(p);
            REQUIRE(rotated.screen_to_world(pixel) == p);
            REQUIRE(rotated.pick_rotated(pixel, targets, 0) ==
                    base.pick_rotated(base.world_to_screen(p), targets, 0));
        }
        REQUIRE(rotated.pick_rotated(rotated.world_to_screen(point), targets, 0) == 0);
        REQUIRE(rotated.pick_rotated(rotated.world_to_screen({499, 56000}), targets, 0) == 1);
        REQUIRE_FALSE(rotated.pick_rotated(rotated.world_to_screen({501, 56000}), targets, 0));
        REQUIRE(rotated.snap_grid(rotated.world_to_screen({-1500, 2100}), 1000) == Point{-2000, 2000});
        REQUIRE(rotated.ruler_mm(rotated.world_to_screen({0, 0}),
                                 rotated.world_to_screen({3000000, 4000000})) == 5);
        REQUIRE(pcb.bytes == live);
    }
    rotated.reset_rotation();
    REQUIRE(rotated.theta_deg() == 0);
    REQUIRE(rotated.world_to_screen(point).x == base.world_to_screen(point).x);
    REQUIRE_THROWS(Viewport({}, {}, 0));
    REQUIRE_THROWS(rotated.rotate_to(std::numeric_limits<double>::infinity()));
    REQUIRE_THROWS(rotated.screen_to_world({1e30, 0}));
    REQUIRE_THROWS(rotated.snap_grid({}, 0));
    REQUIRE_THROWS(rotated.pick_rotated({}, targets, -1));
    std::array<Target, 1> bad{{{{}, {}, -1}}};
    REQUIRE_THROWS(rotated.pick_rotated({}, bad, 1));
}

TEST_CASE("History uses exact device geometry and physical units") {
    Revision a(design()), b(design(second));
    auto diff = compare(a, b);
    REQUIRE(diff.summary == "Moved J1 44.0 mm left · 1 moved");
    REQUIRE(diff.overlays.size() == 1);
    const auto& move = diff.overlays.front();
    REQUIRE(move.change == Change::Moved);
    REQUIRE(move.color == "#2563eb");
    REQUIRE(move.from == Point{50000000, 5000000});
    REQUIRE(move.to == Point{6000000, 5000000});
    REQUIRE(diff.cursor == move.to);
    REQUIRE(diff.cursor_label == "You");
    REQUIRE(diff.zoom_to_change(100) == Box{{5999900, 2999900}, {52000100, 7000100}});
    REQUIRE_FALSE(diff.zoom_to_change(100, Domain::Schematic));
    REQUIRE_THROWS(diff.zoom_to_change(-1));
    Revision c(design(R"((kicad_pcb (net 1 "signal")
        (segment (start -1.000001 0) (end 3 5) (width 0.2) (net 1))
        (segment (start 3 5) (end 4 5) (net 1))
        (zone (polygon (pts (xy 1 2) (xy 3 4))))))"));
    auto copper = compare(b, c);
    REQUIRE(copper.summary.find("Routed 1 net · 2 segments added") != string::npos);
    REQUIRE(copper.summary.find("Removed 1 part") != string::npos);
    REQUIRE(copper.overlays.front().color == "#dc2626");
    REQUIRE(copper.overlays[1].color == "#16803c");
    REQUIRE(copper.zoom_to_change(0)->min == Point{-1100001, -100000});
    auto schematic = compare(c, Revision(design(second, revised)), {}, Domain::Schematic);
    REQUIRE(schematic.summary.find("Moved R1 0.000001 mm right 1.1 mm down") != string::npos);
    REQUIRE(schematic.summary.find("Added 1 part") != string::npos);
    REQUIRE(schematic.overlays.size() == 4);
    auto setup = compare(b, Revision(design(R"((kicad_pcb
        (layers (0 "F.Cu" signal) (1 "In1.Cu" signal) (2 "In2.Cu" signal) (31 "B.Cu" signal))
        (setup (stackup (layer "F.Cu") (layer "In1.Cu") (layer "In2.Cu") (layer "B.Cu")))
        (gr_circle (center 0 0) (end 3 4) (stroke (width 0.1)) (layer "Edge.Cuts"))))")),
                         {}, Domain::Setup);
    REQUIRE(setup.summary == "Updated 4-layer stackup · Updated board outline");
    REQUIRE(setup.zoom_to_change(0) == Box{{-5050000, -5050000}, {5050000, 5050000}});
    auto reformatted = second;
    reformatted.insert(reformatted.find("(at"), "   \n");
    REQUIRE(compare(b, Revision(design(reformatted))).summary == "No design changes");
    auto circle = version_of(design("(kicad_pcb (gr_circle (center 0 0) (end 1 1) (layer Edge.Cuts)))"));
    REQUIRE(Review(version_of({}), circle, Domain::Pcb).html().find("<circle") != string::npos);
    REQUIRE_THROWS(Revision(design("(other)")));
    REQUIRE_THROWS(Revision(design("(kicad_pcb (via (at 10000000 0)))")));
}

TEST_CASE("Batch edits aggregate movement and netlist changes without dropping duplicates") {
    auto board = [](int count, int x) {
        string data = "(kicad_pcb (net 1 N" + std::to_string(x) + ")";
        for (int i = 0; i < count; ++i)
            data += "(footprint A (at " + std::to_string(x) + " 5) (fp_text reference C" +
                    std::to_string(i + 1) + "))";
        return design(data + "(via (at 1 2)) (via (at 1 3)))");
    };
    auto bulk = compare(Revision(board(68, 1)), Revision(board(121, 2)));
    REQUIRE(bulk.summary == "Moved C1, C10 and 66 more · Added 53 parts · Updated netlist");
    REQUIRE(compare(Revision(board(2, 1)), Revision(board(2, 2))).summary.starts_with("Moved C1 and C2"));
    auto doc = std::make_shared<kr::GuiDesign>();
    doc->board = "(kicad_pcb (footprint A (at 1 2)))";
    doc->object_keys.emplace(doc->board.find("(footprint"), "stable");
    Revision snapshot(Project::capture({0, doc}, sch));
    REQUIRE(snapshot.objects.contains("pcb/footprint/stable"));
    REQUIRE_THROWS(Project::capture({0, nullptr}, sch));
}

TEST_CASE("First-parent Git and local dots share an isolated scrubber with reversible restore") {
    Folder folder;
    folder.git("init -q -b main");
    folder.write("unit.kicad_sch", sch);
    folder.git("add .");
    folder.git("commit -qm schematic");
    folder.git("checkout -qb other");
    folder.write("unit.kicad_sch", revised);
    folder.git("commit -qam symbols");
    folder.git("checkout -q main");
    folder.write("unit.kicad_pcb", first);
    folder.git("add .");
    folder.git("commit -qm board");
    folder.git("merge -q --no-ff -m sheets other");
    folder.write("unit.kicad_pro", "{}\r\n");
    folder.write("unit.kicad_dru", "(rule x)\r\n");
    folder.git("add .");
    folder.git("commit -qm setup");
    folder.write("unit.kicad_pcb", second);
    folder.git(
        "commit -qam move -m \"Actor: LocalAI\" -m \"Turn: layout\" -m \"Edits: 4\" -m \"Elapsed-ms: 890\"");
    folder.write("unit.kicad_pcb", "unsaved");
    LocalGit repo{folder.dir, "unit"};
    auto entries = repo.first_parent();
    REQUIRE(entries.size() == 5);
    REQUIRE(entries.front().snapshot->bytes.schematic == sch);
    REQUIRE_FALSE(entries.front().snapshot->bytes.board);
    REQUIRE(entries.back().snapshot->bytes.board == second);
    REQUIRE(entries.back().by.actor == Actor::LocalAI);
    REQUIRE(entries.back().by.edits == 4);
    REQUIRE(entries.back().by.elapsed_ms == 890);
    REQUIRE(entries.back().by.turn == "layout");
    REQUIRE(entries.back().by.author == "Editor");
    REQUIRE(entries[2].snapshot->bytes.schematic == revised);
    REQUIRE(repo.read(entries[1].commit).snapshot->bytes.board == first);
    REQUIRE(repo.first_parent("main", 1).front().commit == entries.back().commit);
    auto branch = repo.read("other");
    REQUIRE(branch.snapshot->bytes.schematic == revised);
    REQUIRE_THROWS(repo.first_parent("main", 0));
    REQUIRE_THROWS(repo.read("bogus ref '"));
    REQUIRE_THROWS(repo.read(string("main\0x", 6)));
    REQUIRE_THROWS(LocalGit{folder.dir, "../file"}.read("HEAD"));

    ProjectLock lock;
    TimeMachine machine(lock, entries);
    REQUIRE(machine.versions({Domain::Schematic}) == std::vector<std::size_t>{0, 2});
    REQUIRE(machine.versions({Domain::Pcb, Actor::Human}) == std::vector<std::size_t>{1});
    REQUIRE(machine.versions({Domain::Setup}) == std::vector<std::size_t>{3});
    REQUIRE(machine.versions({Domain::All, Actor::LocalAI}) == std::vector<std::size_t>{4});
    REQUIRE(machine.changes().cursor_label == "Local AI");
    REQUIRE_THROWS(machine.undo());
    REQUIRE_THROWS(machine.restore());
    REQUIRE_THROWS(machine.scrub(77));
    Attribution ai{Actor::LocalAI, "assistant", "turn-7", 200, 3, Point{1, 2}};
    REQUIRE(machine.checkpoint(design(first, revised), ai));
    ai.elapsed_ms = 300;
    auto live = design(second, sch);
    live.project = string("abc\0\r\n", 6);
    live.rules = std::nullopt;
    REQUIRE(machine.checkpoint(live, ai));
    auto cards = machine.timeline({Domain::All, Actor::LocalAI});
    REQUIRE(cards.size() == 2);
    REQUIRE(cards.back().dots == std::vector<std::size_t>{5, 6});
    REQUIRE(cards.back().by.edits == 6);
    REQUIRE(cards.back().by.elapsed_ms == 500);
    REQUIRE(machine.changes().cursor == Point{1, 2});
    auto saved = machine.view().snapshot;
    auto head = machine.head();
    for (std::size_t i = 0; i < head; ++i) {
        machine.scrub(i);
        REQUIRE(machine.earlier_version());
        REQUIRE(machine.view().snapshot == machine.version(i).snapshot);
        REQUIRE(machine.head() == head);
        REQUIRE(machine.version(head).snapshot == saved);
        REQUIRE(machine.undo_depth() == 2);
        REQUIRE_FALSE(machine.checkpoint(design()));
        REQUIRE_FALSE(machine.undo());
        machine.back_to_now();
        REQUIRE(machine.view().snapshot == saved);
    }
    machine.scrub(1);
    machine.scrub(head);
    REQUIRE_FALSE(machine.earlier_version());
    machine.scrub(3);
    lock.set_view_only(true);
    REQUIRE_FALSE(machine.restore());
    REQUIRE(machine.earlier_version());
    REQUIRE(machine.undo_depth() == 2);
    lock.set_view_only(false);
    REQUIRE(machine.restore());
    REQUIRE(machine.head() == head + 1);
    REQUIRE(machine.view().event == Event::Restore);
    REQUIRE(machine.view().snapshot == entries[3].snapshot);
    REQUIRE(machine.version(head).snapshot == saved);
    REQUIRE(machine.undo());
    REQUIRE(machine.view().snapshot->bytes == live);
    REQUIRE(machine.redo());
    REQUIRE(machine.view().snapshot == entries[3].snapshot);
    REQUIRE(machine.undo());
    REQUIRE(machine.undo());
    REQUIRE(machine.view().snapshot->bytes == design(first, revised));
    REQUIRE(machine.versions({Domain::All, Actor::Everyone, false}).size() == head + 2);
    REQUIRE(machine.versions().size() == head + 6);
    REQUIRE(folder.read("unit.kicad_pcb") == "unsaved");
    REQUIRE(folder.read("unit.kicad_pro") == "{}\r\n");
    Review sheets(entries[0], branch, Domain::Schematic);
    REQUIRE(sheets.part_counts() == std::array<std::size_t, 2>{1, 2});
    REQUIRE(sheets.html().find("After: 2 parts") != string::npos);
    Review pcb(entries[1], machine.version(head), Domain::Pcb);
    REQUIRE(pcb.diff.overlays.front().change == Change::Moved);
    REQUIRE(pcb.part_counts() == std::array<std::size_t, 2>{1, 1});
    pcb.camera = Viewport({2000000, 1000}, {610, 130}, 23);
    auto projected = pcb.camera.world_to_screen(*pcb.diff.overlays.front().to);
    REQUIRE(pcb.camera.screen_to_world(projected) == Point{6000000, 5000000});
    pcb.comments.push_back({"J1", "</script><img src=https://example.invalid> & http://example.invalid"});
    auto html = pcb.html();
    REQUIRE(html.find("https://") == string::npos);
    REQUIRE(html.find("http://") == string::npos);
    REQUIRE(html.find("<img") == string::npos);
    REQUIRE(html.find("&lt;/script&gt;") != string::npos);
    REQUIRE(html.find("Before: 1 part") != string::npos);
    REQUIRE(html.find("data-box=") != string::npos);
    REQUIRE(html.find("onwheel") != string::npos);
    REQUIRE(html.find("<line") != string::npos);
    REQUIRE(html == pcb.html());
}

TEST_CASE("Side by side handles absent parts and empty designs") {
    auto empty = version_of({});
    auto after = version_of(design());
    REQUIRE_THROWS(Review(empty, {}, Domain::Pcb));
    REQUIRE_THROWS(Review(empty, after, Domain::Setup));
    auto html = Review(empty, after, Domain::Pcb).html();
    REQUIRE(html.find("Before: 0 parts") != string::npos);
    REQUIRE(html.find("#16803c") != string::npos);
    REQUIRE(Review(after, empty, Domain::Pcb).html().find("#dc2626") != string::npos);
    ProjectLock lock;
    REQUIRE_THROWS(TimeMachine(lock, {}));
    REQUIRE_THROWS(TimeMachine(lock, {Version{}}));
}

TEST_CASE("A copper arc includes swept extrema and a moved pad retains its net change") {
    auto old = version_of(design());
    auto after = second;
    const string pad_net = R"((net 1 "signal"))";
    after.replace(after.find(pad_net, after.find("(pad")), pad_net.size(), R"((net 2 "other"))");
    after.insert(after.size() - 1, R"(
        (arc (start 3 4) (mid -4 3) (end -3 -4) (width 0.2) (uuid a))
        (arc (start 0 0) (mid 1 1) (end 2 2) (uuid line))
        (footprint "round" (at 1 2 90) (pad 1 smd circle (at 0 0 45) (size 1 1))))");
    auto now = version_of(design(after));
    auto review = Review(old, now, Domain::Pcb);
    REQUIRE(review.diff.summary.find("Updated netlist") != string::npos);
    REQUIRE(now.snapshot->objects.at("pcb/arc/a").bounds == Box{{-5100000, -4100000}, {3100000, 5100000}});
    REQUIRE(now.snapshot->objects.at("pcb/footprint/").bounds == Box{{500000, 1500000}, {1500000, 2500000}});
    REQUIRE(review.html().find("<path") != string::npos);
    auto make = [](int n) {
        return Revision(
            design("(kicad_pcb (setup (stackup (layer F.Cu)) (clearance " + std::to_string(n) + ")))"));
    };
    REQUIRE(compare(make(1), make(2)).summary == "Updated design rules");
}

TEST_CASE("Reopening local checkpoints preserves both stacks and rejects inconsistent Undo") {
    auto base = version_of(design()), next = version_of(design(second));
    auto undo = base;
    undo.event = Event::Undo;
    ProjectLock lock;
    TimeMachine h(lock, {base, next, undo});
    REQUIRE(h.redo());
    REQUIRE(h.view().snapshot == next.snapshot);
    REQUIRE(h.undo());
    REQUIRE(h.view().snapshot == base.snapshot);
    REQUIRE(h.checkpoint(design()));
    REQUIRE_THROWS(h.redo());
    REQUIRE_THROWS(TimeMachine(lock, {base, undo}));
    lock.set_view_only(true);
    REQUIRE(h.checkpoint(design("not a board")).code == Code::ReadOnlyLocked);
}

#ifndef _WIN32
TEST_CASE("History never follows a symlink in a committed project") {
    Folder folder;
    folder.git("init -q -b main");
    fs::create_symlink("elsewhere", folder.dir / "unit.kicad_pcb");
    folder.git("add .");
    folder.git("commit -qm symlink");
    LocalGit repo{folder.dir, "unit"};
    REQUIRE_THROWS(repo.read("HEAD"));
}
#endif
} // namespace
