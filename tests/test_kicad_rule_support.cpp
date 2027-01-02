// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 351: the table of KiCad rule types and the report of the rules that a job ignores.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/cross_format.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/placement_rules.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/teardrops.hpp"
#include "obstacles.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream is(p, std::ios::binary);
    std::ostringstream ss;
    ss << is.rdbuf();
    return ss.str();
}

const fs::path kFixtures = fs::path(KR_SOURCE_DIR) / "tests" / "fixtures";

struct TempDir {
    fs::path path;
    TempDir() {
        static std::atomic<int> next{0};
        path = fs::temp_directory_path() /
               ("kr_rules351_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) + "_" + std::to_string(next++));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
    void write(const std::string& name, const std::string& bytes) const {
        std::ofstream(path / name, std::ios::binary) << bytes;
    }
};

// {type: arguments} from one object of the fixture. The file has one pair on each line.
std::map<std::string, std::string> fixture_types(const std::string& member) {
    const std::string text = slurp(kFixtures / "kicad_rules" / "kicad10_rule_types.json");
    const auto from = text.find("\"" + member + "\": {");
    REQUIRE(from != std::string::npos);
    const std::string body = text.substr(from + member.size() + 5, text.find('}', from) - from - member.size() - 5);
    std::map<std::string, std::string> out;
    const std::regex pair("\"([a-z_]+)\": \"([a-z_ ]*)\"");
    for (std::sregex_iterator it(body.begin(), body.end(), pair), end; it != end; ++it) out[(*it)[1]] = (*it)[2];
    return out;
}

std::vector<std::string> split(std::string_view s) {
    std::vector<std::string> out;
    std::string word;
    for (const char c : s) {
        if (c != ' ' && c != '|') {
            word += c;
            continue;
        }
        if (!word.empty()) out.push_back(word);
        word.clear();
    }
    if (!word.empty()) out.push_back(word);
    return out;
}

bool has(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

// A constraint with one argument. The values are extreme, so that a stage that reads one must react.
std::string constraint(const std::string& type, const std::string& arg) {
    if (arg == "expression") return "(constraint assertion \"A.Width > 9mm\")";
    if (arg == "value") return "(constraint min_resolved_spokes 4)";
    if (arg == "layers") return "(constraint via_span (layers \"F.Cu\" \"In1.Cu\"))";
    if (arg == "within_diff_pairs") return "(constraint skew (max 0.01mm) (within_diff_pairs))";
    if (type == "disallow" || type == "zone_connection") return "(constraint " + type + " " + arg + ")";
    if (arg.empty()) return "(constraint " + type + ")";
    if (type == "track_width" && arg == "min") return "(constraint track_width (min 0.5mm))";
    if (type == "track_angle" || type == "via_count") return "(constraint " + type + " (" + arg + " 1))";
    if (type == "solder_paste_rel_margin") return "(constraint " + type + " (opt 0.5))";
    if (type == "hole_clearance") return "(constraint hole_clearance (" + arg + " 4mm))";
    if (type == "hole_to_hole") return "(constraint hole_to_hole (" + arg + " 6mm))";
    return "(constraint " + type + " (" + arg + (arg == "max" ? " 0.01mm))" : " 2.5mm))");
}

std::string rule(const std::string& name, const std::string& con, const std::string& more = "") {
    return "(rule \"" + name + "\" " + more + " " + con + ")\n";
}

// The parser of the rule engine refuses some constraints that KiCad accepts.
bool engine_reads(const std::string& con) {
    std::vector<std::string> errors;
    parse_dru_rules("(rule \"r\" " + con + ")", nullptr, &errors);
    return errors.empty();
}

// Each argument of each type that the table says the stage never uses, in one file.
std::string unused_rules(RuleStage stage, bool features) {
    std::string out = "(version 1)\n";
    for (const auto& row : kicad_rule_support_table()) {
        const auto& cell = row.cell(stage);
        auto args = split(row.arguments);
        for (const auto* extra : {"min", "opt", "max"})
            if (!has(args, extra) && row.type != "disallow" && row.type != "zone_connection" && row.type != "via_span" &&
                row.type != "min_resolved_spokes")
                args.emplace_back(extra);
        for (const auto& arg : args) {
            const std::string con = constraint(std::string(row.type), arg);
            if (has(split(cell.applied), arg) || (features && has(split(cell.feature_applied), arg)) || !engine_reads(con))
                continue;
            out += rule("unused_" + std::string(row.type) + "_" + arg, con);
        }
    }
    return out;
}

// The small four layer board of the cross-format tests, with a mounting hole beside the path of
// SIG_A, copper on two nets and a filled zone.
struct SmallBoard {
    std::string pcb = slurp(kFixtures / "cross_format" / "kicad" / "hr_crossfmt_4l.kicad_pcb");
    std::string pro = slurp(kFixtures / "cross_format" / "kicad" / "hr_crossfmt_4l.kicad_pro");
    std::string dsn = slurp(kFixtures / "cross_format" / "dsn" / "hr_crossfmt_4l.dsn");

    explicit SmallBoard(bool routed = false) {
        std::string more =
            "  (footprint \"HR:MH\" (layer \"F.Cu\") (uuid \"20000000-0000-4000-8000-000000000009\") (at 12 -2.4)\n"
            "    (property \"Reference\" \"H1\" (at 0 0 0) (layer \"F.SilkS\") (uuid \"20000000-0000-4000-8000-000000000901\"))\n"
            "    (pad \"\" np_thru_hole circle (at 0 0) (size 1 1) (drill 1) (layers \"*.Cu\" \"*.Mask\") (uuid \"30000000-0000-4000-8000-000000000010\")))\n";
        if (routed)
            more +=
                "  (segment (start 5 -13) (end 9 -13) (width 0.2) (layer \"F.Cu\") (net 1) (uuid \"40000000-0000-4000-8000-000000000011\"))\n"
                "  (segment (start 5 -4) (end 9 -4) (width 0.2) (layer \"F.Cu\") (net 2) (uuid \"40000000-0000-4000-8000-000000000012\"))\n"
                "  (via (at 9 -4) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2) (uuid \"50000000-0000-4000-8000-000000000011\"))\n"
                "  (zone (net 1) (net_name \"PWR_3V3\") (layer \"In2.Cu\") (uuid \"60000000-0000-4000-8000-000000000001\") (hatch edge 0.5)\n"
                "    (connect_pads (clearance 0.2)) (min_thickness 0.2) (fill yes)\n"
                "    (polygon (pts (xy 1 -1) (xy 3 -1) (xy 3 -3) (xy 1 -3)))\n"
                "    (filled_polygon (layer \"In2.Cu\") (pts (xy 1 -1) (xy 3 -1) (xy 3 -3) (xy 1 -3))))\n";
        pcb.insert(pcb.rfind(')'), more);
    }
};

// Parts with a courtyard of 2 mm by 2 mm, on a board of 60 mm by 60 mm. Each part has a pad on one net.
struct GapPart {
    std::string ref;
    double x = 0.0, y = 0.0;
    std::string more = {};  // more child nodes, for example a component class
    std::string side = "F";
};

SmallBoard gap_board(const std::vector<GapPart>& parts, const std::string& layers = "", const std::string& more = "") {
    std::ostringstream o;
    o << "(kicad_pcb (version 20260206) (generator \"test\") (general (thickness 1.6))\n(layers "
      << (layers.empty() ? "(0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user) (31 \"F.CrtYd\" user) "
                           "(29 \"B.CrtYd\" user)"
                         : layers)
      << ")\n(net 0 \"\") (net 1 \"N\")\n(gr_rect (start 0 0) (end 60 60) (stroke (width 0.1) (type solid)) (fill no) "
         "(layer \"Edge.Cuts\"))\n";
    for (const auto& p : parts)
        o << "(footprint \"L:P\" (layer \"" << p.side << ".Cu\") (uuid \"u-" << p.ref << "\") (at " << p.x << " " << p.y
          << ") (property \"Reference\" \"" << p.ref << "\" (at 0 0 0) (layer \"" << p.side << ".Cu\")) (attr smd) " << p.more
          << " (fp_rect (start -1 -1) (end 1 1) (stroke (width 0.05) (type solid)) (fill no) (layer \"" << p.side
          << ".CrtYd\")) (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"" << p.side << ".Cu\") (net 1 \"N\")))\n";
    SmallBoard b;
    b.pcb = o.str() + more + ")\n";
    return b;
}

// Two parts with a gap of 0.5 mm, and one part away from them.
SmallBoard near_parts() { return gap_board({{"R1", 10, 10}, {"R2", 12.5, 10}, {"C1", 40, 40}}); }

bool is_gap_type(std::string_view type) { return type == "courtyard_clearance" || type == "physical_clearance"; }

struct Run {
    int code = -1;
    std::string out, err, report, copper;
};

// Remove the member that this item adds and the members of items 187 and 332. They describe the rule
// file. A gap that is too small also changes the verdict and the number of violations.
std::string without_rule_members(std::string json) {
    if (const auto at = json.find("\"rule_coverage\": "); at != std::string::npos) json.erase(at, json.find('\n', at) - at);
    if (const auto at = json.find("  \"placement_rules\": "); at != std::string::npos) {
        const auto end = json.find("\"rules\":", at);
        json.erase(at, json.find('\n', end) + 1 - at);
    }
    const auto at = json.find("\"kicad_rules\"");
    if (at == std::string::npos) return json;
    int depth = 0;
    bool quoted = false;
    for (std::size_t i = json.find('{', at); i < json.size(); ++i) {
        if (json[i] == '\\') ++i;
        else if (json[i] == '"') quoted = !quoted;
        else if (!quoted && json[i] == '{') ++depth;
        else if (!quoted && json[i] == '}' && --depth == 0) {
            const auto from = json.rfind('\n', at);
            json.erase(from, json.find('\n', i) - from);
            break;
        }
    }
    return json;
}

// A rule file that exists, but that no program can read as a file. This also works on Windows.
const std::string kDirectory = "<directory>";

Run run(const SmallBoard& b, const std::string& dru, std::vector<std::string> args, const std::string& copper) {
    const TempDir dir;
    dir.write("b.kicad_pcb", b.pcb);
    dir.write("b.kicad_pro", b.pro);
    dir.write("b.dsn", b.dsn);
    if (dru == kDirectory) fs::create_directory(dir.path / "b.kicad_dru");
    else if (!dru.empty()) dir.write("b.kicad_dru", dru);
    for (auto& a : args)
        if (a.starts_with("@")) a = dir.at(a.substr(1));
    std::ostringstream o, e;
    Run r;
    r.code = run_cli(args, o, e);
    r.out = o.str();
    r.err = e.str();
    r.report = slurp(dir.path / "r.json");
    r.copper = slurp(dir.path / copper);
    return r;
}

const std::vector<std::string> kPlaceArgs = {"--pcb-in",       "@b.kicad_pcb", "--place",   "all",
                                             "--place-only",   "--pcb-out",    "@o.kicad_pcb", "--place-report", "@r.json"};
const std::vector<std::string> kRouteArgs = {"--pcb-in", "@b.kicad_pcb", "--input",  "@b.dsn",  "--output",
                                             "@o.ses",   "--threads",    "1",        "--report", "@r.json"};
const std::vector<std::string> kAuditArgs = {"--pcb-in", "@b.kicad_pcb", "--audit-board", "--audit-json", "@r.json"};

// Copper and existing violations. The other members of the route report hold times.
std::string route_result(const Run& r) {
    const auto from = r.report.find("\"existing_violations\""), to = r.report.find("\"expansions\"");
    return std::to_string(r.code) + r.copper + (from < to ? r.report.substr(from, to - from) : "");
}

const RuleConstraintResult& only(const KiCadRuleReport& r) {
    REQUIRE(r.rules.size() == 1);
    REQUIRE(r.rules[0].constraints.size() == 1);
    return r.rules[0].constraints[0];
}

RuleJob job(std::vector<RuleStage> stages, std::vector<RuleFeature> features = {}) {
    return {std::move(stages), std::move(features)};
}

// The small board without its inner layers.
std::string two_layer_pcb() {
    std::string pcb = SmallBoard().pcb;
    for (const std::string name : {"\"In1.Cu\"", "\"In2.Cu\""}) {
        const auto at = pcb.find(name);
        REQUIRE(at != std::string::npos);
        const auto from = pcb.rfind('\n', at);
        pcb.erase(from, pcb.find('\n', at) - from);
    }
    return pcb;
}

KiCadRuleReport analyze(const std::string& dru, const RuleJob& j) {
    static const KiCadPcb pcb = read_kicad_pcb(SmallBoard().pcb);
    static const KiCadDesignRules rules = parse_kicad_project_rules(SmallBoard().pro);
    return analyze_kicad_rules(dru, pcb, rules, j);
}

constexpr RuleStage P = RuleStage::Placement, R = RuleStage::Routing, A = RuleStage::Audit;

const RuleStageResult& at(const KiCadRuleReport& r, RuleStage s) { return only(r).stages[static_cast<std::size_t>(s)]; }

}  // namespace

TEST_CASE("KiCad rules: the table has each type and each argument of the KiCad 10 manual", "[kicad_rules]") {
    std::map<std::string, std::string> manual, parser_only;
    std::set<std::string> all;
    std::string previous;
    for (const auto& row : kicad_rule_support_table()) {
        CHECK(previous < row.type);  // sorted, so also without a double row
        previous = row.type;
        all.insert(previous);
        if (row.origin == RuleOrigin::Manual) manual[previous] = row.arguments;
        if (row.origin == RuleOrigin::ParserOnly) parser_only[previous] = row.arguments;
        CHECK(find_kicad_rule_support(row.type) == &row);
        for (const RuleStage s : {P, R, A}) {
            const auto& cell = row.cell(s);
            CHECK((cell.feature == RuleFeature::None) == cell.feature_applied.empty());
            // A stage that applies a type must be a stage that the type concerns.
            CHECK((row.concerns(s) || (cell.applied.empty() && cell.feature_applied.empty())));
        }
    }
    CHECK(manual == fixture_types("types"));
    CHECK(manual.size() == 34);
    CHECK(parser_only == fixture_types("parser_only"));
    CHECK(find_kicad_rule_support("quantum_gap") == nullptr);
}

TEST_CASE("KiCad rules: one rule of each type gives one line in the report", "[kicad_rules]") {
    std::string dru = "(version 1)\n";
    std::vector<std::string> types;
    for (const auto& [type, args] : fixture_types("types")) {
        types.push_back(type);
        dru += rule("r_" + type, constraint(type, args.empty() ? "" : split(args).front()));
    }
    const auto report = analyze(dru, job({P, R, A}));
    REQUIRE(report.rules.size() == types.size());
    const std::string json = report.to_json();
    for (std::size_t i = 0; i < types.size(); ++i) {
        INFO(types[i]);
        const auto& r = report.rules[i];
        CHECK(r.name == "r_" + types[i]);
        CHECK(r.line == static_cast<int>(i) + 2);
        REQUIRE(r.constraints.size() == 1);
        CHECK(r.constraints[0].type == types[i]);
        CHECK(r.constraints[0].known);
        std::size_t lines = 0;
        for (std::size_t k = json.find("{\"type\": \"" + types[i] + "\""); k != std::string::npos;
             k = json.find("{\"type\": \"" + types[i] + "\"", k + 1))
            ++lines;
        CHECK(lines == 1);
        // A rule without an effect has its own warning, or it is in the line for the other types.
        const auto& stages = r.constraints[0].stages;
        if (std::any_of(stages.begin(), stages.end(), [](const auto& s) { return s.state == RuleState::Applied; }))
            continue;
        const std::string name = "rule 'r_" + types[i] + "' (line " + std::to_string(r.line) + "):";
        const bool warned = std::any_of(report.ignored.begin(), report.ignored.end(),
                                        [&](const auto& l) { return l.starts_with(name); });
        const bool grouped = std::any_of(report.notes.begin(), report.notes.end(),
                                         [&](const auto& l) { return l.find(types[i] + " (1)") != std::string::npos; });
        CHECK(warned != grouped);
        CHECK(grouped == !(r.constraints[0].concerns[0] || r.constraints[0].concerns[1] || r.constraints[0].concerns[2]));
    }
}

TEST_CASE("KiCad rules: placement reacts to exactly the arguments in the table", "[kicad_rules][cli]") {
    // The gap of 0.5 mm in the input and the default gap are both smaller than the gap of the rules.
    const SmallBoard gaps = near_parts(), b;
    const std::string dru = unused_rules(P, true);
    for (const char* unused : {"clearance_min", "edge_clearance_min", "courtyard_clearance_max", "physical_clearance_opt"})
        CHECK_THAT(dru, ContainsSubstring("unused_" + std::string(unused)));
    const Run gaps_plain = run(gaps, "", kPlaceArgs, "o.kicad_pcb");
    REQUIRE(gaps_plain.code == kExitOk);
    CHECK(run(gaps, dru, kPlaceArgs, "o.kicad_pcb").copper == gaps_plain.copper);
    int applied = 0;
    for (const auto& row : kicad_rule_support_table()) {
        for (const auto& arg : split(row.cell(P).applied)) {
            INFO(row.type << " " << arg);
            const Run r = run(gaps, rule("probe", constraint(std::string(row.type), arg)), kPlaceArgs, "o.kicad_pcb");
            CHECK(r.code == kExitOk);
            CHECK(r.copper != gaps_plain.copper);  // the rule moved a part
            ++applied;
        }
    }
    CHECK(applied == 2);

    const Run plain = run(b, "", kPlaceArgs, "o.kicad_pcb"), with = run(b, dru, kPlaceArgs, "o.kicad_pcb");
    REQUIRE_FALSE(plain.copper.empty());
    CHECK(plain.copper != b.pcb);  // the placer moved parts, so that the comparison can fail
    CHECK(with.code == plain.code);
    CHECK(with.copper == plain.copper);

    auto loop = kPlaceArgs;
    loop.erase(std::find(loop.begin(), loop.end(), "--place-only"));
    loop.insert(loop.end(), {"--place-rounds", "1"});
    const std::string all = rule("stop", constraint("disallow", "track"));
    const Run loop_plain = run(b, "", loop, "o.kicad_pcb"), loop_with = run(b, all, loop, "o.kicad_pcb");
    REQUIRE_FALSE(loop_plain.copper.empty());
    CHECK(loop_with.copper != loop_plain.copper);
    CHECK(loop_with.err.find("does not read the rule file") == std::string::npos);
    CHECK_THAT(loop_with.report, ContainsSubstring("\"job_stages\": [\"placement\", \"routing\"]"));
}

TEST_CASE("KiCad rules: routing reacts to exactly the arguments in the table", "[kicad_rules][cli]") {
    const SmallBoard b;
    // The rules that the table calls unused. The file also starts the rule engine for the base run.
    const std::string base = route_result(run(b, rule("other", constraint("silk_clearance", "min")), kRouteArgs, "o.ses"));
    REQUIRE_THAT(base, ContainsSubstring("(wire"));
    CHECK(route_result(run(b, unused_rules(R, true), kRouteArgs, "o.ses")) == base);

    for (const auto& row : kicad_rule_support_table()) {
        for (const auto& arg : split(row.cell(R).applied)) {
            // The board has through vias only. The next test covers the other kinds.
            if (arg == "blind_via" || arg == "buried_via" || arg == "micro_via") continue;
            INFO(row.type << " " << arg);
            CHECK(route_result(run(b, rule("probe", constraint(std::string(row.type), arg)), kRouteArgs, "o.ses")) != base);
        }
    }
}

TEST_CASE("KiCad rules: unsupported KiCad expressions warn or stop routing by name", "[kicad_rules][cli]") {
    const SmallBoard b;
    for (const std::string type : {"assertion", "zone_connection"}) {
        const auto text = rule("probe", constraint(type, type == "assertion" ? "expression" : "solid"));
        const Run r = run(b, text, kRouteArgs, "o.ses");
        CHECK(r.code == kExitError);
        CHECK(r.copper.empty());
        CHECK_THAT(r.err, ContainsSubstring("probe"));
        CHECK_THAT(r.err, ContainsSubstring(type));
    }
    // Unsupported KiCad 10 condition functions warn and allow routing unless --stop-on-ignored-rule is set.
    const auto from_to = rule("probe", constraint("clearance", "min"),
                              R"cond((condition "A.fromTo('U1-1', 'U2-1')"))cond");
    const Run warn_run = run(b, from_to, kRouteArgs, "o.ses");
    CHECK(warn_run.code == kExitOk);
    CHECK_THAT(warn_run.err, ContainsSubstring("probe"));
    CHECK_THAT(warn_run.err, ContainsSubstring("fromTo"));

    auto strict_args = kRouteArgs;
    strict_args.push_back("--stop-on-ignored-rule");
    const Run stop_run = run(b, from_to, strict_args, "o.ses");
    CHECK(stop_run.code == kExitError);
    CHECK(stop_run.copper.empty());
    CHECK_THAT(stop_run.err, ContainsSubstring("probe"));
    CHECK_THAT(stop_run.err, ContainsSubstring("fromTo"));
}

TEST_CASE("KiCad rules: the check layer is not a literal", "[kicad_rules]") {
    for (const std::string attr : {"A.Footprint", "B.Footprint"}) {
        const auto text = rule("bad", constraint("clearance", "min"), "(condition \"" + attr + " == 'U1'\")");
        const auto r = analyze(text, job({R}));
        CHECK(at(r, R).state == RuleState::Ignored);
        CHECK_THAT(r.ignored.at(0), ContainsSubstring("unrecognized attribute '" + attr + "'"));
    }
    for (const std::string cond : {"L == 'F.Cu'", "'B.Cu' != L"}) {
        const auto r = analyze(rule("layer", constraint("clearance", "min"), "(condition \"" + cond + "\")"), job({R}));
        CHECK(at(r, R).state == RuleState::Ignored);
        CHECK_THAT(r.ignored.at(0), ContainsSubstring("unsupported check layer L"));
    }
    CHECK(analyze(rule("net", constraint("clearance", "min"), "(condition \"A.NetName == 'L'\")"), job({R})).ignored.empty());
}

TEST_CASE("KiCad rules: name the clearance that cannot cover netless copper", "[kicad_rules][cli]") {
    const auto text = rule("space", "(constraint clearance (min 1mm))");
    for (const std::string object : {
             "(segment (start 5 5) (end 6 5) (width 0.2) (layer F.Cu) (net 0))",
             "(via (at 5 5) (size 1) (drill 0.3) (layers F.Cu B.Cu) (net 0))",
             "(gr_line (start 5 5) (end 6 5) (layer F.Cu) (width 0.2))"}) {
        const auto b = gap_board({}, "", object);
        for (const auto stage : {R, A}) {
            const auto r = analyze_kicad_rules(text, read_kicad_pcb(b.pcb), {}, job({stage}));
            CHECK(at(r, stage).state == RuleState::AppliedInPart);
            CHECK_THAT(r.ignored.at(0), ContainsSubstring("without a net"));
        }
        auto args = kAuditArgs;
        args.emplace_back("--stop-on-ignored-rule");
        const auto strict = run(b, text, args, "r.json");
        CHECK(strict.code == kExitError);
        CHECK_THAT(strict.err, ContainsSubstring("without a net"));
    }
    CHECK(analyze(text, job({R})).ignored.empty());
}

TEST_CASE("KiCad rules: an assignment alone warns and can stop a job", "[kicad_rules][cli]") {
    const std::string assignment = R"cond((assign_component_class HV (condition "A.Reference == 'U1'")))cond";
    for (auto args : {kPlaceArgs, kRouteArgs, kAuditArgs}) {
        args.emplace_back("--stop-on-ignored-rule");
        const Run r = run(SmallBoard(), assignment, args, "r.json");
        CHECK(r.code == kExitError);
        CHECK_THAT(r.err, ContainsSubstring("assign_component_class 'HV' (line 1)"));
        CHECK_THAT(r.err, ContainsSubstring("--stop-on-ignored-rule"));
    }
}

TEST_CASE("KiCad rules: KiCad's spoke count parses but is not enforced", "[kicad_rules][cli]") {
    const auto text = rule("spokes", constraint("min_resolved_spokes", "value"));
    REQUIRE(engine_reads(constraint("min_resolved_spokes", "value")));
    CHECK(parse_dru_rules(text).at(0).constraints.at(0).min_count == 4);
    CHECK_FALSE(engine_reads("(constraint min_resolved_spokes -1)"));
    const Run r = run(SmallBoard(), text, kRouteArgs, "o.ses");
    CHECK_FALSE(r.copper.empty());
    CHECK_THAT(r.err, ContainsSubstring("routing ignored min_resolved_spokes"));
}

TEST_CASE("KiCad rules: hole_size sets the minimum drill on a via", "[kicad_rules]") {
    DruEngineConfig cfg;
    cfg.raw_dru_text = "(rule drill (constraint hole_size (min 0.55mm)))";
    const auto engine = DruRuleEngine::compile(read_kicad_pcb(SmallBoard().pcb), {}, cfg);
    REQUIRE(engine.ok());
    const auto via = engine.query_via_rules(engine.net_index("SIG_A"), 0, 3);
    CHECK(via.drill.min_um == 550);
    CHECK(via.drill.source_name == "drill");
}

TEST_CASE("KiCad rules: routing applies the via kinds in the table", "[kicad_rules]") {
    const KiCadPcb pcb = read_kicad_pcb(SmallBoard().pcb);
    KiCadDesignRules rules = parse_kicad_project_rules(SmallBoard().pro);
    rules.board_rules.allow_blind_buried_vias = true;
    rules.board_rules.allow_microvias = true;
    const Board board = read_dsn(SmallBoard().dsn);
    const auto net = std::find_if(board.nets.begin(), board.nets.end(), [](const auto& n) { return n.name == "SIG_A"; });
    REQUIRE(net != board.nets.end());
    const std::map<std::string, std::tuple<ViaKind, int, int>> kinds = {{"through_via", {ViaKind::Through, 0, 3}},
                                                                        {"blind_via", {ViaKind::Blind, 0, 1}},
                                                                        {"buried_via", {ViaKind::Buried, 1, 2}},
                                                                        {"micro_via", {ViaKind::Micro, 0, 1}}};
    // The search and the verifier both ask this function before they accept a via.
    auto allowed = [&](const std::string& item, const std::string& kind) {
        DruEngineConfig cfg;
        cfg.raw_dru_text = rule("r", item.empty() ? constraint("silk_clearance", "min") : constraint("disallow", item));
        RouterOptions opt;
        const auto engine = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(engine.ok());
        opt.dru_engine = &engine;
        const auto policy = detail::PolicyContext::build(board, opt);
        const auto [via, from, to] = kinds.at(kind);
        return policy.check_dru_via(static_cast<int>(net - board.nets.begin()), {9000.0, -7000.0}, 600.0, 300.0, from, to,
                                    via, 0.0, nullptr);
    };
    const auto applied = split(find_kicad_rule_support("disallow")->cell(R).applied);
    for (const auto& [kind, span] : kinds) {
        INFO(kind);
        CHECK(allowed("", kind));
        CHECK_FALSE(allowed("via", kind));
        CHECK(allowed(kind, kind) == !has(applied, kind));
        for (const auto& other : kinds)
            if (kind != other.first) CHECK(allowed(other.first, kind));
        for (const auto* item : {"pad", "zone", "footprint", "track"}) CHECK(allowed(item, kind));
    }
}

TEST_CASE("KiCad rules: the audit reacts to exactly the arguments in the table", "[kicad_rules][cli]") {
    // The two gap types need parts with a courtyard. The other types need copper.
    const SmallBoard copper(true), gaps = near_parts();
    auto result = [&](bool gap, const std::string& dru) {
        const Run r = run(gap ? gaps : copper, dru, kAuditArgs, "b.dsn");
        return std::to_string(r.code) + without_rule_members(r.report);
    };
    const std::map<bool, std::string> base = {{false, result(false, "")}, {true, result(true, "")}};
    for (const auto& [gap, text] : base) REQUIRE(text.size() > 100);
    // The verdict also counts the findings of item 187. Each rule here applies to each net.
    std::istringstream unused(unused_rules(A, false));
    for (std::string line; std::getline(unused, line);) {
        INFO(line);
        const bool gap = line.find("courtyard_clearance") != std::string::npos ||
                         line.find("physical_clearance") != std::string::npos;
        CHECK((result(gap, line) == base.at(gap)));
    }
    for (const auto& row : kicad_rule_support_table()) {
        for (const auto& arg : split(row.cell(A).applied)) {
            INFO(row.type << " " << arg);
            if (arg == "buried_via" || arg == "micro_via") continue;  // separate via matrix below
            const bool gap = is_gap_type(row.type);
            CHECK((result(gap, rule("probe", constraint(std::string(row.type), arg))) != base.at(gap)));
        }
    }
}

TEST_CASE("KiCad rules: teardrops and differential pairs use the types in the table", "[kicad_rules]") {
    const KiCadPcb pcb = read_kicad_pcb(SmallBoard(true).pcb);
    const KiCadDesignRules project = parse_kicad_project_rules(SmallBoard().pro);
    auto with = [&](const std::string& con) {
        KiCadDesignRules r = project;
        if (!con.empty()) r.custom_rules = parse_kicad_dru_rules(rule("r", con));
        return r;
    };
    auto teardrops = [&](const std::string& con) {
        const auto r = with(con);
        const auto plan = plan_teardrops(pcb, TeardropOptions{}, &r);
        std::string out = std::to_string(plan.teardrops_generated);
        for (const auto& s : plan.skipped) out += "|" + s.detail;
        return out;
    };
    DiffPairIntent pair;
    pair.name = "SIG";
    pair.net_p = "SIG_A";
    pair.net_n = "SIG_B";
    auto pairs = [&](const std::string& con) {
        const auto rules = with(con);
        const auto r = resolve_diff_pair_rules(pcb, pair, rules);
        std::ostringstream os;
        os << r.ok << " " << r.effective_width_um << " " << r.effective_gap_um << " " << r.effective_clearance_um;
        for (const auto& c : r.hard_limit_conflicts) os << "|" << c;
        // The inspector checks the total on the final copper after the gap and width checks.
        for (const auto& total : inspect_diff_pair(pcb, pair, &rules).uncoupled_totals)
            if (total.limit_um) os << "|" << total.check.summary;
        return os.str();
    };
    const std::string base_drops = teardrops(""), base_pairs = pairs("");
    REQUIRE(base_drops.front() != '0');
    for (const auto& row : kicad_rule_support_table()) {
        const std::string type(row.type);
        const RuleStageCell &route = row.cell(R), &audit = row.cell(A);
        for (const auto* arg : {"min", "opt", "max"}) {
            if (row.type == "disallow" || row.type == "zone_connection" || row.type == "via_span") continue;
            INFO(type << " " << arg);
            const bool in_pairs = route.feature == RuleFeature::DiffPairStage && has(split(route.feature_applied), arg);
            const bool also_pairs = has(split(route.applied), arg);  // the routing test covers it
            if (!also_pairs) CHECK((pairs(constraint(type, arg)) != base_pairs) == in_pairs);
            const bool in_drops = audit.feature == RuleFeature::Teardrops && has(split(audit.feature_applied), arg);
            const bool also_drops = has(split(audit.applied), arg);
            if (!also_drops) CHECK((teardrops(constraint(type, arg)) != base_drops) == in_drops);
        }
    }
}

TEST_CASE("KiCad rules: applied, applied in part and ignored are different states", "[kicad_rules]") {
    const auto routing = job({R});
    SECTION("each argument") {
        auto r = analyze(rule("w", "(constraint track_width (min 0.2mm) (opt 0.3mm) (max 0.4mm))"), routing);
        CHECK(at(r, R).state == RuleState::Applied);
        CHECK(at(r, R).reason.empty());
        CHECK(at(r, P).state == RuleState::Ignored);
        CHECK(r.ignored.empty());

        r = analyze(rule("v", "(constraint via_diameter (min 0.4mm) (opt 0.5mm) (max 0.6mm))"), routing);
        CHECK(at(r, R).state == RuleState::AppliedInPart);
        CHECK(at(r, R).ignored_arguments == std::vector<std::string>{"opt", "max"});
        CHECK(r.ignored ==
              std::vector<std::string>{"rule 'v' (line 1): routing applied via_diameter in part: it does not use opt and max"});

        r = analyze(rule("v", "(constraint via_diameter (max 0.6mm))"), routing);
        CHECK(at(r, R).state == RuleState::Ignored);
        CHECK(at(r, R).reason == "it does not use max");

        r = analyze(rule("d", "(constraint disallow via pad)"), job({R, A}));
        CHECK(at(r, R).ignored_arguments == std::vector<std::string>{"pad"});
        CHECK(at(r, A).state == RuleState::AppliedInPart);
        // Non-routing `text` warns and is ignored without dropping the routing `via` prohibition.
        r = analyze(rule("d", "(constraint disallow via text)"), job({R, A}));
        CHECK(at(r, A).state == RuleState::AppliedInPart);
        CHECK(at(r, A).ignored_arguments == std::vector<std::string>{"text"});
    }
    SECTION("an argument that KiCad does not use for the type") {
        auto r = analyze(rule("c", "(constraint clearance (min 0.2mm) (opt 0.3mm))"), routing);
        CHECK(at(r, R).state == RuleState::Applied);
        CHECK(at(r, R).ignored_arguments == std::vector<std::string>{"opt"});
        r = analyze(rule("c", "(constraint clearance (opt 0.3mm))"), routing);
        CHECK(at(r, R).state == RuleState::Ignored);
        for (const std::string type : {"hole_clearance", "hole_to_hole"}) {
            INFO(type);
            const std::string reason = "it uses opt, but KiCad does not use opt for this type";
            r = analyze(rule("c", "(constraint " + type + " (opt 0.3mm))"), routing);
            CHECK(at(r, R).state == RuleState::AppliedInPart);
            CHECK(at(r, R).reason.starts_with(reason));
            CHECK(r.ignored.size() == 1);
            r = analyze(rule("c", "(constraint " + type + " (min 0.2mm) (opt 0.3mm))"), routing);
            CHECK(at(r, R).reason.find(reason) == std::string::npos);
        }
        r = analyze(rule("c", "(constraint clearance (opt 0.3mm))"), job({A}));
        CHECK(at(r, A).state == RuleState::Ignored);
        r = analyze(rule("c", "(constraint clearance (max 0.3mm))"), routing);
        CHECK(at(r, R).state == RuleState::Ignored);
        CHECK(at(r, R).reason == "KiCad does not use max for this type");
        r = analyze(rule("c", "(constraint clearance)"), routing);
        CHECK(at(r, R).reason == "the constraint has no value");
    }
    SECTION("A comparison of two nets does not make hole_clearance fully effective") {
        const auto r = analyze(rule("h", "(constraint hole_clearance (min 0.8mm))",
                                    "(condition \"A.Net != B.Net\")"), routing);
        CHECK(at(r, R).state == RuleState::AppliedInPart);
        CHECK_THAT(at(r, R).reason, ContainsSubstring("full effect only at the holes of pads without a net"));
    }
    SECTION("hole_to_hole depends on the condition") {
        const std::string limit = "cannot apply this hole condition";
        const std::string terms = "only if the condition has no term for";
        struct Case { std::string condition, reason; };
        for (const Case& c : {Case{"A.Net != B.Net", ""}, Case{"A.NetName == B.NetName", ""},
                              Case{"!(A.Net == B.Net)", ""}, Case{"A.Net != B.Net && A.Type == 'Via'", ""},
                              Case{"A.Net != B.Net && A.NetClass == 'HV'", terms},
                              Case{"A.Net != B.Net && A.NetName == 'N5'", terms},
                              Case{"A.Net != B.Net && A.Type == 'Via' && B.Type == 'Via'", terms},
                              Case{"A.Net != B.Net && A.intersectsArea('Z')", terms},
                              Case{"A.Type == 'Via'", limit}, Case{"A.NetClass == 'HV'", limit},
                              Case{"A.intersectsArea('Z')", ""}, Case{"", ""}}) {
            INFO(c.condition);
            const std::string condition = c.condition.empty() ? "" : "(condition \"" + c.condition + "\")";
            const auto r = analyze(rule("h", "(constraint hole_to_hole (min 0.8mm))", condition), routing);
            CHECK(at(r, R).state == (c.reason.empty() ? RuleState::Applied : RuleState::AppliedInPart));
            CHECK(at(r, R).reason.empty() == c.reason.empty());
            CHECK_THAT(at(r, R).reason, ContainsSubstring(c.reason));
            CHECK(r.ignored.size() == (c.reason.empty() ? 0u : 1u));
        }
    }
    SECTION("the report separates unsupported pad geometry from the supported area condition") {
        for (const std::string pad : {"oval (drill oval 0.4 0.3)", "trapezoid (drill 0.3)"}) {
            const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229)
                (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (net 1 "A")
                (footprint "R" (layer "F.Cu") (at 10 6) (pad "1" thru_hole )" + pad +
                R"( (size 1 0.6) (layers "*.Cu" "*.Mask") (net 1 "A")))))");
            const auto dru = rule("local", "(constraint hole_to_hole (min 0.8mm))", "(condition \"A.intersectsArea('Z')\")");
            const auto report = analyze_kicad_rules(dru, pcb, {}, routing);
            CHECK(at(report, R).state == RuleState::AppliedInPart);
            CHECK_THAT(at(report, R).reason, ContainsSubstring("slot or an unsupported pad shape"));
            DruEngineConfig config;
            config.raw_dru_text = dru;
            const auto engine = DruRuleEngine::compile(pcb, {}, config);
            REQUIRE(engine.ok());
            CHECK(std::any_of(engine.warnings().begin(), engine.warnings().end(), [](const std::string& text) {
                return text.find("hole_to_hole is not applied in full at pad") != std::string::npos;
            }));
        }
    }
    SECTION("via types") {
        const std::vector<std::string> kinds = {"through", "blind", "buried", "micro"};
        for (const auto& ban : kinds) {
            const auto dru = rule("v", constraint("disallow", ban + "_via"));
            CHECK(analyze(dru, job({A})).ignored.empty());
            for (const auto& kind : kinds) {
                INFO(ban << " / " << kind);
                const std::string span = kind == "through" ? "F.Cu B.Cu" :
                                         kind == "buried" ? "In1.Cu In2.Cu" : "F.Cu In1.Cu";
                const auto board = gap_board({}, "(0 F.Cu signal) (4 In1.Cu signal) (6 In2.Cu signal) (2 B.Cu signal)",
                                             "(via " + (kind == "through" ? "" : kind) +
                                             " (at 20 20) (size 0.6) (drill 0.3) (layers " + span + ") (net 1))");
                auto verdict = [&](const std::string& text) {
                    return without_rule_members(run(board, text, kAuditArgs, "b.dsn").report);
                };
                CHECK((verdict(dru) != verdict("")) == (kind == ban));
            }
        }

        // Each kind has a separate permission.
        auto route = [&](const std::string& items) {
            return at(analyze(rule("d", "(constraint disallow " + items + ")"), routing), R).state;
        };
        for (const std::string item : {"through_via", "blind_via", "micro_via", "via buried_via", "blind_via buried_via"})
            CHECK(route(item) == RuleState::Applied);
        CHECK(route("buried_via") == RuleState::Applied);
        CHECK(route("through_via buried_via") == RuleState::Applied);
    }
    SECTION("object types") {
        auto clearance = [](const std::string& cond) {
            return rule("t", "(constraint clearance (min 0.3mm))", "(condition \"" + cond + "\")");
        };
        auto r = analyze(clearance("A.Type == 'Track' && B.Type == 'track'"), job({R, A}));
        CHECK(at(r, R).state == RuleState::Applied);
        r = analyze(clearance("A.Type == 'Zone'"), job({R, A}));
        CHECK(at(r, R).state == RuleState::Ignored);
        CHECK(at(r, R).reason == "it does not compare objects of type 'zone'");
        CHECK(at(r, A).state == RuleState::AppliedInPart);
        r = analyze(clearance("A.Type == 'Zone' || A.Type == 'Track'"), routing);
        CHECK(at(r, R).state == RuleState::AppliedInPart);
        r = analyze(clearance("!(A.Type == 'Zone')"), routing);
        CHECK(at(r, R).state == RuleState::AppliedInPart);
        r = analyze(clearance("A.Type != 'Zone'"), routing);
        CHECK(at(r, R).state == RuleState::Applied);
        r = analyze(clearance("A.Type == 'Via'"), routing);
        CHECK(at(r, R).state == RuleState::Applied);
        r = analyze(clearance("A.Type == 'Pad'"), routing);
        CHECK(at(r, R).reason == "it compares only some objects of type 'pad'");
    }
    SECTION("a limit of the stage and a feature of the job") {
        const std::string hole = rule("h", "(constraint hole_clearance (min 0.3mm))");
        CHECK(at(analyze(hole, routing), R).state == RuleState::AppliedInPart);
        CHECK(at(analyze(hole, job({A})), A).reason == "only --add-teardrops uses this type");
        CHECK(at(analyze(hole, job({A}, {RuleFeature::Teardrops})), A).state == RuleState::Applied);
        const std::string gap = rule("g", "(constraint diff_pair_gap (opt 0.2mm))");
        CHECK(at(analyze(gap, routing), R).reason == "only the differential pair stage of a plan uses this type");
        CHECK(at(analyze(gap, job({R}, {RuleFeature::DiffPairStage})), R).state == RuleState::Applied);
        CHECK(at(analyze(gap, job({A})), A).reason == "only a channel without coupled_gap_um in the plan uses this type");
        CHECK(at(analyze(gap, job({A}, {RuleFeature::Channels})), A).state == RuleState::AppliedInPart);
    }
}

TEST_CASE("KiCad rules: a condition or a constraint that cannot be read", "[kicad_rules]") {
    const auto routing = job({R});
    auto r = analyze(rule("cc", "(constraint clearance (min 1mm))", "(condition \"A.hasComponentClass('HV')\")"), routing);
    CHECK(r.rules.at(0).condition_error == "unsupported function 'A.hasComponentClass'");
    CHECK(at(r, R).state == RuleState::Ignored);
    CHECK(r.ignored == std::vector<std::string>{"rule 'cc' (line 1): the condition cannot be read (unsupported function "
                                                "'A.hasComponentClass'); routing ignored clearance: the condition cannot be read"});
    // The known side of `||` can still be true.
    r = analyze(rule("or", "(constraint clearance (min 1mm))",
                     "(condition \"A.NetName == 'SIG_A' || A.hasComponentClass('HV')\")"), routing);
    CHECK(at(r, R).state == RuleState::AppliedInPart);
    CHECK(at(r, R).reason == "a part of the condition cannot be read");
    r = analyze(rule("bad", "(constraint clearance (min 1mm))", "(condition \"A.NetName == || ((\")"), routing);
    CHECK_FALSE(r.rules.at(0).condition_error.empty());
    CHECK(at(r, R).state == RuleState::Ignored);

    r = analyze(rule("neg", "(constraint clearance (min -1mm))"), routing);
    CHECK_THAT(at(r, R).reason, ContainsSubstring("the constraint cannot be read: unrecognized value '-1mm'"));
    r = analyze(rule("odd", "(constraint quantum_gap (min 1mm))"), routing);
    CHECK_FALSE(only(r).known);
    CHECK(at(r, R).reason == "KiCad 10 has no such rule type");
    CHECK_THAT(r.notes.at(0), ContainsSubstring("refuses a rule file"));
    for (const std::string bad : {"(constraint quantum_gap value)", "(layer WRONG) (constraint track_width (min 2mm))"}) {
        DruEngineConfig cfg;
        cfg.raw_dru_text = rule("good", constraint("track_width", "min")) + rule("bad", bad);
        const auto eng = DruRuleEngine::compile(read_kicad_pcb(SmallBoard().pcb), {}, cfg);
        REQUIRE(eng.ok());
        WidthQuery query;
        query.net_idx = 1;
        query.layer_idx = 0;
        CHECK(eng.query_track_width(query).source_name == "good");
        CHECK_THAT(analyze(cfg.raw_dru_text, routing).ignored.at(0), ContainsSubstring("bad"));
    }
    r = analyze("(rule \"none\" (condition \"A.Type == 'Via'\"))", routing);
    CHECK(r.ignored == std::vector<std::string>{"rule 'none' (line 1): the rule has no constraint"});

    r = analyze("(version 1)\n(rule \"open\" (constraint", routing);
    CHECK_FALSE(r.file_error.empty());
    CHECK_FALSE(r.empty());
    REQUIRE(r.ignored.size() == 1);
    CHECK_THAT(r.ignored[0], ContainsSubstring("the rule file cannot be read"));
    CHECK(analyze("", routing).empty());
    CHECK(analyze(" \n", routing).empty());
    CHECK(analyze("(version 1)\n", routing).empty());
}

TEST_CASE("KiCad rules: a rule without a net and a disabled rule are not ignored rules", "[kicad_rules]") {
    const auto routing = job({R});
    auto r = analyze(rule("dead", "(constraint clearance (min 1mm))", "(condition \"A.NetName == 'NO_NET'\")"), routing);
    CHECK(r.rules.at(0).matches_no_net);
    CHECK(at(r, R).state == RuleState::Applied);
    CHECK(r.ignored.empty());
    CHECK(r.notes == std::vector<std::string>{"rule 'dead' (line 1): the condition matches no net of this board"});
    // Rejecting the first layer must not attach the second rule's selector to the first rule.
    for (const std::string layer : {"(layer)", "(layer \"outer\")"}) {
        r = analyze(rule("invalid", constraint("clearance", "min"), layer) +
                    rule("dead", constraint("clearance", "min"), "(condition \"A.NetName == 'NO_NET'\")"), routing);
        CHECK_FALSE(r.rules.at(0).matches_no_net);
        CHECK(r.rules.at(1).matches_no_net);
    }
    r = analyze(rule("one", "(constraint clearance (min 1mm))", "(condition \"A.NetName == 'NO_NET' || A.NetName == 'SIG_A'\")"),
                routing);
    CHECK_FALSE(r.rules.at(0).matches_no_net);
    CHECK(r.notes.empty());
    r = analyze(rule("off", "(constraint length (max 1mm))", "(severity ignore)"), routing);
    CHECK(r.rules.at(0).disabled);
    CHECK(r.ignored.empty());
    CHECK(r.notes.empty());
}

TEST_CASE("KiCad rules: a layer clause that selects no copper layer", "[kicad_rules][cli]") {
    const KiCadPcb four = read_kicad_pcb(SmallBoard().pcb), two = read_kicad_pcb(two_layer_pcb());
    REQUIRE(four.copper_layer_names().size() == 4);
    REQUIRE(two.copper_layer_names().size() == 2);
    auto with = [](const std::string& layer, const KiCadPcb& pcb, const std::string& con = "(constraint clearance (min 1mm))",
                   const std::string& more = "") {
        return analyze_kicad_rules(rule("r", con, "(layer " + layer + ") " + more), pcb, {}, job({R}));
    };
    SECTION("a name that KiCad does not have") {
        for (const std::string layer : {"\"NoSuchLayer\"", "\"In99.Cu\"", "\"f.silks\"", "\"no*\""}) {
            INFO(layer);
            const std::string name = layer.substr(1, layer.size() - 2);
            const auto r = with(layer, four);
            CHECK(at(r, R).state == RuleState::Ignored);
            CHECK(at(r, R).reason == "the layer does not exist");
            CHECK_FALSE(r.rules[0].matches_no_layer);
            CHECK(r.ignored == std::vector<std::string>{
                                   "rule 'r' (line 1): KiCad 10 and this board have no layer with the name '" + name +
                                   "', and KiCad refuses a rule file that contains it; routing ignored clearance: the layer "
                                   "does not exist"});
            CHECK(r.notes.empty());
        }
    }
    SECTION("a layer that the board does not have, or that is not copper") {
        for (const std::string layer : {"inner", "\"In3.Cu\"", "\"F.SilkS\"", "\"F.Silkscreen\"", "\"User.45\"", "\"*.Mask\""}) {
            INFO(layer);
            const auto r = with(layer, two);
            CHECK(at(r, R).state == RuleState::Applied);
            CHECK(r.rules[0].matches_no_layer);
            CHECK(r.rules[0].layer_error.empty());
            CHECK(r.ignored.empty());
            CHECK(r.notes == std::vector<std::string>{"rule 'r' (line 1): the layer clause '" + r.rules[0].layer +
                                                      "' selects no copper layer of this board"});
            CHECK_THAT(r.to_json(), ContainsSubstring("\"layer_error\": \"\", \"matches_no_layer\": true"));
        }
    }
    SECTION("a layer of the board") {
        for (const std::string layer : {"outer", "\"F.Cu\"", "F.Cu", "\"*.Cu\"", "\"F.*\""}) {
            INFO(layer);
            const auto r = with(layer, two);
            CHECK(at(r, R).state == RuleState::Applied);
            CHECK_FALSE(r.rules[0].matches_no_layer);
            CHECK(r.ignored.empty());
            CHECK(r.notes.empty());
        }
        CHECK(with("inner", four).notes.empty());
        CHECK(with("\"In2.Cu\"", four).notes.empty());
    }
    SECTION("each inner layer name of KiCad") {
        for (int i = 3; i <= 62; ++i) {
            INFO(i);
            CHECK(with("\"In" + std::to_string(i) + ".Cu\"", four).rules[0].matches_no_layer);
        }
        CHECK_FALSE(with("\"In63.Cu\"", four).rules[0].layer_error.empty());
    }
    SECTION("invalid names never select copper") {
        for (const std::string clause : {"(layer \"all\")", "(layer \"f.cu\")", "(layer \"outer\")", "(layer OUTER)",
                                         "(layer outer_layers)", "(layer inner_layers)", "(layer \"*.cu\")", "(layer \" F.Cu\")", "(layer)"}) {
            INFO(clause);
            const std::string dru = rule("r", "(constraint clearance (min 1mm))", clause);
            const auto r = analyze_kicad_rules(dru + dru, four, {}, job({R}));
            CHECK(r.rules[0].constraints[0].stages[static_cast<std::size_t>(R)].state == RuleState::Ignored);
            CHECK(r.ignored.size() == 2);
            DruEngineConfig cfg;
            cfg.raw_dru_text = rule("bad", constraint("track_width", "min"), clause);
            const auto eng = DruRuleEngine::compile(four, {}, cfg);
            WidthQuery q;
            q.net_idx = 1;
            for (q.layer_idx = 0; q.layer_idx < 4; ++q.layer_idx)
                CHECK(eng.query_track_width(q).source_name != "bad");
        }
        // `outer` and `inner` are keywords. KiCad does not compare them with a wildcard.
        for (const std::string layer : {"out*", "\"inn*\"", "\"o*\""}) {
            INFO(layer);
            CHECK_FALSE(with(layer, four).rules[0].matches_no_layer);
            CHECK(with(layer, four).ignored.size() == 1);
        }
    }
    SECTION("a board without a layer table has the two layers of the engine") {
        CHECK(with("\"F.Cu\"", KiCadPcb{}).notes.empty());
        CHECK(with("inner", KiCadPcb{}).rules[0].matches_no_layer);
    }
    SECTION("the layer names of the board") {
        SmallBoard b;
        auto name = [&](const std::string& from, const std::string& to) {
            const auto at = b.pcb.find(from);
            REQUIRE(at != std::string::npos);
            b.pcb.replace(at, from.size(), to);
        };
        name("(1 \"In1.Cu\" signal)", "(1 \"In1.Cu\" signal \"GND\")\n    (39 \"User.1\" user \"Assembly\")\n"
                                    "    (45 \"User.4\" user \"Front parts\")");
        const KiCadPcb named = read_kicad_pcb(b.pcb);
        for (const std::string layer : {"GND", "G*"}) {
            INFO(layer);
            auto r = with("\"" + layer + "\"", named);
            CHECK(at(r, R).state == RuleState::Applied);
            CHECK(r.ignored.empty());
            for (const auto& clause : {"(layer \"" + layer + "\")", "(condition \"A.Layer == '" + layer + "'\")"}) {
                DruEngineConfig cfg;
                cfg.raw_dru_text = rule("alias", constraint("track_width", "min"), clause);
                const auto eng = DruRuleEngine::compile(named, {}, cfg);
                REQUIRE(eng.ok());
                WidthQuery q;
                q.net_idx = 1;
                for (q.layer_idx = 0; q.layer_idx < 4; ++q.layer_idx)
                    CHECK((eng.query_track_width(q).source_name == "alias") == (q.layer_idx == 1));
            }
            r = with("\"" + layer + "\"", four);
            CHECK(at(r, R).reason == "the layer does not exist");
        }
        CHECK(at(with("\"gnd\"", named), R).reason == "the layer does not exist");
        CHECK(at(with("\"gnd\"", four), R).reason == "the layer does not exist");
        CHECK(with("\"Assembly\"", named).rules[0].matches_no_layer);
        CHECK(with("\"Assembly\"", named).ignored.empty());
        CHECK(at(with("\"Assembly\"", four), R).reason == "the layer does not exist");
        // The name of the board replaces the name that KiCad shows, but not the name in the file.
        KiCadPcb legend = named;
        legend.layers.back().canonical_name = "F.SilkS";
        legend.layers.back().user_name = "Legend";
        CHECK(with("\"Legend\"", legend).rules[0].matches_no_layer);
        CHECK(with("\"F.SilkS\"", legend).rules[0].matches_no_layer);
        CHECK(at(with("\"F.Silkscreen\"", legend), R).reason == "the layer does not exist");
        // `F*` is F.Cu for the engine. For KiCad, it is also a copper layer with the name FAST.
        CHECK(at(with("\"F*\"", named), R).state == RuleState::Applied);
        KiCadPcb fast = named;
        for (auto& l : fast.layers)
            if (l.canonical_name == "In2.Cu") l.user_name = "FAST";
        CHECK(at(with("\"F*\"", fast), R).state == RuleState::Applied);

        auto args = kAuditArgs;
        args.emplace_back("--stop-on-ignored-rule");
        const std::string con = "(constraint clearance (min 0.1mm))";
        const Run other = run(b, rule("r", con, "(layer \"Assembly\")"), args, "r.json");
        CHECK(other.code != kExitError);
        CHECK_FALSE(other.copper.empty());
        CHECK_THAT(other.err, ContainsSubstring("the layer clause 'Assembly' selects no copper layer of this board"));
        const Run copper = run(b, rule("r", con, "(layer \"GND\")"), args, "r.json");
        CHECK(copper.code != kExitError);
        CHECK_FALSE(copper.copper.empty());
    }
    SECTION("no note for a rule that does not concern the job") {
        const auto r = with("inner", two, "(constraint courtyard_clearance (min 1mm))");
        CHECK(r.rules[0].matches_no_layer);
        CHECK(r.notes == std::vector<std::string>{"these types concern a stage that this job does not run: "
                                                  "courtyard_clearance (1)"});
    }
    SECTION("the note does not hide a part of the rule that is not read") {
        auto r = with("inner", two, "(constraint hole_size (min 1mm))");
        CHECK(r.ignored.size() == 1);
        CHECK(r.notes.empty());
        r = with("inner", two, "(constraint clearance (min 1mm))", "(condition \"A.hasComponentClass('HV')\")");
        CHECK(r.ignored.size() == 1);
        CHECK(r.notes.empty());
        r = with("inner", two, "(constraint clearance (min 1mm))", "(condition \"A.NetName == 'NO_NET'\")");
        CHECK(r.ignored.empty());
        CHECK(r.notes.size() == 2);
    }
    SECTION("the engine uses the same layers") {
        const auto layers = four.copper_layer_names();
        CHECK(dru_layer_mask("", layers) == 0b1111);
        CHECK(dru_layer_mask("*.Cu", layers) == 0b1111);
        CHECK(dru_layer_mask("all", layers) == 0);
        CHECK(dru_layer_mask("outer", layers) == 0b1001);
        CHECK(dru_layer_mask("inner", layers) == 0b0110);
        CHECK(dru_layer_mask("inner", two.copper_layer_names()) == 0);
        CHECK(dru_layer_mask("In2.Cu", layers) == 0b0100);
        CHECK(dru_layer_mask("B.*", layers) == 0b1000);
        CHECK(dru_layer_mask("NoSuchLayer", layers) == 0);
    }
    SECTION("one rule file for boards with two and four layers does not stop a job") {
        SmallBoard b;
        b.pcb = two_layer_pcb();
        auto args = kAuditArgs;
        args.emplace_back("--stop-on-ignored-rule");
        Run r = run(b, rule("r", "(constraint clearance (min 0.1mm))", "(layer inner)"), args, "r.json");
        INFO(r.err);
        CHECK_THAT(r.err, ContainsSubstring("note: rule 'r' (line 1): the layer clause 'inner' selects no copper layer"));
        CHECK_THAT(r.copper, ContainsSubstring("\"matches_no_layer\": true"));
        r = run(b, rule("r", "(constraint clearance (min 0.1mm))", "(layer \"NoSuchLayer\")"), args, "r.json");
        CHECK(r.code == kExitError);
        CHECK(r.copper.empty());
    }
}

TEST_CASE("KiCad rules: a rule file that cannot be read stops the job", "[kicad_rules][cli]") {
    const SmallBoard b;
    const std::vector<std::string> lengths = {"--match-lengths", "@b.kicad_pcb", "--output", "@o.kicad_pcb"};
    const std::vector<std::string> pair = {"--input", "@b.kicad_pcb", "--inspect-diff-pair", "SIG", "--report", "@r.json"};
    const std::vector<std::string> cross = {"--input", "@b.kicad_pcb", "--cross-format-report", "@r.json"};
    auto reuse = kPlaceArgs;
    reuse.erase(std::find(reuse.begin(), reuse.end(), "--place"), std::find(reuse.begin(), reuse.end(), "--pcb-out"));
    reuse.insert(reuse.end(), {"--reuse-layout", "@b.kicad_pcb"});
    for (const auto& base : {kPlaceArgs, kRouteArgs, kAuditArgs, lengths, pair, cross, reuse}) {
        for (const bool stop : {false, true}) {
            const bool native = base == kPlaceArgs || base == kRouteArgs || base == kAuditArgs;
            if (stop && !native) continue;
            auto args = base;
            if (stop) args.emplace_back("--stop-on-ignored-rule");
            const Run r = run(b, kDirectory, args, has(args, "--output") && native ? "o.ses" : "o.kicad_pcb");
            INFO(args[0] << " " << args[2] << ": " << r.err);
            CHECK(r.code == kExitError);
            CHECK(r.copper.empty());
            CHECK_THAT(r.err, ContainsSubstring("error: "));
            CHECK_THAT(r.err, ContainsSubstring("b.kicad_dru'"));
            // `--report` holds the error. The other reports do not exist.
            CHECK((r.report.empty() || r.report.find("b.kicad_dru") != std::string::npos));
        }
    }
#ifndef _WIN32
    // An ordinary file without read permission. The administrator can read it, so there is no fault then.
    {
        const TempDir locked;
        locked.write("b.kicad_dru", "(version 1)\n");
        fs::permissions(locked.path / "b.kicad_dru", fs::perms::none);
        if (!std::ifstream(locked.path / "b.kicad_dru")) {
            CHECK_THROWS_WITH(load_companion_dru_text(locked.at("b.kicad_pcb")), ContainsSubstring("cannot open '"));
            CHECK_THROWS_WITH(load_kicad_design_rules(locked.at("b.kicad_pcb")), ContainsSubstring("cannot open '"));
        }
    }
#endif
    const TempDir dir;
    const std::string board = dir.at("b.kicad_pcb");
    CHECK(load_companion_dru_text(board).empty());  // no rule file
    CHECK(load_kicad_design_rules(board).custom_rules.empty());
    {
        const TempDir unreadable;
        fs::create_directory(unreadable.path / "b.kicad_pro");
        CHECK_THROWS_WITH(load_kicad_design_rules(unreadable.at("b.kicad_pcb")),
                          ContainsSubstring("b.kicad_pro") && ContainsSubstring("directory"));
        unreadable.write("b.kicad_pcb", b.pcb);
        std::ostringstream out, err;
        CHECK(run_cli({"--pcb-in", unreadable.at("b.kicad_pcb"), "--audit-board"}, out, err) == kExitError);
        CHECK_THAT(err.str(), ContainsSubstring("b.kicad_pro"));
    }
    fs::create_directory(dir.path / "b.kicad_dru");
    CHECK_THROWS_WITH(load_companion_dru_text(board), ContainsSubstring("cannot read '") && ContainsSubstring("directory"));
    CHECK_THROWS_WITH(load_kicad_design_rules(board), ContainsSubstring("cannot read '"));
}

TEST_CASE("KiCad rules: a clause with a list or without a text does not stop the program", "[kicad_rules][cli]") {
    const SmallBoard gaps = near_parts(), b;
    const KiCadPcb pcb = read_kicad_pcb(gaps.pcb);
    const std::string cons = "(constraint clearance (min 0.2mm)) (constraint courtyard_clearance (min 1mm))";
    for (const std::string head : {"layer", "condition", "severity"}) {
        const std::string clause = "it cannot read the " + head + " clause, and uses the rule without this clause";
        for (const std::string value : {" (x)", " (F.Cu)", " ()"}) {
            const std::string dru = "(version 1)\n(rule \"r\" (" + head + value + ") " + cons + ")";
            INFO(dru);
            for (const RuleStage stage : {P, R, A}) {
                const auto r = analyze_kicad_rules(dru, pcb, {}, job({stage}));
                CHECK(r.file_error.empty());
                REQUIRE(r.rules.size() == 1);
                for (const auto& con : r.rules[0].constraints)
                    CHECK(con.stages[static_cast<std::size_t>(stage)].state != RuleState::Applied);
                REQUIRE(r.ignored.size() == 1);
                CHECK_THAT(r.ignored[0], ContainsSubstring(stage == P && head == "severity" ? "severity ''" : clause));
                REQUIRE_FALSE(r.notes.empty());
                CHECK(r.notes.back() ==
                      "KiCad 10 refuses a rule file that contains two layer clauses in one rule, or a layer, condition or "
                      "severity clause without a text: rule 'r' (line 2)");
            }
        }
        // A clause without a text gives no condition and no limit, so the reader of the rule engine loses nothing.
        const auto empty = analyze_kicad_rules("(rule r (" + head + ") (constraint track_width (min 0.2mm)))", pcb, {}, job({R}));
        if (head == "layer") {
            CHECK(at(empty, R).state == RuleState::Ignored);
            CHECK_THAT(empty.ignored.at(0), ContainsSubstring("the layer does not exist"));
        } else {
            CHECK(at(empty, R).state == RuleState::Applied);
            CHECK_THAT(empty.notes.at(0), ContainsSubstring("without a text: rule 'r'"));
        }
        // Each native job completes and names the rule.
        const std::string dru = "(version 1)\n(rule \"r\" (" + head + " (x)) " + cons + ")";
        for (const auto& args : {kPlaceArgs, kAuditArgs, kRouteArgs}) {
            const Run r = run(args == kRouteArgs ? b : gaps, dru, args, "o.kicad_pcb");
            INFO(args[2] << ": " << r.err);
            CHECK(r.code != kExitUsage);
            CHECK_THAT(r.err, ContainsSubstring("warning: rule 'r' (line 2): "));
            CHECK_THAT(r.report, ContainsSubstring("\"kicad_rules\""));
        }
    }
    // No reader can use a file with a list in place of the name of a rule. Each job stops with an error.
    for (const std::string dru : {"(version 1) (rule (constraint clearance (min 0.2mm)))", "(rule (x) (constraint clearance (min 0.2mm)))",
                                  "(rule ())"}) {
        INFO(dru);
        const auto r = analyze_kicad_rules(dru, pcb, {}, job({A}));
        CHECK(r.rules.empty());
        CHECK_THAT(r.file_error, ContainsSubstring("should be an atom"));
        CHECK(r.ignored.size() == 1);
        for (const auto& args : {kPlaceArgs, kAuditArgs, kRouteArgs}) {
            const Run stopped = run(args == kRouteArgs ? b : gaps, dru, args, has(args, "--output") ? "o.ses" : "o.kicad_pcb");
            CHECK(stopped.code == kExitError);
            CHECK(stopped.copper.empty());
            CHECK_THAT(stopped.err, ContainsSubstring("error: ") && ContainsSubstring("should be an atom"));
        }
    }
}

TEST_CASE("KiCad rules: a rule with two clauses of the same type", "[kicad_rules]") {
    // KiCad 10.0.9 refuses two layer clauses. It uses the last condition and the last severity.
    const KiCadPcb pcb = read_kicad_pcb(near_parts().pcb);
    auto with = [&](const std::string& clauses, const std::string& type, RuleStage stage) {
        return analyze_kicad_rules("(rule r " + clauses + " (constraint " + type + " (min 1mm)))", pcb, {}, job({stage}));
    };
    using Lines = std::vector<std::string>;
    const std::string yard = "courtyard_clearance", width = "track_width", head = "rule 'r' (line 1): ";
    const Lines refused = {"KiCad 10 refuses a rule file that contains two layer clauses in one rule, or a layer, condition or "
                           "severity clause without a text: rule 'r' (line 1)"};
    SECTION("layer") {
        auto r = with("(layer \"F.Cu\") (layer \"B.Cu\")", yard, A);
        CHECK(r.ignored == Lines{head + "audit ignored courtyard_clearance: it uses only the last layer clause, but KiCad permits "
                                        "only one; the rule then applies to no two courtyards"});
        CHECK(r.notes == refused);
        CHECK(r.rules[0].layer == "B.Cu");
        r = with("(layer \"B.Cu\") (layer \"F.Cu\")", yard, A);
        CHECK(at(r, A).state == RuleState::AppliedInPart);
        CHECK(r.notes == refused);
        // Two equal clauses are also two clauses.
        CHECK(at(with("(layer \"F.Cu\") (layer \"F.Cu\")", yard, A), A).state == RuleState::AppliedInPart);
        r = with("(layer \"F.Cu\") (layer \"B.Cu\")", width, R);
        CHECK(r.ignored == Lines{head + "routing applied track_width in part: it uses only the first layer clause, but KiCad "
                                        "permits only one"});
        CHECK(r.notes == refused);
        // Each reader has its own clause: the name that does not exist has an effect only on one of them.
        CHECK(at(with("(layer \"F.Nothing\") (layer \"F.Cu\")", yard, A), A).state == RuleState::AppliedInPart);
        CHECK(at(with("(layer \"F.Nothing\") (layer \"F.Cu\")", width, R), R).reason == "the layer does not exist");
        CHECK(at(with("(layer \"F.Cu\") (layer \"F.Nothing\")", yard, A), A).reason == "the layer does not exist");
        CHECK(at(with("(layer \"F.Cu\") (layer \"F.Nothing\")", width, R), R).state == RuleState::AppliedInPart);
    }
    SECTION("condition") {
        const std::string two = "(condition \"A.NetName == 'N'\") (condition \"A.Type == 'Footprint'\")";
        const auto r = with(two, yard, A);
        CHECK(at(r, A).state == RuleState::Applied);
        CHECK(r.ignored.empty());
        CHECK(r.notes.empty());
        CHECK(r.rules[0].condition == "A.Type == 'Footprint'");
        CHECK(with(two, width, R).ignored == Lines{head + "routing applied track_width in part: it uses only the first condition "
                                                          "clause, but KiCad uses the last one"});
        CHECK(at(with("(condition \"A.Type == 'Track'\") (condition \"A.Type == 'Track'\")", width, R), R).state == RuleState::Applied);
    }
    SECTION("one of the two clauses has a list") {
        const std::string list = "(condition (x)) ", text = "(condition \"A.Reference == 'R1'\") ";
        CHECK(at(with(list + text, yard, A), A).state == RuleState::Applied);
        CHECK_THAT(at(with(text + list, yard, A), A).reason, ContainsSubstring("it cannot read the condition clause"));
        CHECK_THAT(at(with(list + text, width, R), R).reason, ContainsSubstring("it cannot read the condition clause"));
        CHECK_THAT(at(with(text + list, width, R), R).reason, ContainsSubstring("it uses only the first condition clause"));
    }
    SECTION("severity") {
        const std::string on_off = "(severity error) (severity ignore)", off_on = "(severity ignore) (severity error)";
        CHECK(with(on_off, yard, A).ignored.empty());
        CHECK(with(on_off, yard, A).rules[0].disabled);
        CHECK(with(off_on, yard, A).ignored.empty());
        // The rule engine applies a rule that KiCad does not check, and the opposite.
        CHECK(with(on_off, width, R).ignored == Lines{head + "routing applied track_width in part: it uses only the first severity "
                                                             "clause, but KiCad uses the last one"});
        CHECK(with(off_on, width, R).ignored ==
              Lines{head + "routing ignored track_width: it uses the first severity clause, which is ignore"});
        CHECK_FALSE(with(off_on, width, R).rules[0].disabled);
        // The readers of the two stages agree with the report.
        for (const auto& [clauses, engine] : std::map<std::string, bool>{{on_off, true}, {off_on, false}}) {
            DruEngineConfig cfg;
            cfg.raw_dru_text = "(rule r " + clauses + " (constraint track_width (min 1mm)))";
            const auto width_of = [&](const DruEngineConfig& c) {
                WidthQuery q;
                q.net_idx = 1;
                q.layer_idx = 0;
                return DruRuleEngine::compile(pcb, {}, c).query_track_width(q).min_um;
            };
            CHECK((width_of(cfg) != width_of({})) == engine);
        }
    }
}

TEST_CASE("KiCad rules: a note names the types that KiCad does not have", "[kicad_rules]") {
    const std::string dru = rule("a", constraint("via_drill", "min")) + rule("b", constraint("via_drill", "min")) +
                            rule("c", constraint("via_span", "layers"));
    const auto r = analyze(dru, job({R}));
    CHECK(r.ignored.empty());  // routing applies them
    CHECK(r.notes == std::vector<std::string>{"KiCad 10 does not have these types and refuses a rule file that contains "
                                              "them: via_drill (2), via_span (1)"});
    CHECK(r.rules[0].constraints[0].stages[static_cast<std::size_t>(R)].state == RuleState::Applied);
    CHECK_THAT(analyze(rule("a", constraint("uncoupled_length", "max"), "(severity ignore)"), job({A})).notes.at(0),
               ContainsSubstring("uncoupled_length (1)"));
}

TEST_CASE("KiCad rules: the rule files of real boards have a warning for each rule without an effect", "[kicad_rules]") {
    const fs::path root(KR_SOURCE_DIR), large = root / "bench" / "corpus" / "large";
    // The first file is from a KiCad 10 demo board.
    for (const auto& path : {large / "jetson-agx-thor-baseboard" / "jetson-agx-thor-baseboard.kicad_dru",
                             large / "kintex-410t-devboard" / "k410t-devboard.kicad_dru",
                             large / "polarfire-som" / "polarfire-som.kicad_dru",
                             large / "rdimm-ddr4-tester" / "data-center-rdimm-ddr4-tester.kicad_dru",
                             large / "rdimm-ddr5-tester" / "data-center-rdimm-ddr5-tester.kicad_dru",
                             root / "rules" / "pic_programmer-rules.kicad_dru"}) {
        const std::string dru = slurp(path);
        REQUIRE_FALSE(dru.empty());
        for (const RuleStage stage : {P, R, A}) {
            const auto k = static_cast<std::size_t>(stage);
            const auto report = analyze(dru, job({stage}));
            CHECK(report.file_error.empty());
            CHECK_FALSE(report.rules.empty());
            for (const auto& r : report.rules) {
                INFO(path.filename().string() << " " << r.name);
                if (r.disabled) continue;
                const bool ignored = std::any_of(r.constraints.begin(), r.constraints.end(), [&](const auto& c) {
                    return c.concerns[k] && c.stages[k].state != RuleState::Applied;
                });
                const std::string head = "rule '" + r.name + "' (line " + std::to_string(r.line) + "): ";
                CHECK(std::count_if(report.ignored.begin(), report.ignored.end(),
                                    [&](const auto& l) { return l.starts_with(head); }) == (ignored ? 1 : 0));
            }
        }
    }
}

TEST_CASE("KiCad rules: the state of a gap rule agrees with the reader of the gap rules", "[kicad_rules]") {
    // R1 and R2 have a gap of 0.5 mm. The class, the group and the sheet are those of R1.
    const std::string r1 = "(component_classes (class \"HV\")) (sheetname \"/power/\")";
    const SmallBoard b = gap_board({{"R1", 10, 10, r1}, {"R2", 12.5, 10}, {"C1", 40, 40}}, "",
                                   "(group \"GR\" (uuid \"g1\") (members \"u-R1\"))\n");
    const KiCadPcb pcb = read_kicad_pcb(b.pcb);
    const std::string yard = "courtyard_clearance", phys = "physical_clearance";
    enum class Reader { Yes, No, Unknown };
    // The state of the audit, the state of placement, and what the check of the board says.
    struct Case {
        std::string type, min, condition, more;
        RuleState audit, placement;
        Reader reader;
    };
    constexpr RuleState full = RuleState::Applied, part = RuleState::AppliedInPart, none = RuleState::Ignored;
    const std::vector<Case> cases = {
        {yard, "1mm", "", "", full, full, Reader::Yes},
        {yard, "1mm", "A.hasComponentClass('HV')", "", full, full, Reader::Yes},
        {yard, "1mm", "A.memberOfGroup('GR')", "", full, full, Reader::Yes},
        {yard, "1mm", "A.memberOfSheet('/power/')", "", full, full, Reader::Yes},
        {yard, "1mm", "A.Reference == 'R1' && B.Reference == 'R2'", "", full, full, Reader::Yes},
        {yard, "1mm", "A.hasComponentClass('LV')", "", full, full, Reader::No},
        {yard, "-1mm", "", "", full, full, Reader::No},
        {yard, "40mil", "", "", full, full, Reader::Yes},
        {yard, "1mm", "", "(layer \"F.Cu\")", full, full, Reader::Yes},
        {yard, "1mm", "", "(layer outer)", full, full, Reader::Yes},
        {yard, "1mm", "", "(layer inner)", full, full, Reader::No},
        // The reader has no result for a part of the pairs, or for each pair.
        {yard, "1mm", "A.Orientation == 0 deg", "", none, part, Reader::Unknown},
        {yard, "1mm", "A.Orientation == '0'", "", none, part, Reader::Unknown},
        {yard, "1mm", "A.Reference == 'R1' && A.Locked == 'x'", "", none, part, Reader::Unknown},
        {yard, "1mm", "A.Reference == 'C1' || A.Locked == 'x'", "", part, part, Reader::Unknown},
        // The reader refuses the value or the rule.
        {yard, "1", "", "", none, none, Reader::Unknown},
        {yard, "0.5mm + 0.5mm", "", "", none, none, Reader::Unknown},
        {yard, "1mm", "", "(severity fatal)", none, none, Reader::Unknown},
        // It compares only courtyards.
        {phys, "1mm", "", "", part, part, Reader::Yes},
        {phys, "1mm", "", "(layer \"F.CrtYd\")", part, part, Reader::Yes},
        {phys, "1mm", "", "(layer \"F.Cu\")", none, none, Reader::No},
        {phys, "1mm", "A.Type == 'Pad'", "", none, none, Reader::No},
        {phys, "1mm", "", "(layer outer)", none, part, Reader::Unknown},
        {phys, "9mm", "B.Layer == 'Edge.Cuts'", "", part, part, Reader::Yes},
    };
    for (const auto& c : cases) {
        const std::string dru = "(rule r " + c.more + " (constraint " + c.type + " (min \"" + c.min + "\"))" +
                                (c.condition.empty() ? "" : " (condition \"" + c.condition + "\")") + ")";
        INFO(dru);
        KiCadDesignRules rules;
        rules.placement_rules = parse_placement_rules(dru);
        const auto findings = audit_placement_rules(pcb, rules).findings;
        const bool unknown = std::any_of(findings.begin(), findings.end(), [](const auto& f) {
            return f.kind == PlacementViolationKind::RuleNotEvaluated;
        });
        CHECK((unknown ? Reader::Unknown : findings.empty() ? Reader::No : Reader::Yes) == c.reader);

        const auto audit = analyze_kicad_rules(dru, pcb, {}, job({A})), place = analyze_kicad_rules(dru, pcb, {}, job({P}));
        const auto &audited = at(audit, A), &placed = at(place, P);
        INFO(audited.reason << " | " << placed.reason);
        CHECK(audited.state == c.audit);
        CHECK(placed.state == c.placement);
        CHECK(audit.ignored.size() == (c.audit == full ? 0U : 1U));
        CHECK(place.ignored.size() == (c.placement == full ? 0U : 1U));
        CHECK(audited.reason.empty() == (c.audit == full));
        CHECK(audited.ignored_arguments == (c.audit == none ? std::vector<std::string>{"min"} : std::vector<std::string>{}));
        // The reader of the gap rules has other limits than the rule engine.
        CHECK(audit.rules[0].condition_error.empty());
        CHECK(audit.rules[0].layer_error.empty());
        for (const auto& line : audit.ignored) CHECK(line.find("does not use this type") == std::string::npos);
        for (const auto& line : audit.notes) CHECK(line.find("selects no copper layer") == std::string::npos);
    }
}

TEST_CASE("KiCad rules: the reasons and the notes of a gap rule", "[kicad_rules]") {
    const KiCadPcb pcb = read_kicad_pcb(near_parts().pcb);
    auto with = [&](const std::string& dru, const RuleJob& j, const KiCadDesignRules& rules = {}) {
        return analyze_kicad_rules(dru, pcb, rules, j);
    };
    using Lines = std::vector<std::string>;
    const std::string only_yards = "it compares only courtyards with courtyards and with Edge.Cuts";
    SECTION("a condition without a result") {
        const std::string dru = rule("r", "(constraint courtyard_clearance (min 1mm)) (condition \"A.Locked == 'x'\")");
        CHECK(with(dru, job({P})).ignored ==
              Lines{"rule 'r' (line 1): placement applied courtyard_clearance in part: it cannot evaluate the condition for "
                    "each pair of items, and then keeps the largest gap that is possible"});
        CHECK(with(dru, job({A})).ignored ==
              Lines{"rule 'r' (line 1): audit ignored courtyard_clearance: it cannot evaluate the condition for each pair of "
                    "items, and then gives rule_not_evaluated if the result can change"});
    }
    SECTION("a class that the project gives to a part") {
        const std::string dru = rule("r", "(constraint courtyard_clearance (min 1mm)) (condition \"A.hasComponentClass('HV')\")");
        CHECK(at(with(dru, job({A})), A).state == RuleState::Applied);
        KiCadDesignRules project;
        project.project_component_classes = {"HV"};
        CHECK(at(with(dru, job({A}), project), A).state == RuleState::Ignored);
        project.project_component_classes = {"LV"};
        CHECK(at(with(dru, job({A}), project), A).state == RuleState::Applied);
        project.sheet_component_classes = true;
        CHECK(at(with(dru, job({A}), project), A).state == RuleState::Ignored);
    }
    SECTION("the objects of physical_clearance") {
        CHECK(with(rule("r", constraint("physical_clearance", "min")), job({P})).ignored ==
              Lines{"rule 'r' (line 1): placement applied physical_clearance in part: " + only_yards});
        CHECK(with(rule("r", constraint("physical_clearance", "min") + " (condition \"A.Type == 'Pad'\")"), job({A})).ignored ==
              Lines{"rule 'r' (line 1): audit ignored physical_clearance: " + only_yards +
                    ", and the rule applies to none of them"});
        CHECK(with(rule("r", constraint("physical_clearance", "min")), job({R})).ignored ==
              Lines{"rule 'r' (line 1): routing ignored physical_clearance: it does not use this type"});
    }
    SECTION("severity ignore") {
        // The rule permits the gap that the first rule refuses. It is not an ignored rule.
        const std::string first = rule("first", constraint("courtyard_clearance", "min"));
        auto second = [&](const std::string& more) {
            return with(first + rule("off", constraint("courtyard_clearance", "min") + more, "(severity ignore)"), job({A}));
        };
        auto r = second("");
        CHECK(r.ignored.empty());
        CHECK(r.notes.empty());
        CHECK(r.rules[1].disabled);
        CHECK(r.rules[1].constraints[0].stages[2].state == RuleState::Applied);
        // The audit does not know if this rule permits the gap.
        r = second(" (condition \"A.Locked == 'x'\")");
        REQUIRE(r.ignored.size() == 1);
        CHECK_THAT(r.ignored[0], ContainsSubstring("rule 'off' (line 2): audit ignored courtyard_clearance: it cannot evaluate"));
        // KiCad refuses two layer clauses even when the rule has severity ignore.
        r = second(" (layer \"F.Cu\") (layer \"F.Cu\")");
        REQUIRE(r.ignored.size() == 1);
        CHECK_THAT(r.ignored[0], ContainsSubstring("it uses only the last layer clause"));
        // The other types and the objects without a courtyard have no line, as before.
        r = with(rule("off", constraint("physical_clearance", "min") + constraint("hole_size", "min"), "(severity ignore)"),
                 job({P, R, A}));
        CHECK(r.ignored.empty());
        CHECK(r.notes.empty());
    }
    SECTION("no min") {
        for (const std::string value : {"", " (max 1mm)", " (opt 1mm)"}) {
            const auto r = with(rule("r", "(constraint courtyard_clearance" + value + ")"), job({A}));
            INFO(value);
            CHECK(at(r, A).state == RuleState::Applied);
            CHECK(at(r, A).ignored_arguments.size() == (value.empty() ? 0U : 1U));
            CHECK(r.ignored.empty());
            CHECK(r.notes == Lines{"rule 'r' (line 1): courtyard_clearance has no min. As in KiCad, the min of the earlier rules "
                                   "stays, and this rule gives the severity"});
        }
    }
    SECTION("no pair of courtyards") {
        const std::string dru = rule("r", constraint("courtyard_clearance", "min") + " (condition \"A.NetClass == 'HV'\")");
        for (const auto& j : {job({P}), job({A})}) {
            const auto r = with(dru, j);
            CHECK(r.ignored.empty());
            CHECK(r.notes == Lines{"rule 'r' (line 1): courtyard_clearance applies to no two courtyards of this board"});
        }
        CHECK(with(dru, job({R})).notes ==
              Lines{"these types concern a stage that this job does not run: courtyard_clearance (1)"});
        // The back has no part, but the placer can move a part to it.
        const std::string back = rule("r", constraint("courtyard_clearance", "min"), "(layer \"B.Cu\")");
        CHECK(with(back, job({P})).notes.empty());
        CHECK(with(back, job({A})).notes.size() == 1);
    }
    SECTION("a mixed rule, and the number of the rule") {
        // The rule engine cannot read this condition, but the reader of the gap rules can.
        const auto r = with(rule("w", "(constraint track_width (min 0.2mm))") + rule("bad", "(constraint courtyard_clearance (min 1))") +
                                rule("mixed", "(constraint clearance (min 0.2mm)) (constraint courtyard_clearance (min 1mm)) "
                                              "(condition \"A.hasComponentClass('HV')\")") +
                                rule("last", constraint("courtyard_clearance", "min")) + rule("worse", "(constraint courtyard_clearance (min 2))"),
                            job({P, A}));
        REQUIRE(r.rules.size() == 5);
        CHECK(r.rules[1].constraints[0].stages[2].state == RuleState::Ignored);
        CHECK_THAT(r.rules[1].constraints[0].stages[2].reason,
                   ContainsSubstring("the value of courtyard_clearance is not a length with a unit"));
        CHECK(r.rules[2].constraints[0].stages[2].state == RuleState::Ignored);
        CHECK(r.rules[2].constraints[1].stages[2].state == RuleState::Applied);
        CHECK_THAT(r.rules[2].condition_error, ContainsSubstring("hasComponentClass"));
        CHECK(r.rules[3].constraints[0].stages[2].state == RuleState::Applied);
        CHECK(r.rules[4].constraints[0].stages[2].state == RuleState::Ignored);
        CHECK(std::none_of(r.ignored.begin(), r.ignored.end(), [](const auto& l) { return l.starts_with("rule 'last'"); }));
    }
    SECTION("the spelling of the type") {
        const auto r = with("(rule r (constraint Courtyard_Clearance (min 1mm)))", job({A}));
        CHECK_THAT(at(r, A).reason, ContainsSubstring("only in lower case"));
    }
}

TEST_CASE("KiCad rules: the layer clause of a gap rule", "[kicad_rules]") {
    // The board gives its own names to three layers. The reader does not read them.
    const KiCadPcb pcb = read_kicad_pcb(gap_board({{"R1", 10, 10}, {"R2", 12.5, 10}, {"Q1", 30, 30, "", "B"}, {"Q2", 32.5, 30, "", "B"}},
                                                  "(0 \"F.Cu\" signal \"TOP\") (2 \"B.Cu\" signal \"In the back\") "
                                                  "(25 \"Edge.Cuts\" user) (31 \"F.CrtYd\" user \"F.Keepaway\") (29 \"B.CrtYd\" user)")
                                            .pcb);
    auto with = [&](const std::string& type, const std::string& layer) {
        return analyze_kicad_rules(rule("r", constraint(type, "min"), "(layer " + layer + ")"), pcb, {}, job({A}));
    };
    const std::string yard = "courtyard_clearance", phys = "physical_clearance";
    // KiCad uses these names for a layer of the check.
    CHECK(at(with(yard, "\"TOP\""), A).state == RuleState::Ignored);
    CHECK_THAT(at(with(yard, "\"TOP\""), A).reason, ContainsSubstring("it cannot evaluate the layer clause"));
    CHECK(with(yard, "\"TOP\"").rules[0].layer_error.empty());  // this is the reason of the rule engine
    CHECK(at(with(yard, "\"In the back\""), A).reason == "it does not read this layer name");
    CHECK(at(with(yard, "\"In the back\""), A).state == RuleState::Ignored);
    CHECK_THAT(at(with(phys, "\"F.Keepaway\""), A).reason, ContainsSubstring("it does not read this layer name"));
    CHECK(at(with(phys, "\"F.Keepaway\""), A).state == RuleState::Ignored);
    CHECK_THAT(at(with(phys, "\"*.CrtYd\""), A).reason, !ContainsSubstring("layer name"));
    // KiCad has no such layer.
    for (const auto& type : {yard, phys}) {
        const auto r = with(type, "\"F.Nothing\"");
        CHECK(at(r, A).reason == "the layer does not exist");
        REQUIRE(r.ignored.size() == 1);
        CHECK_THAT(r.ignored[0], ContainsSubstring("KiCad refuses a rule file that contains it"));
    }
    // The reader compares the names without the case, but KiCad does not. It has no result for the back.
    auto r = with(yard, "\"f.cu\"");
    CHECK(at(r, A).state == RuleState::AppliedInPart);
    REQUIRE_FALSE(r.notes.empty());
    CHECK_THAT(r.notes.back(), ContainsSubstring("KiCad 10 does not accept these layer clauses"));
    r = with(phys, "\"f.crtyd\"");
    REQUIRE_FALSE(r.notes.empty());
    CHECK_THAT(r.notes.back(), ContainsSubstring("KiCad 10 does not accept these layer clauses"));
    CHECK(with(yard, "\"F.Cu\"").notes.empty());
    CHECK(with(yard, "\"F.Cu\"").ignored.empty());
}

TEST_CASE("KiCad rules: many silkscreen rules give one line and stay in the JSON", "[kicad_rules]") {
    std::string dru;
    for (int i = 0; i < 40; ++i) dru += rule("silk" + std::to_string(i), constraint("silk_clearance", "min"));
    dru += rule("width", constraint("track_width", "min"));
    dru += rule("hole \\\"1\\\"", constraint("physical_hole_clearance", "min"));
    const auto r = analyze(dru, job({P}));
    CHECK(r.ignored == std::vector<std::string>{
                           "rule 'hole \"1\"' (line 42): placement ignored physical_hole_clearance: it does not use this type"});
    CHECK(r.notes == std::vector<std::string>{
                         "no stage applies these types, which do not concern copper or placement: silk_clearance (40)",
                         "these types concern a stage that this job does not run: track_width (1)"});
    const std::string json = r.to_json();
    CHECK_THAT(json, ContainsSubstring("\"rule_count\": 42"));
    CHECK_THAT(json, ContainsSubstring("\"silk39\""));
    CHECK_THAT(json, ContainsSubstring("\"hole \\\"1\\\"\""));
}

TEST_CASE("KiCad rules: the reports name a rule that no stage applies", "[kicad_rules][cli]") {
    // The defect of item 351: neither report named the rule. The two stages apply the rule after it.
    const SmallBoard b = gap_board({{"R1", 10, 10}, {"R2", 20, 10}});
    const std::string dru =
        "(version 1)\n(rule hole_gap\n  (constraint physical_hole_clearance (min 1mm)))\n"
        "(rule yard (constraint courtyard_clearance (min 1mm)))\n";
    const std::string text = "rule 'hole_gap' (line 2): ";
    const Run place = run(b, dru, kPlaceArgs, "o.kicad_pcb");
    CHECK_THAT(place.err, ContainsSubstring("warning: " + text + "placement ignored physical_hole_clearance"));
    CHECK_THAT(place.report, ContainsSubstring(text));
    CHECK(place.err.find("rule 'yard'") == std::string::npos);
    auto html_args = kAuditArgs;
    html_args.insert(html_args.end(), {"--report-html", "@o.html"});
    const Run audit = run(b, dru, html_args, "o.html");
    CHECK_THAT(audit.err, ContainsSubstring("warning: " + text + "audit ignored physical_hole_clearance"));
    CHECK_THAT(audit.report, ContainsSubstring(text));
    CHECK(audit.err.find("rule 'yard'") == std::string::npos);
    CHECK_THAT(audit.copper, ContainsSubstring("audit ignored physical_hole_clearance"));

    const SmallBoard routed;
    const Run route = run(routed, "(rule hole (constraint hole_size (min 0.3mm)))", kRouteArgs, "o.ses");
    CHECK_THAT(route.err, ContainsSubstring("warning: rule 'hole' (line 1): routing applied hole_size in part"));
    CHECK_THAT(route.report, ContainsSubstring("\"kicad_rules\": {\"schema_version\": 1, \"job_stages\": [\"routing\"]"));
    CHECK(route.code == kExitOk);

    // A plan with a differential pair stage applies `diff_pair_gap`.
    for (const bool pairs : {false, true}) {
        RoutingPlan plan = make_default_autoroute_plan();
        plan.stages.insert(plan.stages.begin(),
                           PlanStage{"pairs", PlanStageKind::DiffPairs, pairs, true, false, DiffPairsStageParams{}});
        const TempDir plan_dir;
        plan_dir.write("plan.json", serialize_routing_plan_json(plan));
        auto with_plan = kRouteArgs;
        with_plan.insert(with_plan.end(), {"--plan", plan_dir.at("plan.json")});
        const Run r = run(routed, "(rule gap (constraint diff_pair_gap (opt 0.2mm)))", with_plan, "o.ses");
        INFO(r.err);
        CHECK((r.err.find("warning: rule 'gap'") == std::string::npos) == pairs);
    }
    SmallBoard bad_project = routed;
    bad_project.pro = "{";
    const Run bad = run(bad_project, "(rule w (constraint track_width (min 0.2mm)))", kRouteArgs, "o.ses");
    CHECK(bad.code == kExitError);
    CHECK_THAT(bad.err, ContainsSubstring("error: "));

    // Cross-format routing applies clearance and still identifies unsupported constraints.
    const TempDir cross;
    cross.write("b.kicad_pcb", routed.pcb);
    cross.write("b.kicad_pro", routed.pro);
    cross.write("b.kicad_dru", "(rule long (constraint length (max 9mm)))\n(rule gap (constraint clearance (min 0.2mm)))");
    std::ostringstream o, e;
    CHECK(run_cli({"--input", cross.at("b.kicad_pcb"), "--cross-format-report", "-", "--threads", "1"}, o, e) != kExitUsage);
    CHECK_THAT(e.str(), ContainsSubstring("warning: rule 'long' (line 1): routing ignored length: it does not use this type"));
    CHECK(e.str().find("routing ignored clearance") == std::string::npos);
    CHECK(o.str().find("ses.unsupported_constraint") == std::string::npos);
    cross.write("b.kicad_dru", "");
    const auto baseline = run_cross_format_pipeline(cross.at("b.kicad_pcb"), {});
    cross.write("b.kicad_dru", "(rule stop (constraint disallow track))");
    const auto blocked = run_cross_format_pipeline(cross.at("b.kicad_pcb"), {});
    REQUIRE(baseline.connections_routed > 0);
    CHECK(blocked.connections_routed < baseline.connections_routed);

    // The router and the audit after it are one job.
    auto both = kRouteArgs;
    both.insert(both.end(), {"--audit-json", "@o.json"});
    const Run job2 = run(routed, "(rule w (constraint track_width (min 0.2mm)))", both, "o.json");
    CHECK_THAT(job2.copper, ContainsSubstring("\"job_stages\": [\"routing\", \"audit\"]"));
    CHECK(job2.err.find("warning: rule") == std::string::npos);  // routing applied the rule

    // Adding partial vias does not broaden a through-only rule.
    SmallBoard through = routed;
    for (auto k = through.pcb.find("(via blind "); k != std::string::npos; k = through.pcb.find("(via blind "))
        through.pcb.replace(k, 11, "(via ");
    const std::string mixed = "it does not read the via type";
    for (const bool partial : {false, true}) {
        auto vias = both;
        if (partial) vias.emplace_back("--allow-partial-vias");
        const Run v = run(through, "(rule v (constraint disallow through_via))", vias, "o.json");
        INFO(v.err);
        REQUIRE_FALSE(v.copper.empty());
        CHECK(v.copper.find(mixed) == std::string::npos);
    }
}

TEST_CASE("KiCad rules: a board without a rule file has no new member and no message", "[kicad_rules][cli]") {
    const SmallBoard b;
    for (const auto& args : {kPlaceArgs, kRouteArgs, kAuditArgs}) {
        for (const std::string dru : {"", "(version 1)\n"}) {
            const Run r = run(b, dru, args, "b.dsn");
            CHECK(r.report.find("kicad_rules") == std::string::npos);
            CHECK(r.err.find("warning: ") == std::string::npos);
            CHECK_FALSE(r.report.empty());
        }
    }
}

TEST_CASE("KiCad rules: --stop-on-ignored-rule stops the job before its output", "[kicad_rules][cli]") {
    const SmallBoard b;
    const std::string bad = rule("gap", constraint("physical_hole_clearance", "min")) + rule("size", constraint("hole_size", "min"));
    const std::string good = rule("w", "(constraint track_width (min 0.2mm))") + rule("s", constraint("silk_clearance", "min"));
    for (auto args : {kPlaceArgs, kRouteArgs, kAuditArgs}) {
        const bool audit = has(args, "--audit-board");
        const std::string output = has(args, "--output") ? "o.ses" : audit ? "r.json" : "o.kicad_pcb";
        CHECK_FALSE(run(b, bad, args, output).copper.empty());  // off by default
        args.emplace_back("--stop-on-ignored-rule");
        const Run stopped = run(b, bad, args, output);
        CHECK(stopped.code == kExitError);
        CHECK(stopped.copper.empty());
        CHECK_THAT(stopped.err, ContainsSubstring(std::string("error: --stop-on-ignored-rule: this job does not apply ") +
                                                  (has(args, "--place") ? "1 custom rule" : "2 custom rules") + " in full"));
        if (!audit) CHECK_FALSE(run(b, good, args, output).copper.empty());  // the audit ignores track_width
    }
    for (const std::string term : {"", " && A.NetClass == 'Default'"}) {
        auto args = kRouteArgs;
        args.emplace_back("--stop-on-ignored-rule");
        const Run r = run(b, rule("h", "(constraint hole_to_hole (min 0.8mm))", "(condition \"A.Net != B.Net" + term + "\")"),
                          args, "o.ses");
        INFO(term << r.err);
        CHECK(r.copper.empty() == !term.empty());
        CHECK((r.err.find("does not apply 1 custom rule in full") != std::string::npos) == !term.empty());
    }
    std::ostringstream o, e;
    CHECK(run_cli({"--input", "a.dsn", "--output", "a.ses", "--stop-on-ignored-rule"}, o, e) == kExitUsage);
    CHECK_THAT(e.str(), ContainsSubstring("--stop-on-ignored-rule needs --pcb-in"));

    // These jobs do not stop for a rule, so they must refuse the option.
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {"--pcb-in", "@b.kicad_pcb", "--input", "@b.kicad_pcb", "--cross-format-report", "@r.json"},
             {"--pcb-in", "@b.kicad_pcb", "--audit-board", "--input", "@b.kicad_pcb", "--cross-format-report", "@r.json"},
             {"--pcb-in", "@b.kicad_pcb", "--dc-cases", "@b.dsn", "--report-html", "@o.html", "--report", "@r.json"}}) {
        auto with_option = args;
        with_option.emplace_back("--stop-on-ignored-rule");
        const Run r = run(b, bad, with_option, "o.html");
        INFO(r.err);
        CHECK(r.code == kExitUsage);
        CHECK(r.report.empty());
        CHECK(r.copper.empty());
        CHECK_THAT(r.err, ContainsSubstring("--stop-on-ignored-rule"));
    }
}

TEST_CASE("KiCad rules: unknown types for the cross-format reader", "[kicad_rules]") {
    CHECK(unknown_kicad_rule_types("").empty());
    CHECK(unknown_kicad_rule_types(rule("a", constraint("via_count", "max")) + rule("b", "(constraint quantum_gap (min 1mm))") +
                                   "(rule (constraint copper_finish (min 1mm)))") ==
          std::vector<std::string>{"b:quantum_gap", "<unnamed>:copper_finish"});
}

TEST_CASE("rule support: unread rules without file positions and declarations without constraints",
          "[kicad_rule_support][unread_rules]") {
    kr::KiCadDesignRules rules;
    const kr::KiCadPcb pcb;
    const std::string text = R"dru((rule "gap" (condition "A.Unknown()") (constraint clearance (min 0.2mm)))
(rule "empty" (condition "A.Unknown()")))dru";
    rules.custom_rules = kr::parse_kicad_dru_rules(text);
    const auto parsed = kr::find_unread_kicad_rules("", pcb, rules);
    REQUIRE_FALSE(parsed.empty());
    CHECK(parsed.front().line == 0);
    CHECK_THAT(kr::format_unread_custom_rule_text(parsed.front()),
               Catch::Matchers::ContainsSubstring("rule 'gap' (clearance)"));
    const auto raw = kr::find_unread_kicad_rules(text, pcb, rules);
    REQUIRE(raw.size() == 2);
    CHECK_THAT(kr::format_unread_custom_rule_text(raw.back()),
               Catch::Matchers::ContainsSubstring("rule 'empty' (line 2)"));
}

TEST_CASE("KiCad rules: a refused condition still stops routing before the session", "[kicad_rules][unread_rules]") {
    const SmallBoard board;
    const auto stopped = run(board, R"dru((rule "guard" (condition "A.getField('X') == 'Y'")
                                         (constraint clearance (min 0.2mm))))dru", kRouteArgs, "o.ses");
    CHECK(stopped.code == kExitError);
    CHECK(stopped.copper.empty());
    CHECK_THAT(stopped.err, ContainsSubstring("error: dru: rule 'guard'"));
}
