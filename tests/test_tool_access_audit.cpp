// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace {

using Refs = std::vector<std::string>;
const std::string board = R"((kicad_pcb (version 20260101) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (variants (variant (name "omit")))
  (footprint "Lib:R" (layer "F.Cu") (at 10 5) (uuid "r") (path "/r")
    (property "Reference" "R_short") (property "Value" "10k") (property "MPN" "R"))
  (footprint "Lib:J" (layer "F.Cu") (at 12 5) (uuid "j") (path "/j")
    (property "Reference" "J_tall") (property "Value" "Connector") (property "MPN" "J")
    (attr through_hole exclude_from_pos_files) (variant (name "omit") (dnp yes)))
  (footprint "Lib:J" (layer "B.Cu") (at 10 5) (uuid "b") (path "/b")
    (property "Reference" "J_back") (property "Value" "Connector") (property "MPN" "J"))
  (segment (start 9 5) (end 12 5) (width 0.25) (layer "F.Cu"))
))";

const std::string project = R"({"schematic":{"variants":[{"name":"omit"}]}})";
const std::string config = R"({
  "side":"front",
  "parts":{
    "R_short":{"outline_um":[9500,4500,10500,5500],"height_um":500,
               "pickup_um":[10000,5000],"radius_um":1600,"gap_um":100,"tip_um":500},
    "J_tall":{"outline_um":[11500,4500,12500,5500],"height_um":4000,
              "pickup_um":[12000,5000],"radius_um":1700,"gap_um":100,"tip_um":4000},
    "J_back":{"outline_um":[9500,4500,10500,5500],"height_um":8000,
              "pickup_um":[10000,5000],"radius_um":1800,"gap_um":100,"tip_um":8000}
  },"before":[]})";

std::string change(std::string s, const std::string& from, const std::string& to) {
    return s.replace(s.find(from), from.size(), to);
}

kr::AssemblyVariantReport assembly(std::string name = {}) {
    kr::AssemblyVariantOptions opt;
    opt.project_json = project;
    opt.variant = name;
    return kr::audit_assembly_variant(kr::read_kicad_pcb(board), opt);
}

}  // namespace

TEST_CASE("Vertical access adds an order constraint without a heat or screw hazard", "[tool-access]") {
    const auto pcb = kr::read_kicad_pcb(board);
    CHECK(kr::audit_assembly_placement(pcb).findings.empty());
    const auto list = assembly();
    const auto r = kr::audit_tool_access(list, config);
    REQUIRE(r.status == "clear");
    CHECK(r.order == Refs{"R_short", "J_tall"});
    REQUIRE(r.findings.size() == 1);
    const auto& f = r.findings.front();
    CHECK(f.issue == kr::ToolAccessIssue::Before);
    CHECK(f.target == "R_short");
    CHECK(f.blocker == "J_tall");
    CHECK(f.gap_um == -100);
    CHECK(f.required_um == 100);
    const auto reversed = change(config, "[]", R"([["J_tall","R_short"]])");
    const auto bad = kr::audit_tool_access(list, reversed);
    CHECK(bad.status == "blocked");
    CHECK(bad.order.empty());
    CHECK(bad.cycle == Refs{"J_tall", "R_short", "J_tall"});
    const auto mutual = kr::audit_tool_access(list, change(config, R"("tip_um":4000)", R"("tip_um":300)"));
    CHECK(mutual.order.empty());
    CHECK(mutual.cycle == bad.cycle);
    CHECK(mutual.findings.size() == 3);
    const auto thin = kr::audit_tool_access(list, change(reversed, "1600", "1400"));
    CHECK(thin.findings.empty());
    CHECK(thin.order == Refs{"J_tall", "R_short"});
    const auto tight = kr::audit_tool_access(list, change(reversed, "1600", "1401"));
    REQUIRE_FALSE(tight.findings.empty());
    CHECK(tight.findings.front().gap_um == 99);
    CHECK(tight.order.empty());
    CHECK(kr::audit_tool_access(assembly("omit"), config).order == Refs{"R_short"});
    CHECK(kr::audit_tool_access(list, change(config, "front", "back")).order == Refs{"J_back"});
    CHECK(pcb.serialize() == board);
}

TEST_CASE("Fixed bodies use exact height and radial limits on either face", "[tool-access]") {
    auto list = assembly();
    const auto fixed = change(config, R"("height_um":4000)", R"("fixed":true,"height_um":4000)");
    const auto r = kr::audit_tool_access(list, fixed);
    REQUIRE(r.findings.size() == 1);
    CHECK(r.findings[0].issue == kr::ToolAccessIssue::Fixed);
    CHECK(r.order.empty());
    const auto raised = change(fixed, R"("tip_um":500)", R"("tip_um":4100)");
    CHECK(kr::audit_tool_access(list, raised).order == Refs{"R_short"});
    const auto lowered = kr::audit_tool_access(list, change(raised, "4100", "4099"));
    REQUIRE(lowered.findings.size() == 1);
    CHECK(lowered.findings.front().gap_um == 99);
    CHECK(lowered.order.empty());
    const auto back = change(change(config, "front", "back"), R"("before":[])",
        R"("obstacles":{"P<1":{"outline_um":[9000,4000,11000,6000],"height_um":9000}})");
    const auto pillar = kr::audit_tool_access(list, back);
    REQUIRE(pillar.findings.size() == 1);
    CHECK(pillar.findings[0].gap_um == -1000);
    CHECK(pillar.order.empty());
    const auto corner = change(back, "9000,4000,11000,6000", "11140,6520,12000,7000");
    CHECK(kr::audit_tool_access(list, corner).order == Refs{"J_back"});
    CHECK(kr::audit_tool_access(list, change(corner, "11140", "11139")).order.empty());
    CHECK(kr::format_tool_access_json(pillar).find("tool.fixed") != std::string::npos);
    const auto contact = change(change(fixed, "1600", "1500"), R"("gap_um":100)", R"("gap_um":0)");
    CHECK(kr::audit_tool_access(list, contact).order == Refs{"R_short"});
    CHECK(kr::audit_tool_access(list, change(contact, "1500,", "1501,")).order.empty());
}

TEST_CASE("Tool access requires explicit dimensions and valid references", "[tool-access]") {
    auto list = assembly();
    for (const auto& text : {change(config, R"("height_um":500,)", ""),
                             change(config, R"("outline_um":[9500,4500,10500,5500],)", ""),
                             change(config, "1600", "0"), change(config, "1600", "1.5"),
                             change(config, "R_short", "typo"), std::string(R"({"side":"front"})")}) {
        const auto report = kr::audit_tool_access(list, text);
        CHECK(report.status == "unassessed");
        CHECK(report.order.empty());
        CHECK(kr::format_tool_access_json(report).find("tool.unassessed") != std::string::npos);
    }
    for (const auto& text : {std::string("{"), change(config, "front", "left"),
                             change(config, "before", "after"), change(config, "[]", "{}"),
                             change(config, "[]", R"([["J_back","R_short"]])"),
                             change(config, R"("height_um":500)", R"("fixed":1)")})
        CHECK_THROWS_AS(kr::audit_tool_access(list, text), std::invalid_argument);
    const auto target = std::find_if(list.parts.begin(), list.parts.end(),
                                     [](const auto& part) { return part.reference == "R_short"; });
    REQUIRE(target != list.parts.end());
    list.parts.push_back(*target);
    CHECK(kr::audit_tool_access(list, config).status == "unassessed");
    list.parts.back().dnp = true;
    CHECK(kr::audit_tool_access(list, config).status == "clear");
    list.parts.back().dnp = false;
    list.parts.back().layer = "B.Cu";
    CHECK(kr::audit_tool_access(list, config).status == "clear");
}

TEST_CASE("Tool access uses stable IDs and reports a closed cycle without the tail", "[tool-access]") {
    auto list = assembly();
    for (auto& p : list.parts) {
        p.layer = "F.Cu";
        p.object_id = p.reference == "R_short" ? "a" : p.reference == "J_tall" ? "b" : "c";
    }
    const auto separated = change(change(config, "1600", "1400"),
                                  "9500,4500,10500,5500", "9100,4500,10500,5500");
    const auto moved = change(separated, "9500,4500,10500,5500", "29500,4500,30500,5500");
    const auto free = change(moved, "10000,5000],\"radius_um\":1800", "30000,5000],\"radius_um\":1800");
    CHECK(kr::audit_tool_access(list, free).order == Refs{"R_short", "J_tall", "J_back"});
    const auto a = change(free, "[]", R"([["J_tall","R_short"],["R_short","J_back"]])");
    const auto b = change(free, "[]", R"([["R_short","J_back"],["J_tall","R_short"],["R_short","J_back"]])");
    const auto first = kr::audit_tool_access(list, a);
    CHECK(first.order == Refs{"J_tall", "R_short", "J_back"});
    std::reverse(list.parts.begin(), list.parts.end());
    CHECK(kr::format_tool_access_json(first) == kr::format_tool_access_json(kr::audit_tool_access(list, b)));
    const auto cycle = kr::audit_tool_access(list, change(b, "1400", "1600"));
    CHECK(cycle.cycle == Refs{"R_short", "J_tall", "R_short"});
    CHECK(cycle.order.empty());
}

TEST_CASE("Tool reports are read-only and identical at one and four threads", "[tool-access]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_test_tool_access_201";
    fs::create_directories(dir);
    const auto path = (dir / "unit.kicad_pcb").string();
    const auto file = (dir / "tool.json").string();
    const auto json = (dir / "audit.json").string();
    const auto html = (dir / "audit.html").string();
    std::ofstream(path, std::ios::binary) << board;
    std::ofstream(dir / "unit.kicad_pro") << project;
    std::ofstream(file, std::ios::binary) << config;
    auto read = [](const std::string& name) {
        std::ifstream in(name, std::ios::binary);
        std::ostringstream data;
        data << in.rdbuf();
        return data.str();
    };
    std::ostringstream out, err;
    std::string first_json, first_html;
    for (const auto* threads : {"1", "4"}) {
        const int rc = kr::run_cli({"--pcb-in", path, "--threads", threads, "--tool-access", file,
                                    "--audit-json", json, "--report-html", html}, out, err);
        INFO(err.str());
        REQUIRE(rc == kr::kExitOk);
        const auto j = read(json), h = read(html);
        kr::detail::JsonValue root;
        std::string error;
        REQUIRE(kr::detail::StrictJsonParser(j).parse(root, error));
        const auto& tool = root.obj_val.at("tool_access").obj_val;
        CHECK(tool.at("status").str_val == "clear");
        REQUIRE(tool.at("order").arr_val.size() == 2);
        CHECK(tool.at("order").arr_val[0].str_val == "R_short");
        CHECK(h.find("Verified order R_short &rarr; J_tall") != std::string::npos);
        CHECK(h.find("tool.before") != std::string::npos);
        if (first_json.empty()) { first_json = j; first_html = h; }
        CHECK(j == first_json);
        CHECK(h == first_html);
    }
    CHECK(out.str().find("tool_access=clear") != std::string::npos);
    for (const auto& args : std::vector<Refs>{{"--tool-access"}, {"--tool-access", file},
            {"--pcb-in", path, "--tool-access", file, "--tool-access", file},
            {"--pcb-in", path, "--tool-access", file, "--pcb-out", path},
            {"--pcb-in", path, "--tool-access", file, "--initial-session", file},
            {"--pcb-in", path, "--tool-access", file, "--cross-format-report", file},
            {"--pcb-in", path, "--tool-access", file, "--plan-report", file},
            {"--pcb-in", path, "--tool-access", file, "--autoroute"},
            {"--pcb-in", path, "--tool-access", file, "--dc-cases", file}})
        CHECK(kr::run_cli(args, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--pcb-in", path, "--tool-access", file, "--audit-json", file}, out, err) != 0);
    CHECK(read(file) == config);
    CHECK(read(path) == board);
    fs::remove_all(dir);
}

TEST_CASE("Tool access gives no instructions for incomplete or impossible operations", "[tool-access]") {
    const auto pcb = kr::read_kicad_pcb(board);
    kr::UnifiedAuditOptions opt;
    opt.board_audit.tool_access_json = change(config, "[]", R"([["J_tall","R_short"]])");
    CHECK_THROWS_AS(kr::audit_board(pcb, nullptr, opt.board_audit), std::invalid_argument);
    opt.board_audit.assembly_variant.emplace().project_json = project;
    auto result = kr::run_unified_board_audit(pcb, nullptr, opt);
    CHECK(kr::format_board_audit_json(result.board_audit).find("tool.cycle") != std::string::npos);
    const auto html = kr::render_unified_audit_html(result);
    CHECK(html.find("Cycle J_tall &rarr; R_short &rarr; J_tall") != std::string::npos);
    CHECK(html.find("Verified order") == std::string::npos);
    opt.board_audit.tool_access_json = R"({"side":"front"})";
    result = kr::run_unified_board_audit(pcb, nullptr, opt);
    CHECK(kr::render_unified_audit_html(result).find("tool.unassessed") != std::string::npos);
    CHECK_FALSE(result.pcb_modified);
    CHECK(pcb.serialize() == board);
}
