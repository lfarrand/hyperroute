// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/native_build_replay.hpp"
#include "kr/input_sha256.hpp"
#include "kr/visual_time_machine.hpp"
#include "../src/strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>
#include <random>
#include <set>

namespace {
using namespace kr;
using replay::Kind;
using replay::NativeTimeline;
using std::string;
namespace fs = std::filesystem;

const string project = R"({"board":{"design_settings":{"rules":{"min_clearance":0.1,"min_track_width":0.1}}},
"net_settings":{"classes":[{"name":"Default","clearance":0.1}]}})";
const string initial = R"pcb(
(kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0)(end 40 35)(stroke(width 0.05)(type default))(fill no)(layer "Edge.Cuts"))
 (footprint "Source"(layer "F.Cu")(at 8 12)(property "Reference" "U1")
  (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "BUS")))
 (footprint "Load"(layer "F.Cu")(at 32 12)(property "Reference" "J1")
  (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "BUS")))
 (footprint "Test"(layer "F.Cu")(at 13 5)(property "Reference" "TP1")
  (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "SENSE")))
 (footprint "Cap"(layer "F.Cu")(at 20 20)(property "Reference" "C1")
  (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "VDD")))
 (footprint "Return"(layer "B.Cu")(at 12 26)(property "Reference" "J2")
  (pad "1" smd rect(at 0 0)(size 1 1)(layers "B.Cu")(net "GND")))
 (footprint "Return"(layer "B.Cu")(at 28 26)(property "Reference" "J3")
  (pad "1" smd rect(at 0 0)(size 1 1)(layers "B.Cu")(net "GND")))
))pcb";
const string pour = R"((zone (net "GND")(layer "B.Cu")(hatch edge 0.5)(connect_pads yes(clearance 0.2))
  (min_thickness 0.2)(fill yes(thermal_gap 0.3)(thermal_bridge_width 0.3))
  (polygon(pts(xy 5 24)(xy 35 24)(xy 35 30)(xy 5 30)))
  (filled_polygon(layer "B.Cu")(pts(xy 5 24)(xy 35 24)(xy 35 30)(xy 5 30)))))";
const string route = R"((segment(start 10 12)(end 30 12)(width 0.2)(layer "F.Cu")(net "BUS")))";

string change(string s, const string& from, const string& to) {
    return s.replace(s.find(from), from.size(), to);
}

struct Document {
    fs::path dir = fs::temp_directory_path() / ("replay-" + std::to_string(std::random_device{}()));
    GuiDocument board;
    Document() {
        REQUIRE(fs::create_directory(dir));
        std::ofstream(dir / "test.kicad_pcb", std::ios::binary) << initial;
        std::ofstream(dir / "test.kicad_pro", std::ios::binary) << project;
        board.open(dir / "test.kicad_pcb");
    }
    ~Document() { fs::remove_all(dir); }
    string bytes() const { return board.snapshot().design->board; }
};

NativeTimeline build() {
    NativeTimeline t(initial, project);
    auto pcb = initial;
    auto record = [&](Kind kind, const string& reason, const string& next) {
        pcb = next;
        const bool ok = t.record(kind, reason, pcb);
        INFO((ok ? reason : t.conflicts().front().reason));
        REQUIRE(ok);
        REQUIRE(t.scrub(t.size())->pcb == pcb);
    };
    record(Kind::PlacementBlock, "Align the load.", change(pcb, "32 12", "30 12"));
    record(Kind::PlacementBlock, "Keep the bus straight.", change(change(pcb, "8 12", "10 12"), "13 5", "14 5"));
    auto add = [&](const string& text) {
        const auto source = read_kicad_pcb(pcb);
        KiCadEditSet edits;
        edits.append_raw_elements.push_back(source.indent + text);
        return source.write_with_edits(edits);
    };
    record(Kind::PowerPour, "Connect the ground pads.", add(pour));
    record(Kind::CriticalBusRoute, "Connect the bus.", add(route));
    record(Kind::DecouplingMove, "Reduce the bypass distance.", change(pcb, "20 20", "20 17"));
    return t;
}

std::vector<string> outputs(const NativeTimeline& t, std::size_t step) {
    std::vector<string> out;
    for (const auto& r : t.scrub(step)->callout->records) out.push_back(r.replacement);
    return out;
}

std::set<std::size_t> issues(const NativeTimeline& t) {
    std::set<std::size_t> steps;
    for (const auto& c : t.conflicts()) steps.insert(c.step_index);
    return steps;
}

TEST_CASE_METHOD(Document, "918 native decisions form one assisted turn and one editor command", "[918][912]") {
    history::VisualTimeMachine h(fs::canonical(board.path()), history::Project::capture(board.snapshot(), {}));
    const auto run = build();
    REQUIRE(run.commit(board, 317));
    h.observe(board.last_build());
    REQUIRE(h.head() == run.size());
    const auto cards = h.timeline({history::Domain::All, history::Actor::LocalAI});
    REQUIRE(cards.size() == 1);
    CHECK(cards.front().by.elapsed_ms == 317);
    CHECK(cards.front().by.edits == run.size());
    for (std::size_t i = 1; i <= run.size(); ++i) {
        CHECK(h.version(i).snapshot->bytes.board == run.scrub(i)->pcb);
        CHECK(h.step(i).cursor_label == "Local AI");
    }
    CHECK(h.step(4).cursor->y == 12000000);
    board.undo();
    CHECK(board.last_build().frames.empty());
    CHECK(bytes() == initial);
}

TEST_CASE_METHOD(Document, "912 private native frames retain all decisions and the live SHA-256", "[912]") {
    const auto hash = input_sha256(bytes());
    const auto revision = board.revision();
    auto t = build();
    REQUIRE(t.size() == 5);
    for (auto i : {0, 5, 2, 0, 3, 1, 4, 5}) {
        auto f = t.scrub(i);
        REQUIRE(f->board_sha256 == input_sha256(f->pcb));
        REQUIRE(input_sha256(bytes()) == hash);
        CHECK(board.revision() == revision);
        CHECK_FALSE(board.preview());
        CHECK_FALSE(board.can_undo());
        if (!i) {
            CHECK_FALSE(f->callout);
            CHECK(f->pcb == initial);
            continue;
        }
        REQUIRE(f->callout);
        const auto& c = *f->callout;
        CHECK(c.label() == "#" + std::to_string(i));
        CHECK(c.bounds_um.contains(c.anchor_um));
        CHECK(c.layer == (i == 3 ? "B.Cu" : "F.Cu"));
        CHECK_FALSE(c.rationale.empty());
        CHECK_FALSE(c.delta.empty());
        CHECK_FALSE(f->copper.empty());
    }
    CHECK_THROWS(t.scrub(6));
    const auto& plane = *t.scrub(3)->callout;
    CHECK(plane.anchor_um.x == 20000);
    CHECK(plane.anchor_um.y == 27000);
    CHECK(plane.bounds_um.x0 == 5000);
    CHECK(plane.bounds_um.y1 == 30000);
    const auto& bus = *t.scrub(4)->callout;
    CHECK(bus.bounds_um.x0 == 9900);
    CHECK(bus.bounds_um.y1 == 12100);
    CHECK(bus.anchor_um.y == 12000);
    CHECK(bus.delta == "Added 1, changed 0");
    CHECK(t.scrub(2)->callout->delta == "Added 0, changed 2");
    for (int run = 1; run < 3; ++run) {
        const auto other = build();
        for (std::size_t i = 0; i <= t.size(); ++i)
            CHECK(t.scrub(i)->timeline_sha256 == other.scrub(i)->timeline_sha256);
    }
}

TEST_CASE_METHOD(Document, "912 a failed revision blocks commit and identifies the downstream decisions", "[912]") {
    auto t = build();
    auto old = t.scrub(5);
    auto edit = outputs(t, 2);
    SECTION("Clearance without contact") {
        edit[1] = change(edit[1], "14 5", "20 12.65");
        CHECK_FALSE(t.revise(2, edit));
        CHECK(issues(t) == std::set<std::size_t>{4});
    }
    SECTION("Track overlap") {
        edit[1] = change(edit[1], "14 5", "20 12");
        CHECK_FALSE(t.revise(2, edit));
        CHECK(issues(t) == std::set<std::size_t>{4});
    }
    SECTION("A broken route and a later part overlap") {
        edit[0] = change(edit[0], "10 12", "10 10");
        edit[1] = change(edit[1], "14 5", "20 17");
        CHECK_FALSE(t.revise(2, edit));
        CHECK(issues(t) == std::set<std::size_t>{4, 5});
        CHECK(t.conflicts().front().reason.find("BUS") != string::npos);
    }
    SECTION("The saved plane no longer connects its pads") {
        CHECK_FALSE(t.revise(3, {change(change(pour, "35 24)(xy 35 30", "16 24)(xy 16 30"),
                                     "35 24)(xy 35 30", "16 24)(xy 16 30")}));
        CHECK(issues(t) == std::set<std::size_t>{3});
    }
    SECTION("A revision cannot edit the net list or a different part") {
        CHECK_FALSE(t.revise(0, {}));
        CHECK_FALSE(t.revise(6, {}));
        CHECK_FALSE(t.revise(2, {}));
        CHECK_FALSE(t.revise(4, {"(setup)"}));
        CHECK_FALSE(t.revise(4, {change(route, "F.Cu", "No.Cu")}));
        CHECK_FALSE(t.revise(4, {change(route, "0.2", "0.01")}));
        CHECK_FALSE(t.revise(4, {"("}));
        edit[0] = change(edit[0], "BUS", "SENSE");
        CHECK_FALSE(t.revise(2, edit));
        CHECK(issues(t) == std::set<std::size_t>{2});
    }
    REQUIRE_FALSE(t.ready());
    REQUIRE_FALSE(t.commit(board));
    CHECK(t.scrub(5) == old);
    CHECK(bytes() == initial);
    REQUIRE(t.revise(2, outputs(t, 2)));
    REQUIRE(t.ready());
    CHECK(t.scrub(5)->timeline_sha256 == old->timeline_sha256);
}

TEST_CASE_METHOD(Document, "912 a compatible revision keeps unrelated edits and needs one Undo", "[912]") {
    auto t = build();
    const auto old = t.scrub(5);
    auto prefix = t.scrub(1);
    const auto edits = outputs(t, 2);
    REQUIRE(t.revise(2, {edits[0], change(edits[1], "14 5", "15 5")}));
    CHECK(t.scrub(1) == prefix);
    CHECK(t.scrub(5)->pcb == change(old->pcb, "14 5", "15 5"));
    CHECK(t.scrub(5)->timeline_sha256 != old->timeline_sha256);
    const auto user = change(initial, "Return", "MyReturn");
    board.apply_placement(read_kicad_pcb(user), board.revision());
    CHECK_FALSE(t.commit(board));
    REQUIRE(t.rebase(board.snapshot()));
    const auto hash = input_sha256(bytes());
    REQUIRE(t.commit(board));
    CHECK(bytes() == change(change(old->pcb, "14 5", "15 5"), "Return", "MyReturn"));
    CHECK(input_sha256(bytes()) == t.scrub(5)->board_sha256);
    CHECK_FALSE(t.commit(board));
    board.undo();
    CHECK(input_sha256(bytes()) == hash);
    CHECK(bytes() == user);
    auto changed = std::make_shared<GuiDesign>(*board.snapshot().design);
    changed->board = change(user, "32 12", "33 12");
    CHECK_FALSE(t.rebase({1, changed}));
    CHECK(issues(t) == std::set<std::size_t>{1});
    changed->rules = "new rules";
    CHECK_FALSE(t.rebase({2, changed}));
    CHECK_FALSE(t.commit(board));
}

TEST_CASE("912 unknown evidence and unrelated bytes block a native decision", "[912]") {
    CHECK_THROWS(NativeTimeline(initial, "{}"));
    CHECK_THROWS(NativeTimeline(initial, project, "(bad rule)"));
    CHECK_NOTHROW(NativeTimeline(initial, project, "(version 1)"));
    CHECK_THROWS(NativeTimeline(change(initial, "13 5", "8 12"), project));
    NativeTimeline t(initial, project);
    CHECK_FALSE(t.ready());
    CHECK_FALSE(t.record(Kind::PowerPour, "", initial));
    CHECK_FALSE(t.record(Kind::PowerPour, "Empty", initial));
    CHECK_FALSE(t.record(Kind::PlacementBlock, "Wrong", change(initial, "Source", "Other")));
    CHECK_FALSE(t.record(Kind::PlacementBlock, "Extra bytes", change(initial, "32 12", "31 12") + " "));
    CHECK_FALSE(t.record(Kind::PlacementBlock, "Remove", "(kicad_pcb)"));
    CHECK_FALSE(t.record(Kind::PowerPour, "Invalid", "invalid"));
}

TEST_CASE_METHOD(Document, "912 KiCad checks both committed builds", "[912][kicad]") {
    if (!std::getenv("KR_TEST_REPLAY_KICAD")) SKIP("Set KR_TEST_REPLAY_KICAD with KiCad 10.0.9.");
    auto t = build();
    for (bool revise : {false, true}) {
        if (revise) {
            auto edit = outputs(t, 2);
            edit[1] = change(edit[1], "14 5", "16 5");
            REQUIRE(t.revise(2, edit));
        }
        REQUIRE(t.commit(board));
        const auto path = dir / (revise ? "revision.kicad_pcb" : "build.kicad_pcb");
        std::ofstream(path, std::ios::binary) << bytes();
        const auto json = path.string() + ".json";
        const string command = "kicad-cli pcb drc --refill-zones --format json --severity-all --output \"" +
                               json + "\" \"" + path.string() + "\"";
        REQUIRE(std::system(command.c_str()) == 0);
        std::ifstream in(json);
        const string text{std::istreambuf_iterator<char>(in), {}};
        detail::JsonValue report;
        string error;
        REQUIRE(detail::StrictJsonParser(text).parse(report, error));
        CHECK(report.obj_val.at("kicad_version").str_val == "10.0.9");
        for (auto key : {"violations", "unconnected_items"}) {
            CAPTURE(text);
            CHECK(report.obj_val.at(key).arr_val.empty());
        }
        board.undo();
        CHECK(input_sha256(bytes()) == input_sha256(initial));
    }
}
} // namespace
