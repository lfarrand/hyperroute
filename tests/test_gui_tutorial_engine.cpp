// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_tutorial_engine.hpp"
#include "kr/gui_document.hpp"
#include "kr/schematic_writer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <future>
#include <random>

namespace {
namespace fs = std::filesystem;
using Session = kr::GuiTutorialEngine;
using Action = Session::Action;
using Track = Session::Track;
using kr::tutorial::Probe;

struct Project {
    fs::path root = fs::temp_directory_path() / ("lesson 913 " + std::to_string(std::random_device{}()));
    Project() { REQUIRE(fs::create_directory(root)); }
    ~Project() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    REQUIRE(in.good());
    return std::string(std::istreambuf_iterator<char>(in), {});
}
void write(const fs::path& file, const std::string& data) {
    std::ofstream out(file, std::ios::binary);
    out << data;
    out.close();
    REQUIRE(out.good());
}

constexpr std::array actions{Action::Place, Action::Wire, Action::Erc, Action::Update, Action::Route,
                             Action::Pour, Action::Drc, Action::Inspect, Action::Export};

TEST_CASE_METHOD(Project, "913 board checks each edit on disk and after a restart", "[tutorial][item913]") {
    Session session(root, Track::FirstBoard);
    const auto dir = session.directory();
    const auto path = dir / "first.kicad_pcb";
    const auto sheet = dir / "first.kicad_sch";
    std::string placed, pads, routed;
    for (std::size_t i = 0; i != actions.size(); ++i) {
        CAPTURE(i);
        REQUIRE(session.completed() == i);
        REQUIRE(session.lesson()->action == actions[i]);
        REQUIRE_FALSE(session.apply(actions[(i + 1) % actions.size()]));
        auto before = session.board();
        kr::tutorial::Engine gate(Track::FirstBoard);
        for (std::size_t j = 0; j < i; ++j) REQUIRE(gate.advance(before));
        REQUIRE_FALSE(gate.advance(before));
        REQUIRE(session.apply(actions[i]));
        REQUIRE(gate.advance(session.board()));
        CHECK_FALSE(gate.advance(session.board()));
        session = Session(root, Track::FirstBoard);
        REQUIRE_FALSE(session.stale());
        CHECK(session.completed() == i + 1);
        CHECK_FALSE(session.apply(actions[i]));
        if (i == 0) placed = read(sheet);
        if (i == 1) {
            const auto nets = kr::extract_schematic_netlist_memory("first.kicad_sch", {{"first.kicad_sch", read(sheet)}});
            CHECK(nets.components.size() == 2);
            CHECK(nets.nets.size() == 2);
        }
        if (i == 3) pads = read(path);
        if (i == 4) routed = read(path);
        if (i == 5) {
            kr::GuiDocument doc;
            doc.open(path);
            auto board = kr::read_kicad_pcb(doc.snapshot().design->board);
            CHECK(board.footprints.size() == 2);
            CHECK(board.segments.size() == 2);
            REQUIRE(board.zones.size() == 1);
            CHECK(board.zones[0].filled_polygons.size() == 1);
        }
        if (i == 7) CHECK(session.view().size() == 16);
    }
    CHECK_FALSE(session.lesson());
    CHECK(read(dir / "copper.svg") == session.board().copper_svg());
    SECTION("Restore the last valid board prefix") {
        write(dir / "copper.svg", "truncated");
        session.reload();
        CHECK(session.stale());
        REQUIRE(session.completed() == 8);
        REQUIRE(session.apply(Action::Export));
        write(path, routed);
        session.reload();
        CHECK(session.completed() == 5);
        write(path, pads);
        CHECK_FALSE(session.apply(Action::Pour));
        CHECK(session.completed() == 4);
        write(sheet, placed);
        session.reload();
        CHECK(session.completed() == 1);
        REQUIRE(session.apply(Action::Wire));
        write(sheet, "invalid");
        CHECK_FALSE(session.apply(Action::Erc));
        CHECK(session.completed() == 0);
        CHECK(session.stale());
    }
    SECTION("Reject a copied workspace, an edited hash and an invalid count") {
        const auto state = dir / "progress.json";
        const auto good = read(state);
        auto bad = good;
        bad[bad.rfind("sha256") + 9] = '!';
        write(state, bad);
        session.reload();
        CHECK(session.stale());
        CHECK(session.completed() == 8);
        write(state, good + "x");
        session.reload();
        CHECK(session.completed() == 0);
        bad = good;
        bad[bad.find("active") + 8] = '1';
        write(state, bad);
        session.reload();
        CHECK(session.completed() == 0);
        REQUIRE(session.apply(Action::Place));
        CHECK(session.board().wires.empty());
    }
}

TEST_CASE_METHOD(Project, "913 each workspace owns its local files", "[tutorial]") {
    REQUIRE_THROWS(Session("relative", Track::FirstBoard));
    Session session(root, Track::FirstBoard);
    REQUIRE(session.apply(Action::Place));
    fs::create_directory(root / "copy");
    fs::copy(session.directory(), root / "copy/first-board", fs::copy_options::recursive);
    Session copy(root / "copy", Track::FirstBoard);
    CHECK(copy.stale());
    CHECK(copy.completed() == 0);
    CHECK_THROWS(kr::tutorial::Spice{}.measure_native(Probe::AC));
}

void probes(const fs::path& root, bool native) {
    Session lesson(root, Track::Spice);
    CHECK_FALSE(lesson.apply(Action::Ac));
    REQUIRE(lesson.apply(Action::Load));
    CHECK_FALSE(lesson.apply(Action::Transient));
    REQUIRE(lesson.apply(Action::Ac, native));
    lesson = Session(root, Track::Spice);
    CHECK(lesson.native() == native);
    REQUIRE(lesson.completed() == 2);
    REQUIRE(lesson.apply(Action::Transient));
    lesson.reload();
    REQUIRE(lesson.completed() == 3);
    const double hz = kr::tutorial::crossing(Probe::AC, lesson.spice().samples(Probe::AC));
    const double us = kr::tutorial::crossing(Probe::Transient, lesson.spice().samples(Probe::Transient)) * 1e6;
    CHECK(std::abs(hz - 1591.54943) < .1);
    CHECK(std::abs(us - 100) < .1);
    write(lesson.directory() / "transient.csv", "invalid");
    lesson.reload();
    CHECK(lesson.completed() == 2);
    write(lesson.directory() / "ac.csv", "invalid");
    lesson.reload();
    CHECK(lesson.completed() == 1);
    write(lesson.directory() / "rc.cir", ".include other");
    CHECK_FALSE(lesson.apply(Action::Ac, native));
    CHECK(lesson.completed() == 0);
}

TEST_CASE_METHOD(Project, "913 offline RC probes use the native solver", "[tutorial]") {
    probes(root, true);
}
TEST_CASE_METHOD(Project, "913 offline RC probes use installed ngspice", "[tutorial]") {
    if (!std::getenv("KR_TEST_NGSPICE")) SKIP("Set KR_TEST_NGSPICE=1 to run ngspice.");
    probes(root, false);
}

TEST_CASE_METHOD(Project, "913 three replays agree with one and four workers", "[tutorial]") {
    std::string baseline;
    for (int workers : {1, 4}) {
        for (int repeat = 0; repeat < 3; ++repeat) {
            std::vector<std::future<std::string>> jobs;
            for (int i = 0; i < workers; ++i) {
                auto project = root / (std::to_string(workers) + "-" + std::to_string(repeat) + "-" + std::to_string(i));
                jobs.push_back(std::async(std::launch::async, [project] {
                    std::string result;
                    for (auto track : {Track::FirstBoard, Track::Spice}) {
                        Session lesson(project, track);
                        while (auto step = lesson.lesson())
                            if (!lesson.apply(step->action, true)) throw std::runtime_error("The step failed.");
                        for (const auto* name : {"progress.json", "copper.svg", "first.kicad_pcb", "first.kicad_sch",
                                                 "rc.cir", "ac.csv", "transient.csv"}) {
                            std::ifstream file(lesson.directory() / name, std::ios::binary);
                            if (!file) continue;
                            std::string text(std::istreambuf_iterator<char>(file), {});
                            // The absolute workspace is different for each run.
                            result += std::string_view(name) == "progress.json" ? text.substr(text.find(",\"native\"")) : text;
                        }
                    }
                    return result;
                }));
            }
            for (auto& job : jobs) {
                auto result = job.get();
                if (baseline.empty()) baseline = result;
                REQUIRE(result == baseline);
            }
        }
    }
}
}  // namespace
