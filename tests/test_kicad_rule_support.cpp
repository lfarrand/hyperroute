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
#include "kr/cli.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/kicad_rule_support.hpp"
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

struct Run {
    int code = -1;
    std::string out, err, report, copper;
};

// Remove the member that this item adds and the member of item 187. Both describe the rule file.
std::string without_rule_members(std::string json) {
    if (const auto at = json.find("\"rule_coverage\": "); at != std::string::npos) json.erase(at, json.find('\n', at) - at);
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

Run run(const SmallBoard& b, const std::string& dru, std::vector<std::string> args, const std::string& copper) {
    const TempDir dir;
    dir.write("b.kicad_pcb", b.pcb);
    dir.write("b.kicad_pro", b.pro);
    dir.write("b.dsn", b.dsn);
    if (!dru.empty()) dir.write("b.kicad_dru", dru);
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
    return {std::move(stages), std::move(features), true};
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

TEST_CASE("KiCad rules: placement gives the same board with and without each rule type", "[kicad_rules][cli]") {
    // This is the evidence for the empty placement cells. A placer that reads a type changes the
    // result, and the cell must then change with it (item 332).
    const SmallBoard b;
    const std::string dru = unused_rules(P, true);
    for (const char* type : {"clearance", "courtyard_clearance", "physical_clearance", "edge_clearance"})
        CHECK_THAT(dru, ContainsSubstring("unused_" + std::string(type) + "_min"));
    const Run plain = run(b, "", kPlaceArgs, "o.kicad_pcb"), with = run(b, dru, kPlaceArgs, "o.kicad_pcb");
    REQUIRE_FALSE(plain.copper.empty());
    CHECK(plain.copper != b.pcb);  // the placer moved parts, so that the comparison can fail
    CHECK(with.code == plain.code);
    CHECK(with.copper == plain.copper);

    auto loop = kPlaceArgs;
    loop.erase(std::find(loop.begin(), loop.end(), "--place-only"));
    loop.insert(loop.end(), {"--place-rounds", "1"});
    const std::string all = dru + rule("w", constraint("track_width", "min")) + rule("v", constraint("disallow", "via"));
    const Run loop_plain = run(b, "", loop, "o.kicad_pcb"), loop_with = run(b, all, loop, "o.kicad_pcb");
    CHECK(loop_with.copper == loop_plain.copper);  // the router of the loop reads no custom rules
    CHECK_THAT(loop_with.err, ContainsSubstring("the router of this job does not read the rule file"));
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
            if (arg == "blind_via" || arg == "micro_via") continue;
            INFO(row.type << " " << arg);
            CHECK(route_result(run(b, rule("probe", constraint(std::string(row.type), arg)), kRouteArgs, "o.ses")) != base);
        }
    }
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
        for (const auto* item : {"pad", "zone", "footprint", "track"}) CHECK(allowed(item, kind));
    }
}

TEST_CASE("KiCad rules: the audit reacts to exactly the arguments in the table", "[kicad_rules][cli]") {
    const SmallBoard b(true);
    const std::string base = without_rule_members(run(b, "", kAuditArgs, "b.dsn").report);
    REQUIRE_FALSE(base.empty());
    auto result = [&](const std::string& dru) { return without_rule_members(run(b, dru, kAuditArgs, "b.dsn").report); };
    // The verdict also counts the findings of item 187. Each rule here applies to each net.
    std::istringstream unused(unused_rules(A, false));
    for (std::string line; std::getline(unused, line);) {
        INFO(line);
        CHECK((result(line) == base));
    }
    for (const auto& row : kicad_rule_support_table()) {
        for (const auto& arg : split(row.cell(A).applied)) {
            INFO(row.type << " " << arg);
            CHECK((result(rule("probe", constraint(std::string(row.type), arg))) != base));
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
        const auto r = resolve_diff_pair_rules(pcb, pair, with(con));
        std::ostringstream os;
        os << r.ok << " " << r.effective_width_um << " " << r.effective_gap_um << " " << r.effective_clearance_um;
        for (const auto& c : r.hard_limit_conflicts) os << "|" << c;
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
        // The rule engine refuses `text`, so no part of the constraint has an effect.
        r = analyze(rule("d", "(constraint disallow via text)"), job({R, A}));
        CHECK(at(r, A).state == RuleState::Ignored);
        CHECK(at(r, A).ignored_arguments == std::vector<std::string>{"via", "text"});
    }
    SECTION("an argument that KiCad does not use for the type") {
        auto r = analyze(rule("c", "(constraint clearance (min 0.2mm) (opt 0.3mm))"), routing);
        CHECK(at(r, R).state == RuleState::Applied);
        CHECK(at(r, R).ignored_arguments == std::vector<std::string>{"opt"});
        r = analyze(rule("c", "(constraint clearance (opt 0.3mm))"), routing);
        CHECK(at(r, R).state == RuleState::Applied);
        r = analyze(rule("c", "(constraint clearance (max 0.3mm))"), routing);
        CHECK(at(r, R).state == RuleState::Ignored);
        CHECK(at(r, R).reason == "KiCad does not use max for this type");
        r = analyze(rule("c", "(constraint clearance)"), routing);
        CHECK(at(r, R).reason == "the constraint has no value");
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
        r = analyze(clearance("!(A.Type == 'Via')"), routing);
        CHECK(at(r, R).state == RuleState::AppliedInPart);
        r = analyze(clearance("A.Type != 'Via'"), routing);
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
    r = analyze(rule("one", "(constraint clearance (min 1mm))", "(condition \"A.NetName == 'NO_NET' || A.NetName == 'SIG_A'\")"),
                routing);
    CHECK_FALSE(r.rules.at(0).matches_no_net);
    CHECK(r.notes.empty());
    r = analyze(rule("off", "(constraint length (max 1mm))", "(severity ignore)"), routing);
    CHECK(r.rules.at(0).disabled);
    CHECK(r.ignored.empty());
    CHECK(r.notes.empty());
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

TEST_CASE("KiCad rules: many silkscreen rules give one line and stay in the JSON", "[kicad_rules]") {
    std::string dru;
    for (int i = 0; i < 40; ++i) dru += rule("silk" + std::to_string(i), constraint("silk_clearance", "min"));
    dru += rule("width", constraint("track_width", "min"));
    dru += rule("yard \\\"1\\\"", constraint("courtyard_clearance", "min"));
    const auto r = analyze(dru, job({P}));
    CHECK(r.ignored == std::vector<std::string>{
                           "rule 'yard \"1\"' (line 42): placement ignored courtyard_clearance: it does not use this type"});
    CHECK(r.notes == std::vector<std::string>{
                         "no stage applies these types, which do not concern copper or placement: silk_clearance (40)",
                         "these types concern a stage that this job does not run: track_width (1)"});
    const std::string json = r.to_json();
    CHECK_THAT(json, ContainsSubstring("\"rule_count\": 42"));
    CHECK_THAT(json, ContainsSubstring("\"silk39\""));
    CHECK_THAT(json, ContainsSubstring("\"yard \\\"1\\\"\""));
}

TEST_CASE("KiCad rules: the reports name a courtyard rule that no stage applies", "[kicad_rules][cli]") {
    // The defect of item 351: neither report named the rule.
    const SmallBoard b;
    const std::string dru = "(version 1)\n(rule courtyard_gap\n  (constraint courtyard_clearance (min 1mm)))\n";
    const std::string text = "rule 'courtyard_gap' (line 2): ";
    const Run place = run(b, dru, kPlaceArgs, "o.kicad_pcb");
    CHECK_THAT(place.err, ContainsSubstring("warning: " + text + "placement ignored courtyard_clearance"));
    CHECK_THAT(place.report, ContainsSubstring(text));
    auto html_args = kAuditArgs;
    html_args.insert(html_args.end(), {"--report-html", "@o.html"});
    const Run audit = run(b, dru, html_args, "o.html");
    CHECK_THAT(audit.err, ContainsSubstring("warning: " + text + "audit ignored courtyard_clearance"));
    CHECK_THAT(audit.report, ContainsSubstring(text));
    CHECK_THAT(audit.copper, ContainsSubstring("audit ignored courtyard_clearance"));

    const Run route = run(b, "(rule hole (constraint hole_size (min 0.3mm)))", kRouteArgs, "o.ses");
    CHECK_THAT(route.err, ContainsSubstring("warning: rule 'hole' (line 1): routing ignored hole_size"));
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
        const Run r = run(b, "(rule gap (constraint diff_pair_gap (opt 0.2mm)))", with_plan, "o.ses");
        INFO(r.err);
        CHECK((r.err.find("warning: rule 'gap'") == std::string::npos) == pairs);
    }
    SmallBoard bad_project = b;
    bad_project.pro = "{";
    const Run bad = run(bad_project, "(rule w (constraint track_width (min 0.2mm)))", kRouteArgs, "o.ses");
    CHECK(bad.code == kExitError);
    CHECK_THAT(bad.err, ContainsSubstring("error: "));

    // The cross-format command accepts the type, but its router reads no custom rule.
    const TempDir cross;
    cross.write("b.kicad_pcb", b.pcb);
    cross.write("b.kicad_pro", b.pro);
    cross.write("b.kicad_dru", "(rule long (constraint length (max 9mm)))\n(rule gap (constraint clearance (min 0.2mm)))");
    std::ostringstream o, e;
    CHECK(run_cli({"--input", cross.at("b.kicad_pcb"), "--cross-format-report", "-", "--threads", "1"}, o, e) != kExitUsage);
    CHECK_THAT(e.str(), ContainsSubstring("warning: rule 'long' (line 1): routing ignored length: it does not use this type"));
    CHECK_THAT(e.str(), ContainsSubstring("warning: rule 'gap' (line 2): routing ignored clearance: the router of this job"));
    CHECK(o.str().find("ses.unsupported_constraint") == std::string::npos);

    // The router and the audit after it are one job.
    auto both = kRouteArgs;
    both.insert(both.end(), {"--audit-json", "@o.json"});
    const Run job2 = run(b, "(rule w (constraint track_width (min 0.2mm)))", both, "o.json");
    CHECK_THAT(job2.copper, ContainsSubstring("\"job_stages\": [\"routing\", \"audit\"]"));
    CHECK(job2.err.find("warning: rule") == std::string::npos);  // routing applied the rule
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
    const std::string bad = rule("yard", constraint("courtyard_clearance", "min")) + rule("size", constraint("hole_size", "min"));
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
                                                  (audit ? "2 custom rules" : "1 custom rule") + " in full"));
        if (!audit) CHECK_FALSE(run(b, good, args, output).copper.empty());  // the audit ignores track_width
    }
    std::ostringstream o, e;
    CHECK(run_cli({"--input", "a.dsn", "--output", "a.ses", "--stop-on-ignored-rule"}, o, e) == kExitUsage);
    CHECK_THAT(e.str(), ContainsSubstring("--stop-on-ignored-rule needs --pcb-in"));
}

TEST_CASE("KiCad rules: unknown types for the cross-format reader", "[kicad_rules]") {
    CHECK(unknown_kicad_rule_types("").empty());
    CHECK(unknown_kicad_rule_types(rule("a", constraint("via_count", "max")) + rule("b", "(constraint quantum_gap (min 1mm))") +
                                   "(rule (constraint copper_finish (min 1mm)))") ==
          std::vector<std::string>{"b:quantum_gap", "<unnamed>:copper_finish"});
}
