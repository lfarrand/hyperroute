// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_house_rules_brief.hpp"
#include "kr/gui_ai_spatial_overlay.hpp"
#include "kr/input_sha256.hpp"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iterator>
#include <stdexcept>

namespace {
using namespace kr::gui_ai;
using namespace kr::ai_house;
namespace fs = std::filesystem;

struct Project {
    fs::path dir;
    Project() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("dd-fixture-" + std::to_string(stamp));
        if (!fs::create_directory(dir)) throw std::runtime_error("Temporary project exists");
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

SpatialPoint at(std::int64_t x, std::int64_t y, std::int64_t z = 0) {
    return {{x, y}, z};
}

TEST_CASE("DD lasso bounds a 5000-net graph, including the serialized links", "[951]") {
    using enum SpatialKind;
    SpatialScene scene;
    for (int i = 0; i < 5000; ++i) {
        const auto id = std::to_string(i);
        scene[{Net, "bus-" + id}] = {};
        scene[{Component, "R" + id}] = {at(i * 10, 0), {}, {"bus-" + id}, {}};
    }
    auto& ic = scene[{Component, "U1"}];
    ic = {at(2, 2), {}, {"bus-0", "bus-1"},
          {{{3, 0, 0}, "2", "RX", kr::pdf_datasheet::PinRole::Input, "out-of-scope description"},
           {{2, 0, 0}, "1", "TX", kr::pdf_datasheet::PinRole::Output, ""}}};
    scene[{Component, "R1"}].nets.insert("bus-4999"); // Three edges from U1.
    scene[{ReturnPlane, "plane"}] = {at(3, 3, -2), {}, {"bus-0"}, {}};
    scene[{Copper, "trace"}] = {at(5, 5), at(6, 7), {"bus-1"}, {}};
    Lasso box{{{2, 2}, {3, 3}}, {{0, 1}}, 0, 4096};
    const auto seed = micro_snapshot(scene, box);
    REQUIRE(seed.distance.size() == 1);
    CHECK(seed.json_lines.find("bus-") == std::string::npos);
    CHECK(seed.json_lines.find("description") == std::string::npos);
    CHECK(seed.json_lines.find(R"(["1","TX","output",2],["2","RX","input",3])") != std::string::npos);
    std::reverse(ic.pins.begin(), ic.pins.end());
    CHECK(micro_snapshot(scene, box) == seed);
    box.hops = 1;
    const auto one = micro_snapshot(scene, box);
    REQUIRE(one.distance.size() == 3);
    CHECK(one.distance.at({Net, "bus-1"}) == 1);
    CHECK(one.json_lines.find("R1") == std::string::npos);
    box.hops = 2;
    const auto two = micro_snapshot(scene, box);
    REQUIRE(two.distance.size() == 7);
    CHECK(two.distance.at({ReturnPlane, "plane"}) == 2);
    CHECK(two.distance.at({Copper, "trace"}) == 2);
    CHECK(two.distance.at({Component, "R1"}) == 2);
    CHECK(two.json_lines.find("bus-4999") == std::string::npos);
    CHECK(two.json_lines.find("R4999") == std::string::npos);
    box.token_budget = one.json_lines.size();
    const auto packed = micro_snapshot(scene, box);
    CHECK(packed.truncated);
    CHECK(packed.json_lines == one.json_lines);
    box.token_budget = seed.json_lines.size() - 1;
    CHECK(micro_snapshot(scene, box).json_lines.empty());
    box = {{{-1, -1}, {50000, 10}}, {}, 2, 4u << 20};
    const auto serial = micro_snapshot(scene, box);
    REQUIRE(serial.distance.size() == scene.size());
    REQUIRE_FALSE(serial.truncated);
    std::vector<std::future<MicroSnapshot>> jobs;
    for (int i = 0; i < 4; ++i)
        jobs.push_back(std::async(std::launch::async, [&] { return micro_snapshot(scene, box); }));
    for (auto& job : jobs) CHECK(job.get() == serial);
}

TEST_CASE("DD concave lasso checks whole segments, boundary touches and invalid inputs", "[951]") {
    using enum SpatialKind;
    Lasso l{{{0, 0}, {8, 0}, {8, 8}, {5, 8}, {5, 3}, {3, 3}, {3, 8}, {0, 8}}, {}, 0, 2048};
    SpatialScene scene;
    scene[{Copper, "cross"}] = {at(1, 5), at(7, 5), {}, {}};
    scene[{Copper, "bridge"}] = {at(3, 8), at(5, 8), {}, {}};
    scene[{Copper, "edge"}] = {at(1, 3), at(7, 3), {}, {}};
    scene[{Copper, "leaves"}] = {at(1, 1), at(4, 9), {}, {}};
    scene[{Net, "CLK\"A"}] = {at(2, 2), {}, {}, {}};
    const auto got = micro_snapshot(scene, l);
    REQUIRE(got.distance.size() == 2);
    CHECK(got.distance.contains({Copper, "edge"}));
    CHECK(got.json_lines.find("CLK\\\"A") != std::string::npos);
    std::reverse(l.outline.begin(), l.outline.end());
    CHECK(micro_snapshot(scene, l) == got);
    l.hops = 3;
    CHECK_THROWS_AS(micro_snapshot(scene, l), std::invalid_argument);
    l.hops = 0;
    l.depth_nm = {{2, 1}};
    CHECK_THROWS(micro_snapshot(scene, l));
    l.depth_nm.reset();
    l.outline = {{0, 0}, {4, 4}, {0, 4}, {4, 0}};
    CHECK_THROWS(micro_snapshot(scene, l));
    l.outline = {{0, 0}, {0, 1}};
    CHECK_THROWS(micro_snapshot(scene, l));
    l.outline = {{0, 0}, {1, 1}};
    scene[{Component, "bad"}] = {at(0, 0), {}, {"missing"}, {}};
    CHECK_THROWS(micro_snapshot(scene, l));
}

TEST_CASE("DD HUD numbers come only from the exact probe and solver result", "[951]") {
    Probe p{ProbeTool::TwoPads, ProbeAction::ExplainInductance, at(0, 0), at(1250, 0),
            kr::input_sha256("board"), "pads A and B"};
    ProbeReading evidence{p, 18000, "loop solver", true};
    auto get = [&] { return probe_chip(p, [&](const Probe&) { return evidence; }); };
    auto chip = get();
    REQUIRE(chip);
    CHECK(chip->label == "Why is this loop 18 nH?");
    CHECK(chip->prompt.starts_with(chip->label));
    CHECK(chip->evidence == evidence);
    CHECK_FALSE(probe_chip(p, {}));
    CHECK_FALSE(probe_chip(p, [](const Probe&) { return std::nullopt; }));
    evidence.verified = false;
    CHECK_FALSE(get());
    evidence.verified = true;
    evidence.source = " ";
    CHECK_FALSE(get());
    evidence.source = "solver";
    evidence.value = -1;
    CHECK_FALSE(get());
    evidence.value = 400000;
    evidence.probe.to = at(1, 1);
    CHECK_FALSE(get());
    evidence.probe = p;
    evidence.probe.board_sha256 = kr::input_sha256("old");
    CHECK_FALSE(get());
    p.tool = ProbeTool::CrossSection;
    p.action = ProbeAction::CheckCreepage;
    evidence.probe = p;
    REQUIRE(get());
    CHECK(get()->label == "Check 400 V creepage here");
    p.action = ProbeAction::SimulateRC;
    evidence = {p, 5, "transient", true};
    REQUIRE(get());
    CHECK(get()->prompt.starts_with("Simulate this RC stage (0.005 ns)"));
    p.tool = ProbeTool::Ruler;
    p.action = ProbeAction::ExplainDistance;
    auto gap = probe_chip(p, [](const Probe& q) {
        return ProbeReading{q, q.to.xy.x - q.from.xy.x, "geometry", true};
    });
    REQUIRE(gap);
    CHECK(gap->label == "Explain this 1.25 um gap");
    p.action = static_cast<ProbeAction>(99);
    evidence.probe = p;
    CHECK_FALSE(get());
    p.board_sha256.clear();
    CHECK_FALSE(get());
}

TEST_CASE("DD overlay catches all seeded faults on symbol and footprint", "[951]") {
    using enum PinVerdict;
    std::vector<DatasheetPin> d{{"1", "TX", "output"}, {"2", "RX", "input"},
        {"3", "VDD", "3V3"}, {"4", "EP", "GND", true}, {"5", "CLK", "clock"}};
    std::vector<SymbolPin> s{{"2", "TX", "output"}, {"1", "RX", "input"},
        {"3", "VDD", "3V3"}, {"4", "EP", "GND"}, {"5", "CLK", "clock"}};
    std::vector<FootprintPad> f{{"1", "output", {}}, {"2", "input", {}}, {"3", "5V", {}},
        {"4", "GND", 0}, {"5", "clock", {}}, {"6", "extra", {}}};
    auto rows = verify_pinout(d, s, f);
    REQUIRE(rows.size() == 6);
    CHECK(rows[0].verdict == Swapped);
    CHECK(rows[1].verdict == Swapped);
    CHECK(rows[2].verdict == WrongRail);
    CHECK(rows[3].verdict == MissingThermalVia);
    CHECK(rows[4].verdict == OK);
    CHECK(rows[5].verdict == Unverified);
    CHECK(rows[0].symbol->pin_name == "RX");
    std::swap(s[0].pin_number, s[1].pin_number);
    std::swap(f[0].rail_or_role, f[1].rail_or_role);
    f[3].thermal_vias.reset();
    s[4].pin_name = "other";
    rows = verify_pinout(d, s, f);
    CHECK(rows[0].verdict == Swapped);
    CHECK(rows[1].verdict == Swapped);
    CHECK(rows[3].verdict == Unverified);
    CHECK(rows[4].verdict == Unverified);
    f[3].thermal_vias = 1;
    CHECK(verify_pinout(d, s, f)[3].verdict == OK);
    f.push_back(f[3]);
    f.push_back(f[3]);
    s[2].rail_or_role.clear();
    rows = verify_pinout(d, s, f);
    CHECK(rows[2].verdict == Unverified);
    CHECK(rows[3].verdict == Unverified);
    CHECK(verify_pinout({{"1", "VDD", "Unknown"}}, {{"1", "VDD", "Unknown"}},
                        {{"1", "Unknown", {}}}).at(0).verdict == Unverified);
}

TEST_CASE("DD style scope is field-wise, cited and subordinate to hard checks", "[954]") {
    constexpr auto user = R"({"schema_version":1,"fab_house":"local","stackup_id":"four",
        "preferred_passives":["0402","0603"],"preferred_esd_ldo":"local ESD",
        "testpoint_policy":"each rail","silkscreen_policy":"top","naming_conventions":"snake"})";
    constexpr auto project = R"({"schema_version":1,"stackup_id":"two","preferred_passives":["0201"]})";
    auto rules = playbook(user, project, [](auto key, const auto& values) {
        if (key == "preferred_passives" && values.front() == "0201") return Safety::Blocked;
        return Safety::Allowed;
    });
    REQUIRE(rules.size() == 7);
    for (const auto& [key, pref] : rules) {
        CHECK(pref.rationale.find(".hrstyle.json#/" + key) != std::string::npos);
        CHECK(pref.rationale.starts_with((key == "stackup_id" || key == "preferred_passives")
                                             ? "[project/" : "[user/"));
    }
    CHECK(rules.at("stackup_id").values == std::vector<std::string>{"two"});
    CHECK(rules.at("preferred_passives").safety == Safety::Blocked);
    CHECK(rules.at("preferred_passives").values.empty());
    CHECK(rules.at("preferred_passives").rationale.find("0201") == std::string::npos);
    CHECK(playbook({}, project, {}).at("stackup_id").values.empty());
    CHECK(playbook({}, {}, {}).empty());
    for (const auto* bad : {R"({"schema_version":2})", R"({"schema_version":1,"drc":false})",
             R"({"schema_version":1,"fab_house":"one","fab_house":"two"})",
             R"({"schema_version":1,"fab_house":"line\nbreak"})",
             R"({"schema_version":1,"preferred_passives":[]})", R"({"schema_version":1,"stackup_id":3})"})
        CHECK_THROWS_AS(playbook(user, bad, {}), std::invalid_argument);
}

TEST_CASE("DD capture preserves bytes, rejects stale undo and never guesses rejected intent", "[954]") {
    Project project;
    const auto path = project.dir / ".hrintent.json";
    const GhostEdit reject{Feedback::Reject, Dimension::PinDistance, "C1 to U1.1", 1200000, {}};
    const GhostEdit tweak{Feedback::Tweak, Dimension::TraceWidth, "GATE \"A\"", 100000, 180000};
    const auto first = capture(project.dir, reject);
    CHECK_FALSE(fs::exists(path));
    CHECK(first.preview().find("chosen_nm") == std::string::npos);
    CHECK(first.preview().find("pin_distance") != std::string::npos);
    first.apply();
    CHECK(read_file(path) == first.preview());
    CHECK_THROWS(first.apply());
    first.undo();
    CHECK_FALSE(fs::exists(path));

    const auto before = " \n" + first.preview() + " \t\n";
    std::ofstream(path, std::ios::binary) << before;
    const auto second = capture(project.dir, tweak);
    REQUIRE(second.preview() == capture(project.dir, tweak).preview());
    CHECK(second.preview().find(R"("target":"GATE \"A\"")") != std::string::npos);
    CHECK(second.preview().find(R"("chosen_nm":180000)") != std::string::npos);
    CHECK(second.preview().find(R"("feedback":"reject")") != std::string::npos);
    const auto lock = project.dir / ".hrintent.lock";
    fs::create_directory(lock);
    CHECK_THROWS(second.apply());
    fs::remove(lock);
    second.apply();
    CHECK(read_file(path) == second.preview());
    CHECK_NOTHROW(capture(project.dir, reject));
    std::ofstream(path, std::ios::binary) << "intervening edit";
    CHECK_THROWS(second.undo());
    CHECK(read_file(path) == "intervening edit");
    CHECK_THROWS(capture(project.dir, reject));
    std::ofstream(path, std::ios::binary) << second.preview();
    second.undo();
    CHECK(read_file(path) == before);
    auto invalid = tweak;
    invalid.chosen_nm.reset();
    CHECK_THROWS(capture(project.dir, invalid));
    invalid = reject;
    invalid.chosen_nm = 1;
    CHECK_THROWS(capture(project.dir, invalid));
    std::ofstream(path) << R"({"schema_version":1,"rules":[{"feedback":"approve","dimension":"pin_distance"}]})";
    CHECK_THROWS(capture(project.dir, reject));
}

constexpr std::string_view old_board = R"({"schema_version":1,"nets":{
  "A":{"net":"USB","refdes":"U1","layer":"F.Cu","x_nm":1,"y_nm":2,
       "impedance_mohm":50000,"return_path":"P1","thermal_margin_mc":4000,"drc_margin_nm":120},
  "B":{"net":"RET","layer":"F.Cu","x_nm":7,"y_nm":8,"return_path":"P1"},
  "C":{"net":"CLK","layer":"F.Cu","x_nm":3,"y_nm":4,"impedance_mohm":100},
  "D":{"net":"OLD","layer":"F.Cu","x_nm":5,"y_nm":6}
}})";
constexpr std::string_view new_board = R"({"schema_version":1,"nets":{
  "E":{"net":"NEW","layer":"B.Cu","x_nm":9,"y_nm":10},
  "C":{"net":"CLK","layer":"F.Cu","x_nm":3,"y_nm":4,"return_path":""},
  "B":{"net":"RET","layer":"F.Cu","x_nm":7,"y_nm":8,"return_path":"P2"},
  "A":{"net":"USB","refdes":"U1","layer":"B.Cu","x_nm":9007199254740993,"y_nm":-9,
       "impedance_mohm":49750,"return_path":"","thermal_margin_mc":5000,"drc_margin_nm":-20}
}})";

TEST_CASE("DD Time Machine reports only paired evidence with exact destinations", "[954]") {
    const auto brief = impact_brief(old_board, new_board);
    CHECK(brief.before_sha256 == kr::input_sha256(old_board));
    CHECK(brief.after_sha256 == kr::input_sha256(new_board));
    const BoardJump jump{9007199254740993, -9, "B.Cu", "U1", "USB"};
    const std::vector<Impact> expected{
        {"A", Change::Moved, jump, {}}, {"A", Change::Impedance, jump, -250},
        {"A", Change::ReturnBroken, jump, {}}, {"A", Change::ThermalMargin, jump, 1000},
        {"A", Change::DrcMargin, jump, -140},
        {"B", Change::ReturnChanged, {7, 8, "F.Cu", "", "RET"}, {}},
        {"D", Change::Removed, {5, 6, "F.Cu", "", "OLD"}, {}},
        {"E", Change::Added, {9, 10, "B.Cu", "", "NEW"}, {}}};
    CHECK(brief.changes == expected);
    CHECK(impact_brief(new_board, new_board).changes.empty());
    CHECK(impact_brief(new_board, old_board).changes.at(2).change == Change::ReturnChanged);
    std::vector<std::future<Brief>> jobs;
    for (int i = 0; i < 4; ++i)
        jobs.push_back(std::async(std::launch::async, [] { return impact_brief(old_board, new_board); }));
    for (auto& job : jobs) CHECK(job.get() == brief);
    auto changed = [](std::string from, std::string to) {
        std::string v(old_board);
        return v.replace(v.find(from), from.size(), to);
    };
    CHECK_THROWS(impact_brief(old_board, changed("50000", "-1")));
    CHECK_THROWS(impact_brief(old_board, changed("50000", "0.5")));
    CHECK_THROWS(impact_brief(old_board, changed("USB", "DIFFERENT")));
    CHECK_THROWS(impact_brief(old_board, changed("4000", "-9223372036854775808")));
    CHECK_THROWS(impact_brief(changed("4000", "-9223372036854775808"), old_board));
}

#ifndef _WIN32
TEST_CASE("DD local Git compares committed blobs even with a dirty worktree", "[954]") {
    Project project;
    // Quote the temporary directory as one shell word. Only these fixed
    // fixture commands use the shell. No revision or blob data enters it.
    std::string command = "cd '";
    for (char c : project.dir.string()) command += c == '\'' ? "'\\''" : std::string(1, c);
    command += "' && unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE && "
               "export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1 GIT_ALLOW_PROTOCOL='' && ";
    REQUIRE(std::system((command + "git init -q").c_str()) == 0);
    auto commit = [&](std::string_view json) {
        std::ofstream(project.dir / "board.json", std::ios::binary) << json;
        const auto cmd = command + "git add board.json && git -c user.name=Fixture "
            "-c user.email=fixture@example.invalid commit -qm snapshot && git rev-parse HEAD > oid";
        if (std::system(cmd.c_str()) != 0) throw std::runtime_error("Cannot create Git fixture");
        std::string id;
        std::ifstream(project.dir / "oid") >> id;
        return id;
    };
    const auto a = commit(old_board);
    const auto b = commit(new_board);
    REQUIRE(a != b);
    std::ofstream(project.dir / "board.json") << "not committed";
    CHECK(git_brief(project.dir, a, b, "board.json") == impact_brief(old_board, new_board));
    fs::create_directory(project.dir / "nested");
    CHECK_THROWS(git_brief(project.dir / "nested", a, b, "board.json"));
    CHECK_THROWS(git_brief(project.dir, "HEAD", b, "board.json"));
    CHECK_THROWS(git_brief(project.dir, a, b, "../board.json"));
    CHECK_THROWS(git_brief(project.dir, a, b, "/board.json"));
    CHECK_THROWS(git_brief(project.dir, a, b, "missing.json"));
}
#endif

} // namespace
