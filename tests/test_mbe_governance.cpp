// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/mbe_reqif_library_gov.hpp"
#include "kr/input_sha256.hpp"
#include "../src/strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <fstream>
#include <future>

namespace {
using namespace kr::mbe;
using kr::input_sha256;
namespace fs = std::filesystem;

TEST_CASE("ReqIF records bind the current requirement, build, check and evidence in order", "[mbe][903]") {
    kr::ReqIfRequirement req;
    req.id = "_power";
    req.text = "Check the supply.";
    req.checks = {"DRC", "DFM", "Solver", "Thermal", "SI"};
    auto extra = req;
    extra.id = "_option";
    extra.checks = {"SPICE"};
    extra.variants = {"A&B"};
    using Engine = kr::ReqIfTraceabilityEngine;
    auto source = Engine::parse(Engine::create({req, extra}, "2027-01-01T01:02:03Z").xml());
    const auto board = input_sha256("board");
    const auto suite =
        instantiate(source, {{"A&B", {board, input_sha256("a")}}, {"C", {board, input_sha256("c")}}}, {});
    const auto hash = source.requirements().at(req.id).sha256;
    std::vector<Evidence> reports;
    for (const auto& [v, rev] : suite.builds)
        for (const auto& check : req.checks)
            reports.push_back({req.id, hash, v, check, rev, check != "Thermal", v + check});

    REQUIRE_THROWS(populate(suite, reports));
    const auto exchange = populate(suite, reports, Missing::Unassessed);
    const auto& xml = exchange.xml;
    const auto& head = exchange.head_sha256;
    auto imported = import_records(suite, xml, head);
    REQUIRE(imported == exchange);
    REQUIRE(imported.rows.size() == 11);
    CHECK_FALSE(imported.passed);
    CHECK(imported.rows.front().status == "unassessed");
    CHECK(imported.rows.front().report_sha256.empty());
    CHECK(imported.rows.front().variant == "A&B");
    CHECK(imported.rows.back().sha256 == head);
    for (size_t i = 1; i < imported.rows.size(); ++i) {
        const auto& row = imported.rows[i];
        CHECK(row.requirement == req.id);
        CHECK(row.revision == suite.builds.at(row.variant));
        CHECK(row.status == (row.check == "Thermal" ? "fail" : "pass"));
        CHECK(row.report_sha256 == input_sha256(row.variant + row.check));
        CHECK(row.previous_sha256 == imported.rows[i - 1].sha256);
    }
    std::reverse(reports.begin(), reports.end());
    CHECK(verify(suite, reports, imported, head));
    CHECK_THROWS(import_records(suite, xml, input_sha256("another head")));
    CHECK_THROWS(import_records(suite, xml.substr(0, xml.size() - 1), head));
    auto changed = xml;
    auto pos = changed.find(imported.rows[1].report_sha256);
    REQUIRE(pos != changed.npos);
    changed[pos] = changed[pos] == '0' ? '1' : '0';
    CHECK_THROWS(import_records(suite, changed, head));
    changed = xml;
    changed.replace(changed.find("unassessed"), 10, "pass");
    CHECK_THROWS(import_records(suite, changed, head));
    changed = xml;
    const auto first = changed.find("<SPEC-OBJECT ");
    const auto second = changed.find("<SPEC-OBJECT ", first + 1);
    const auto third = changed.find("<SPEC-OBJECT ", second + 1);
    REQUIRE(third != changed.npos);
    std::rotate(changed.begin() + first, changed.begin() + second, changed.begin() + third);
    CHECK_THROWS(import_records(suite, changed, head));
    changed.erase(first, third - second);
    CHECK_THROWS(import_records(suite, changed, head));
    auto next = suite;
    next.builds.at("C").board_sha256 = input_sha256("new board");
    CHECK_THROWS(import_records(next, xml, head));
    CHECK_THROWS(populate(next, reports, Missing::Unassessed));
    auto stale = reports.front();
    stale.variant = "A&B";
    CHECK_THROWS(populate(suite, {stale}, Missing::Unassessed));
    stale = reports.front();
    stale.requirement_sha256 = input_sha256("different requirement");
    CHECK_THROWS(populate(suite, {stale}, Missing::Unassessed));
    stale = reports.front();
    stale.report_bytes.clear();
    CHECK_THROWS(populate(suite, {stale}, Missing::Unassessed));
    CHECK_THROWS(populate(suite, {reports.front(), reports.front()}, Missing::Unassessed));
    auto empty = populate(next, {}, Missing::Unassessed);
    CHECK(import_records(next, empty.xml, empty.head_sha256) == empty);
    CHECK_FALSE(empty.passed);
    std::vector<std::future<Records>> runs;
    for (int i = 0; i < 4; ++i)
        runs.push_back(
            std::async(std::launch::async, [&] { return populate(suite, reports, Missing::Unassessed); }));
    for (auto& task : runs) CHECK(task.get() == exchange);
}

TEST_CASE("Symbol units preserve package pins and electrical properties", "[mbe][903]") {
    std::vector<Pin> pins{{"1", "VCC", Group::Power, Role::Supply},
                          {"2", "GND", Group::Ground, Role::Supply},
                          {"3", "SCL", Group::Clock, Role::Input, true},
                          {"4", "DATA", Group::Bank, Role::Bidirectional, false, "A"},
                          {"5", "TX", Group::Interface, Role::Output, true, "UART"},
                          {"6", "RX", Group::Interface, Role::Input, true, "UART"},
                          {"7", "TX2", Group::Interface, Role::Output, false, "SPI"},
                          {"8", "NC", Group::Bank, Role::NoConnect, false, "B"},
                          {"9", "CLK", Group::Clock, Role::Output},
                          {"10", "VOUT", Group::Power, Role::PowerOutput}};
    std::set<std::string> package;
    for (const auto& p : pins) package.insert(p.number);
    for (auto standard : {Standard::IEEE315, Standard::IEC60617}) {
        const bool iec = standard == Standard::IEC60617;
        auto s = symbol("Test:IC", pins, standard, package);
        REQUIRE(s.pins.size() == pins.size());
        REQUIRE(s.rectangles.size() == 1);
        auto find = [&](const std::string& number) -> const auto& {
            auto it =
                std::find_if(s.pins.begin(), s.pins.end(), [&](const auto& p) { return p.number == number; });
            REQUIRE(it != s.pins.end());
            return *it;
        };
        CHECK(find("1").unit != find("2").unit);
        CHECK(find("10").electrical_type == "power_out");
        CHECK(find("8").electrical_type == "no_connect");
        CHECK(find("4").unit != find("8").unit);
        CHECK(find("5").unit == find("6").unit);
        CHECK(find("5").unit != find("7").unit);
        CHECK(find("5").angle_deg == 180);
        CHECK(find("6").angle_deg == 0);
        CHECK(find("3").graphic_style == (iec ? "clock_low" : "inverted_clock"));
        CHECK(find("5").graphic_style == (iec ? "output_low" : "inverted"));
        CHECK(find("6").graphic_style == (iec ? "input_low" : "inverted"));
        CHECK(find("9").graphic_style == "clock");
        CHECK(find("9").length_mm == (iec ? 2.5 : 2.54));
        std::reverse(pins.begin(), pins.end());
        auto other = symbol("Test:IC", pins, standard, package);
        for (size_t i = 0; i < s.pins.size(); ++i) {
            CHECK(other.pins[i].number == s.pins[i].number);
            CHECK(other.pins[i].unit == s.pins[i].unit);
        }
    }
    const auto ieee = Standard::IEEE315;
    CHECK(synthesize(pins, ieee, 1).size() == pins.size());
    CHECK_THROWS(synthesize(pins, static_cast<Standard>(42)));
    CHECK_THROWS(synthesize(pins, ieee, 0));
    CHECK_THROWS(symbol("Test:IC", pins, ieee, {}));
    package.insert("missing");
    CHECK_THROWS(symbol("Test:IC", pins, ieee, package));
    for (const Pin& pin : std::vector<Pin>{{"1", "A", Group::Power, Role::Input},
                                           {"1", "A", Group::Bank, Role::Input},
                                           {"1", "A", Group::Clock, Role::Passive},
                                           {"1", "A", Group::Debug, static_cast<Role>(123)},
                                           {"1", "A", static_cast<Group>(123), Role::Input},
                                           {" ", "A", Group::Debug, Role::Input}})
        CHECK_THROWS(synthesize({pin}, ieee));
    pins.push_back(pins.front());
    CHECK_THROWS(synthesize(pins, ieee));
}

TEST_CASE("The offline index distinguishes model moves, damage and release drift", "[mbe][903]") {
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    };
    auto root = fs::temp_directory_path() /
                ("mbe-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(root));
    Cleanup clean{root};
    const auto release = root / "release", a = root / "a&b", b = root / "c";
    const std::string uuid = "eac2f40a-4aaf-475b-9966-dcb310f6846f";
    const auto part = fs::path("models") / "case.STEP";
    const auto footprint = fs::path("parts.pretty") / "post.kicad_mod";
    fs::create_directories(release / "models");
    fs::create_directories(release / "parts.pretty");
    std::ofstream(release / part) << "model";
    std::ofstream(release / "shield.wrl") << "shield";
    std::ofstream(release / "pin.hrpad") << "pad";
    std::ofstream(release / footprint) << "footprint";
    std::ofstream(release / "parts.kicad_sym") << "symbol";
    std::ofstream(release / "board.kicad_pro") << "project";
    fs::copy(release, a, fs::copy_options::recursive);
    fs::copy(release, b, fs::copy_options::recursive);
    auto base = baseline(release, {{uuid, part}});
    REQUIRE(base.size() == 5);
    for (auto& entry : base)
        if (entry.kind == Kind::Symbol) entry.superseded.insert(input_sha256("old"));
    const auto before = scan({a, b}, base);
    CHECK(before.findings.empty());
    CHECK(before.json.find("\"findings\":[]") != before.json.npos);
    const Registry index{{uuid, a / part}};
    const Asset model{uuid, input_sha256("model")};
    const auto moved = a / "parts.pretty" / "renamed.stp";
    fs::rename(a / part, moved);
    CHECK(resolve(model, index, a) == moved);
    auto reserved = index;
    reserved.emplace("eac2f40a-4aaf-475b-9966-dcb310f68460", moved);
    CHECK_THROWS(resolve(model, reserved, a));
    reserved.at(uuid) = moved;
    CHECK_THROWS(resolve(model, reserved));
    CHECK(scan({a, b}, base).findings.empty());
    std::ofstream(a / "copy.step") << "model";
    CHECK_THROWS(resolve(model, index, a));
    auto ambiguous = scan({a}, base);
    REQUIRE(ambiguous.findings.size() == 3);
    CHECK(ambiguous.findings.front().issue == Issue::Ambiguous);
    fs::remove(a / "copy.step");
    std::ofstream(moved) << "damaged";
    CHECK_THROWS(resolve(model, index, a));
    auto damaged = scan({a}, base);
    REQUIRE(damaged.findings.size() == 2);
    CHECK(damaged.findings.front().issue == Issue::Missing);
    CHECK(damaged.findings.back().issue == Issue::Orphan);
    CHECK_THROWS(resolve(model, {{uuid, moved}}, a));
    fs::rename(moved, a / part);
    std::ofstream(a / "parts.kicad_sym") << "old";
    std::ofstream(b / footprint) << "edited";
    fs::remove(b / "pin.hrpad");
    std::ofstream(a / "local.hrpad") << "orphan";
    std::ofstream(b / "shield.wrl") << "edited";
    const auto result = scan({b, a}, base);
    REQUIRE(result.findings.size() == 6);
    std::map<fs::path, Issue> issues;
    for (const auto& d : result.findings) {
        issues.emplace(d.expected.relative, d.issue);
        if (d.issue == Issue::Orphan) CHECK(d.expected.sha256.empty());
        if (d.issue == Issue::Missing) CHECK(d.actual_sha256.empty());
    }
    CHECK(issues.at(part) == Issue::ModelMismatch);
    CHECK(issues.at("parts.kicad_sym") == Issue::Stale);
    CHECK(issues.at("local.hrpad") == Issue::Orphan);
    CHECK(issues.at(footprint) == Issue::Modified);
    CHECK(issues.at("pin.hrpad") == Issue::Missing);
    CHECK(issues.at("shield.wrl") == Issue::ModelMismatch);
    CHECK(result.html.find("a&amp;b") != result.html.npos);
    CHECK(result.text.find(uuid) != result.text.npos);
    CHECK(result.json.find(input_sha256("edited")) != result.json.npos);
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(result.json).parse(parsed, error));
    CHECK(parsed.obj_val.at("findings").arr_val.size() == 6);
    std::reverse(base.begin(), base.end());
    auto repeat = scan({a, b, a}, base);
    CHECK(result.text == repeat.text);
    CHECK(result.json == repeat.json);
    CHECK(result.html == repeat.html);
    std::ofstream(b / "pin.hrpad") << "changed";
    auto modified = scan({b}, base);
    CHECK(std::any_of(modified.findings.begin(), modified.findings.end(), [](const Drift& d) {
        return d.expected.kind == Kind::Padstack && d.issue == Issue::Modified;
    }));
    CHECK_THROWS(scan({}, base));
    CHECK_THROWS(scan({a}, {{Kind::Model, "../other.step", model.content_sha256}}));
    CHECK_THROWS(baseline(release, {{uuid, "pin.hrpad"}}));
    CHECK_THROWS(baseline(release, {{"not-a-uuid", part}}));
    base.push_back(base.front());
    CHECK_THROWS(scan({a}, base));
#ifndef _WIN32
    std::ofstream(b / "A\"B\tC.kicad_sym") << "symbol";
    const auto escaped = scan({b}, {});
    CHECK(kr::detail::StrictJsonParser(escaped.json).parse(parsed, error));
    CHECK(escaped.html.find("&quot;") != escaped.html.npos);
    fs::create_symlink(release / part, b / "linked.step");
    CHECK_THROWS(scan({b}, {}));
    CHECK_THROWS(resolve(model, {{uuid, b / "linked.step"}}));
#endif
}
} // namespace
