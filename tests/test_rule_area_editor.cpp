// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_document.hpp"
#include "kr/rule_area_editor.hpp"
#include "kr/placement_io.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <fstream>
#include <random>

namespace {
using namespace kr;
namespace fs = std::filesystem;

const std::string board_text = R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (gr_rect (start 0 0) (end 30 20) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
  (segment (start 1 15) (end 12 15) (width 0.20) (layer "F.Cu") (net "CLK"))
  (segment (start 1 5) (end 12 5) (width 0.20) (layer "F.Cu") (net "SIG"))
  (segment (start 1 7) (end 12 7) (width 0.20) (layer "B.Cu") (net "SIG"))
  (segment (start 1 9) (end 12 9) (width 0.20) (layer "F.Cu") (net "OTHER"))
))";

std::string bytes(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

struct Project {
    fs::path dir = fs::temp_directory_path() / ("kr-area-" + std::to_string(std::random_device{}()));
    fs::path board = dir / "test.kicad_pcb";
    fs::path rules = dir / "test.kicad_dru";
    fs::path project = dir / "test.kicad_pro";

    Project() {
        REQUIRE(fs::create_directory(dir));
        std::ofstream(board, std::ios::binary) << board_text;
        std::ofstream(project) << R"({"board":{"design_settings":{"rules":{
            "min_clearance":0.15,"min_track_width":0.10,"min_hole_clearance":0.17}}}})";
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

LocalRuleArea box() {
    return {"Bus", LocalRuleArea::box({8000, 10000}, {2000, 2000}), {"F.Cu"},
            {AreaObject::Track, AreaObject::Via}, {"SIG", "CLK"}, {250, 300, 350}, 10, {}};
}

LocalRuleArea triangle() {
    return {"Corner", {{4000, 2000}, {11000, 5000}, {4000, 8000}}, {"F.Cu", "B.Cu"},
            {AreaObject::Track}, {"SIG"}, {500, 210, 350}, 1, {}};
}

TEST_CASE_METHOD(Project, "907 View Only permits rule inspection but stops publication", "[907][rule_area_editor]") {
    std::ofstream(rules) << "(version 1)\n";
    const auto original_rules = bytes(rules), original_project = bytes(project);
    RuleAreaEditor editor(board);
    editor.areas = {box(), triangle()};
    GuiDocument doc;
    doc.open(board);
    doc.set_view_only(true);
    CHECK(editor.inspect({5000, 5000}, "F.Cu", AreaObject::Track, "SIG").clearance.effective_um == 500);
    CHECK_THROWS_WITH(editor.save(), "View Only: The project is read-only. No changes permitted.");
    CHECK(bytes(board) == board_text);
    CHECK(bytes(rules) == original_rules);
    CHECK(bytes(project) == original_project);
}

TEST_CASE_METHOD(Project, "Local areas select each minimum at a trace boundary", "[rule_area_editor]") {
    std::ofstream(rules) << "(version 1)\n# Keep this project comment.\n";
    const auto initial = bytes(rules);
    RuleAreaEditor editor(board);
    editor.areas = {box(), triangle()};
    const auto preview = editor.inspect({5000, 5000}, "F.Cu", AreaObject::Track, "SIG");
    CHECK(preview.clearance.effective_um == 500);
    CHECK(preview.track_width.effective_um == 300);
    CHECK(preview.hole_clearance.source_name.find("Bus") != std::string::npos);
    editor.save();
    REQUIRE(bytes(rules).starts_with(initial));
    RuleAreaEditor loaded(board);
    REQUIRE(loaded.areas.size() == 2);
    CHECK(loaded.areas[0].objects == box().objects);
    CHECK(loaded.areas[0].nets == box().nets);
    CHECK(loaded.areas[1].layers == triangle().layers);
    CHECK(loaded.areas[0].priority == 10);
    const auto engine = DruRuleEngine::compile_from_files(board.string());
    REQUIRE(engine.ok());
    const int net = engine.net_index("SIG"), layer = engine.layer_index("F.Cu");
    struct Sample {
        double x;
        AreaPosition bus;
        double gap, width, hole;
    };
    for (auto sample : {Sample{1000, AreaPosition::Outside, 150, 100, 170},
                        Sample{2000, AreaPosition::OnBoundary, 250, 300, 350},
                        Sample{3000, AreaPosition::Inside, 250, 300, 350},
                        Sample{5000, AreaPosition::Inside, 500, 300, 350},
                        Sample{8000, AreaPosition::OnBoundary, 500, 300, 350},
                        Sample{9000, AreaPosition::Outside, 500, 210, 350},
                        Sample{12000, AreaPosition::Outside, 150, 100, 170}}) {
        CAPTURE(sample.x);
        Vec2 p{sample.x, 5000};
        auto hit = loaded.inspect(p, "F.Cu", AreaObject::Track, "SIG");
        REQUIRE(hit.areas.size() == 2);
        CHECK(hit.areas[0].position == sample.bus);
        CHECK(hit.clearance.effective_um == sample.gap);
        CHECK(hit.track_width.effective_um == sample.width);
        CHECK(hit.hole_clearance.effective_um == sample.hole);
        ClearanceQuery q;
        q.layer_idx = layer;
        q.net_a = net;
        q.point_um = p;
        q.single_net = true;
        CHECK(engine.query_clearance(q).effective_um == hit.clearance.effective_um);
        CHECK(engine.query_track_width({net, layer, DruItemType::Track, p, {}}).effective_um ==
              hit.track_width.effective_um);
        CHECK(engine.query_hole_clearance(net, layer, p).effective_um == hit.hole_clearance.effective_um);
    }
    WidthQuery crossing{net, layer, DruItemType::Track, {}, std::pair{Vec2{1000, 5000}, Vec2{12000, 5000}}};
    CHECK(engine.query_track_width(crossing).effective_um == 300);
    std::reverse(loaded.areas.begin(), loaded.areas.end());
    CHECK(loaded.inspect({5000, 5000}, "F.Cu", AreaObject::Track, "SIG").hole_clearance.source_name ==
          preview.hole_clearance.source_name);
    loaded.areas.erase(loaded.areas.begin());
    loaded.areas[0].limits.track_width_um = 450;
    loaded.save();
    CHECK(RuleAreaEditor(board).inspect({5000, 5000}, "F.Cu", AreaObject::Track, "SIG").track_width.effective_um == 450);
    loaded.areas.clear();
    loaded.save();
    CHECK(bytes(board) == board_text);
    CHECK(bytes(rules) == initial);
}

TEST_CASE_METHOD(Project, "Local areas exclude other layers nets and objects", "[rule_area_editor]") {
    RuleAreaEditor editor(board);
    editor.areas = {box()};
    auto gap = [&](AreaObject object, const std::string& layer, const std::string& net) {
        return editor.inspect({4000, 5000}, layer, object, net).clearance.effective_um;
    };
    CHECK(gap(AreaObject::Track, "B.Cu", "SIG") == 150);
    CHECK(gap(AreaObject::Track, "F.Cu", "OTHER") == 150);
    CHECK(gap(AreaObject::Track, "F.Cu", "") == 150);
    CHECK(gap(AreaObject::Via, "F.Cu", "CLK") == 250);
    CHECK(gap(AreaObject::Pad, "F.Cu", "SIG") == 150);
    CHECK_THROWS(gap(AreaObject::Track, "F.Mask", "SIG"));
    CHECK_THROWS(gap(AreaObject::Track, "F.Cu", "UNKNOWN"));
    auto& a = editor.areas.front();
    a.nets.clear();
    a.objects = {AreaObject::Pad, AreaObject::Zone};
    a.limits = {400, 0, 0};
    editor.save();
    CHECK(gap(AreaObject::Zone, "F.Cu", "OTHER") == 400);
    CHECK(gap(AreaObject::Pad, "F.Cu", "SIG") == 400);
    CHECK(gap(AreaObject::Via, "F.Cu", "SIG") == 150);
}

TEST_CASE_METHOD(Project, "A placement group has no copper restriction", "[rule_area_editor]") {
    RuleAreaEditor editor(board);
    auto a = box();
    a.objects = {AreaObject::Footprint};
    a.placement_group = "Power stage";
    editor.areas = {a};
    CHECK_THROWS(editor.save());
    editor.areas[0].nets.clear();
    editor.areas[0].limits = {};
    editor.save();
    RuleAreaEditor loaded(board);
    const Vec2 p{3000, 3000};
    CHECK(loaded.inspect(p, "F.Cu", AreaObject::Footprint, "Power stage").areas.at(0).position == AreaPosition::Inside);
    CHECK(loaded.inspect(p, "F.Cu", AreaObject::Footprint, "Other").areas.empty());
    CHECK(loaded.inspect(p, "F.Cu", AreaObject::Track, "SIG").clearance.effective_um == 150);
    const auto placement = extract_placement_board(read_kicad_pcb_file(board.string()));
    REQUIRE(placement.keepouts.size() == 1);
    CHECK(placement.keepouts.front().is_placement_rule_area);
    CHECK(placement.keepouts.front().placement_group == "Power stage");
    CHECK_FALSE(placement.keepouts.front().forbid_tracks);
}

TEST_CASE_METHOD(Project, "Invalid local areas leave both files intact", "[rule_area_editor]") {
    RuleAreaEditor editor(board, {180, 200, 220});
    for (auto limits : {AreaLimits{149, 300, 350}, AreaLimits{250, 199, 350}, AreaLimits{250, 300, 219},
                        AreaLimits{250.0001, 300, 350}, AreaLimits{}}) {
        editor.areas = {box()};
        editor.areas[0].limits = limits;
        CHECK_THROWS(editor.save());
    }
    editor.areas = {box(), box()};
    CHECK_THROWS(editor.save());
    editor.areas = {box()};
    auto& a = editor.areas[0];
    a.name = "Bus*";
    CHECK_THROWS(editor.save());
    a = box();
    a.nets = {"S?G"};
    CHECK_THROWS(editor.save());
    a = box();
    a.layers = {"*.Cu"};
    CHECK_THROWS(editor.save());
    a = box();
    a.outline_um = {{0, 0}, {500, 500}, {500, 0}, {0, 500}};
    CHECK_THROWS(editor.save());
    a.outline_um = LocalRuleArea::box({0, 0}, {0, 500});
    CHECK_THROWS(editor.save());
    CHECK(bytes(board) == board_text);
    CHECK_FALSE(fs::exists(rules));
}

TEST_CASE_METHOD(Project, "Local areas reject unsupported or stale rules before a write", "[rule_area_editor]") {
    std::ofstream(rules) << R"DRU((version 1)
(rule "unknown" (condition "A.unknownPredicate('X')") (constraint clearance (min 0.3mm))))DRU";
    const auto bad = bytes(rules);
    CHECK_THROWS(RuleAreaEditor{board});
    CHECK(bytes(rules) == bad);
    std::ofstream(rules) << "(version 1)\n(rule \"floor\" (constraint clearance (min 0.4mm)))\n";
    RuleAreaEditor editor(board);
    editor.areas = {box()};
    CHECK_THROWS(editor.save());
    editor.areas[0].limits.clearance_um = 450;
    std::ofstream(rules, std::ios::app) << "# External edit\n";
    CHECK_THROWS(editor.save());
    CHECK(bytes(board) == board_text);
    RuleAreaEditor current(board);
    current.areas = editor.areas;
    current.save();
    auto changed = bytes(rules);
    changed.replace(changed.find("0.450000mm"), 10, "0.200000mm");
    std::ofstream(rules, std::ios::binary) << changed;
    CHECK_THROWS(RuleAreaEditor{board});
}

TEST_CASE_METHOD(Project, "A local selector must identify one name", "[rule_area_editor]") {
    RuleAreaEditor editor(board);
    editor.areas = {box(), triangle()};
    editor.areas[1].name = "BUS";
    CHECK_THROWS(editor.save());

    auto text = board_text;
    text.insert(text.rfind(')'), R"((segment (start 1 4) (end 2 4) (width 0.2) (layer "F.Cu") (net "sig")))");
    std::ofstream(board, std::ios::binary) << text;
    RuleAreaEditor ambiguous(board);
    ambiguous.areas = {box()};
    CHECK_THROWS(ambiguous.save());
    CHECK_FALSE(fs::exists(rules));
    CHECK(bytes(board) == text);
}

TEST_CASE_METHOD(Project, "A new area cannot activate an existing condition", "[rule_area_editor]") {
    std::ofstream(rules) << R"DRU((version 1)
(rule "reserved" (condition "A.intersectsArea( 'B*' )") (constraint clearance (min 0.2mm))))DRU";
    RuleAreaEditor editor(board);
    editor.areas = {box()};
    CHECK_THROWS(editor.save());
    editor.areas = {triangle()};
    editor.save();
    CHECK(RuleAreaEditor(board).areas.at(0).name == "Corner");
    std::ofstream(rules) << R"DRU((version 1)
(rule "two" (condition "A.Type == 'Track'") (condition "A.unknown()") (constraint clearance (min 0.2mm))))DRU";
    CHECK_THROWS(RuleAreaEditor{board});
}

TEST_CASE_METHOD(Project, "The inspector keeps the project and process minima", "[rule_area_editor]") {
    std::ofstream(project) << R"({"board":{"design_settings":{"rules":{"min_clearance":0.25}}},
        "net_settings":{"classes":[{"name":"Default","clearance":0.3}]}})";
    RuleAreaEditor editor(board, {180, 200, 220});
    editor.areas = {box()};
    CHECK_THROWS(editor.save());
    editor.areas[0].limits = {350, 300, 230};
    CHECK_THROWS(editor.save());
    editor.areas[0].limits = {350, 300, 250};
    const auto outer = editor.inspect({500, 500}, "F.Cu", AreaObject::Track, "SIG");
    CHECK(outer.track_width.effective_um == 200);
    CHECK(outer.hole_clearance.effective_um == 250);
    std::ofstream(project) << "{}";
    CHECK_THROWS(editor.save());
    CHECK_FALSE(fs::exists(rules));
}

TEST_CASE_METHOD(Project, "A concave area preserves the recess and the board floor", "[rule_area_editor]") {
    RuleAreaEditor editor(board);
    editor.areas = {box()};
    auto& a = editor.areas.front();
    a.outline_um = {{1000, 1000}, {6000, 1000}, {6000, 2500}, {2000.125, 2500},
                    {2000.125, 7000}, {1000, 7000}};
    a.limits.clearance_um = 149;
    CHECK_THROWS(editor.save());
    a.limits.clearance_um = 150;
    editor.save();
    RuleAreaEditor loaded(board);
    auto inspect = [&](double x) { return loaded.inspect({x, 4000}, "F.Cu", AreaObject::Track, "SIG"); };
    CHECK(inspect(2000.125).areas.at(0).position == AreaPosition::OnBoundary);
    CHECK(inspect(2000.124).track_width.effective_um == 300);
    CHECK(inspect(2000.126).track_width.effective_um == 100);
    auto altered = bytes(board);
    altered.replace(altered.find("(tracks allowed)"), 16, "(tracks not_allowed)");
    std::ofstream(board, std::ios::binary) << altered;
    CHECK_THROWS(RuleAreaEditor{board});
}

}  // namespace
