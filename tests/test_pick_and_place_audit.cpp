// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

using Issue = kr::PositionIssue;
const std::string profile = "mm,all,board,normal,all,include,include";
const std::string header = "Ref,Val,Package,PosX,PosY,Rot,Side\r\n";
const std::string front = "R1,\"10k, \"\"A\"\"\",Offset,13.345670,-8.115000,-0.0,top\r\n";
const std::string back = "J2,Conn,Plug,31.004000,-15.625000,-90.000000,bottom\r\n";

std::string read_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string replace_one(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    REQUIRE(at != text.npos);
    return text.replace(at, from.size(), to);
}

kr::AssemblyVariantOptions assembly_options() {
    kr::AssemblyVariantOptions opt;
    opt.project_json = "{}";
    return opt;
}

kr::PickAndPlaceReport check(const std::string& csv, const std::string& spec = profile,
                             const std::string& board = read_bytes(KR_SOURCE_DIR "/tests/fixtures/position.kicad_pcb")) {
    const auto pcb = kr::read_kicad_pcb(board);
    return kr::audit_pick_and_place(pcb, kr::audit_assembly_variant(pcb, assembly_options()), {csv, spec});
}

}  // namespace

TEST_CASE("Position files use the declared frame and the anchor, independent of pad centers", "[position]") {
    const auto clean = check("\xef\xbb\xbf" + header + front + "\n" + back);
    CHECK(clean.status == "verified");
    CHECK(clean.expected == 2);
    CHECK(clean.matched == 2);
    const auto angles = replace_one(front, "-0.0", "360") + replace_one(back, "-90.000000", "270");
    CHECK(check(header + angles).findings.empty());
    const auto drill = header + "J2,Conn,Plug,-1.092677,-0.452756,-90.000000,bottom\n"
                                "R1,10k,Offset,0.397467,-0.157087,0.000000,top\n";
    CHECK(check(drill, "in,all,drill,negate,all,include,include").findings.empty());
    auto reflected = check(drill, "in,all,drill,normal,all,include,include");
    REQUIRE(reflected.findings.size() == 1);
    const auto& x = reflected.findings.front();
    CHECK(x.issue == Issue::X);
    CHECK(x.row == 2);
    CHECK(x.reference == "J2");
    CHECK(x.object_id.find("J2") != std::string::npos);
    CHECK(x.error.value() < -55.5);
    CHECK(x.limit.value() == 0.0000127);
    CHECK(x.units == "mm");
    auto wrong = check(drill, "mm,all,drill,negate,all,include,include");
    REQUIRE(wrong.findings.size() == 4);
    CHECK(wrong.findings[0].reference == "J2");
    CHECK(wrong.findings[2].reference == "R1");
    auto faulty = check(header + front + "J2,X,Wrong,31.004,-15.626,360,top\n" + back);
    REQUIRE(faulty.findings.size() == 5);
    CHECK(faulty.status == "violated");
    CHECK(faulty.matched == 2);
    for (const auto& issue : faulty.findings) CHECK(issue.reference == "J2");
    CHECK(faulty.findings[0].issue == Issue::Package);
    CHECK(faulty.findings[1].issue == Issue::Side);
    CHECK(faulty.findings[2].issue == Issue::Y);
    CHECK(faulty.findings[2].error.value() == 0.001);
    CHECK(faulty.findings[3].issue == Issue::Rotation);
    CHECK(faulty.findings[3].error.value() == 90);
    CHECK(faulty.findings[4].issue == Issue::Duplicate);
    CHECK(faulty.findings[4].row == 4);
    const auto wrapped = check(header + front + replace_one(back, "-90.000000", "-361"));
    REQUIRE(wrapped.findings.size() == 1);
    CHECK(wrapped.findings[0].error.value() == 89);
}

TEST_CASE("Half a printed unit is inclusive in either direction and in inches", "[position]") {
    const auto board = read_bytes(KR_SOURCE_DIR "/tests/fixtures/position.kicad_pcb");
    for (const auto& value : {"13.345", "13.346"}) {
        const auto csv = header + replace_one(front, "13.345670", value) + back;
        CHECK(check(csv, profile, replace_one(board, "13.34567", "13.345500")).findings.empty());
        const auto over = check(csv, profile, replace_one(board, "13.34567",
                                std::string(value) == "13.345" ? "13.345501" : "13.345499"));
        REQUIRE(over.findings.size() == 1);
        CHECK(over.findings.front().limit.value() == 0.0005);
        CHECK(over.findings.front().error.value() == (std::string(value) == "13.345" ? -0.000501 : 0.000501));
    }
    const auto csv = header + "R1,10k,Offset,0.500,-0.319488,0,top\n";
    const std::string spec = "in,front,board,normal,all,include,include";
    CHECK(check(csv, spec, replace_one(board, "13.34567", "12.712700")).findings.empty());
    const auto over = check(csv, spec, replace_one(board, "13.34567", "12.712701"));
    REQUIRE(over.findings.size() == 1);
    CHECK(over.findings[0].error.value() == -0.012701);
    CHECK(over.findings[0].limit.value() == 0.0127);
}

TEST_CASE("Each position row has one reference and a separate export decision", "[position]") {
    const auto board = read_bytes(KR_SOURCE_DIR "/tests/fixtures/position.kicad_pcb");
    const auto csv = header + front + back;
    for (const auto* spec : {"mm,front,board,normal,all,include,include",
                             "mm,all,board,normal,smd,include,include",
                             "mm,all,board,normal,all,exclude,include"}) {
        auto result = check(csv, spec);
        REQUIRE(result.findings.size() == 1);
        CHECK(result.findings.front().issue == Issue::Excluded);
        CHECK(result.findings.front().reference == "J2");
        CHECK(check(header + front, spec).status == "verified");
    }
    const auto npth = replace_one(board, "thru_hole", "np_thru_hole");
    CHECK(check(header + front, "mm,all,board,normal,all,exclude,include", npth).status == "verified");
    const auto variant = replace_one(board, "(attr smd)", "(attr smd dnp)");
    CHECK(check(csv, profile, variant).findings.empty());
    const auto pcb = kr::read_kicad_pcb(variant);
    auto opt = assembly_options();
    opt.exclude_dnp = true;
    CHECK(kr::audit_pick_and_place(pcb, kr::audit_assembly_variant(pcb, opt), {csv, profile}).findings.empty());
    auto excluded = check(csv, "mm,all,board,normal,all,include,exclude", variant);
    REQUIRE(excluded.findings.size() == 1);
    CHECK(excluded.findings.front().message == "DNP");
    excluded = check(csv, profile, replace_one(board, "(attr smd)", "(attr smd exclude_from_pos_files)"));
    REQUIRE(excluded.findings.size() == 1);
    CHECK(excluded.findings.front().message == "attr.exclude_from_pos_files");
    const auto bad = check(header + front + replace_one(back, "J2", "X5"));
    REQUIRE(bad.findings.size() == 2);
    CHECK(bad.findings[0].issue == Issue::Extra);
    CHECK(bad.findings[1].issue == Issue::Missing);
    CHECK(bad.findings[1].reference == "J2");
    CHECK(bad.findings[1].row == 0);
    CHECK(check(header + back, "mm,back,board,normal,all,include,include").status == "verified");
    CHECK(check(header + front, profile, replace_one(board, "J2", "R1")).status == "unassessed");
}

TEST_CASE("Unknown position conventions and incomplete evidence cannot pass", "[position]") {
    const auto csv = header + front + back;
    for (const auto* spec : {"", "mm,all", "mm,all,board,auto,all,include,include",
                             "mm,all,board,normal,all,include,include,extra"}) {
        const auto result = check(csv, spec);
        CHECK(result.status == "unassessed");
        CHECK(result.matched == 0);
    }
    for (const std::string& invalid : {std::string(), header + "\"bad", csv + "bad,row",
                                       replace_one(csv, "13.345670", "NaN"),
                                       replace_one(csv, "13.345670", "123456789"),
                                       replace_one(csv, "13.345670", "1.0000000000")})
        CHECK(check(invalid).status == "unassessed");
    const auto board = read_bytes(KR_SOURCE_DIR "/tests/fixtures/position.kicad_pcb");
    CHECK(check(header + "bad,row").status == "unassessed");
    CHECK(check(csv, profile, replace_one(board, "(at 13.34567 8.115)", "")).status == "unassessed");
    CHECK(check(csv, "mm,all,drill,normal,all,include,include",
                replace_one(board, "3.25", "bad")).status == "unassessed");
    const auto pcb = kr::read_kicad_pcb(board);
    CHECK(kr::audit_pick_and_place(pcb, {}, {csv, profile}).status == "unassessed");
}

TEST_CASE("Missing footprint source data cannot prove a position exclusion", "[position][review200]") {
    kr::KiCadPcb pcb;
    auto& fp = pcb.footprints.emplace_back();
    fp.reference = "R1";
    fp.library_id = "Lib:Offset";
    fp.layer = "F.Cu";
    fp.uuid = "a";
    const std::string smd = "mm,all,board,normal,smd,include,include";
    for (int state = 0; state < 5; ++state) {
        CAPTURE(state);
        if (state == 1) pcb.root = kr::parse_kicad_sexpr("(kicad_pcb)");
        if (state == 2) fp.top_level_index = pcb.root.size();
        if (state == 3) {
            pcb.root = kr::parse_kicad_sexpr("(kicad_pcb (footprint Lib:Offset (attr smd)))");
            pcb.root.is_list = false;
        }
        if (state == 4) pcb.root = kr::parse_kicad_sexpr("(kicad_pcb (setup))");
        const auto assembly = kr::audit_assembly_variant(pcb, assembly_options());
        for (const auto& csv : {header, header + front}) {
            const auto result = kr::audit_pick_and_place(pcb, assembly, {csv, smd});
            REQUIRE(result.status == "unassessed");
            REQUIRE(result.findings.size() == 1);
            CHECK(result.findings[0].issue == Issue::Unassessed);
            CHECK(result.findings[0].reference == "R1");
            CHECK(result.matched == 0);
        }
    }
}

TEST_CASE("A malformed position row still counts as a reference occurrence", "[position][review200]") {
    for (const std::string malformed : {"R1,10k\n", "R1,10k,Offset,13.34567,-8.115,0,top,extra\n"}) {
        for (bool first : {true, false}) {
            CAPTURE(malformed, first);
            const auto result = check(header + (first ? malformed + front : front + malformed) + back);
            CHECK(result.status == "violated");
            REQUIRE(result.findings.size() == 2);
            for (const auto issue : {Issue::Duplicate, Issue::Unassessed}) {
                const auto row = issue == Issue::Duplicate || !first ? 3u : 2u;
                CHECK(std::any_of(result.findings.begin(), result.findings.end(), [&](const auto& f) {
                    return f.reference == "R1" && f.issue == issue && f.row == row;
                }));
            }
        }
    }
}

TEST_CASE("Only exported footprints contribute to position reference ambiguity", "[position][review200]") {
    auto board = read_bytes(KR_SOURCE_DIR "/tests/fixtures/position.kicad_pcb");
    board = replace_one(board, "(at 13.34567 8.115)", "(at 13.34567 8.115 unlocked)");
    board.insert(board.rfind(')'), R"(
      (footprint "Logo" (layer "F.Cu") (property "Reference" "REF**") (attr exclude_from_pos_files))
      (footprint "Logo" (layer "B.Cu") (property "Reference" "REF**") (attr exclude_from_pos_files))
      (footprint "Logo" (layer "F.Cu") (property "Reference" "EMARD") (attr exclude_from_pos_files))
      (footprint "Logo" (layer "B.Cu") (property "Reference" "EMARD") (attr exclude_from_pos_files))
      (footprint "Graphic" (layer "F.SilkS") (property "Reference" "") (attr exclude_from_pos_files))
      (footprint "Graphic" (layer "F.SilkS") (property "Reference" "R1") (attr exclude_from_pos_files))
      (footprint "Mark" (layer "F.Cu") (property "Reference" "R1") (attr dnp))
      (footprint "Mark" (layer "B.Cu") (property "Reference" "R1") (attr dnp))
    )");
    const std::string spec = "mm,all,board,normal,all,include,exclude";
    const auto clean = check(header + front + back, spec, board);
    CHECK(clean.status == "verified");
    CHECK(clean.expected == 2);
    CHECK(clean.matched == 2);
    const auto bad = check(header + front + back + "EMARD,Logo,Logo,0,0,0,top\n", spec, board);
    CHECK(bad.status == "violated");
    REQUIRE(bad.findings.size() == 1);
    CHECK(bad.findings.front().issue == Issue::Excluded);
    CHECK(bad.findings.front().reference == "EMARD");
    CHECK(bad.findings.front().row == 4);
    CHECK(bad.findings.front().object_id.starts_with("board|"));
    CHECK(check(header + front, "mm,front,board,normal,smd,include,include", board).status == "verified");
    const auto graphic = replace_one(board, "(property \"Reference\" \"\") (attr exclude_from_pos_files)",
                                     "(property \"Reference\" \"\")");
    CHECK(check(header + front + back, spec, graphic).status == "unassessed");
}

TEST_CASE("Position witnesses identify the footprint and both reports are read-only", "[position]") {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "kr_test_positions_200";
    fs::create_directories(root);
    const auto board = read_bytes(KR_SOURCE_DIR "/tests/fixtures/position.kicad_pcb");
    const auto csv = header + front + replace_one(back, "31.004000", "-31.004000");
    const auto pcb = kr::read_kicad_pcb(board);
    kr::BoardAuditOptions opt;
    opt.pick_and_place = kr::PickAndPlaceOptions{csv, profile};
    CHECK_THROWS_AS(kr::audit_board(pcb, nullptr, opt), std::invalid_argument);
    opt.assembly_variant = assembly_options();
    const auto audit = kr::audit_board(pcb, nullptr, opt);
    CHECK(kr::format_board_audit_json(audit).find("\"pick_and_place\"") != std::string::npos);
    const auto& witnesses = audit.finding_witnesses.witnesses;
    const auto w = std::find_if(witnesses.begin(), witnesses.end(),
                                [](const auto& item) { return item.rule_id == "position.x"; });
    REQUIRE(w != witnesses.end());
    CHECK(w->layer == "B.Cu");
    CHECK(w->location_um.x == 31004);
    CHECK(w->location_um.y == 15625);
    CHECK(w->reference == "J2");
    CHECK(w->measured_value.value() == -62.008);
    const auto path = (root / "unit.kicad_pcb").string(), pos = (root / "unit.pos").string();
    const auto json = (root / "result.json").string(), html = (root / "result.html").string();
    std::ofstream(path, std::ios::binary) << board;
    std::ofstream(root / "unit.kicad_pro") << "{}";
    std::ofstream(pos, std::ios::binary) << csv;
    std::ostringstream out, err;
    std::string previous_json, previous_html;
    for (const auto* threads : {"1", "4"}) {
        const int rc = kr::run_cli({"--pcb-in", path, "--position-csv", pos, "--position-profile", profile,
                                     "--threads", threads, "--audit-json", json, "--report-html", html}, out, err);
        INFO(err.str());
        REQUIRE(rc == 0);
        const auto j = read_bytes(json), h = read_bytes(html);
        kr::detail::JsonValue data;
        std::string error;
        REQUIRE(kr::detail::StrictJsonParser(j).parse(data, error));
        CHECK(data.obj_val.at("pick_and_place").obj_val.at("status").str_val == "violated");
        CHECK(h.find("position.x") != h.npos);
        CHECK(h.find("-62.0080000000 mm") != h.npos);
        if (!previous_json.empty()) {
            CHECK(j == previous_json);
            CHECK(h == previous_html);
        }
        previous_json = j;
        previous_html = h;
    }
    CHECK(kr::run_cli({"--pcb-in", path, "--position-csv", pos}, out, err) == 0);
    CHECK(out.str().find("positions=unassessed") != std::string::npos);
    CHECK(kr::run_cli({"--position-profile", profile}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--pcb-in", path, "--position-csv", "--audit-board"}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--position-csv"}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--pcb-in", path, "--position-csv", pos, "--pcb-out", path}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--pcb-in", path, "--position-csv", pos, "--autoroute"}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--pcb-in", path, "--position-csv", pos, "--audit-json", pos}, out, err) != 0);
    CHECK(read_bytes(path) == board);
    CHECK(read_bytes(pos) == csv);
    fs::remove_all(root);
}

TEST_CASE("Panel CPL checks IPC zero and reflected bottom angles against the exact table", "[position][panel]") {
    const auto board = read_bytes(KR_SOURCE_DIR "/tests/fixtures/position.kicad_pcb");
    const auto pcb = kr::read_kicad_pcb(replace_one(board, "8.115)", "8.115 37.125)"));
    const auto assembly = kr::audit_assembly_variant(pcb, assembly_options());
    const std::string table = R"({"schema_version":1,"assembler":"Line 2","bottom":"negate","entries":[
        {"family":"Lib:Offset","mpn":"AAA","ipc_zero_deg":270,"offset_deg":90,"pin":"1"},
        {"family":"Lib:Plug","mpn":"BBB","ipc_zero_deg":90,"offset_deg":180,"pin":"1"}]})";
    const auto csv = header + replace_one(front, "-0.0", "217.125000") +
                     "J2,Conn,Plug,-31.004000,-15.625000,180.000000,bottom\n";
    const auto audit = [&](const std::string& data, const std::string& database) {
        return kr::audit_pick_and_place(pcb, assembly, {data, "mm,all,board,negate,all,include,include", database});
    };
    const auto good = audit(csv, table);
    CHECK(good.status == "verified");
    CHECK(good.assembler == "Line 2");
    CHECK(good.orientations_sha256.size() == 64);
    CHECK(kr::format_pick_and_place_json(good).find(good.orientations_sha256) != std::string::npos);
    CHECK(audit(csv, table + "\n").orientations_sha256 != good.orientations_sha256);
    CHECK(audit(replace_one(csv, "-31.004000", "31.004000"), table).status == "violated");
    CHECK(audit(replace_one(csv, "180.000000", "0.000000"), table).status == "violated");
    for (const auto& bad : {replace_one(table, "AAA", "unmapped"), replace_one(table, "Lib:Plug", "Plug"),
                            replace_one(table, "negate", "normal"), replace_one(table, "270", "45"),
                            replace_one(table, "\"pin\":\"1\"", "\"pin\":\"K\""),
                            replace_one(table, "version\":1", "version\":2"),
                            replace_one(table, "version\":1", "version\":1,\"schema_version\":1")}) {
        const auto report = audit(csv, bad);
        CHECK(report.status == "unassessed");
        REQUIRE_FALSE(report.findings.empty());
        CHECK(report.findings.front().message.starts_with("orientation_unverified"));
    }
}

TEST_CASE("A mixed panel uses exact side frames for four board rotations", "[position][panel]") {
    const auto pcb = kr::read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "test")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (footprint "QFN" (layer "F.Cu") (at 18 10) (uuid "a") (path "/a")
        (property "Reference" "P1_U1") (property "MPN" "Q1")
        (pad "1" smd rect (at 1 -2) (size 1 1) (layers "F.Cu")))
      (footprint "QFN" (layer "F.Cu") (at 40 10 180) (uuid "b") (path "/b")
        (property "Reference" "P2_U1") (property "MPN" "Q1")
        (pad "1" smd rect (at 1 -2 180) (size 1 1) (layers "F.Cu")))
      (footprint "Diode" (layer "B.Cu") (at 67 10 90) (uuid "c") (path "/c")
        (property "Reference" "P3_D1") (property "MPN" "D1")
        (pad "K" smd rect (at -2 0 90) (size 1 1) (layers "B.Cu")))
      (footprint "Diode" (layer "B.Cu") (at 60 30 270) (uuid "d") (path "/d")
        (property "Reference" "P4_D1") (property "MPN" "D1")
        (pad "K" smd rect (at -2 0 270) (size 1 1) (layers "B.Cu")))))");
    const auto assembly = kr::audit_assembly_variant(pcb, assembly_options());
    const std::string rules = R"({"schema_version":1,"assembler":"A","bottom":"negate","entries":[
        {"family":"QFN","mpn":"Q1","ipc_zero_deg":0,"offset_deg":90,"pin":"1"},
        {"family":"Diode","mpn":"D1","ipc_zero_deg":0,"offset_deg":90,"pin":"K"}]})";
    const auto csv = header + "P1_U1,,QFN,18.000000,-10.000000,90.000000,top\n"
                              "P2_U1,,QFN,40.000000,-10.000000,270.000000,top\n"
                              "P3_D1,,Diode,-67.000000,-10.000000,180.000000,bottom\n"
                              "P4_D1,,Diode,-60.000000,-30.000000,0.000000,bottom\n";
    const auto audit = [&](const std::string& data) {
        return kr::audit_pick_and_place(pcb, assembly, {data, "mm,all,board,negate,all,include,include", rules});
    };
    const auto clean = audit(csv);
    REQUIRE(clean.status == "verified");
    CHECK(clean.matched == 4);
    CHECK(kr::format_pick_and_place_json(clean) == kr::format_pick_and_place_json(audit(csv)));
    CHECK(audit(replace_one(csv, "-67.000000", "-67.001000")).status == "violated");
    CHECK(audit(replace_one(csv, "270.000000", "270.010000")).status == "violated");
}
