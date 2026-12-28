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

namespace {

const std::string project = R"({"schematic":{"variants":["loaded","alternate","omit","value"]}})";
const std::string unit = R"((kicad_pcb (version 20260101) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 1 "+3V3") (net 2 "FB") (net 3 "0V") (net 4 "other")
  (variants (variant (name "loaded")) (variant (name "alternate")) (variant (name "omit")) (variant (name "value")))
  (footprint "Lib:IC" (layer "F.Cu") (at 10 5) (uuid "u")
    (property "Reference" "U1") (property "Value" "REG") (property "MPN" "REG-ADJ")
    (variant (name "alternate") (field (name "MPN") (value "REG-33")))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+3V3"))
    (pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 2 "FB"))
    (pad "3" smd rect (at 4 0) (size 1 1) (layers "F.Cu") (net 3 "0V")))
  (footprint "Lib:C" (layer "F.Cu") (at 8 5) (uuid "c")
    (property "Reference" "C1") (property "Value" "10u") (property "MPN" "C")
    (pad "A" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+3V3")))
)";

const std::string upper = R"(
  (footprint "Lib:R" (layer "F.Cu") (at 20 5) (uuid "a")
    (property "Reference" "R1") (property "Value" "20k") (property "MPN" "R20")
    (variant (name "omit") (dnp yes))
    (variant (name "value") (field (name "Value") (value "100k")))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+3V3"))
    (pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 2 "FB")))
)";
const std::string lower = R"(
  (footprint "Lib:R" (layer "F.Cu") (at 30 5) (uuid "b")
    (property "Reference" "R2") (property "Value" "10k") (property "MPN" "R10")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 2 "FB"))
    (pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 3 "0V")))
)";
const std::string load = R"(
  (footprint "Lib:R" (layer "F.Cu") (at 40 5) (uuid "d")
    (property "Reference" "R3") (property "Value" "10k") (property "MPN" "R10")
    (attr smd dnp) (variant (name "loaded") (dnp no))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 2 "FB"))
    (pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 3 "0V")))
)";
const std::string board = unit + upper + lower + load + ")";
const std::string fixed = R"({"U1":{
    "device":{"mpn":"REG-33","out":"1","fb":"2","gnd":"3","equation":"fixed","source":"DS 1"},
    "point":{"ref":"C1","pin":"A","source":"Plan A"},
    "required_uv":{"min":3200000,"max":3400000,"source":"Rail A"},
    "fixed_uv":{"min":3200000,"max":3400000,"source":"DS 2"}}})";
const std::string divider = R"({"U1":{
    "device":{"mpn":"REG-ADJ","out":"1","fb":"2","gnd":"3","equation":"divider","source":"DS 3"},
    "point":{"ref":"C1","pin":"A","source":"Plan A"},
    "required_uv":{"min":2928812,"max":3074849,"source":"Rail A"},
    "reference_uv":{"min":990000,"max":1010000,"source":"DS 4"},
    "bias_na":{"min":-100,"max":200,"source":"DS 5"},
    "upper":{"ref":"R1","mpn":"R20","source":"Plan B","ohm":{"min":19800,"max":20200,"source":"R20 1%"}},
    "lower":{"ref":"R2","mpn":"R10","source":"Plan C","ohm":{"min":9900,"max":10100,"source":"R10 1%"}}
}})";

std::string change(std::string s, const std::string& from, const std::string& to) {
    return s.replace(s.find(from), from.size(), to);
}

kr::RegulatorFeedback check(const std::string& data, const std::string& spec, std::string variant = {}) {
    const auto pcb = kr::read_kicad_pcb(data);
    kr::AssemblyVariantOptions opt;
    opt.project_json = project;
    opt.variant = variant;
    auto results = kr::audit_regulator_feedback(pcb, kr::audit_assembly_variant(pcb, opt), spec);
    REQUIRE(results.size() == 1);
    return results.front();
}

bool has(const kr::RegulatorFeedback& r, std::string a, std::string b) {
    return std::any_of(r.findings.begin(), r.findings.end(), [&](const auto& f) {
        return f.find(a) != std::string::npos && f.find(b) != std::string::npos;
    });
}

}  // namespace

TEST_CASE("Fixed feedback requires the selected part and the actual sense point", "[regulator-feedback]") {
    const auto closed = change(unit, R"((layers "F.Cu") (net 2 "FB"))", R"((layers "F.Cu") (net 1 "+3V3"))") + ")";
    const auto ok = check(closed, fixed, "alternate");
    REQUIRE(ok.status == "pass");
    REQUIRE(ok.output_uv);
    CHECK(ok.output_uv->min == 3200000);
    CHECK(ok.output_uv->max == 3400000);
    CHECK(check(closed, fixed).status == "unknown");
    const auto open = check(change(unit, R"((layers "F.Cu") (net 2 "FB"))", R"((layers "F.Cu"))") + ")", fixed, "alternate");
    CHECK(open.status == "fail");
    CHECK_FALSE(open.output_uv);
    CHECK(has(open, "U1.2", "C1.A"));
    const auto shorted = change(closed, R"((layers "F.Cu") (net 3 "0V"))", R"((layers "F.Cu") (net 1 "+3V3"))");
    CHECK(has(check(shorted, fixed, "alternate"), "U1.1", "U1.3"));
    const auto wrong = check(closed, change(fixed, R"("pin":"A")", R"("pin":"B")"), "alternate");
    CHECK(has(wrong, "U1.1", "C1.B"));
    CHECK(has(wrong, "U1.2", "C1.B"));
    const auto link = change(fixed, R"("fixed_uv")", R"("link":{"ref":"R1","mpn":"J0","source":"Plan D"},"fixed_uv")");
    const auto linked = unit + change(change(upper, "20k", "0R"), "R20", "J0") + ")";
    CHECK(check(linked, link, "alternate").status == "pass");
    CHECK(check(change(linked, "0R", "1R"), link, "alternate").status == "unknown");
    CHECK(has(check(unit + ")", fixed, "alternate"), "U1.2", "C1.A"));
}

TEST_CASE("Feedback uses electrical pins even when other pads retain net text", "[regulator-feedback]") {
    const std::string sense = R"((pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu"))";
    const std::string point = R"((pad "A" smd rect (at 0 0) (size 1 1) (layers "F.Cu"))";
    const auto direct = change(unit, sense + R"( (net 2 "FB"))", sense + R"( (net 1 "+3V3"))") + ")";
    const auto link = change(fixed, R"("fixed_uv")", R"("link":{"ref":"R1","mpn":"J0","source":"Plan D"},"fixed_uv")");
    const auto with_link = [&](const std::string& part) {
        return check(unit + change(change(part, "20k", "0R"), "R20", "J0") + ")", link, "alternate");
    };
    const std::string marker = R"((property "MPN" "R20"))";
    const auto window = change(upper, marker, marker + R"( (pad "" smd rect (at 0 0) (size 1 1) (layers "F.Paste")))");
    CHECK(check(unit + window + lower + ")", divider).status == "pass");
    CHECK(with_link(window).status == "pass");
    for (const std::string kind : {"F.Paste", "B.Mask", "np_thru_hole"}) {
        CAPTURE(kind);
        const auto non_electrical = [&](const std::string& pad) {
            if (kind == "np_thru_hole")
                return change(change(pad, "smd rect", "np_thru_hole circle"), "(layers", "(drill 0.6) (layers");
            return change(pad, "F.Cu", kind);
        };
        const auto fb = check(change(board, sense, non_electrical(sense)), divider);
        CHECK(fb.status == "fail");
        CHECK(has(fb, "U1.2", "R1.2"));
        CHECK_FALSE(fb.output_uv);
        const auto fixed_fb = check(change(direct, sense, non_electrical(sense)), fixed, "alternate");
        CHECK(fixed_fb.status == "fail");
        CHECK(has(fixed_fb, "U1.2", "C1.A"));
        const auto tap = check(change(board, point, non_electrical(point)), divider);
        CHECK(tap.status == "fail");
        CHECK(has(tap, "U1.1", "C1.A"));
        const auto one_pin = change(upper, sense, non_electrical(sense));
        CHECK(check(unit + one_pin + lower + ")", divider).status == "unknown");
        CHECK(with_link(one_pin).status == "unknown");
        const auto extra = non_electrical(change(sense, R"("2")", R"("3")")) + R"( (net 2 "FB")))";
        CHECK(check(change(board, marker, marker + extra), divider).status == "pass");
        const auto branch = change(point, R"("A")", R"("1")");
        const auto other = change(load, branch, non_electrical(branch));
        CHECK(check(unit + upper + lower + other + ")", divider, "loaded").status == "pass");
    }
}

TEST_CASE("Feedback groups matching copper pads but rejects conflicting nets and extra pins", "[regulator-feedback]") {
    const std::string marker = R"((property "MPN" "R20"))";
    const std::string pad = R"( (pad "2" smd rect (at 3 0) (size 1 1) (layers "B.Cu") (net 2 "FB")))";
    const auto duplicate = check(change(board, marker, marker + pad), divider);
    REQUIRE(duplicate.output_uv);
    CHECK(duplicate.output_uv->min == 2928812);
    CHECK(duplicate.output_uv->max == 3074849);
    const auto conflict = check(change(board, marker, marker + change(pad, R"(2 "FB")", R"(4 "other")")), divider);
    CHECK(conflict.status == "unknown");
    CHECK(has(conflict, "Conflicting nets", "R1.2"));
    CHECK(check(change(board, marker, marker + change(pad, R"("2")", R"("3")")), divider).status == "unknown");
}

TEST_CASE("Divider checks both endpoints including signed bias and outward rounding", "[regulator-feedback]") {
    const auto r = check(board, divider);
    REQUIRE(r.status == "pass");
    REQUIRE(r.output_uv);
    // 990000 + 990000*19800/10100 - 1980 = 2928812.079...
    // 1010000 + 1010000*20200/9900 + 4040 = 3074848.080...
    CHECK(r.output_uv->min == 2928812);
    CHECK(r.output_uv->max == 3074849);
    const auto json = kr::format_regulator_feedback_json({r});
    for (auto s : {"DS 3", "DS 4", "DS 5", "R20 1%", "R10 1%", "Plan A", "Plan B", "Plan C", "Rail A",
                   "19800", "10100", "-100", "U1.2", "R2.1", "C1.A"})
        CHECK(json.find(s) != std::string::npos);
    for (const auto& spec : {change(divider, "3074849", "3074848"), change(divider, "2928812", "2928813")}) {
        const auto bad = check(board, spec);
        CHECK(bad.status == "fail");
        CHECK(bad.output_uv);
    }
    const auto negative = check(board, change(change(divider, "-100,", "-200000,"), "200,", "-150000,"));
    REQUIRE(negative.output_uv);
    CHECK(negative.output_uv->min < 0);
    CHECK(negative.status == "fail");
}

TEST_CASE("Only the fitted divider may connect to FB", "[regulator-feedback]") {
    const auto reversed = unit + change(upper, R"((net 1 "+3V3"))", R"((net 3 "0V"))") +
                          change(lower, R"((net 3 "0V"))", R"((net 1 "+3V3"))") + ")";
    const auto bad = check(reversed, divider);
    CHECK(bad.status == "fail");
    CHECK_FALSE(bad.output_uv);
    CHECK(has(bad, "R1.1", "C1.A"));
    CHECK(has(bad, "R2.2", "U1.3"));
    const auto loaded = check(board, divider, "loaded");
    CHECK(loaded.status == "fail");
    CHECK(has(loaded, "R3.1", "U1.2"));
    CHECK_FALSE(loaded.output_uv);
    const auto bridge = change(unit, R"((layers "F.Cu") (net 2 "FB"))", R"((layers "F.Cu") (net 1 "+3V3"))");
    CHECK(has(check(bridge + upper + lower + ")", divider), "U1.2", "U1.1"));
    const auto omitted = check(board, divider, "omit");
    CHECK(omitted.status == "fail");
    CHECK(has(omitted, "U1.2", "C1.A"));
    CHECK(has(check(change(board, R"("R2")", R"("R4")"), divider), "U1.2", "U1.3"));
    CHECK(check(board, divider, "alternate").status == "unknown");
    CHECK(check(board, divider, "value").status == "unknown");
    CHECK(check(change(board, "R20", "OTHER"), divider).status == "unknown");
    const auto invalid = change(upper, R"(pad "2")", R"(pad "1")");
    CHECK(check(unit + invalid + lower + ")", divider).status == "unknown");
    CHECK(check(change(board, R"("R2")", R"("R1")"), divider).status == "unknown");
}

TEST_CASE("Unqualified feedback data cannot certify a voltage", "[regulator-feedback]") {
    for (auto citation : {"DS 3", "DS 4", "DS 5", "R20 1%", "R10 1%", "Plan A", "Plan B", "Plan C", "Rail A"})
        CHECK(check(board, change(divider, citation, "  ")).status == "unknown");
    for (const auto& spec : {change(divider, "divider", "unsupported"), change(divider, "19800", "0"),
                            change(divider, "9900,", "10200,"), change(divider, "10100,", "10100.5,"),
                            change(divider, "990000,", "100000001,"), change(divider, "-100,", "-1000001,"),
                            change(divider, R"("fb":"2")", R"("fb":"1")"),
                            change(divider, R"("source":"DS 4")", R"("source":null)")}) {
        const auto r = check(board, spec);
        CHECK(r.status == "unknown");
        CHECK_FALSE(r.output_uv);
    }
    for (const auto& spec : {std::string("{}"), std::string("{"), change(divider, "bias_na", "typo")})
        CHECK_THROWS_AS(check(board, spec), std::invalid_argument);
}

TEST_CASE("Assembly reports keep feedback results separate from routing", "[regulator-feedback]") {
    const auto pcb = kr::read_kicad_pcb(board);
    kr::UnifiedAuditOptions opt;
    opt.board_audit.regulator_feedback_json = divider;
    CHECK_THROWS_AS(kr::audit_board(pcb, nullptr, opt.board_audit), std::invalid_argument);
    auto& assembly = opt.board_audit.assembly_variant.emplace();
    assembly.project_json = project;
    assembly.variant = "alternate";
    const auto unknown = kr::run_unified_board_audit(pcb, nullptr, opt);
    CHECK(kr::render_unified_audit_html(unknown).find("feedback.unknown") != std::string::npos);
    CHECK(kr::format_board_audit_json(unknown.board_audit).find(R"("output_uv":null)") != std::string::npos);
    CHECK_FALSE(unknown.pcb_modified);
    CHECK(pcb.serialize() == board);

    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_test_regulator_feedback_461";
    fs::create_directories(dir);
    const auto path = (dir / "unit.kicad_pcb").string();
    const auto file = (dir / "feedback.json").string();
    const auto json = (dir / "audit.json").string();
    const auto html = (dir / "audit.html").string();
    std::ofstream(path, std::ios::binary) << board;
    std::ofstream(dir / "unit.kicad_pro") << project;
    std::ofstream(file, std::ios::binary) << divider;
    auto read = [](const std::string& name) {
        std::ifstream in(name, std::ios::binary);
        std::ostringstream data;
        data << in.rdbuf();
        return data.str();
    };
    std::ostringstream out, err;
    for (bool loaded : {false, true}) {
        std::vector<std::string> args{"--pcb-in", path, "--regulator-feedback", file,
                                      "--audit-json", json, "--report-html", html};
        if (loaded) args.insert(args.end(), {"--assembly-variant", "loaded"});
        const auto rc = kr::run_cli(args, out, err);
        INFO(err.str());
        // The fixture has pad nets but no tracks. The routing verdict remains incomplete.
        REQUIRE(rc == kr::kExitPartial);
        kr::detail::JsonValue root;
        std::string error;
        const auto bytes = read(json);
        REQUIRE(kr::detail::StrictJsonParser(bytes).parse(root, error));
        CHECK(root.obj_val.at("verdict").obj_val.at("verdict").str_val == "incomplete");
        const auto& results = root.obj_val.at("regulator_feedback").arr_val;
        REQUIRE(results.size() == 1);
        CHECK(results.front().obj_val.at("scope").str_val == "pad_nets_only");
        CHECK(read(html).find("does not verify copper continuity") != std::string::npos);
        CHECK(results.front().obj_val.at("status").str_val == (loaded ? "fail" : "pass"));
        CHECK(read(html).find(loaded ? "feedback.fail" : "2928812 to 3074849") != std::string::npos);
    }
    CHECK(out.str().find("feedback U1=fail (pad nets only)") != std::string::npos);
    CHECK(kr::run_cli({"--regulator-feedback"}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--pcb-in", path, "--regulator-feedback", file, "--pcb-out", path}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--pcb-in", path, "--regulator-feedback", file, "--audit-json", file}, out, err) != 0);
    CHECK(read(file) == divider);
    CHECK(read(path) == board);
    fs::remove_all(dir);
}
