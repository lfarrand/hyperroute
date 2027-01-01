// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cli.hpp"
#include "kr/component_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gui_options.hpp"
#include <fstream>
#include <random>
#include <sstream>
#include "kr/kicad_pcb.hpp"
#include "kr/land_pattern_audit.hpp"
#include "../src/strict_json.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using S = EnforcementStatus;
using V = ComponentVerdict;

const std::string registry_json = R"({"schema_version":1,"records":[{
 "order_code":"ABC-04-R","package":"SQ4","drawing_revision":"A","datum":"center","side":"Front","units":"nm",
 "brand":"TestFab","source_sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
 "reviewed":true,"center_tol_nm":5000,"size_tol_nm":10000,"drill_tol_nm":2000,"slot_tol_nm":3000,
 "pads":[
 {"pad_number":"1","pad_type":"smd","x_nm":-1000000,"y_nm":-1000000,"size_x":600000,"size_y":800000},
 {"pad_number":"2","pad_type":"smd","x_nm":1000000,"y_nm":-1000000,"size_x":600000,"size_y":800000},
 {"pad_number":"3","pad_type":"thru_hole","x_nm":1000000,"y_nm":1000000,"size_x":600000,"size_y":800000,"drill":300000},
 {"pad_number":"4","pad_type":"np_thru_hole","x_nm":-1000000,"y_nm":1000000,"size_x":600000,"size_y":800000,"slot_length":500000,"slot_width":200000,"slot_angle_deg":0}
 ]}]})";

std::string replace_one(std::string s, const std::string& from, const std::string& to) {
    s.replace(s.find(from), from.size(), to);
    return s;
}
LandPatternRegistry approved() { return load_land_patterns(registry_json, {"TestFab"}); }
KiCadPad pin(std::string n, std::string function, std::string net, double x, double y = 0) {
    KiCadPad p;
    p.pad_number = n;
    p.pin_function = function;
    p.net_name = net;
    p.pad_type = "smd";
    p.position_um = {x, y};
    p.size_um = {600, 800};
    return p;
}
KiCadFootprint part(std::string ref, std::string value, std::vector<KiCadPad> pads) {
    KiCadFootprint f;
    f.reference = ref;
    f.value = value;
    f.layer = "F.Cu";
    f.pads = std::move(pads);
    return f;
}
KiCadFootprint square(int angle = 0, bool back = false) {
    auto f = part("U1", "square",
                  {pin("1", "", "", -1000, -1000), pin("2", "", "", 1000, -1000),
                   pin("3", "", "", 1000, 1000), pin("4", "", "", -1000, 1000)});
    f.mpn = "ABC-04-R";
    f.position_um = {500, 800};
    f.rotation_deg = -angle;
    f.layer = back ? "B.Cu" : "F.Cu";
    f.pads[2].pad_type = "thru_hole";
    f.pads[2].drill_um = 300;
    f.pads[3].pad_type = "np_thru_hole";
    f.pads[3].drill_is_oval = true;
    f.pads[3].drill_size_um = {500, 200};
    for (auto& p : f.pads) {
        p.rotation_deg = -angle;
        auto [x, y] = p.position_um;
        if (back) y = -y;
        Vec2 offsets[] = {{x, y}, {-y, x}, {-x, -y}, {y, -x}};
        p.position_um = offsets[angle / 90] + Vec2{12000, -4500};
    }
    return f;
}
bool issue(const LandPatternAudit& a, LandIssue code) {
    return std::any_of(a.findings.begin(), a.findings.end(), [&](auto& f) { return f.issue == code; });
}

TEST_CASE("850 rigid registration preserves identity and board handedness") {
    auto reg = approved();
    for (bool back : {false, true})
        for (int angle : {0, 90, 180, 270}) {
            auto f = square(angle, back);
            std::reverse(f.pads.begin(), f.pads.end());
            auto a = audit_land_pattern(f, reg, true);
            REQUIRE(a.status == AuditStatus::Ok);
            CHECK_FALSE(a.blocking);
            CHECK(a.rotation_deg == angle);
            CHECK(a.mirrored == back);
            CHECK(a.translation_x_nm == 12000000);
            CHECK(a.translation_y_nm == -4500000);
        }
    auto f = square(90, true);
    f.layer = "F.Cu";
    CHECK(issue(audit_land_pattern(f, reg), LandIssue::MirroredPinOrder));
    f = square();
    std::swap(f.pads[0].pad_number, f.pads[1].pad_number);
    CHECK(audit_land_pattern(f, reg).status != AuditStatus::Ok);
    f = square();
    f.pads.resize(2);
    reg.records[0].pads.resize(2);
    CHECK(audit_land_pattern(f, reg).status == AuditStatus::Ok);
    std::swap(f.pads[0].pad_number, f.pads[1].pad_number);
    LandPatternSelection selected;
    selected.rotation_deg = 0;
    CHECK(issue(audit_land_pattern(f, reg, true, selected), LandIssue::Center));
    selected.rotation_deg = 45;
    CHECK_THROWS_AS(audit_land_pattern(f, reg, true, selected), std::invalid_argument);
    f.pads.resize(1);
    f.pads[0].pad_number = "1";
    reg.records[0].pads.resize(1);
    auto ambiguous = audit_land_pattern(f, reg, true);
    CHECK(ambiguous.status == AuditStatus::Unknown);
    CHECK(ambiguous.blocking);
    CHECK(issue(ambiguous, LandIssue::AmbiguousAlignment));
}

TEST_CASE("850 one nanometre beyond each independent tolerance fails") {
    auto reg = approved();
    auto f = square();
    f.pads[0].position_um.x += 5;
    f.pads[1].size_um.y -= 10;
    f.pads[2].drill_um += 2;
    f.pads[3].drill_size_um = {503, 197};
    CHECK(audit_land_pattern(f, reg).status == AuditStatus::Ok);
    f.pads[0].position_um.x += 0.001;
    f.pads[1].size_um.y -= 0.001;
    f.pads[2].drill_um += 0.001;
    f.pads[3].drill_size_um = {503.001, 196.999};
    auto a = audit_land_pattern(f, reg);
    REQUIRE(a.findings.size() == 5);
    CHECK(a.blocking);
    for (auto code : {LandIssue::Center, LandIssue::Size, LandIssue::Drill, LandIssue::Slot})
        CHECK(issue(a, code));
    CHECK(a.findings.front().expected == "11000000");
    CHECK(a.findings.front().observed == "11005001");
    CHECK(a.findings.front().highlight.pad_number == "1");
    CHECK(a.findings.front().highlight.x_nm == 11005001);
    CHECK(a.findings.front().y_nm == -5500000);
    f = square();
    f.pads[3].drill_size_um = {200, 500};
    f.pads[2].pad_type = "np_thru_hole";
    f.pads[1].position_um.y += 150;
    a = audit_land_pattern(f, reg);
    CHECK(issue(a, LandIssue::SlotOrientation));
    CHECK(issue(a, LandIssue::PadType));
    CHECK(issue(a, LandIssue::Center));
    CHECK(a.findings.front().observed == "-5350000");
}

TEST_CASE("850 registry provenance, exact order code and disambiguation") {
    auto f = square();
    auto reg = approved();
    reg.trusted_brands.clear();
    CHECK(audit_land_pattern(f, reg).status == AuditStatus::Untrusted);
    reg = approved();
    reg.records.front().reviewed = false;
    CHECK(issue(audit_land_pattern(f, reg), LandIssue::Unreviewed));
    reg = approved();
    reg.records.front().source_sha256[0] = 'z';
    CHECK(issue(audit_land_pattern(f, reg), LandIssue::InvalidDigest));
    reg = approved();
    reg.records.push_back(reg.records[0]);
    reg.records.back().drawing_revision = "B";
    CHECK(issue(audit_land_pattern(f, reg, true), LandIssue::AmbiguousReference));
    LandPatternSelection filter;
    filter.drawing_revision = "A";
    CHECK(audit_land_pattern(f, reg, true, filter).status == AuditStatus::Ok);
    filter.package = "other";
    CHECK(audit_land_pattern(f, reg, true, filter).status == AuditStatus::Unknown);
    KiCadPcb pcb;
    pcb.raw_text = "(kicad_pcb (segment (start 0 0) (end 1 0)))\n";
    pcb.segments.emplace_back().end_um = {1000, 0};
    pcb.footprints = {f, f};
    pcb.footprints[0].reference = "U2";
    pcb.footprints[1].mpn = "ABC-04-T";
    auto original = pcb.raw_text;
    auto results = audit_land_patterns(pcb, approved(), true);
    REQUIRE(results.size() == 2);
    CHECK(results[0].refdes == "U1");
    CHECK(results[0].blocking);
    CHECK(results[0].status == AuditStatus::Unknown);
    CHECK(issue(results[0], LandIssue::MissingReference));
    CHECK(results[1].status == AuditStatus::Ok);
    CHECK(pcb.raw_text == original);
    CHECK(pcb.segments.front().end_um.x == 1000);
}

TEST_CASE("850 fail closed on duplicate, missing, extra and malformed pads") {
    auto f = square();
    auto reg = approved();
    f.pads[1].pad_number = "1";
    CHECK(issue(audit_land_pattern(f, reg), LandIssue::DuplicatePadNumber));
    f.pads[1].pad_number = "01";
    f.pads.pop_back();
    auto a = audit_land_pattern(f, reg);
    for (auto code : {LandIssue::PadCount, LandIssue::ExtraPad, LandIssue::MissingPad})
        CHECK(issue(a, code));
    reg.records[0].pads.back().pad_number = "1";
    CHECK(issue(audit_land_pattern(square(), reg), LandIssue::DuplicatePadNumber));
    for (int i = 0; i < 5; ++i) {
        f = square();
        if (i == 0) f.layer = "";
        if (i == 1) f.pads[0].rotation_deg = 45;
        if (i == 2) f.pads[1].size_um.x = std::numeric_limits<double>::infinity();
        if (i == 3) f.pads[2].drill_um = -1;
        if (i == 4) f.pads[3].drill_size_um = {0, 0};
        CHECK(issue(audit_land_pattern(f, approved()), LandIssue::InvalidGeometry));
    }
    for (auto [from, to] : std::vector<std::pair<std::string, std::string>>{{"5000,", "-1,"},
                                                                            {"Front", "side"},
                                                                            {"nm\"", "mm\""},
                                                                            {"smd", "other"},
                                                                            {"thru_hole", "smd"},
                                                                            {"deg\":0", "deg\":45"},
                                                                            {"\"pads\"", "\"unknown\""}})
        CHECK_THROWS_AS(load_land_patterns(replace_one(registry_json, from, to), {}), std::invalid_argument);
}

TEST_CASE("850 a symmetric body cannot rotate away a pin permutation") {
    auto reg = approved();
    auto f = square();
    for (auto& p : reg.records[0].pads) {
        p.pad_type = "smd";
        p.size_y = p.size_x;
        p.drill = p.slot_length = p.slot_width = 0;
    }
    for (auto& p : f.pads) {
        p.pad_type = "smd";
        p.size_um.y = p.size_um.x;
        p.drill_um = 0;
        p.drill_is_oval = false;
    }
    REQUIRE(audit_land_pattern(f, reg).status == AuditStatus::Ok);
    for (int step = 1; step < 4; ++step) {
        for (int i = 0; i < 4; ++i) f.pads[i].pad_number = std::to_string((i + step) % 4 + 1);
        CHECK(issue(audit_land_pattern(f, reg), LandIssue::Center));
    }
    f = square();
    f.pads.resize(2);
    reg = approved();
    reg.records[0].pads.resize(2);
    std::swap(f.pads[0].pad_number, f.pads[1].pad_number);
    CHECK(audit_land_pattern(f, reg).status == AuditStatus::Mismatch);
    std::swap(f.pads[0].pad_number, f.pads[1].pad_number);
    reg.records[0].center_tol_nm = 2000000;
    CHECK(audit_land_pattern(f, reg).status == AuditStatus::Unknown);
    f.rotation_deg = 45;
    CHECK(issue(audit_land_pattern(f, reg), LandIssue::InvalidGeometry));
    reg.records[0].datum.clear();
    CHECK(audit_land_pattern(f, reg, true).status == AuditStatus::Unknown);
    reg = approved();
    reg.records.front().pads.front().x_nm = std::numeric_limits<std::int64_t>::min();
    CHECK(audit_land_pattern(square(), reg, true).status == AuditStatus::Unknown);
}

TEST_CASE("850 changing the origin leaves placement axes and hole checks intact") {
    auto reg = approved();
    for (auto& p : reg.records.front().pads) {
        p.x_nm += 224500;
        p.y_nm -= 874200;
    }
    for (int turn : {0, 90, 180, 270}) {
        auto f = square(turn, true);
        f.rotation_deg += 360;
        REQUIRE(audit_land_pattern(f, reg).status == AuditStatus::Ok);
        f.pads.front().size_um.x += 150;
        f.pads[1].position_um.x -= 150;
        auto a = audit_land_pattern(f, reg);
        REQUIRE(issue(a, LandIssue::Center));
        REQUIRE(issue(a, LandIssue::Size));
        CHECK(a.findings.front().highlight.pad_number == "1");
        f = square(turn);
        f.pads[2].drill_offset_um.y = 1;
        CHECK(issue(audit_land_pattern(f, reg), LandIssue::InvalidGeometry));
    }
    reg.records[0].side = "Back";
    auto f = square();
    f.layer = "B.Cu";
    CHECK(audit_land_pattern(f, reg).status == AuditStatus::Ok);
}

const std::string native_board = R"((kicad_pcb (version 20260206)
  (layers (0 F.Cu signal) (2 B.Cu signal)) (net 1 SIG)
  (gr_rect (start 0 0) (end 24 16) (layer Edge.Cuts))
  (footprint SQ4 (layer F.Cu) (at 12 8) (property Reference U1) (property MPN ABC-04-R)
    (pad 1 smd rect (at -1 -1) (size 0.6 0.8) (layers F.Cu) (net 1))
    (pad 2 smd rect (at 1 -1) (size 0.6 0.8) (layers F.Cu) (net 1))
    (pad 3 thru_hole oval (at 1 1) (size 0.6 0.8) (drill 0.3) (layers *.Cu))
    (pad 4 np_thru_hole oval (at -1 1) (size 0.6 0.8) (drill oval 0.5 0.2) (layers *.Cu)))
  (segment (start 11 7) (end 11.3 7) (width 0.2) (layer F.Cu) (net 1))))";

namespace fs = std::filesystem;
struct DrawingFiles {
    fs::path root = fs::canonical(fs::temp_directory_path()) / ("land-" + std::to_string(std::random_device{}()));
    fs::path dir = root / "records", brands = root / "brands.json", board = root / "in.kicad_pcb";
    fs::path output = root / "out.kicad_pcb", report = root / "audit.json", html = root / "map.html";
    std::vector<std::string> args{"--pcb-in", board.string(), "--audit-land-patterns", dir.string(),
                                  "--trusted-brands", brands.string()};
    std::ostringstream out, err;
    DrawingFiles() {
        REQUIRE(fs::create_directory(root));
        REQUIRE(fs::create_directory(dir));
        put(dir / "sq.json", registry_json);
        put(brands, R"({"schema_version":1,"trusted_brands":["TestFab"]})");
        put(board, native_board);
    }
    ~DrawingFiles() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    static void put(const fs::path& path, const std::string& data) {
        REQUIRE(std::ofstream(path, std::ios::binary) << data);
    }
    int run(std::vector<std::string> options = {}) {
        auto all = args;
        all.insert(all.end(), options.begin(), options.end());
        out.str("");
        err.str("");
        return run_cli(all, out, err);
    }
};

TEST_CASE("850 strict preflight preserves copper and existing route files") {
    DrawingFiles files;
    auto board = native_board;
    std::string reason;
    SECTION("unlisted") {
        files.put(files.brands, R"({"schema_version":1,"trusted_brands":["Other"]})");
        reason = "untrusted_brand";
    }
    SECTION("unreviewed") {
        files.put(files.dir / "sq.json", replace_one(registry_json, "true", "false"));
        reason = "unreviewed";
    }
    SECTION("ambiguous") {
        files.put(files.dir / "second.json", replace_one(registry_json, R"("A")", R"("B")"));
        reason = "ambiguous_reference";
    }
    SECTION("contradictory order codes") {
        board = replace_one(board, "(property Reference U1)", "(property Reference U1) (property mpn OTHER)");
        reason = "ambiguous_reference";
    }
    SECTION("contradictory packages") {
        board = replace_one(board, "(property Reference U1)",
                            "(property Reference U1) (property Package A) (property Package B)");
        reason = "ambiguous_reference";
    }
    SECTION("unlisted suffix") {
        board = replace_one(board, "ABC-04-R", "ABC-04");
        reason = "missing_reference";
    }
    SECTION("no MPN") {
        board = replace_one(board, "(property MPN ABC-04-R)", "(property Value ABC-04-R)");
        reason = "missing_reference";
    }
    SECTION("different face") {
        board = replace_one(board, "(layers F.Cu)", "(layers B.Cu)");
        reason = "invalid_geometry";
    }
    SECTION("surface pad on both sides") {
        board = replace_one(board, "(layers F.Cu)", "(layers *.Cu)");
        reason = "invalid_geometry";
    }
    SECTION("moved pin") {
        board = replace_one(board, "(at -1 -1)", "(at -0.85 -1)");
        reason = "center";
    }
    files.put(files.board, board);
    files.put(files.output, "previous route");
    const auto rc = files.run({"--strict-land-patterns", "--pcb-out", files.output.string(),
                               "--report", files.report.string(), "--report-html", files.html.string()});
    INFO(files.err.str());
    REQUIRE(rc == kExitDrcFailed);
    CHECK(read_file(files.output.string()) == "previous route");
    CHECK(read_file(files.board.string()) == board);
    const auto report = read_file(files.report.string());
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(report).parse(json, error));
    const auto& rows = json.obj_val.at("land_pattern_audit").obj_val.at("footprints").arr_val;
    REQUIRE(rows.size() == 1);
    const auto& row = rows.front().obj_val;
    CHECK(row.at("blocking").bool_val);
    CHECK(row.at("status").str_val != "ok");
    const auto& finding = row.at("findings").arr_val.at(0).obj_val;
    CHECK(finding.at("issue").str_val == reason);
    const auto html = read_file(files.html.string());
    CHECK(html.find(reason) != std::string::npos);
    if (reason == "center") {
        const auto& h = finding.at("highlight").obj_val;
        CHECK(h.at("x_nm").int_val == 11150000);
        CHECK(h.at("y_nm").int_val == 7000000);
        CHECK(h.at("pad_number").str_val == "1");
        CHECK(html.find("11150000") != std::string::npos);
    }
}

TEST_CASE("850 native drawing properties narrow the exact order code") {
    const auto properties = R"((property Reference U1) (property Manufacturer TestFab)
      (property Package SQ4) (property "Drawing Revision" A) (property "Land Pattern Datum" center)
      (property "Land Pattern Side" Front) (property "Land Pattern Units" nm)
      (property "Land Pattern SHA256" 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef))";
    auto board = replace_one(native_board, "(property Reference U1)", properties);
    auto reg = approved();
    reg.records.push_back(reg.records.front());
    reg.records.back().drawing_revision = "B";
    CHECK(audit_land_patterns(read_kicad_pcb(board), reg).at(0).status == AuditStatus::Ok);
    board = replace_one(board, "01234567", "11234567");
    CHECK(audit_land_patterns(read_kicad_pcb(board), reg).at(0).status == AuditStatus::Unknown);
}

TEST_CASE("850 CLI map and JSON are read only and reject unsafe inputs") {
    DrawingFiles files;
    REQUIRE(files.run() == kExitOk);
    CHECK(files.out.str().find(R"("status":"ok")") != std::string::npos);
    CHECK_FALSE(fs::exists(files.output));
    files.put(files.board, replace_one(native_board, "Reference U1", R"(Reference "</script>")"));
    REQUIRE(files.run({"--report-html", files.html.string()}) == kExitOk);
    CHECK(read_file(files.html.string()).find(R"(\u003c/script\u003e)") != std::string::npos);
    CHECK(files.run({"--report", files.board.string()}) == kExitUsage);
    CHECK(files.run({"--report-html", files.brands.string()}) == kExitUsage);
    CHECK(files.run({"--report", (files.dir / "sq.json").string()}) == kExitUsage);
    CHECK(files.run({"--trusted-brands", "second"}) == kExitUsage);
    CHECK(files.run({"--audit-board"}) == kExitUsage);
    CHECK(files.run({"--output", "a.ses"}) == kExitUsage);
    CHECK(run_cli({"--strict-land-patterns"}, files.out, files.err) == kExitUsage);
    CHECK(run_cli({"--audit-land-patterns"}, files.out, files.err) == kExitUsage);
    CHECK(files.run({"--report-html", (files.root / "missing" / "view.html").string()}) == kExitError);
    files.put(files.dir / "bad.json", "{}");
    CHECK(files.run() == kExitError);
    std::vector<fs::path> inputs;
    CHECK_THROWS(read_land_pattern_directory(files.board, files.brands, inputs));
    CHECK_THROWS(read_land_pattern_directory(files.dir, files.dir, inputs));
}

TEST_CASE("850 native route cannot use a board replaced after approval") {
    DrawingFiles files;
    // The stdout write occurs after the read-only check and before the native
    // route loader. Replace the fixture here without relying on a timed race.
    struct ReplaceBoard : std::stringbuf {
        fs::path board;
        std::streamsize xsputn(const char* bytes, std::streamsize count) override {
            if (std::string_view(bytes, static_cast<std::size_t>(count)).find("land_pattern_audit") !=
                std::string_view::npos) {
                DrawingFiles::put(board, replace_one(native_board, "ABC-04-R", "OTHER"));
            }
            return std::stringbuf::xsputn(bytes, count);
        }
    } buffer;
    buffer.board = files.board;
    std::ostream stream(&buffer);
    auto args = files.args;
    args.insert(args.end(), {"--strict-land-patterns", "--pcb-out", files.output.string()});
    CHECK(run_cli(args, stream, files.err) == kExitError);
    CHECK(files.err.str().find("board changed after the land pattern audit") != std::string::npos);
    CHECK_FALSE(fs::exists(files.output));
}

TEST_CASE("850 identical native sessions and reports across three runs at one and four threads") {
    DrawingFiles files;
    const auto ses = (files.root / "board.ses").string();
    std::string first, audit;
    for (int threads : {1, 4}) {
        for (int repeat = 0; repeat < 3; ++repeat) {
            const auto rc = files.run({"--strict-land-patterns", "--pcb-out", files.output.string(), "--output", ses,
                                       "--report", files.report.string(), "--threads", std::to_string(threads)});
            INFO(files.err.str());
            REQUIRE(rc == kExitOk);
            const auto data = read_file(ses);
            REQUIRE_FALSE(data.empty());
            const auto json = read_file(files.report.string());
            const auto pos = json.find(R"("land_pattern_audit":)");
            REQUIRE(pos != std::string::npos);
            if (first.empty()) {
                first = data;
                audit = json.substr(pos);
            }
            CHECK(first == data);
            CHECK(audit == json.substr(pos));
            CHECK(read_file(files.board.string()) == native_board);
        }
    }
}

TEST_CASE("850 GUI builds the same native audit and rejects incomplete selections") {
    GuiOptionState state;
    state.set_bool("strict_land_patterns", true);
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    state.set_string("pcb_in", "test.kicad_pcb");
    state.set_string("audit_land_patterns", "records");
    state.set_string("trusted_brands", "brands.json");
    CHECK(gui_validate_state(state).empty());
    const auto args = gui_build_cli_args(state);
    for (const auto& flag : {"--audit-land-patterns", "--trusted-brands", "--strict-land-patterns"})
        CHECK(std::count(args.begin(), args.end(), flag) == 1);
    state.set_string("pcb_out", "route.kicad_pcb");
    CHECK(gui_validate_state(state).empty());
    state.set_string("input", "other.dsn");
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
}

const std::string external = R"({"schema_version":1,"rules":[{
 "rule_id":"sensor.guard","version":3,"category":"analog","role":"sensor","citation":"IEC 60664-1",
 "metric":"guard_clearance","predicates":{"refdes":"U","net":"SENSE","topology":"Direct"},
 "action":"KeepoutZone","limit_nm":500000,"minimum":true,"advisory_only":false,
 "requires_stackup":false,"precedence":100,"confidence_threshold_suggest":60,"confidence_threshold_apply":95
}]})";

const ComponentLedgerRow& row_for(const ComponentLedger& rows, std::string id, std::string ref = "") {
    auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& r) {
        return r.rule_id == id && (ref.empty() || r.refdes == ref);
    });
    if (it == rows.end()) throw std::logic_error("missing row " + id);
    return *it;
}
struct Engine final : ComponentEnforcer {
    std::map<std::string, ComponentConstraint> installed;
    bool reuse = false, reject = false, corrupt = false;
    std::string install(const ComponentConstraint& c) override {
        if (reject) return {};
        std::string id = reuse ? "single" : c.rule_id + "/" + c.refdes;
        installed[id] = c;
        if (corrupt) installed[id].limit_nm++;
        return id;
    }
    std::optional<ComponentConstraint> lookup(std::string_view id) const override {
        return installed.at(std::string(id));
    }
};
KiCadFootprint cap(std::string ref, std::string net, double x) {
    return part(ref, "100n", {pin("1", "", net, x), pin("2", "", "GND", x + 500)});
}
KiCadPcb supply() {
    KiCadPcb pcb;
    pcb.raw_text = "(kicad_pcb (segment (start 0 0) (end 1 1)))\n";
    pcb.footprints = {part("U2", "BUCK", {pin("1", "VIN", "IN", 0), pin("2", "VOUT", "OUT", 2000)}),
                      cap("C1", "IN", 2500), cap("C2", "OUT", 2100)};
    return pcb;
}
void segment(KiCadPcb& pcb, std::string net, double x, double end, double y = 0) {
    auto& s = pcb.segments.emplace_back();
    s.start_um = {x, y};
    s.end_um = {end, y};
    s.net_name = net;
    s.layer = "F.Cu";
}
TEST_CASE("857 USB protection is first on each routed leg, skew needs stackup") {
    auto pack = builtin_component_rules();
    KiCadPcb pcb;
    pcb.footprints = {part("J1", "USB-C", {pin("A", "D+", "DP", 0), pin("B", "D-", "DM", 0, 1000)}),
                      part("D1", "ESD", {pin("1", "", "DP", 2000), pin("2", "", "DM", 2500, 1000)}),
                      part("U1", "PHY", {pin("4", "", "DP", 5000), pin("5", "", "DM", 5500, 1000)})};
    segment(pcb, "DP", 0, 2000);
    segment(pcb, "DP", 2000, 5000);
    segment(pcb, "DM", 0, 2500, 1000);
    segment(pcb, "DM", 2500, 5500, 1000);
    auto rows = evaluate_component_rules(pcb, pack);
    REQUIRE(rows.size() == 2);
    const auto esd = row_for(rows, "usb.esd");
    CHECK(esd.enforcement_status == S::SatisfiedByBoard);
    CHECK(esd.independent_measurement.measured_nm == 2500000);
    REQUIRE(esd.bound_objects.size() == 4);
    CHECK(esd.bound_objects[1].refdes == "D1");
    CHECK(esd.bound_objects[3].net == "DM");
    CHECK(row_for(rows, "usb.pair").enforcement_status == S::AbstainedMissingStackup);
    pcb.stackup.has_stackup = true;
    rows = evaluate_component_rules(pcb, pack);
    CHECK(row_for(rows, "usb.pair").independent_measurement.measured_nm == 500000);
    CHECK(row_for(rows, "usb.pair").independent_measurement.verdict == V::Pass);
    std::swap(pcb.footprints[1].pads[0].position_um, pcb.footprints[2].pads[0].position_um);
    rows = evaluate_component_rules(pcb, pack);
    CHECK(row_for(rows, "usb.esd").independent_measurement.verdict == V::Fail);
    segment(pcb, "DM", 0, 1200, 1000);
    CHECK(row_for(evaluate_component_rules(pcb, pack), "usb.pair").independent_measurement.verdict ==
          V::Unknown);
    pcb.vias.emplace_back().net_name = "DP";
    CHECK(row_for(evaluate_component_rules(pcb, pack), "usb.esd").independent_measurement.verdict ==
          V::Unknown);
    pcb.vias.clear();
    pcb.arcs.emplace_back().net_name = "DP";
    CHECK(row_for(evaluate_component_rules(pcb, pack), "usb.esd").independent_measurement.verdict ==
          V::Unknown);
}

TEST_CASE("857 crystal binds both ground-return loads and records ambiguous peers") {
    KiCadPcb pcb;
    pcb.footprints = {part("Y1", "CRYSTAL", {pin("1", "", "XI", 0), pin("2", "", "XO", 2000)}),
                      cap("C1", "XI", 100), cap("C2", "XO", 4500)};
    auto pack = builtin_component_rules();
    auto rows = evaluate_component_rules(pcb, pack);
    auto loads = row_for(rows, "xtal.loads");
    CHECK(loads.confidence == 100);
    CHECK(loads.bound_objects.size() == 4);
    CHECK(loads.independent_measurement.verdict == V::Fail);
    CHECK(row_for(rows, "xtal.guard").requested_action == ComponentAction::KeepoutZone);
    pcb.footprints.push_back(cap("C3", "XO", 4100));
    rows = evaluate_component_rules(pcb, pack);
    CHECK(row_for(rows, "xtal.loads").enforcement_status == S::AbstainedLowConfidence);
    pcb.footprints.back().pads.back().net_name = "OTHER";
    CHECK(row_for(evaluate_component_rules(pcb, pack), "xtal.loads").confidence == 100);
    pcb.footprints[0].value = "OSC CRYSTAL";
    pcb.footprints[0].pads.push_back(pin("3", "OUT", "OUT", 0));
    rows = evaluate_component_rules(pcb, pack);
    for (auto& r : rows)
        CHECK(r.enforcement_status == S::AbstainedLowConfidence);
}

TEST_CASE(
    "857 registry and overrides reject invalid types, conflicts, and weakening either limit direction") {
    auto pack = load_component_rules(external);
    REQUIRE(pack.size() == 1);
    CHECK(pack[0].version == 3);
    for (auto [from, to] :
         std::vector<std::pair<std::string, std::string>>{{"Direct", "Guess"},
                                                          {"95", "59"},
                                                          {"3,", "3.0,"},
                                                          {"\"net\":\"SENSE\",", ""},
                                                          {"\"minimum\":true", "\"minimum\":1"},
                                                          {"\"role\"", "\"rol\""}})
        CHECK_THROWS_AS(load_component_rules(replace_one(external, from, to)), std::invalid_argument);
    CHECK_THROWS_AS(load_component_rules("{"), std::invalid_argument);
    auto builtin = builtin_component_rules();
    auto parse = [&](std::string fields) {
        return load_component_overrides("{\"schema_version\":1," + fields + "}", builtin,
                                        {{"mains.creepage", 8000000}, {"buck.input", 1000000}});
    };
    for (const auto& fields :
         {R"("assert":[{"refdes":"U1","role":"buck"}],"deny":[{"refdes":"U1","role":"buck"}])",
          R"("assert":[{"refdes":"U1","role":"buck"},{"refdes":"U1","role":"ldo"}])",
          R"("deny":[{"refdes":"U1","role":"buc"}])", R"("deny":[1])", R"("disable":false)",
          R"("disable":[],"disable":[])", R"("set":[{"rule_id":"mains.creepage","limit_nm":7999999}])",
          R"("set":[{"rule_id":"buck.input","limit_nm":1000001}])",
          R"("set":[{"rule_id":"buck.input","limit_nm":123}],"disable":["buck.input"])",
          R"("cap_pin_bind":[{"cap":"C1","ic":"U1","pin":"1"},{"cap":"C2","ic":"U1","pin":"1"}])"})
        CHECK_THROWS_AS(parse(fields), std::invalid_argument);
    CHECK_THROWS_WITH(parse(R"("disble":[])"), "unknown 'disble', did you mean 'disable'?");
    CHECK_THROWS_WITH(parse(R"("disable":["usb.par"])"), "unknown 'usb.par', did you mean 'usb.pair'?");
    CHECK_THROWS_WITH(parse(R"("set":[{"rule_id":"buck.input","limt_nm":1}])"),
                      "unknown 'limt_nm', did you mean 'limit_nm'?");
}

TEST_CASE("857 assertions, denials, binding, disable, set and project policy affect only the intended row") {
    auto pack = builtin_component_rules();
    auto pcb = supply();
    pcb.footprints.push_back(cap("C3", "IN", 999));
    pcb.footprints[0].value = "unknown";
    ComponentRuleOptions opts;
    opts.overrides = load_component_overrides(R"({"schema_version":1,"assert":[{"refdes":"U2","role":"buck"}],
 "disable":["buck.loop"],"set":[{"rule_id":"buck.input","limit_nm":999000}],
 "cap_pin_bind":[{"cap":"C3","ic":"U2","pin":"1"}]})",
                                              pack);
    auto rows = evaluate_component_rules(pcb, pack, opts);
    REQUIRE(rows.size() == 3);
    const auto input = row_for(rows, "buck.input");
    CHECK(input.enforcement_status == S::SatisfiedByBoard);
    CHECK(input.override_applied);
    CHECK(input.limit_nm == 999000);
    CHECK(input.bound_objects.back().refdes == "C3");
    CHECK(row_for(rows, "buck.loop").enforcement_status == S::AbstainedDisabled);
    opts.project_limits["buck.input"] = 998999;
    rows = evaluate_component_rules(pcb, pack, opts);
    CHECK(row_for(rows, "buck.input").enforcement_status == S::AbstainedProjectFloorStricter);
    CHECK(row_for(rows, "buck.input").independent_measurement.verdict == V::Fail);
    pcb.footprints.back().pads[0].net_name = "OTHER";
    CHECK_THROWS_AS(evaluate_component_rules(pcb, pack, opts), std::invalid_argument);
    pcb = supply();
    CHECK_THROWS_AS(evaluate_component_rules(pcb, pack, opts), std::invalid_argument);
    opts.overrides =
        load_component_overrides(R"({"schema_version":1,"deny":[{"refdes":"U2","role":"buck"}]})", pack);
    for (const auto& r : evaluate_component_rules(pcb, pack, opts))
        CHECK(r.enforcement_status == S::AbstainedDisabled);
}

TEST_CASE("857 per-instance ledger checks installed constraint contents and independent measurements") {
    auto pcb = supply();
    auto pack = builtin_component_rules();
    ComponentRuleOptions opts;
    opts.report_only = false;
    opts.measure = [](const KiCadPcb&, const ComponentConstraint& c) -> std::optional<std::int64_t> {
        if (c.metric == "hot_loop_perimeter") return 9'000'000;
        return {};
    };
    CHECK(row_for(evaluate_component_rules(pcb, pack, opts), "buck.input").enforcement_status ==
          S::AbstainedUnsupportedEnforcer);
    Engine engine;
    opts.engine = &engine;
    auto rows = evaluate_component_rules(pcb, pack, opts);
    CHECK(row_for(rows, "buck.output").enforcement_status == S::SatisfiedByBoard);
    REQUIRE(engine.installed.size() == 2);
    for (const auto& r : rows) {
        if (r.enforcement_status == S::Applied) {
            REQUIRE_FALSE(r.installed_constraint_id.empty());
            CHECK(engine.lookup(r.installed_constraint_id) == static_cast<const ComponentConstraint&>(r));
            CHECK(r.independent_measurement.verdict == V::Fail);
            CHECK(r.independent_measurement.measured_nm.value() > r.limit_nm);
        } else
            CHECK(r.installed_constraint_id.empty());
    }
    engine.corrupt = true;
    CHECK(row_for(evaluate_component_rules(pcb, pack, opts), "buck.input").enforcement_status ==
          S::AbstainedUnsupportedEnforcer);
    engine.corrupt = false;
    engine.reject = true;
    CHECK(row_for(evaluate_component_rules(pcb, pack, opts), "buck.input").installed_constraint_id.empty());
    engine.reject = false;
    engine.reuse = true;
    rows = evaluate_component_rules(pcb, pack, opts);
    CHECK(row_for(rows, "buck.input").enforcement_status == S::AbstainedUnsupportedEnforcer);
    CHECK(row_for(rows, "buck.loop").enforcement_status == S::Applied);
}

TEST_CASE("857 report only is byte preserving and canonical across input permutations") {
    auto pcb = supply();
    pcb.footprints[0].value = "BUCK \"test\"\n\\";
    pcb.footprints.push_back(part("U1", "LDO", {pin("1", "VIN", "IN", 100), pin("2", "VOUT", "OUT", 2200)}));
    segment(pcb, "IN", 0, 2500);
    auto original = pcb.raw_text;
    auto pack = builtin_component_rules();
    Engine engine;
    ComponentRuleOptions opts;
    opts.engine = &engine;
    auto ledger = evaluate_component_rules(pcb, pack, opts);
    REQUIRE(ledger.size() == 5);
    CHECK(row_for(ledger, "ldo.input").enforcement_status == S::AdvisoryOnly);
    CHECK(row_for(ledger, "buck.input").independent_measurement.measured_nm == 2500000);
    CHECK(engine.installed.empty());
    CHECK(pcb.raw_text == original);
    CHECK(pcb.segments[0].end_um.x == 2500);
    auto json = component_intent_json(ledger);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("component_rules").arr_val.size() == 5);
    std::reverse(pcb.footprints.begin(), pcb.footprints.end());
    for (auto& f : pcb.footprints)
        std::reverse(f.pads.begin(), f.pads.end());
    std::reverse(pack.begin(), pack.end());
    CHECK(component_intent_json(evaluate_component_rules(pcb, pack, opts)) == json);
}

TEST_CASE("857 advisory safety and controller rules, series order and external floor") {
    KiCadPcb pcb;
    pcb.footprints = {
        part("J1", "MAINS", {pin("1", "L", "LINE", 0), pin("2", "N", "NEUTRAL", 5000)}),
        part("F1", "fuse", {pin("1", "", "LINE", 1000), pin("2", "", "FUSED", 2000)}),
        part("U1", "chip",
             {pin("1", "VREF", "SENSE", 0), pin("2", "RESET", "RST", 0), pin("3", "CLKOUT", "CLK", 0)}),
        cap("C1", "SENSE", 2000),
        cap("C2", "RST", 2200),
        part("R1", "33", {pin("1", "", "CLK", 100), pin("2", "", "CLOCK", 1200)})};
    segment(pcb, "LINE", 0, 1000);
    Engine engine;
    ComponentRuleOptions opts;
    opts.engine = &engine;
    opts.report_only = false;
    auto rows = evaluate_component_rules(pcb, builtin_component_rules(), opts);
    CHECK(row_for(rows, "mains.creepage").enforcement_status == S::AdvisoryOnly);
    CHECK(row_for(rows, "input.fuse").enforcement_status == S::SatisfiedByBoard);
    CHECK(row_for(rows, "clock.source").enforcement_status == S::SatisfiedByBoard);
    CHECK(row_for(rows, "reset.filter").enforcement_status == S::AdvisoryOnly);
    CHECK(row_for(rows, "adc.reference").enforcement_status == S::Applied);
    CHECK(engine.installed.size() == 1);
    opts.project_limits["sensor.guard"] = 600000;
    opts.measure = [](const auto&, const auto&) { return 550000; };
    rows = evaluate_component_rules(pcb, load_component_rules(external), opts);
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().enforcement_status == S::AbstainedProjectFloorStricter);
    CHECK(rows.front().independent_measurement.verdict == V::Fail);
    opts.measure = [](const auto&, const auto&) { return -1; };
    CHECK_THROWS_AS(evaluate_component_rules(pcb, load_component_rules(external), opts),
                    std::invalid_argument);
    pcb.footprints.push_back(pcb.footprints.front());
    CHECK_THROWS_AS(evaluate_component_rules(pcb, builtin_component_rules()), std::invalid_argument);
}
} // namespace

namespace {
TEST_CASE("857 routed bypass perimeter includes both power and return legs") {
    auto pcb = supply();
    pcb.footprints[0].pads.push_back(pin("3", "GND", "GND", 500));
    pcb.footprints[2].pads.back().net_name = "AGND";
    segment(pcb, "IN", 0, 2500);
    segment(pcb, "GND", 500, 3000);
    auto pack = builtin_component_rules();
    auto rows = evaluate_component_rules(pcb, pack);
    const auto loop = row_for(rows, "buck.loop");
    CHECK(loop.independent_measurement.measured_nm == 6000000);
    CHECK(loop.bound_objects.size() == 4);
    CHECK(loop.enforcement_status == S::SatisfiedByBoard);
    pcb.footprints[0].pads.push_back(pin("4", "GND", "GND", 1000));
    CHECK(row_for(evaluate_component_rules(pcb, pack), "buck.loop").independent_measurement.verdict ==
          V::Unknown);
    pcb.footprints[0].pads[0].position_um.x = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(evaluate_component_rules(pcb, pack), std::invalid_argument);
}

TEST_CASE("857 thresholds distinguish suggestions from enforcement and ambiguous pins abstain") {
    auto pack = builtin_component_rules();
    for (auto& rule : pack) {
        rule.confidence_threshold_apply = 95;
        rule.confidence_threshold_suggest = 80;
    }
    auto pcb = supply();
    pcb.footprints[0].value = "buck converter";
    auto rows = evaluate_component_rules(pcb, pack);
    for (const auto& row : rows) {
        CHECK(row.suggested);
        CHECK(row.confidence == 90);
        CHECK(row.enforcement_status == S::AbstainedLowConfidence);
    }
    pcb.footprints[0].pads.push_back(pin("3", "VIN", "IN", 100));
    rows = evaluate_component_rules(pcb, pack);
    CHECK_FALSE(row_for(rows, "buck.input").suggested);
    CHECK(row_for(rows, "buck.input").independent_measurement.verdict == V::Unknown);
}

TEST_CASE("857 independent instances retain distinct measures and explicit safety floors") {
    KiCadPcb pcb;
    pcb.footprints = {
        part("J1", "POWER", {pin("1", "", "A", 0)}), part("D1", "TVS", {pin("1", "", "A", 3000)}),
        part("J2", "POWER", {pin("1", "", "B", 0)}), part("D2", "TVS", {pin("1", "", "B", 4100)})};
    segment(pcb, "A", 0, 3000);
    segment(pcb, "B", 0, 4100);
    auto pack = builtin_component_rules();
    auto rows = evaluate_component_rules(pcb, pack);
    REQUIRE(rows.size() == 2);
    CHECK(row_for(rows, "input.tvs", "J1").independent_measurement.verdict == V::Pass);
    CHECK(row_for(rows, "input.tvs", "J2").independent_measurement.verdict == V::Fail);
    pcb.segments[0].layer = "B.Cu";
    CHECK(row_for(evaluate_component_rules(pcb, pack), "input.tvs", "J1").independent_measurement.verdict ==
          V::Unknown);
}
} // namespace
