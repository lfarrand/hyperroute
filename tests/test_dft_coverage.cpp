// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/dft_coverage.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr;
namespace fs = std::filesystem;

const std::string mcu = R"bsdl(
-- ENTITY False IS
entity Demo is
  generic (PHYSICAL_PIN_MAP : string := "Small");
  port (TX, RX : inout bit; BUS_A : inout bit_vector(1 downto 0); GND : linkage bit);
  use STD_1149_1_2001.all;
  attribute PIN_MAP of Demo : entity is PHYSICAL_PIN_MAP;
  constant OTHER : PIN_MAP_STRING := "TX:9";
  constant SMALL : PIN_MAP_STRING := "TX:1, RX:2," & "BUS_A:(3,4), GND:(5,6)";
  attribute BOUNDARY_REGISTER of Demo : entity is
    "0 (BC_1, *, control, 1)," &
    "1 (BC_1, TX, output3, X, 0, 1, Z)," & -- Driver
    "2 (BC_4, RX, input, X)," &
    "3 (BC_7, BUS_A(1), bidir, X, 0, 1, Z)," &
    "4 (BC_1, BUS_A(0), output2, X)," &
    "5 (BC_1, *, internal, X)";
end Demo;
)bsdl";

std::string change(std::string text, const std::string& from, const std::string& to) {
    return text.replace(text.find(from), from.size(), to);
}

TEST_CASE("BSDL binds scalar and vector cells to the selected package", "[dft610]") {
    const auto model = read_bsdl(mcu);
    CHECK(model.entity == "DEMO");
    REQUIRE(model.pins.size() == 4);
    CHECK(model.pins.at("1").control);
    CHECK_FALSE(model.pins.at("1").observe);
    CHECK(model.pins.at("2").observe);
    CHECK_FALSE(model.pins.at("2").control);
    CHECK(model.pins.at("3").control);
    CHECK(model.pins.at("3").observe);
    CHECK(model.pins.at("4").control);
    CHECK_FALSE(model.pins.at("4").observe);
    const auto direct = read_bsdl(R"bsdl(
      ENTITY Part IS PORT (A: IN BIT_VECTOR (0 TO 1));
      ATTRIBUTE PIN_MAP OF Part: ENTITY IS "A:(A1,B2)";
      ATTRIBUTE BOUNDARY_REGISTER OF Part: ENTITY IS
        "0 (BC_4,A(1),observe_only,X),1 (BC_1,A(0),internal,X)";
      END ENTITY Part;)bsdl");
    CHECK(direct.pins.at("B2").observe);
    CHECK_FALSE(direct.pins.contains("A1"));
    CHECK(read_bsdl(change(mcu, "1 (BC_1", "1 (BC_FAKE")).pins.count("1") == 0);
    CHECK(read_bsdl(change(mcu, "1 (BC_1", "1 (BC_10")).pins.at("1").control);
    CHECK(read_bsdl(change(mcu, "control, 1", "controlr, 1")).pins.at("1").control);
    CHECK(read_bsdl(change(mcu, "output3, X, 0, 1, Z", "output3, X")).pins.count("1") == 0);
}

TEST_CASE("BSDL refuses incomplete or ambiguous data", "[dft610]") {
    for (const auto& input : {std::string{}, std::string("-- comment"), std::string("ENTITY Demo \"unfinished"),
                              mcu.substr(0, mcu.find("end Demo")),
                              change(mcu, "control,", "internal,"), change(mcu, "Small", "Absent"),
                              change(mcu, "TX:1", "TX:(1,7)"), change(mcu, "TX:1", "BOGUS:1"),
                              change(mcu, "inout bit;", "in bit;"), change(mcu, "0 (BC_1", "0 (BC_UNKNOWN"),
                              change(mcu, "3,4", "3,4,7"), change(mcu, "RX:2", "RX:1"),
                              change(mcu, "RX:2", "TX:2"), change(mcu, "3,4", "3"),
                              change(mcu, "TX, output3", "RX2, output3"), change(mcu, "1 (BC_1", "2 (BC_1"),
                              change(mcu, "end Demo", "end Other"), change(mcu, "of Demo", "of Other"),
                              change(mcu, "1 downto 0", "1 to 0"), change(mcu, "1 downto 0", "x to 0"),
                              change(mcu, "internal, X)\"", "internal, X)"), mcu + mcu})
        CHECK_THROWS_AS(read_bsdl(input), std::invalid_argument);
}

const std::string board_text = R"pcb((kicad_pcb (version 20260206) (generator "test")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "LOOP") (net 2 "CAP") (net 3 "OPT") (net 4 "FREE")
  (net 5 "TEST") (net 6 "FLY") (net 7 "SINGLE")
  (setup (tenting back))
  (footprint "L:Logic" (layer F.Cu) (at 40 0) (property Reference "U1") (property Height "1 mm")
    (fp_rect (start -2 -2) (end 2 2) (layer F.Fab))
    (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net 1))
    (pad 2 smd rect (at 0 2) (size 1 1) (layers F.Cu F.Mask) (net 1))
    (pad 3 smd rect (at 0 4) (size 1 1) (layers F.Cu F.Mask) (net 7))
    (pad 4 smd rect (at 0 6) (size 1 1) (layers F.Cu F.Mask) (net 5)))
  (footprint "L:Logic" (layer F.Cu) (at 50 0) (property Reference "U2") (property Height "1")
    (fp_rect (start -1 -1) (end 1 1) (layer F.Fab))
    (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net 1))
    (pad 2 smd rect (at 0 2) (size 1 1) (layers F.Cu F.Mask) (net 5))
    (pad 3 smd rect (at 0 4) (size 1 1) (layers F.Cu F.Mask) (net 6))
    (pad 4 smd rect (at 0 6) (size 1 1) (layers F.Cu F.Mask) (net 3)))
  (footprint "L:Logic" (layer F.Cu) (at 0 0) (property Reference "U3") (attr smd dnp)
    (pad 2 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net 5)))
  (footprint "L:Cap" (layer F.Cu) (at 0 0) (property Reference "C1") (property MPN "can")
    (fp_rect (start -1 -1) (end 1 1) (layer F.Fab))
    (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net 2)))
  (via (at 3 0) (size 1) (drill 0.3) (layers F.Cu B.Cu) (net 2))
  (via (at 8 0) (size 1) (drill 0.3) (layers F.Cu B.Cu) (net 3))
  (via (at 12 0) (size 1) (drill 0.3) (layers F.Cu B.Cu) (net 4))
  (via (at 16 0) (size 1) (drill 0.3) (layers F.Cu B.Cu) (net 5))
  (via (at 21.5 0) (size 1) (drill 0.3) (layers F.Cu B.Cu) (net 6))
))pcb";

const std::string fixture = R"({
    "name":"Bench <A>","source":"Lab","date":"2026-12-29","side":"F.Cu",
    "min_diameter_um":900,"min_pitch_um":2000,"body_clearance_um":[[0,100]],
    "probes":{"F.Cu":{"type":"spring","tip_radius_um":200,"slope":0.2,"shaft_radius_um":2500,
      "grid_um":[1000,0,0],"keepouts_um":[[8000,-500,9000,500],[60000,0,61000,1000]]}}
})";

const std::string flying = R"({
    "name":"Flying","source":"Lab","date":"2026-12-29","side":"Both",
    "min_diameter_um":900,"min_pitch_um":500,"body_clearance_um":[[0,100]],
    "probes":{"F.Cu":{"type":"needle","tip_radius_um":100,"slope":0.25,"shaft_radius_um":3000,
                      "keepouts_um":[[8000,-500,9000,500]]},
              "B.Cu":{"type":"crown","tip_radius_um":200,"slope":0.1,"shaft_radius_um":400}}
})";

std::string check_json(const std::string& method, const std::string& id, bool detected = true) {
    auto text = R"({"method":")" + method + R"(","stimulus":"drive","observation":"sense","limit":"<2 V")";
    if (!id.empty()) text += R"(,"result":{"revision":"A","evidence_id":")" + id +
        R"(","detected":)" + (detected ? "true" : "false") + "}";
    return text + "}";
}

const std::string plan_text =
    R"({"revision":"A","bsdl":{"U1":"demo.bsdl","U2":"missing.bsdl","U3":"demo.bsdl"},
        "heights":{"parts_mm":{"can":10}},"do_not_probe":["LOOP"],
        "fixtures":{"ict":)" + fixture + R"(,"flying_probe":)" + flying + R"(},"faults":[
        {"ref":"U1","net":"LOOP","fault":"open","checks":[)" + check_json("bsdl","scan1") + R"(]},
        {"ref":"U2","net":"LOOP","fault":"short","checks":[)" + check_json("bsdl","scan2") + R"(]},
        {"ref":"C1","net":"CAP","fault":"missing","checks":[)" + check_json("ict","nail") + "," +
            check_json("flying_probe","needle") + R"(]},
        {"ref":"U2","net":"OPT","fault":"reversed","checks":[)" + check_json("aoi","photo<&>") + R"(]},
        {"ref":"U1","net":"TEST","fault":"short","checks":[)" + check_json("ict","n1") + "," +
            check_json("functional","f1") + R"(]},
        {"ref":"U2","net":"FLY","fault":"open","checks":[)" + check_json("ict","n2") + "," +
            check_json("flying_probe","p1") + R"(]},
        {"ref":"U1","net":"SINGLE","fault":"open","checks":[)" + check_json("bsdl","scan3") + R"(]},
        {"ref":"U2","net":"TEST","fault":"missing","checks":[)" + check_json("ict","") + "," +
            check_json("axi","x1",false) + R"(]},
        {"ref":"C1","net":"CAP","fault":"reversed","checks":[]}]})";

struct LocalFiles {
    fs::path dir;
    explicit LocalFiles(const std::string& name) : dir(fs::temp_directory_path() / ("kr_dft610_" + name)) {
        fs::create_directories(dir);
        std::ofstream(dir / "demo.bsdl", std::ios::binary) << mcu;
    }
    ~LocalFiles() { fs::remove_all(dir); }
};

TEST_CASE("DFT counts recorded detections once and binds them to the fitted reference and revision", "[dft610]") {
    const LocalFiles files("ledger");
    const auto pcb = read_kicad_pcb(board_text);
    auto plan = parse_dft_plan(plan_text, files.dir);
    const auto report = audit_dft_coverage(pcb, plan);
    REQUIRE(report.faults.size() == 9);
    CHECK(report.covered == 4);
    CHECK(report.unknown_bsdl == std::vector<std::string>{"U2"});
    CHECK(report.entities.size() == 1);
    CHECK(report.endpoints.size() == 4);
    CHECK(report.uncovered_nets == std::vector<std::string>{"CAP","FREE","LOOP","SINGLE","TEST"});
    const auto& ict = report.fixtures.at("ict").nets;
    CHECK(ict.at("FREE").targets.size() == 1);
    CHECK(ict.at("LOOP").do_not_probe);
    CHECK(ict.at("OPT").in_keepout.size() == 1);
    CHECK(ict.at("FLY").off_grid.size() == 1);
    CHECK(ict.at("CAP").shadowed.size() == 1);
    CHECK(ict.at("CAP").targets.empty());
    const auto& f = report.faults;
    CHECK(f[0].checks[0].status == "detected");
    CHECK(f[1].checks[0].status == "unknown_bsdl");
    CHECK(f[2].checks[0].status == "no_access");
    CHECK(f[2].checks[1].status == "no_access");
    CHECK(f[3].covered);
    CHECK(f[3].checks[0].result->evidence_id == "photo<&>");
    CHECK(f[4].checks[0].status == "detected");
    CHECK(f[4].checks[1].status == "detected");
    CHECK(f[5].checks[0].status == "no_access");
    CHECK(f[5].checks[1].status == "detected");
    CHECK(f[6].checks[0].status == "no_scan_path");
    CHECK(f[7].checks[0].status == "planned");
    CHECK(f[7].checks[1].status == "not_detected");
    CHECK_FALSE(f[7].covered);
    CHECK_FALSE(f[8].covered);
    plan.revision = "B";
    const auto stale = audit_dft_coverage(pcb, plan);
    CHECK(stale.covered == 0);
    CHECK(stale.faults[3].checks[0].status == "stale_revision");
    CHECK(stale.faults[3].checks[0].result->revision == "A");
    CHECK(stale.uncovered_nets.size() == 7);
}

TEST_CASE("Scan discovery requires a loaded model at each participating endpoint", "[dft610]") {
    const LocalFiles files("scan");
    auto board = read_kicad_pcb(board_text);
    auto plan = parse_dft_plan(plan_text, files.dir);
    auto& fault = plan.faults[4];
    fault.checks = plan.faults[0].checks;
    const auto status = [&] { return audit_dft_coverage(board, plan).faults[4].checks[0].status; };
    CHECK(status() == "no_scan_path");
    plan.bsdl["U2"] = files.dir / "demo.bsdl";
    CHECK(status() == "detected");
    plan.bsdl.clear();
    CHECK(status() == "unknown_bsdl");
    CHECK(audit_dft_coverage(board, plan).unknown_bsdl == std::vector<std::string>{"U1","U2"});
    plan.bsdl["U1"] = files.dir / "demo.bsdl";
    board.footprints[0].pads[1].pad_number = "4";
    CHECK_THROWS_AS(audit_dft_coverage(board, plan), std::invalid_argument);
}

TEST_CASE("Fitted scan paths and obstacles use the explicit population flag", "[dft610]") {
    const LocalFiles files("fitted");
    auto plan = parse_dft_plan(plan_text, files.dir);
    plan.faults[4].checks = plan.faults[0].checks;
    const auto evaluate = [&](const std::string& flag) {
        return audit_dft_coverage(read_kicad_pcb(change(board_text, "(attr smd dnp)", flag)), plan);
    };
    CHECK(evaluate("(dnp yes)").faults[4].checks[0].status == "no_scan_path");
    CHECK(evaluate("(attr smd dnp) (dnp no)").faults[4].checks[0].status == "detected");
    CHECK_THROWS_AS(evaluate("(dnp maybe)"), std::invalid_argument);
    CHECK_THROWS_AS(evaluate("(dnp yes) (dnp no)"), std::invalid_argument);
    const auto no_cap = read_kicad_pcb(change(board_text, "(property MPN", "(dnp) (property MPN"));
    CHECK(audit_test_access(no_cap, plan.fixtures.at("ict")).nets.at("CAP").targets.size() == 1);
}

TEST_CASE("The cone uses the same side, shaft limit, body edge and resolved height", "[dft610]") {
    auto plan = parse_dft_plan(plan_text, {});
    auto p = plan.fixtures.at("ict");
    const auto board = read_kicad_pcb(board_text);
    auto access = [&] { return audit_test_access(board, p, {}, plan.heights).nets.at("CAP"); };
    CHECK(access().targets.empty());
    plan.heights.parts_mm["can"] = 9;
    CHECK(access().targets.empty());  // Tangent. Body gap is 2000 um.
    plan.heights.parts_mm["can"] = 8.99;
    CHECK(access().targets.size() == 1);
    plan.heights.parts_mm.clear();
    CHECK(access().targets.empty());  // Unknown height uses the shaft radius.
    auto& face = p.probes.at("F.Cu");
    face.shaft_radius_um = 1999;
    CHECK(access().targets.size() == 1);
    face.origin_um.y = 100;
    CHECK(access().off_grid.size() == 1);
    face.origin_um.y = 0;
    face.keepouts_um.push_back({3200,-10,3400,10});
    CHECK(access().in_keepout.size() == 1);
    face.keepouts_um.clear();
    face.tip_radius_um = 501;
    CHECK(access().targets.empty());
    face.tip_radius_um = 200;
    p.min_diameter_um = 1001;
    CHECK(access().targets.empty());
    p.min_diameter_um = 900;
    p.min_pitch_um = 4001;
    CHECK(audit_test_access(board, p).nets.at("TEST").pitch_conflicts.size() == 1);
    const auto both = read_kicad_pcb(change(board_text, "(tenting back)", "(pcbplotparams (viasonmask yes))"));
    const auto report = audit_test_access(both, plan.fixtures.at("flying_probe"));
    REQUIRE(report.nets.at("CAP").targets.size() == 1);
    CHECK(report.nets.at("CAP").targets.front().side == "B.Cu");
}

TEST_CASE("DFT rejects incomplete fixtures and bad fault records", "[dft610]") {
    const auto parse = [](const std::string& text) { return parse_dft_plan(text, {}); };
    for (const auto& text : {std::string("["), std::string("{}"), change(plan_text, "demo.bsdl", "../demo.bsdl"),
                             change(plan_text, "revision\":\"A", "revision\":\" "),
                             change(plan_text, "do_not_probe", "unknown"),
                             change(plan_text, "[\"LOOP\"]", "[0]"),
                             change(plan_text, "fault\":\"open", "fault\":\"unknown"),
                             change(plan_text, "method\":\"bsdl", "method\":\"auto"),
                             change(plan_text, "\"drive\"", "\" \""),
                             change(plan_text, "\"scan1\"", "\"\""),
                             change(plan_text, "\"detected\":true", "\"detected\":1"),
                             change(plan_text, "\"detected\":true", "\"detected\":true,\"extra\":0"),
                             change(plan_text, "\"drive\"", "\"drive\",\"extra\":0"),
                             change(plan_text, "\"checks\":[]", "\"checks\":[],\"extra\":0"),
                             change(plan_text, "\"ict\":", "\"unknown\":"),
                             change(plan_text, "\"slope\":0.2", "\"slope\":0"),
                             change(plan_text, "\"slope\":0.2", "\"slope\":true"),
                             change(plan_text, "\"slope\":0.2", "\"other\":1"),
                             change(plan_text, "\"probes\":{", "\"probes\":{},\"other\":{"),
                             change(plan_text, "\"side\":\"F.Cu\"", "\"side\":\"Both\""),
                             change(plan_text, "[1000,0,0]", "[0,0,0]"),
                             change(plan_text, "[8000,-500,9000,500]", "[0,0,0,1]"),
                             change(plan_text, "[8000,-500,9000,500]", "[0]")})
        CHECK_THROWS_AS(parse(text), std::invalid_argument);
    auto board = read_kicad_pcb(board_text);
    auto plan = parse(plan_text);
    plan.bsdl.clear();
    plan.fixtures.clear();
    const auto report = audit_dft_coverage(board, plan);
    CHECK(report.faults[4].checks[0].status == "no_fixture");
    CHECK(report.covered == 2);  // Optical and functional checks keep their own evidence.
    SECTION("No 3D data") { plan.fixtures.emplace("ict", default_test_fixture_profile()); }
    SECTION("Duplicate fault") { plan.faults.push_back(plan.faults[0]); }
    SECTION("Unfitted part") { plan.faults[0].ref = "U3"; }
    SECTION("Wrong net") { plan.faults[0].net = "CAP"; }
    SECTION("Duplicate reference") { board.footprints[0].reference = "U2"; }
    CHECK_THROWS_AS(audit_dft_coverage(board, plan), std::invalid_argument);
}

TEST_CASE("Combined DFT reports repeat byte for byte without a change to the board verdict", "[dft610][golden]") {
    const LocalFiles files("report");
    const auto board = read_kicad_pcb(board_text);
    const auto base = run_unified_board_audit(board);
    UnifiedAuditOptions opt;
    opt.board_audit.dft_coverage = parse_dft_plan(plan_text, files.dir);
    const auto a = run_unified_board_audit(board, nullptr, opt);
    const auto b = run_unified_board_audit(board, nullptr, opt);
    REQUIRE(a.board_audit.dft_coverage);
    CHECK_FALSE(base.board_audit.dft_coverage);
    CHECK_FALSE(a.pcb_modified);
    CHECK(cli_exit_code_for_verdict(a.verdict) == cli_exit_code_for_verdict(base.verdict));
    const auto standalone = format_dft_coverage_json(*a.board_audit.dft_coverage);
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(standalone).parse(json, error));
    CHECK(json.obj_val.at("covered").int_val == 4);
    CHECK(json.obj_val.at("required").int_val == 9);
    CHECK(standalone.find(R"("status":"planned","result":null)") != std::string::npos);
    CHECK(standalone.find(R"("unknown_bsdl":["U2"])") != std::string::npos);
    CHECK(format_board_audit_json(a.board_audit).find(standalone) != std::string::npos);
    const auto unified = format_unified_audit_json(a);
    CHECK(unified.find(standalone) != std::string::npos);
    CHECK(unified == format_unified_audit_json(b));
    const auto html = render_unified_audit_html(a);
    CHECK(html == render_unified_audit_html(b));
    for (const auto* label : {"Covered 4 of 9", "unknown_bsdl U2", "photo&lt;&amp;&gt;", "U1.1 LOOP control",
                              "U1.2 LOOP observe", "Shadowed via#0", "Keepout via#1", "Off grid via#4",
                              "Bench &lt;A&gt;", "not_detected", "planned"})
        CHECK(html.find(label) != std::string::npos);
    CHECK(html.find("photo<&>") == std::string::npos);
    CHECK(format_dft_coverage_json(audit_dft_coverage(board, parse_dft_plan(R"({"revision":"B","faults":[]})", {}))) ==
          R"({"revision":"B","required":0,"covered":0,"uncovered_nets":["CAP", "FLY", "FREE", "LOOP", "OPT", "SINGLE", "TEST"],)"
          R"("fixtures":{},"entities":{},"unknown_bsdl":["U1", "U2"],"endpoints":[],"faults":[]})");
}

TEST_CASE("DFT CLI loads local files and protects all inputs", "[dft610]") {
    const LocalFiles files("cli");
    const auto pcb = (files.dir / "board.kicad_pcb").string();
    const auto file = (files.dir / "plan.json").string();
    const auto bsdl = (files.dir / "demo.bsdl").string();
    const auto json = (files.dir / "out.json").string();
    const auto html = (files.dir / "out.html").string();
    std::ofstream(pcb, std::ios::binary) << board_text;
    std::ofstream(file, std::ios::binary) << plan_text;
    std::ostringstream out, err;
    const auto board = read_kicad_pcb(board_text);
    const auto expected = format_dft_coverage_json(audit_dft_coverage(board, parse_dft_plan(plan_text, files.dir)));
    REQUIRE(run_cli({"--pcb-in", pcb, "--dft-coverage", file}, out, err) == kExitOk);
    CHECK(out.str() == expected + "\n");
    out.str("");
    const auto code = run_cli({"--dft-coverage", file, "--pcb-in", pcb, "--audit-json", json, "--report-html", html},
                              out, err);
    INFO(err.str());
    REQUIRE(code == cli_exit_code_for_verdict(run_unified_board_audit(board).verdict));
    CHECK(out.str().find("dft_coverage=4/9, unknown_bsdl=1") != std::string::npos);
    CHECK(read_file(json).find(expected) != std::string::npos);
    CHECK(read_file(html).find("photo&lt;&amp;&gt;") != std::string::npos);
    CHECK(run_cli({"--dft-coverage"}, out, err) == kExitUsage);
    CHECK(run_cli({"--dft-coverage", file}, out, err) == kExitUsage);
    CHECK(run_cli({"--dft-coverage", file, "--test-access", file}, out, err) == kExitUsage);
    CHECK(run_cli({"--dft-coverage", file, "--pcb-in", pcb, "--pcb-out", pcb}, out, err) == kExitUsage);
    CHECK(run_cli({"--dft-coverage", file, "--pcb-in", pcb, "--audit-json", bsdl}, out, err) == kExitUsage);
    CHECK(run_cli({"--dft-coverage", file, "--pcb-in", pcb, "--report-html", file}, out, err) == kExitUsage);
    CHECK(run_cli({"--dft-coverage", pcb, "--pcb-in", pcb}, out, err) == kExitError);
    CHECK(read_file(bsdl) == mcu);
    CHECK(read_file(file) == plan_text);
    CHECK(read_file(pcb) == board_text);
}

}  // namespace
