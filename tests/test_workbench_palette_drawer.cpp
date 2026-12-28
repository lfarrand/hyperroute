// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/workbench_palette_drawer.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include "kr/fab_price_tier.hpp"
#include "kr/fab_profile_audit.hpp"

namespace {
using namespace kr::workbench;
namespace fs = std::filesystem;

TEST_CASE("Palette finds all targets and returns an ID only on request", "[item440]") {
    CHECK(palette_shortcut(Platform::MacOS) == "Cmd+K");
    CHECK(palette_shortcut(Platform::Windows) == "Ctrl+K");
    CHECK(palette_shortcut(Platform::Linux) == "Ctrl+K");
    const std::vector<Command> commands{
        {Target::Panel, "panel", "Route inspector"}, {Target::Tool, "route", "Route tracks"},
        {Target::Net, "clock", "Route CLK"}, {Target::Part, "U1", "Route controller"},
        {Target::View, "front", "Route front"}, {Target::Option, "--route", "Route option"},
        {Target::Cli, "run", "Route board", "execute"}};
    Palette palette(commands);
    palette.search("zzz");
    CHECK_FALSE(palette.open(Platform::MacOS, 'k', false, true));
    CHECK_FALSE(palette.open(Platform::Linux, 'k', true, false));
    CHECK_FALSE(palette.open(Platform::Windows, 'k', false, true, true));
    CHECK_FALSE(palette.open(Platform::Linux, 'k', true, true));
    CHECK_FALSE(palette.open(Platform::Linux, 'p', false, true));
    CHECK(palette.matches().empty());
    CHECK(palette.open(Platform::MacOS, 'K', true, false));
    CHECK(palette.matches().size() == commands.size());
    CHECK(palette.open(Platform::Windows, 'k', false, true));
    CHECK(palette.open(Platform::Linux, 'k', false, true));
    palette.search("r T e");
    REQUIRE(palette.matches().size() == commands.size());
    for (const auto& command : commands) {
        REQUIRE(palette.enter());
        CHECK(palette.enter()->target == command.target);
        CHECK(palette.enter()->id == command.id);
        palette.step(true);
    }
    CHECK(palette.enter()->target == Target::Panel);
    palette.step(false);
    CHECK(palette.enter()->target == Target::Cli);
    palette.search("XCT");
    REQUIRE(palette.matches().size() == 1);
    CHECK(palette.enter()->id == "run");
    palette.search("zzz");
    palette.step(false);
    CHECK_FALSE(palette.enter());
    palette.search("");
    CHECK(palette.matches().size() == commands.size());
    Palette tied({{Target::Part, "R2", "resistor"}, {Target::Part, "R1", "resistor"},
                  {Target::Tool, "reset", "re start"}});
    tied.search("res");
    CHECK(tied.enter()->id == "R1");
    tied.step(true);
    CHECK(tied.enter()->id == "R2");
}

TEST_CASE("BOM counts references, not stock records or missing part IDs", "[item440]") {
    Drawer drawer;
    drawer.bom = group_bom({{"R2", "A", 2}, {"C1", "B", 0}, {"R1", "A", 2},
                            {"L1", "C", std::nullopt}, {"U1", "", std::nullopt},
                            {"D1", "D", 5, true}, {"U2", "", std::nullopt},
                            {"J1", "E", 5, false, true}, {"C2", "F", 1}, {"C3", "F", 1}});
    REQUIRE(drawer.bom.size() == 8);
    CHECK(drawer.count(Tab::BOM) == 10);
    CHECK(drawer.bom[2].references == std::vector<std::string>{"R1", "R2"});
    CHECK(drawer.bom[2].stock == 2);
    CHECK(drawer.bom[3].stock == 0);
    CHECK_FALSE(drawer.bom[4].stock);
    CHECK_FALSE(drawer.bom[4].matches(Chip::Out));
    auto filter = [&](Chip chip) {
        std::vector<std::string> ids;
        for (const auto& group : drawer.bom)
            if (group.matches(chip)) ids.push_back(group.part);
        return ids;
    };
    CHECK(filter(Chip::All).size() == 8);
    CHECK(filter(Chip::Issues) == std::vector<std::string>{"", "", "B", "C", "E", "F"});
    CHECK(filter(Chip::Out) == std::vector<std::string>{"B"});
    CHECK(filter(Chip::Unmatched).size() == 2);
    CHECK(filter(Chip::Extended) == std::vector<std::string>{"D"});
    CHECK_THROWS_AS(group_bom({{"R1", "A", 0}, {"R1", "B", 1}}), std::invalid_argument);
    CHECK_THROWS_AS(group_bom({{"R1", "A", 0}, {"R2", "A", std::nullopt}}), std::invalid_argument);
}

TEST_CASE("Drawer retains its tab and excludes stale results from current counts", "[item440]") {
    Drawer d(2);
    CHECK(d.collapsed);
    for (auto tab : {Tab::BOM, Tab::Lifecycle, Tab::Checks, Tab::Terminal, Tab::Fab}) {
        d.select(tab);
        CHECK_FALSE(d.collapsed);
        CHECK(d.count(tab) == 0);
        d.toggle();
        CHECK(d.collapsed);
        CHECK(d.active == tab);
    }
    d.lifecycle_alerts = 4;
    d.fab_reviews = 3;
    CHECK(d.count(Tab::Lifecycle) == 4);
    CHECK(d.count(Tab::Fab) == 3);
    d.current = {4, 7};
    d.drc = Check{1, d.current};
    d.erc = Check{2, d.current};
    d.audit = Check{3, d.current};
    CHECK(d.count(Tab::Checks) == 6);
    ++d.current.board;
    CHECK(d.drc->stale(d.current));
    CHECK(d.erc->stale(d.current));
    CHECK(d.audit->stale(d.current));
    CHECK(d.count(Tab::Checks) == 0);
    d.drc = Check{5, d.current};
    CHECK(d.count(Tab::Checks) == 5);
    ++d.current.rules;
    CHECK(d.drc->stale(d.current));
    CHECK(d.drc->count == 5);
    CHECK(d.count(Tab::Checks) == 0);
    d.append({"old", Stream::Output, "gone"});
    d.append({"route", Stream::Error, "failed"});
    d.append({"audit", Stream::Output, "ok"});
    CHECK(d.count(Tab::Terminal) == 2);
    CHECK(d.terminal().front().command == "route");
    CHECK(d.terminal().front().stream == Stream::Error);
    CHECK(d.terminal().back().text == "ok");
    Drawer disabled(0);
    disabled.append({"disabled", Stream::Output, "line"});
    CHECK(disabled.terminal().empty());
}

TEST_CASE("Tier units and confirmed capability limits remain distinct", "[item440]") {
    const auto base = price_limits({{"plated_drill", 200, "um", true, "source", "date"},
                                    {"trace_width", 120, "um", true, "source", "date"},
                                    {"trace_width", 12, "mm", true, "source", "date"},
                                    {"layer_count", 8, "layers", false, "source", "date"},
                                    {"silk_text_height", 900, "um", true, "source", "date"},
                                    {"silk_line_width", 150, "um", true, "source", "date"}});
    CHECK(base.via_hole == 200);
    CHECK(base.track_width == 120);
    CHECK(base.layers == 8);
    CHECK(base.silk_text_height == 900);
    CHECK(base.silk_line_width == 150);
    kr::FabCapabilityProfile profile;
    profile.expected_copper_layers = 4;
    profile.min_track_width_um = 100;
    profile.min_via_drill_um = 150;
    CHECK_FALSE(capability_limits(profile, 2).track_width);
    CHECK(capability_limits(profile, 4).exact_layers);
    CHECK(capability_limits(profile, 4).via_hole == 150);
    CHECK(capability_limits(profile, 4).track_width == 100);
    profile.unconfirmed_limits.insert("min_track_width");
    profile.ring_and_drill_min_layers = 6;
    CHECK_FALSE(capability_limits(profile, 4).track_width);
    CHECK_FALSE(capability_limits(profile, 4).via_hole);
}

const Profile profile{"service", {300, 200, 1000, 150, 4}, {200, 100, 800, 100, 8}};
const std::vector<Rule> all{Rule::ViaHole, Rule::TrackWidth, Rule::SilkTextHeight,
                            Rule::SilkLineWidth, Rule::Layers};
const std::string project_text =
    R"({"note":"\"board\" }","other":[{"min_track_width":0.05}],"board":{"design_settings":)"
    R"({"rules":{"min_track_width" : 2.50e-1, "min_text_height":0.6,"min_through_hole_diameter":0.15}}}})"
    "\r\n";
const std::string custom_text = "(version 1)\r\n# preserve this\r\n"
    "(rule \"local\" (condition \"A.NetName == 'CLK'\") (constraint track_width (min 0.4mm)))";

void put(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << text;
    out.close();
}

std::string get(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Project {
    fs::path dir = fs::temp_directory_path() /
                   ("hr440-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path pro = dir / "board.kicad_pro", dru = dir / "board.kicad_dru";
    Project() {
        REQUIRE(fs::create_directory(dir));
        put(pro, project_text);
        put(dru, custom_text);
    }
    ~Project() { fs::remove_all(dir); }
    void original() const {
        CHECK(get(pro) == project_text);
        CHECK(get(dru) == custom_text);
    }
};

TEST_CASE_METHOD(Project, "Compare both prices without changing a stricter rule or stackup", "[item440]") {
    Review r(pro, 6, profile, Tier::Base, all);
    const auto& rows = r.rows();
    const std::array<double, 5> base{300, 200, 1000, 150, 4}, higher{200, 100, 800, 100, 8};
    for (std::size_t i = 0; i < rows.size(); ++i) {
        CHECK(rows[i].rule == all[i]);
        CHECK(rows[i].base.limit == base[i]);
        CHECK(rows[i].higher.limit == higher[i]);
    }
    CHECK(rows[0].board == 150);
    CHECK(rows[1].base.verdict == Verdict::Stricter);
    CHECK(rows[2].board == 600);
    CHECK_FALSE(rows[3].board);
    CHECK(rows[4].base.verdict == Verdict::LayerMismatch);
    CHECK(rows[4].higher.verdict == Verdict::Meets);
    REQUIRE(r.changes().size() == 3);
    CHECK(r.after().project.find("2.50e-1") != std::string::npos);
    CHECK(r.after().project.find("0.05") != std::string::npos);
    CHECK(r.after().custom->starts_with(custom_text + "\r\n"));
    CHECK(r.after().custom->find("A.Line_Width >= 0.15mm") != std::string::npos);
    CHECK_THROWS_AS(r.apply(), std::logic_error);
    original();

    auto missing = profile;
    missing.higher = {};
    missing.base.exact_layers = true;
    missing.base.layers = 8;
    Review unsupported(pro, 6, missing, Tier::Higher, all);
    CHECK(unsupported.rows()[4].base.verdict == Verdict::LayerMismatch);
    for (const auto& row : unsupported.rows()) CHECK(row.higher.verdict == Verdict::Unsupported);
    CHECK_FALSE(unsupported.write());
    CHECK_FALSE(unsupported.undo());
    original();
}

TEST_CASE_METHOD(Project, "Single Apply and byte-exact two-file Write and Undo", "[item440]") {
    Review apply(pro, 6, profile, Tier::Higher, {Rule::ViaHole});
    REQUIRE(apply.changes().size() == 1);
    CHECK(apply.changes()[0].before == "0.15");
    CHECK(apply.changes()[0].after == "0.2");
    REQUIRE(apply.apply());
    CHECK(kr::parse_kicad_project_rules(get(pro)).board_rules.min_via_drill_um == 200);
    CHECK(get(dru) == custom_text);
    REQUIRE(apply.undo());
    original();

    Review r(pro, 6, profile, Tier::Base, all);
    auto replay = r.before();
    for (const auto& c : r.changes()) {
        auto& s = c.custom ? *replay.custom : replay.project;
        CHECK(s.substr(c.offset, c.before.size()) == c.before);
        s.replace(c.offset, c.before.size(), c.after);
    }
    CHECK(replay == r.after());
    original();
    REQUIRE(r.write());
    CHECK(get(pro) == replay.project);
    CHECK(get(dru) == *replay.custom);
    CHECK(kr::parse_kicad_project_rules(get(pro)).board_rules.min_via_drill_um == 300);
    CHECK(get(pro).find("\"min_text_height\":1.0") != std::string::npos);
    CHECK(kr::parse_kicad_sexpr_list(get(dru)).size() == 3);
    CHECK_FALSE(r.write());
    Review repeat(pro, 6, profile, Tier::Base, all);
    CHECK(repeat.changes().empty());
    CHECK(repeat.rows()[3].base.verdict == Verdict::Meets);
    CHECK_FALSE(repeat.write());
    CHECK(get(pro) == replay.project);
    CHECK(get(dru) == *replay.custom);
    REQUIRE(r.undo());
    original();
    CHECK_FALSE(r.undo());
}

TEST_CASE_METHOD(Project, "Tighten an existing silk assertion and undo a new file", "[item440]") {
    fs::remove(dru);
    Review add(pro, 4, profile, Tier::Higher, {Rule::SilkLineWidth});
    REQUIRE(add.apply());
    CHECK(get(dru).starts_with("(version 1)\n"));
    Review tighten(pro, 4, profile, Tier::Base, {Rule::SilkLineWidth});
    REQUIRE(tighten.apply());
    CHECK(get(dru).find("0.15mm") != std::string::npos);
    CHECK(kr::parse_kicad_sexpr_list(get(dru)).size() == 2);
    Review preserve(pro, 4, profile, Tier::Higher, {Rule::SilkLineWidth});
    CHECK(preserve.rows()[3].higher.verdict == Verdict::Stricter);
    CHECK_FALSE(preserve.apply());
    REQUIRE(tighten.undo());
    CHECK(get(dru) == *add.after().custom);
    REQUIRE(add.undo());
    CHECK_FALSE(fs::exists(dru));
    CHECK(get(pro) == project_text);
}

TEST_CASE_METHOD(Project, "A second replacement failure rolls back the first and permits retry", "[item440]") {
    Review r(pro, 6, profile, Tier::Base, all);
    auto fail_second = [](const fs::path& src, const fs::path& dst) {
        if (dst.extension() == ".kicad_dru") {
            auto first = dst;
            first.replace_extension(".kicad_pro");
            CHECK(get(first) != project_text);
            throw std::runtime_error("Cannot replace custom rules");
        }
        fs::rename(src, dst);
    };
    CHECK_THROWS_WITH(r.write(fail_second), "Cannot replace custom rules");
    original();
    CHECK_FALSE(r.undo());
    REQUIRE(r.write());
    auto fail_undo = [](const fs::path& src, const fs::path& dst) {
        if (dst.extension() == ".kicad_dru") throw std::runtime_error("Cannot undo custom rules");
        fs::rename(src, dst);
    };
    CHECK_THROWS_WITH(r.undo(fail_undo), "Cannot undo custom rules");
    CHECK(get(pro) == r.after().project);
    CHECK(get(dru) == *r.after().custom);
    put(dru, custom_text + "\n# later");
    CHECK_THROWS_AS(r.undo(), std::runtime_error);
    CHECK(get(pro) == r.after().project);
    CHECK(get(dru) == custom_text + "\n# later");
    put(dru, *r.after().custom);
    REQUIRE(r.undo());
    original();
    put(pro, project_text + " ");
    CHECK_THROWS_AS(r.write(), std::runtime_error);
    CHECK(get(pro) == project_text + " ");
    CHECK(get(dru) == custom_text);
}

TEST_CASE_METHOD(Project, "A reviewed track floor changes only the direct project member", "[item440]") {
    auto stricter = profile;
    stricter.base.track_width = 275.125;
    Review r(pro, 4, stricter, Tier::Base, {Rule::TrackWidth});
    REQUIRE(r.changes().size() == 1);
    CHECK(r.changes()[0].before == "2.50e-1");
    CHECK(r.changes()[0].after == "0.275125");
    auto lock = pro;
    lock += ".hyperroute-edit";
    REQUIRE(fs::create_directory(lock));
    CHECK_THROWS_AS(r.apply(), std::runtime_error);
    original();
    fs::remove(lock);
    REQUIRE(r.apply());
    CHECK(kr::parse_kicad_project_rules(get(pro)).board_rules.min_track_width_um == 275.125);
    CHECK(get(pro).find("0.05") != std::string::npos);
    CHECK(get(dru) == custom_text);
    put(pro, project_text);
    CHECK_THROWS_AS(r.write(), std::runtime_error);
    put(pro, r.after().project);
    REQUIRE(r.undo());
    original();
}

TEST_CASE_METHOD(Project, "Reject ambiguous rules and leave unsupported values alone", "[item440]") {
    put(pro, R"({"board":{}, "board":{}})");
    CHECK_THROWS_AS(Review(pro, 2, profile, Tier::Base, all), std::invalid_argument);
    put(pro, R"({"board":{"design_settings":{"rules":{"min_track_width":null}}}})");
    Review r(pro, 0, profile, Tier::Base, {Rule::ViaHole, Rule::TrackWidth, Rule::Layers});
    CHECK(r.rows()[0].base.verdict == Verdict::Unsupported);
    CHECK(r.rows()[1].base.verdict == Verdict::Unsupported);
    CHECK(r.rows()[4].base.verdict == Verdict::Unsupported);
    CHECK_FALSE(r.write());
    put(dru, "(version 2)");
    CHECK_THROWS_AS(Review(pro, 2, profile, Tier::Base, all), std::invalid_argument);
    put(dru, "(version 1)\n(rule \"HyperRoute silk line width\" (constraint clearance (min 1mm)))");
    CHECK_THROWS_AS(Review(pro, 2, profile, Tier::Base, all), std::invalid_argument);
    put(dru, "(version 1)\n(foo bar)");
    CHECK_THROWS_AS(Review(pro, 2, profile, Tier::Base, all), std::invalid_argument);
}

}  // namespace
