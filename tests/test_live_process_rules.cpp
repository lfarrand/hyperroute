// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/live_process_rules.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <iterator>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;
using Kind = ProcessKind;
using Rule = ProcessRule;
using Face = dfa::Face;
using Rows = std::vector<ProcessFinding>;

LiveProcessBoard blank() {
    LiveProcessBoard board;
    board.outline = Shape::rect(-10000, -10000, 10000, 10000);
    return board;
}

LiveProcessItem item(Kind kind, Shape shape, std::string owner = {}, std::string net = {}) {
    LiveProcessItem f;
    f.kind = kind;
    f.shape = std::move(shape);
    f.owner = std::move(owner);
    f.net = std::move(net);
    return f;
}

bool has(const LiveProcessReport& report, Rule rule) {
    return std::ranges::any_of(report.findings, [&](const auto& row) { return row.rule == rule; });
}

const ProcessFinding& find(const LiveProcessReport& report, Rule rule) {
    for (const auto& row : report.findings)
        if (row.rule == rule) return row;
    throw std::logic_error("Missing process finding");
}

Rows difference(const Rows& a, const Rows& b) {
    Rows result;
    std::ranges::set_difference(a, b, std::back_inserter(result));
    return result;
}

// Compare all fields, including the witness, face, severity and both delta lists.
// Every preview is discarded before settling exactly the same draft.
void compare(LiveProcessChecker& checker, const LiveProcessBoard& board) {
    CAPTURE(board.revision);
    const auto before = checker.current() ? checker.current()->findings : Rows{};
    const auto oracle = complete_process_rules(board);
    const auto preview = checker.preview(board);
    CHECK(preview.revision == board.revision);
    CHECK(preview.findings == oracle.findings);
    CHECK(preview.added == difference(oracle.findings, before));
    CHECK(preview.removed == difference(before, oracle.findings));
    if (checker.current()) CHECK(checker.current()->findings == before);
    REQUIRE(checker.begin(board.revision));
    CHECK_FALSE(checker.current());
    REQUIRE(checker.settle(board));
    REQUIRE(checker.current());
    const auto& result = *checker.current();
    CHECK(result.revision == board.revision);
    CHECK(result.findings == oracle.findings);
    CHECK(result.added == preview.added);
    CHECK(result.removed == preview.removed);
    CHECK(result.candidate_pairs == preview.candidate_pairs);
}

TEST_CASE("Mask registration consumes both sides of a dam and one side of copper", "[live_process]") {
    auto board = blank();
    auto& r = board.rules;
    r.registration_um = 10;
    r.min_web_um = 80;
    auto& a = board.items["A"];
    a = item(Kind::pad, Shape::circle({0, 0}, 40));
    a.mask = Shape::circle({0, 0}, 50);
    auto& b = board.items["B"];
    b = a;
    b.pose.offset.x = 200;
    LiveProcessChecker checker;
    compare(checker, board);
    CHECK(checker.current()->fallback == ProcessFallback::first_revision);
    CHECK(checker.current()->findings.empty());
    b.pose.offset.x -= 0.002;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings == Rows{{Rule::mask_web, ProcessSeverity::error,
                                               Face::Front, "A", "B", 2, 99999, 0}});
    b.pose.offset.x = 500;
    board.items["V"] = item(Kind::via, Shape::circle({68, 0}, 10));
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings == Rows{{Rule::mask_exposure, ProcessSeverity::error,
                                               Face::Front, "A", "V", 2000, 54000, 0}});
    board.items.at("V").pose.offset.x = 2;
    ++board.revision;
    compare(checker, board);
    CHECK(find(*checker.current(), Rule::mask_exposure).deficit_nm == 0);
    board.items.at("V").pose.offset.x += 0.001;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    board.items.erase("V");
    b.pose.offset.x = 60;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.size() == 3);
    CHECK(find(*checker.current(), Rule::mask_web).deficit_nm == 100000);
}

TEST_CASE("Opening changes beyond the copper invalidate old and new ink markers", "[live_process]") {
    auto board = blank();
    board.rules.mask_expansion_um = 20;
    board.rules.legend_um = 5;
    auto& via = board.items["via"];
    via = item(Kind::via, Shape::circle({0, 0}, 5));
    via.mask = Shape::circle({-5000, 0}, 10);
    board.items["west"] = item(Kind::legend, Shape::circle({-5033, 0}, 1));
    board.items["east"] = item(Kind::legend, Shape::circle({5033, 0}, 1));
    LiveProcessChecker checker;
    compare(checker, board);
    CHECK(checker.current()->findings == Rows{{Rule::legend_opening, ProcessSeverity::error,
                                               Face::Front, "west", "via", 3000, -5031000, 0}});
    via.mask = Shape::circle({5000, 0}, 10);
    ++board.revision;
    compare(checker, board);
    REQUIRE(checker.current()->removed.size() == 1);
    CHECK(checker.current()->removed.front().first == "west");
    CHECK(checker.current()->added == Rows{{Rule::legend_opening, ProcessSeverity::error,
                                          Face::Front, "east", "via", 3000, 5031000, 0}});
    via.mask.reset();
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
}

TEST_CASE("A legend crosses exposed copper and a mask-only edit supersedes pending work", "[live_process]") {
    auto board = blank();
    auto& pad = board.items["pad"];
    pad = item(Kind::pad, Shape::rect(-20, -20, 20, 20));
    pad.mask = Shape::rect(-30, -30, 30, 30);
    auto& ink = board.items["ink"];
    ink = item(Kind::legend, Shape::capsule({0, -10}, {0, 10}, 2));
    ink.pose.offset.x = 40;
    LiveProcessChecker checker;
    CHECK_FALSE(checker.settle(board));
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    const auto original = board;
    ink.pose.offset.x = 0;
    ++board.revision;
    const auto drag = checker.preview(board);
    CHECK(has(drag, Rule::legend_pad));
    CHECK(has(drag, Rule::legend_opening));
    CHECK(checker.current()->findings.empty());
    CHECK(checker.preview(original).findings.empty());
    compare(checker, board);
    ink.pose.offset.x = 40;
    ++board.revision;
    REQUIRE(checker.begin(board.revision));
    const auto slow = board;
    CHECK(checker.preview(slow).findings.empty());
    board.rules.mask_expansion_um = 10;
    ++board.revision;
    REQUIRE(checker.begin(board.revision));
    CHECK_FALSE(checker.begin(slow.revision));
    CHECK_FALSE(checker.settle(slow));
    CHECK_FALSE(checker.current());
    REQUIRE(checker.settle(board));
    CHECK(checker.current()->fallback == ProcessFallback::settings);
    CHECK(checker.current()->findings == complete_process_rules(board).findings);
    CHECK(has(*checker.current(), Rule::legend_opening));
    CHECK_FALSE(has(*checker.current(), Rule::legend_pad));
    CHECK_FALSE(checker.settle(board));
    CHECK_FALSE(checker.settle(slow));
    auto undo = original;
    undo.revision = board.revision + 1;
    compare(checker, undo);
    CHECK(checker.current()->findings.empty());
    CHECK(checker.current()->removed.size() == 1);
    CHECK_FALSE(checker.begin(undo.revision));
}

TEST_CASE("Silk stroke witnesses follow the painted line and respect side and label", "[live_process]") {
    auto board = blank();
    auto& a = board.items["stroke-a"];
    a = item(Kind::legend, Shape::capsule({0, 0}, {100, 0}, 2), "label-1");
    auto& b = board.items["stroke-b"];
    b = item(Kind::legend, Shape::capsule({0, 9}, {100, 9}, 8), "label-2");
    LiveProcessChecker checker;
    compare(checker, board);
    const auto hit = find(*checker.current(), Rule::legend_overlap);
    CHECK(hit.x_nm == 50000);
    CHECK(hit.y_nm == 1500);
    b.owner = a.owner;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    b.owner = "label-2";
    b.pose.mirror_x = true;
    b.pose.offset.x = 100;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    a.pose = b.pose;
    ++board.revision;
    compare(checker, board);
    CHECK(find(*checker.current(), Rule::legend_overlap).face == Face::Back);
}

TEST_CASE("Court clearance includes concavities, cutouts, contact and off-board parts", "[live_process]") {
    auto board = blank();
    board.outline = Shape::polygon({{0, 0}, {1000, 0}, {1000, 500}, {500, 500}, {500, 1000}, {0, 1000}},
                                  {{{200, 200}, {300, 200}, {300, 300}, {200, 300}}});
    board.rules.courtyard_um = 50;
    board.rules.edge_um = 20;
    auto& a = board.items["A"];
    a = item(Kind::courtyard, Shape::rect(0, 0, 100, 100), "A");
    a.pose.offset = {20, 100};
    auto& b = board.items["B"];
    b = item(Kind::courtyard, Shape::rect(0, 0, 80, 80), "B");
    b.pose.offset = {160, 110};
    LiveProcessChecker checker;
    compare(checker, board);
    const auto& rows = *checker.current();
    CHECK(find(rows, Rule::courtyard_clearance).deficit_nm == 10000);
    CHECK(find(rows, Rule::courtyard_edge).deficit_nm == 10000);
    for (Vec2 pos : {Vec2{200, 200}, {480, 480}, {600, 600}, {-100, 500}, {0, 800}}) {
        b.pose.offset = pos;
        ++board.revision;
        compare(checker, board);
        CHECK(has(*checker.current(), Rule::courtyard_edge));
        CHECK_FALSE(has(*checker.current(), Rule::courtyard_clearance));
    }
    board.outline = Shape::rect(-5000, -5000, 5000, 5000);
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->fallback == ProcessFallback::outline);
    CHECK(checker.current()->findings.empty());
}

TEST_CASE("Two paste windows on the same footprint still need a bridge", "[live_process]") {
    auto board = blank();
    board.rules.paste_um = 25;
    board.items["w1"] = item(Kind::paste, Shape::rect(0, 0, 100, 100), "U");
    auto& w = board.items["w2"];
    w = item(Kind::paste, Shape::rect(0, 0, 80, 100), "U");
    w.pose.offset = {125, 0};
    LiveProcessChecker checker;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    w.pose.rot_deg = 90;
    w.pose.offset.x = 220;
    ++board.revision;
    compare(checker, board);
    CHECK(find(*checker.current(), Rule::paste_bridge).deficit_nm == 5000);
    board.items.erase("w1");
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    CHECK(checker.current()->candidate_pairs == 0);
}

LiveProcessBoard assembly() {
    auto board = blank();
    auto& body = board.items["body"];
    body = item(Kind::body, Shape::rect(-100, -100, 100, 100), "R1");
    body.height_um = 800;
    body.passive = ProcessPassive{"0402", {"left", "right"}};
    board.items["left"] = item(Kind::pad, Shape::rect(-500, -80, -300, 80), "R1", "P");
    board.items["right"] = item(Kind::pad, Shape::rect(300, -80, 500, 80), "R1", "N");
    board.rules.max_perimeter_delta_um = 20;
    return board;
}

TEST_CASE("Moving heat sinks rechecks the two terminals beyond the body bounds", "[live_process]") {
    auto board = assembly();
    LiveProcessChecker checker;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    auto& via = board.items["via"];
    via = item(Kind::via, Shape::circle({-420, 0}, 10), {}, "P");
    ++board.revision;
    compare(checker, board);
    const auto risk = find(*checker.current(), Rule::thermal_asymmetry);
    CHECK(risk.first == "body");
    CHECK(risk.terminals == board.items.at("body").passive->pads);
    CHECK(risk.severity == ProcessSeverity::warning);
    via.pose.offset.x = 6000;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    CHECK(checker.current()->passive_checks == 1);
    via.pose.offset.x += 1;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->passive_checks == 0);

    auto& sink = board.items["sink"];
    sink = item(Kind::trace, Shape::rect(-800, -30, -450, 30), {}, "P");
    ++board.revision;
    compare(checker, board);
    CHECK(find(*checker.current(), Rule::tombstoning).deficit_nm == 40000);
    for (Kind kind : {Kind::spoke, Kind::plane}) {
        sink.kind = kind;
        ++board.revision;
        compare(checker, board);
        CHECK(has(*checker.current(), Rule::thermal_asymmetry));
        CHECK(has(*checker.current(), Rule::tombstoning));
    }
    sink.net = "unrelated";
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    sink.net = "P";
    auto& left = board.items.at("left");
    left.pose.offset.x = 100;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    left.pose.offset.x = 0;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.size() == 2);
    board.items.erase("sink");
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
}

TEST_CASE("Removing a passive clears its warnings and keeps independent markers", "[live_process]") {
    auto board = assembly();
    board.items["via"] = item(Kind::via, Shape::circle({-420, 0}, 10), {}, "P");
    board.items["first"] = item(Kind::paste, Shape::circle({4000, 0}, 60));
    board.items["second"] = board.items["first"];
    LiveProcessChecker checker;
    compare(checker, board);
    REQUIRE(checker.current()->findings.size() == 2);
    const auto original = board;
    for (const auto* id : {"left", "right", "body"}) board.items.erase(id);
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->passive_checks == 0);
    CHECK(has(*checker.current(), Rule::paste_bridge));
    CHECK_FALSE(has(*checker.current(), Rule::thermal_asymmetry));
    board = original;
    board.revision = 2;
    compare(checker, board);
    CHECK(checker.current()->added.size() == 1);
    board.items.at("body").passive.reset();
    ++board.revision;
    compare(checker, board);
    CHECK_FALSE(has(*checker.current(), Rule::thermal_asymmetry));
}

TEST_CASE("The wave query reaches a downstream pad and excludes the casting component", "[live_process]") {
    auto board = assembly();
    board.rules.wave = ProcessWave{Face::Front, 0, 45};
    auto& other = board.items["other"];
    other = item(Kind::pad, Shape::circle({0, 0}, 20), "U");
    other.pose.offset = {950, 0};
    LiveProcessChecker checker;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    other.pose.offset.x = 880;
    ++board.revision;
    compare(checker, board);
    const auto row = find(*checker.current(), Rule::wave_shadow);
    CHECK(row.first == "body");
    CHECK(row.second == "other");
    CHECK(row.x_nm == 880000);
    CHECK(row.y_nm == 0);
    board.items.at("body").height_um = 100;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
    board.rules.wave->direction_deg = 90;
    other.pose.offset = {0, 160};
    ++board.revision;
    compare(checker, board);
    CHECK(has(*checker.current(), Rule::wave_shadow));
    other.pose.mirror_x = true;
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
}

TEST_CASE("Invalid drafts stay pending and uncertainty survives superseding edits", "[live_process]") {
    auto board = assembly();
    LiveProcessChecker checker;
    compare(checker, board);
    REQUIRE(checker.begin(++board.revision, false));
    REQUIRE(checker.begin(++board.revision));
    const auto left = board.items.at("left");
    board.items.erase("left");
    CHECK_THROWS_AS(checker.settle(board), std::invalid_argument);
    CHECK_FALSE(checker.current());
    board.items["left"] = left;
    REQUIRE(checker.settle(board));
    CHECK(checker.current()->fallback == ProcessFallback::unknown_dependency);
    CHECK(checker.current()->findings == complete_process_rules(board).findings);
    const auto reject = [&](LiveProcessBoard bad) {
        CHECK_THROWS_AS(checker.preview(bad), std::invalid_argument);
        CHECK(checker.current()->revision == board.revision);
    };
    auto bad = board;
    bad.rules.paste_um = -1;
    reject(bad);
    bad = board;
    bad.rules.wave = ProcessWave{Face::Front, 0, 90};
    reject(bad);
    bad = board;
    bad.items["left"].shape = Shape::polygon({{0, 0}, {3, 3}, {3, 0}, {0, 3}});
    reject(bad);
    bad = board;
    bad.items["left"].pose.offset.x = std::numeric_limits<double>::quiet_NaN();
    reject(bad);
    bad = board;
    bad.items["body"].passive->pads[1] = "left";
    reject(bad);
    bad = board;
    bad.outline.holes = {Shape::rect(0, 0, 50, 50), Shape::rect(25, 25, 100, 100)};
    reject(bad);
}

TEST_CASE("Spatial queries skip unrelated pairs and retain all remote markers", "[live_process]") {
    auto board = blank();
    for (int i = 0; i < 128; ++i) {
        auto stroke = item(Kind::legend, Shape::circle({0, 0}, 30));
        const int pair_index = i / 2;
        stroke.pose.offset.x = (pair_index - 32) * 100000.;
        board.items.emplace(std::to_string(i), stroke);
    }
    LiveProcessChecker checker;
    compare(checker, board);
    CHECK(checker.current()->findings.size() == 64);
    auto& ink = board.items.at("0");
    ink.pose.offset.x += 100000;
    ++board.revision;
    CHECK(checker.preview(board).indexed_items == 1);
    compare(checker, board);
    CHECK(checker.current()->candidate_pairs == 2);
    CHECK(checker.current()->added.size() == 2);
    CHECK(checker.current()->removed.size() == 1);
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->candidate_pairs == 0);
    CHECK(checker.preview(board).indexed_items == 0);
    CHECK(checker.current()->added.empty());
    CHECK(checker.current()->removed.empty());
    board.items.clear();
    ++board.revision;
    compare(checker, board);
    CHECK(checker.current()->findings.empty());
}

LiveProcessBoard mixed_board() {
    auto board = assembly();
    board.rules.min_web_um = 70;
    board.rules.registration_um = 12;
    board.rules.paste_um = 40;
    board.rules.courtyard_um = 25;
    board.rules.edge_um = 60;
    board.rules.legend_um = 20;
    board.rules.wave = ProcessWave{Face::Front, 35, 40};
    board.outline = Shape::rect(-1800, -1800, 1800, 1800);
    board.items["right"].mask = Shape::rect(280, -100, 520, 100);
    board.items["left"].mask = Shape::rect(-520, -100, -280, 100);
    board.items["court"] = item(Kind::courtyard, Shape::rect(-600, -180, 600, 180), "R1");
    board.items["aperture"] = item(Kind::paste, Shape::rect(-490, -70, -310, 70), "R1");
    board.items["legend"] = item(Kind::legend, Shape::capsule({-300, 0}, {300, 0}, 20));
    board.items["via"] = item(Kind::via, Shape::circle({0, 0}, 40), {}, "P");
    board.items["via"].mask = Shape::circle({0, 0}, 55);
    board.items["trace"] = item(Kind::trace, Shape::rect(-1200, -40, -450, 40), {}, "P");
    board.items["label"] = item(Kind::legend, Shape::capsule({-800, -400}, {800, 400}, 20));
    board.items["fixed"] = item(Kind::courtyard, Shape::rect(-120, -500, 120, 500), "U1");
    board.items["window"] = item(Kind::paste, Shape::circle({0, 0}, 120), "U1");
    board.items["pin"] = item(Kind::pad, Shape::circle({0, 0}, 120), "U1");
    board.items["pin"].mask = Shape::circle({0, 0}, 140);
    return board;
}

TEST_CASE("Every unsaved move, flip, label edit, deletion and undo agrees with all pairs", "[live_process]") {
    const auto original = mixed_board();
    std::set<Rule> observed;
    for (unsigned seed = 655; seed < 655 + 128; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        auto board = original;
        LiveProcessChecker checker;
        compare(checker, board);
        auto coordinate = [&]() { return static_cast<double>(rng() % 2401) - 1200; };
        for (int i = 0; i < 32; ++i) {
            CAPTURE(i);
            const Transform pose{{coordinate(), coordinate()}, static_cast<double>(rng() % 360), rng() % 2 == 0};
            switch (i % 8) {
                case 0:
                    for (auto& [id, f] : board.items)
                        if (f.owner == "R1") f.pose = pose;
                    break;
                case 1: board.items.at("legend").pose = pose; break;
                case 2: board.items.at("pin").mask = Shape::circle({0, 0}, 100 + rng() % 250); break;
                case 3: board.items.at("via").pose = pose; break;
                case 4:
                    if (!board.items.erase("extra")) board.items.emplace("extra", board.items.at("legend"));
                    break;
                case 5: board.items.at("pin").pose = pose; break;
                case 6: board.items.at("trace").pose = pose; break;
                case 7: board.items.at("label").pose = pose; break;
            }
            ++board.revision;
            compare(checker, board);
            CHECK(checker.current()->fallback == ProcessFallback::none);
            for (const auto& row : checker.current()->findings) observed.insert(row.rule);
        }
        auto restored = original;
        restored.revision = board.revision + 1;
        compare(checker, restored);
        CHECK(checker.current()->findings == complete_process_rules(original).findings);
    }
    CHECK(observed.contains(Rule::mask_web));
    CHECK(observed.contains(Rule::legend_opening));
    CHECK(observed.contains(Rule::courtyard_clearance));
    CHECK(observed.contains(Rule::paste_bridge));
    CHECK(observed.contains(Rule::wave_shadow));
}

TEST_CASE("Replaying the same drag after unrelated history gives identical sorted markers", "[live_process]") {
    auto board = mixed_board();
    LiveProcessChecker first, second;
    compare(first, board);
    auto reordered = board;
    reordered.items.clear();
    for (auto it = board.items.rbegin(); it != board.items.rend(); ++it)
        reordered.items.insert(*it);
    reordered.items.at("via").pose.offset.x = 200000;
    compare(second, reordered);
    ++board.revision;
    compare(second, board);
    ++board.revision;
    board.items.at("via").pose.offset = {-500, 0};
    board.items.at("legend").pose = {{100, -200}, 45, false};
    const auto a = first.preview(board);
    const auto b = second.preview(board);
    CHECK(a.findings == b.findings);
    CHECK(a.added == b.added);
    CHECK(a.removed == b.removed);
    CHECK(a.candidate_pairs == b.candidate_pairs);
    CHECK(first.preview(board).findings == a.findings);
}
}  // namespace
