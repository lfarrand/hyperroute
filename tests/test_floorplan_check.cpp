// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 346: each rule of a floorplan file has a state on any board.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

#include "kr/board_audit.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/floorplan_check.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/placement_reuse.hpp"
#include "strict_json.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using State = FloorplanRuleState;
namespace fs = std::filesystem;

namespace {

struct TestPart {
    std::string ref;
    double x, y;  // mm, KiCad: Y down
    double rotation = 0;
    bool back = false, locked = false;
    std::string sheet = {}, net = "A";
};

const std::string kOutline = R"((gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts") (width 0.1)))";

// Each part has a 2 mm x 1 mm courtyard and two pads at -0.6 mm and +0.6 mm.
std::string board_text(const std::vector<TestPart>& parts, const std::string& extra = kOutline) {
    std::ostringstream os;
    os << "(kicad_pcb (version 20240108) (generator \"test\")\n(layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) "
          "(44 \"Edge.Cuts\" user) (46 \"B.CrtYd\" user) (47 \"F.CrtYd\" user))\n"
          "(net 0 \"\") (net 1 \"A\") (net 2 \"B\") (net 3 \"GND\")\n";
    int id = 0;
    for (const auto& p : parts) {
        const std::string side = p.back ? "B" : "F";
        const std::string uuid = "00000000-0000-0000-0000-00000000000" + std::to_string(id++);
        os << "(footprint \"T:P\" " << (p.locked ? "(locked yes) " : "") << "(layer \"" << side << ".Cu\") (uuid \""
           << uuid << "\") (at " << p.x << " " << p.y << " " << p.rotation << ")\n"
           << "(property \"Reference\" \"" << p.ref << "\" (at 0 0) (layer \"" << side << ".SilkS\"))\n";
        if (!p.sheet.empty()) os << "(sheetname \"" << p.sheet << "\")\n";
        os << "(fp_rect (start -1 -0.5) (end 1 0.5) (layer \"" << side << ".CrtYd\") (width 0.05))\n"
           << "(pad \"1\" smd rect (at -0.6 0 " << p.rotation << ") (size 0.4 0.4) (layers \"" << side
           << ".Cu\") (net " << (p.net == "A" ? 1 : 2) << " \"" << p.net << "\"))\n"
           << "(pad \"2\" smd rect (at 0.6 0 " << p.rotation << ") (size 0.4 0.4) (layers \"" << side
           << ".Cu\") (net 3 \"GND\")))\n";
    }
    os << extra << ")\n";
    return os.str();
}

FloorplanSpec floorplan(const std::string& body) {
    FloorplanSpec spec;
    std::string error;
    INFO(body);
    const bool ok = parse_floorplan_json("{\"schema_version\": 1, " + body + "}", spec, &error);
    INFO(error);
    REQUIRE(ok);
    return spec;
}

FloorplanRuleReport check(const std::vector<TestPart>& parts, const std::string& body,
                          const std::string& extra = kOutline) {
    return check_floorplan_rules(read_kicad_pcb(board_text(parts, extra)), floorplan(body));
}

const FloorplanRuleResult& row(const FloorplanRuleReport& report, std::string_view rule,
                               std::string_view check = {}) {
    const auto it = std::find_if(report.rules.begin(), report.rules.end(), [&](const auto& r) {
        return r.rule == rule && (check.empty() || r.check == check);
    });
    INFO(rule << " " << check << "\n" << report.to_json());
    REQUIRE(it != report.rules.end());
    return *it;
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
        text.replace(at, from.size(), to);
    return text;
}

struct Cli {
    int code;
    std::string out, err;
};
Cli cli(const std::vector<std::string>& args) {
    std::ostringstream out, err;
    const int code = run_cli(args, out, err);
    return {code, out.str(), err.str()};
}

struct TempDir {
    fs::path path = fs::temp_directory_path() /
                    ("kr_floorplan_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    TempDir() { fs::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
    std::string file(const std::string& name, const std::string& text) const {
        std::ofstream(path / name, std::ios::binary) << text;
        return at(name);
    }
};

std::string slurp(const std::string& path) {
    std::ifstream is(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(is), {}};
}

const std::string kUsbBoard =
    (fs::path(KR_SOURCE_DIR) / "tests/fixtures/protection_switch/usb_c.kicad_pcb").string();
const std::string kImpossible =
    R"({"schema_version": 1, "part_rules": [{"ref": "C1", "attach_to_pin": "J1.A4", "max_distance_mm": 0.01}]})";

const std::string kRow = R"("intent":{"rows":[{
    "name":"bias & gain","origin_mm":[10,10],"axis_deg":90,"datum":"min_edge",
    "pitch_mm":3,"tolerance_mm":0.1,
    "slots":[{"ref":"R1"},{"vacant":"spare <2>"},{"ref":"R3"},{"ref":"R4"}]
}]})";

std::string row_board(bool reverse = false) {
    std::vector<TestPart> parts{{"R1", 9, 10}, {"R3", 10.25, 17.25, 90, true, true},
                                {"R4", 9.5, 18.9}, {"R5", 29, 15}};
    if (reverse) std::reverse(parts.begin(), parts.end());
    auto text = board_text(parts);
    const auto body = [&](const std::string& ref, const std::string& drawing) {
        text.insert(text.find("(fp_rect", text.find("\"" + ref + "\"")), drawing);
    };
    body("R1", R"((fp_rect (start -1 -0.5) (end 1 0.5) (layer "F.Fab")))");
    body("R3", R"((fp_rect (start 0 -2) (end 2 1) (layer "B.Fab"))
                  (fp_rect (start -5 -5) (end 5 5) (layer "F.Fab")))");
    body("R4", R"((fp_circle (center 0 0) (end 0.5 0) (layer "F.Fab")))");
    return text;
}

}  // namespace

TEST_CASE("A declared row checks signed body deviations in slot order", "[floorplan_check][item464]") {
    const auto pcb = read_kicad_pcb(row_board());
    CHECK(check_floorplan_rules(pcb, {}).rules.empty());
    const auto spec = floorplan(kRow);
    const auto report = check_floorplan_rules(pcb, spec);
    CHECK(report.ok());
    REQUIRE(report.rules.size() == 6);
    CHECK(report.to_json() == check_floorplan_rules(read_kicad_pcb(row_board(true)), spec).to_json());
    CHECK(report.count(State::NotMet) == 2);
    for (const auto& r : report.rules) {
        CHECK_FALSE(r.hard);
        CHECK(r.comparison == "abs <=");
        CHECK(r.limit == 0.1);
        REQUIRE(r.measured);
    }
    // At 90 degrees the axis points down and its positive normal points left.
    // R3 spans X = 8.25..11.25 and Y = 15.25..17.25 after the back footprint rotation.
    CHECK(report.rules[0].measured == 0);
    CHECK(report.rules[1].measured == 0);
    const auto& outlier = row(report, "intent.rows[0].slots[2]", "row_offset");
    CHECK(outlier.subject == "bias & gain/R3");
    CHECK(outlier.measured == -1.25);
    CHECK(outlier.state == State::NotMet);
    CHECK(outlier.parts == std::vector<std::string>{"R3"});
    CHECK(row(report, "intent.rows[0].slots[2]", "row_pitch_error").measured == 0.25);
    CHECK(report.rules[4].measured == 0);
    CHECK(*report.rules[5].measured == Approx(-0.1));
    CHECK(report.rules[5].state == State::Met);
    for (const auto& [datum, offset] : std::map<std::string, double>{{"center", 0.25}, {"max_edge", 1.75}}) {
        const auto other = check_floorplan_rules(pcb, floorplan(replaced(kRow, "min_edge", datum)));
        CHECK(row(other, "intent.rows[0].slots[2]", "row_offset").measured == offset);
    }
    const auto audit = audit_placement_intent(pcb, spec.intent);
    REQUIRE(audit.size() == 6);
    CHECK(audit[2].status == "fail");
    CHECK(audit[2].measured == -1.25);
    CHECK(audit[5].status == "pass");
    FloorplanSpec copy;
    REQUIRE(parse_floorplan_json(format_floorplan_json(spec), copy));
    CHECK(check_floorplan_rules(pcb, copy).to_json() == report.to_json());
    CHECK(copy.intent.rows.at(0).slots.at(1).vacancy == "spare <2>");
    const auto alias = floorplan(replaced(kRow, "R3", "00000000-0000-0000-0000-000000000000"));
    const auto conflict = check_floorplan_rules(pcb, alias);
    CHECK(conflict.count(State::NotChecked) == 4);
    CHECK_THAT(conflict.rules.at(0).reason, ContainsSubstring("same part"));
    CHECK(conflict.rules.at(2).reason == conflict.rules.at(0).reason);
    CHECK(conflict.rules.at(5).measured == report.rules[5].measured);
}

TEST_CASE("Oblique row edges use the actual fabrication strokes", "[floorplan_check][item464]") {
    const auto text = replaced(board_text({{"R1", 10, 10, -45}}), "(fp_rect",
        R"((fp_line (start -2 -1) (end 2 -1) (layer "F.Fab"))
           (fp_line (start -2 1) (end 2 1) (layer "F.Fab")) (fp_rect)");
    const auto spec = floorplan(replaced(kRow, "90", "45"));
    const auto report = check_floorplan_rules(read_kicad_pcb(text), spec);
    REQUIRE(report.rules.size() == 6);
    REQUIRE(report.rules[0].measured);
    CHECK(*report.rules[0].measured == Approx(-1));
    REQUIRE(report.rules[1].measured);
    CHECK(*report.rules[1].measured == Approx(0).margin(1e-10));
    CHECK(report.count(State::NotChecked) == 4);
    CHECK(report.ok());
    const auto missing = check({{"R1", 10, 10}, {"R1", 9, 10}, {"R4", 9, 19}}, kRow);
    CHECK(missing.count(State::NotChecked) == 6);
    CHECK_THAT(missing.rules.at(0).reason, ContainsSubstring("More than one"));
    CHECK_THAT(missing.rules.at(4).reason, ContainsSubstring("fabrication outline"));
}

TEST_CASE("Row deviations use the projected extrema of the original fabrication drawings",
          "[floorplan_check][item464]") {
    const auto measure = [](const std::string& drawing, double y, double angle, double tolerance,
                            double offset, double pitch_error, bool back = false) {
        const auto text = replaced(board_text({{"R1", 10, y, 0, back}}), "(fp_rect",
                                   (back ? replaced(drawing, "F.Fab", "B.Fab") : drawing) + " (fp_rect");
        const auto pcb = read_kicad_pcb(text);
        auto spec = floorplan(kRow);
        auto& guide = spec.intent.rows.front();
        guide.slots.resize(1);
        guide.axis_deg = angle;
        guide.tolerance_mm = tolerance;
        const auto report = check_floorplan_rules(pcb, spec);
        INFO(report.to_json());
        REQUIRE(report.rules.size() == 2);
        CHECK(report.ok());
        const auto audit = audit_placement_intent(pcb, spec.intent);
        REQUIRE(audit.size() == 2);
        for (std::size_t i = 0; i < 2; ++i) {
            const double expected = i == 0 ? offset : pitch_error;
            REQUIRE(report.rules[i].measured);
            CHECK(*report.rules[i].measured == Approx(expected).margin(1e-10));
            const bool met = std::abs(expected) <= tolerance;
            CHECK(report.rules[i].state == (met ? State::Met : State::NotMet));
            CHECK(audit[i].measured == report.rules[i].measured);
            CHECK(audit[i].status == (met ? "pass" : "fail"));
        }
    };
    const std::string curve = R"((fp_rect (start -1 -1) (end 1 1) (layer "F.Fab"))
        (fp_curve (pts (xy -1 -1) (xy -1 -3) (xy 1 -3) (xy 1 -1)) (layer "F.Fab")))";
    const std::string arc = R"((fp_line (start -1.1 0) (end 1.1 0) (layer "F.Fab"))
        (fp_arc (start -1.1 0) (mid 0 -1.1) (end 1.1 0) (layer "F.Fab")))";
    // At t = 1/2 the curve reaches -2.5 mm. The semicircle reaches exactly -1.1 mm.
    measure(curve, 11, 0, 0.1, -1.5, 0);
    measure(arc, 11.1, 0, 0.0001, 0, 0);
    // At 45 degrees the cubic minima occur at 1 - 1/sqrt(2) and 1/sqrt(2).
    // Each maximum is a corner of the rectangle. Only half the circle is present.
    measure(curve, 10, 45, 0.1, -2, (std::sqrt(2.0) - 2) / 2, true);
    measure(arc, 10, 45, 0.0001, -1.1, 0.55 * (1 / std::sqrt(2.0) - 1));
    measure(R"((fp_arc (start 0 0) (end -1.1 0) (angle 180) (layer "F.Fab")))", 11.1, 0, 0.0001, 0, 0);
    // The major arc passes through the left and bottom extrema, but excludes the upper right quadrant.
    measure(R"((fp_arc (start 1 0) (mid -1 0) (end 0 -1) (layer "F.Fab")))", 10, 45, 0, -1 / std::sqrt(2.0), 0);
    const auto broken = replaced(board_text({{"R1", 10, 11}}), "(fp_rect",
                                 replaced(curve, "(xy -1 -3)", "(xy -1 bad)") + " (fp_rect");
    const auto report = check_floorplan_rules(read_kicad_pcb(broken), floorplan(kRow));
    CHECK(report.ok());
    CHECK(report.rules.at(0).state == State::NotChecked);
    CHECK_THAT(report.rules.at(0).reason, ContainsSubstring("Invalid fabrication outline"));
}

TEST_CASE("A row needs explicit coordinates, dimensions, datum and slots", "[floorplan_check][item464]") {
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"[10,10]", "[10]"}, {"90", "null"}, {"min_edge", "top"}, {"\"pitch_mm\":3", "\"pitch_mm\":0"},
             {"0.1", "-0.1"}, {"\"slots\"", "\"names\""},
             {R"([{"ref":"R1"},{"vacant":"spare <2>"},{"ref":"R3"},{"ref":"R4"}])", "false"},
             {"[10,10]", "[1e308,10]"}, {"\"ref\":\"R1\"", "\"vacant\":\"spare <2>\""},
             {"\"ref\":\"R1\"", "\"ref\":\"R1\",\"vacant\":\"x\""}, {"R3", "R1"}, {"spare <2>", ""},
             {"\"ref\"", "\"vacant\""}, {"\"ref\":\"R1\"", "\"ref\":null"}}) {
        FloorplanSpec spec;
        std::string error;
        INFO(from << " -> " << to);
        CHECK_FALSE(parse_floorplan_json("{\"schema_version\":1," + replaced(kRow, from, to) + "}", spec, &error));
        CHECK_THAT(error, ContainsSubstring("intent"));
    }
    auto invalid = floorplan(kRow);
    invalid.intent.rows.push_back(invalid.intent.rows.front());
    CHECK_FALSE(validate_floorplan(invalid));
    invalid.intent.rows.pop_back();
    invalid.intent.rows[0].slots[0].vacancy = "also vacant";
    CHECK_FALSE(validate_floorplan(invalid));
    const auto skipped = audit_placement_intent(read_kicad_pcb(row_board()), invalid.intent);
    CHECK(skipped.at(0).status == "skipped");
    CHECK_FALSE(skipped.at(0).measured);
}

TEST_CASE("Row guides leave hard rules, positions and locks intact", "[cli][floorplan_check][item464]") {
    TempDir d;
    const auto input = d.file("row.kicad_pcb", row_board());
    const auto rules = d.file("row.json", "{\"schema_version\":1," + kRow + "}");
    const auto checked = cli({"--pcb-in", input, "--check-floorplan", rules, "--report", d.at("row-check.json")});
    INFO(checked.err);
    REQUIRE(checked.code == kExitOk);
    CHECK_THAT(slurp(d.at("row-check.json")), ContainsSubstring("\"measured\": -1.250000"));
    const auto preview = cli({"--pcb-in", input, "--floorplan", rules, "--floorplan-svg", d.at("row.svg"),
                              "--floorplan-out", d.at("export.json")});
    INFO(preview.err);
    REQUIRE(preview.code == kExitOk);
    const auto svg = slurp(d.at("row.svg"));
    CHECK_THAT(svg, ContainsSubstring("bias &amp; gain (min_edge)"));
    CHECK_THAT(svg, ContainsSubstring("cx=\"10000\" cy=\"13000\" r=\"160\" fill=\"white\""));
    CHECK_THAT(svg, ContainsSubstring("vacant: spare &lt;2&gt;"));
    FloorplanSpec exported;
    REQUIRE(parse_floorplan_json(slurp(d.at("export.json")), exported));
    CHECK(exported.intent.rows.at(0).slots.at(1).vacancy == "spare <2>");
    CHECK(slurp(input) == row_board());
    const auto hard = check_floorplan_rules(read_kicad_pcb(row_board()),
        floorplan(R"("part_rules":[{"ref":"R3","fixed_point_mm":[5,-5]}],)" + kRow));
    CHECK(hard.hard_rule_broken());
    const auto plain = d.file("plain.json", R"({"schema_version":1})");
    REQUIRE(cli({"--pcb-in", input, "--floorplan", plain, "--floorplan-svg", d.at("plain.svg")}).code == kExitOk);
    CHECK(slurp(d.at("plain.svg")).find("row-guide") == std::string::npos);
    const auto place = [&](const std::string& file, const std::string& output) {
        const auto placed = cli({"--pcb-in", input, "--place", "all", "--place-only", "--floorplan", file,
                                 "--pcb-out", d.at(output)});
        INFO(placed.err);
        REQUIRE(placed.code == kExitOk);
        return slurp(d.at(output));
    };
    const auto guided = place(rules, "guided.kicad_pcb");
    CHECK(guided == place(plain, "plain.kicad_pcb"));
    const auto board = extract_placement_board(read_kicad_pcb(guided));
    const auto* locked = board.find_part("R3");
    REQUIRE(locked);
    CHECK(locked->locked);
    CHECK(locked->x_um == 10250);
    CHECK(locked->y_um == 17250);
}

TEST_CASE("Each rule type has a met and a not met fixture on each kind of part", "[floorplan_check]") {
    struct Case {
        const char* name;
        std::string body;  // $ is the part under test
        std::string rule, check;
        TestPart good, bad;
        std::optional<double> good_value, bad_value, limit;
        bool hard = true;
    };
    const std::string array = R"("channel_arrays": [{"name": "bank", "mode": "hard", "columns": 2, "pitch_x_um": 5000,
        "origin_um": [20000, -25000], "auto_discover": false, "roles": [{"role": "r", "side": "front"}],
        "slices": [{"channel": 0, "refs": ["A1"]}, {"channel": 1, "refs": ["$"]}]}])";
    const std::vector<Case> cases = {
        // The file has Y up: KiCad y = 10 mm is -10 mm here.
        {"fixed point", R"("part_rules": [{"ref": "$", "fixed_point_mm": [10, -10]}])", "part_rules[0].fixed_point_mm",
         "fixed_point", {"$", 10, 10}, {"$", 13, 14}, 0.0, 5.0, 0.05},
        {"board edge", R"("part_rules": [{"ref": "$", "board_edge": "north", "edge_margin_mm": 1.5}])",
         "part_rules[0].board_edge", "board_edge", {"$", 20, 1}, {"$", 20, 28}, {}, {}, 1.5},
        {"distance", R"("part_rules": [{"ref": "$", "attach_to_pin": "U1.1", "max_distance_mm": 3}])",
         "part_rules[0].max_distance_mm", "max_distance", {"$", 19.4, 12}, {"$", 19.4, 10}, 3.0, 5.0, 3.0},
        {"connector edge", R"("connectors": [{"ref": "$", "edge": "left"}])", "connectors[0].edge", "connector_edge",
         {"$", 2, 15}, {"$", 10, 15}, 1.0, 9.0, 2.0},
        {"connector angle", R"("connectors": [{"ref": "$", "edge": "left", "angle_deg": 90}])",
         "connectors[0].angle_deg", "connector_angle", {"$", 2, 15, 90}, {"$", 2, 15, 0}, 0.0, 90.0, 0.0},
        {"hard fence", R"("blocks": [{"name": "b", "refs": ["$"], "hard_fence_um": {"x0": 5000, "y0": -15000,
          "x1": 15000, "y1": -5000}}])", "blocks[0].hard_fence_um", "hard_fence", {"$", 10, 10}, {"$", 10, 16}, 0.0, 1.5, 0.0},
        {"exclusive fence", R"("blocks": [{"name": "b", "refs": ["U1"], "hard_fence_exclusive": true,
          "hard_fence_um": {"x0": 15000, "y0": -20000, "x1": 25000, "y1": -10000}}])", "blocks[0].hard_fence_exclusive",
         "hard_fence_exclusive", {"$", 5, 5}, {"$", 20, 10}, 0.0, 0.5, 0.0},
        {"target box", R"("blocks": [{"name": "b", "refs": ["$"], "target_box_um": {"x0": 5000, "y0": -15000,
          "x1": 15000, "y1": -5000}}])", "blocks[0].target_box_um", "target_box", {"$", 10, 10}, {"$", 18, 19}, 0.0, 5.0, 0.0, false},
        {"side", R"("blocks": [{"name": "b", "refs": ["$"], "preferred_side": "front"}])", "blocks[0].preferred_side",
         "preferred_side", {"$", 10, 10}, {"$", 10, 10, 0, true}, 0.0, 1.0, 0.0, false},
        {"keep away", R"("blocks": [{"name": "a", "refs": ["$"]}, {"name": "b", "refs": ["U1"]}],
          "keep_away": [{"block_a": "a", "block_b": "b", "min_distance_um": 4000, "hard": true}])", "keep_away[0]",
         "keep_away", {"$", 14, 15}, {"$", 15, 15}, 4.0, 3.0, 4.0},
        {"adjacency", R"("blocks": [{"name": "a", "refs": ["$"]}, {"name": "b", "refs": ["U1"]}],
          "adjacency": [{"block_a": "a", "block_b": "b", "max_distance_um": 5000}])", "adjacency[0]", "adjacency",
         {"$", 17, 11}, {"$", 14, 7}, 5.0, 10.0, 5.0, false},
        {"channel position", array, "channel_arrays[0]", "channel_position", {"$", 25, 25}, {"$", 28, 21}, 0.0, 5.0, 0.0},
        {"channel angle", array, "channel_arrays[0].rotation_deg", "channel_angle", {"$", 25, 25}, {"$", 25, 25, 90}, 0.0, 90.0, 0.0},
        {"channel side", array, "channel_arrays[0].side", "channel_side", {"$", 25, 25}, {"$", 25, 25, 0, true}, 0.0, 1.0, 0.0},
        {"loop area", R"("intent": {"hot_loops": [{"name": "h", "max_area_mm2": 20, "contacts": [{"ref": "$", "net": "A"},
          {"ref": "U1", "net": "A"}, {"ref": "A1", "net": "A"}]}]})", "intent.hot_loops[0]", "hot_loop_area",
         {"$", 17, 15}, {"$", 10, 15}, 15.0, 50.0, 20.0},
        {"chain order", R"("intent": {"chains": [{"name": "c", "refs": ["U1", "$", "A1"], "max_detour_ratio": 1.2}]})",
         "intent.chains[0].refs", "chain_order", {"$", 20, 20}, {"$", 20, 28}, 0.0, 1.0, 0.0},
        {"chain detour", R"("intent": {"chains": [{"name": "c", "refs": ["U1", "$", "A1"], "max_detour_ratio": 1.2}]})",
         "intent.chains[0].max_detour_ratio", "chain_detour", {"$", 20, 20}, {"$", 20, 28}, 1.0, 1.6, 1.2},
        {"crystal", R"("intent": {"crystal_min_edge_mm": {"$": 3}})", "intent.crystal_min_edge_mm.$", "crystal_edge",
         {"$", 5, 15}, {"$", 1, 15}, 5.0, 1.0, 3.0},
        {"radio", R"("intent": {"radio_max_edge_mm": {"$": 3}})", "intent.radio_max_edge_mm.$", "radio_edge",
         {"$", 1, 15}, {"$", 5, 15}, 1.0, 5.0, 3.0},
        {"foreign part", R"("intent": {"blocks": [{"name": "b", "refs": ["U1", "A1", "B1"], "foreign_refs": ["$"]}]})",
         "intent.blocks[0].foreign_refs[0]", "foreign_block_intrusion", {"$", 5, 5}, {"$", 22, 20}, 0.0, 2.0, 0.0},
    };
    for (const auto& kind : {std::pair{"C1", false}, {"C1", true}, {"J1", false}, {"J1", true}}) {
        for (const auto& c : cases) {
            CAPTURE(c.name, kind.first, kind.second);
            for (const bool good : {true, false}) {
                TestPart part = good ? c.good : c.bad;
                part.ref = kind.first;
                part.locked = kind.second;
                const auto report = check({{"U1", 20, 15}, {"A1", 20, 25}, {"B1", 30, 20}, part},
                                          replaced(c.body, "$", kind.first));
                const auto& r = row(report, replaced(c.rule, "$", kind.first), c.check);
                CAPTURE(good, report.to_json());
                CHECK(r.state == (good ? State::Met : State::NotMet));
                CHECK(r.hard == c.hard);
                CHECK(report.ok() == (good || !c.hard));
                CHECK(r.reason.empty() == good);
                REQUIRE(r.measured);
                if (const auto& value = good ? c.good_value : c.bad_value) CHECK(*r.measured == Approx(*value).margin(1e-6));
                CHECK(r.limit == c.limit);
                if (!good && !c.rule.starts_with("intent") && c.check != std::string("adjacency"))
                    CHECK(std::find(r.parts.begin(), r.parts.end(), part.ref) != r.parts.end());
            }
        }
    }
    // The origin is a wish: the placer uses a different origin if this one is not legal.
    const auto moved = check({{"A1", 25, 24}, {"C1", 20, 24}}, replaced(replaced(array, "[\"A1\"]", "[\"C1\"]"), "[\"$\"]", "[\"A1\"]"));
    CHECK(row(moved, "channel_arrays[0]").state == State::Met);
    CHECK(row(moved, "channel_arrays[0].origin_um").state == State::NotMet);
    CHECK(*row(moved, "channel_arrays[0].origin_um").measured == Approx(1.0));
    CHECK(moved.ok());
}

TEST_CASE("A connector edge uses the real outline", "[floorplan_check]") {
    // The board has a recess at the top right: x 30 to 40, y 0 to 10.
    const std::string recess = R"((gr_poly (pts (xy 0 0) (xy 30 0) (xy 30 10) (xy 40 10) (xy 40 30) (xy 0 30))
        (layer "Edge.Cuts") (width 0.1)))";
    const auto state = [&](TestPart part, const std::string& edge, const std::string& outline) {
        const auto report = check({part}, R"("connectors": [{"ref": "J1", "edge": ")" + edge + "\"}]", outline);
        return row(report, "connectors[0].edge");
    };
    CHECK(state({"J1", 28, 5}, "right", recess).state == State::Met);
    CHECK(state({"J1", 38, 20}, "right", recess).state == State::Met);
    CHECK(state({"J1", 28, 20}, "right", recess).state == State::NotMet);
    CHECK(state({"J1", 20, 2}, "top", recess).state == State::Met);
    CHECK(state({"J1", 20, 28}, "bottom", recess).state == State::Met);
    CHECK(state({"J1", 20, 28}, "top", recess).state == State::NotMet);
    CHECK(state({"J1", 35, 12}, "top", recess).state == State::Met);
    // An overhang is at the edge. Pads off the board are not.
    const auto overhang = state({"J1", 39.2, 15}, "right", kOutline);
    CHECK(overhang.state == State::Met);
    CHECK(*overhang.measured == 0.0);
    const auto outside = state({"J1", 45, 15}, "right", kOutline);
    CHECK(outside.state == State::NotMet);
    CHECK_FALSE(outside.measured);
    CHECK_THAT(outside.reason, ContainsSubstring("outside the board"));
    // A pad shape without a known bound uses the pad centers and radii.
    const auto trapezoid = read_kicad_pcb(replaced(board_text({{"J1", 2, 15}}), "smd rect", "smd trapezoid"));
    const auto gap = check_floorplan_rules(trapezoid, floorplan(R"("connectors": [{"ref": "J1", "edge": "left"}])"));
    CHECK(*row(gap, "connectors[0].edge").measured == Approx(1.0));
    // The notch of this board is in front of the body, but the board continues after it.
    const std::string notch = R"((gr_poly (pts (xy 0 0) (xy 40 0) (xy 40 20) (xy 20 20) (xy 20 22) (xy 40 22)
        (xy 40 30) (xy 0 30)) (layer "Edge.Cuts") (width 0.1)))";
    CHECK(state({"J1", 21, 18}, "bottom", notch).state == State::NotMet);
}

TEST_CASE("A rule without a usable part is not checked", "[floorplan_check]") {
    const std::vector<TestPart> parts = {{"U1", 20, 15}, {"C1", 10, 10}, {"D1", 5, 5}, {"D1", 5, 20}, {"E1", 30, 5}};
    const std::vector<std::tuple<std::string, std::string, std::string>> cases = {
        {R"("part_rules": [{"ref": "X9", "fixed_point_mm": [1, 1]}])", "part_rules[0].fixed_point_mm", "no part 'X9'"},
        {R"("part_rules": [{"ref": "D1", "fixed_point_mm": [5, -5]}])", "part_rules[0].fixed_point_mm", "ambiguous: 2 parts"},
        {R"("part_rules": [{"ref": "C1", "attach_to_pin": "X9.1", "max_distance_mm": 3}])", "part_rules[0].max_distance_mm", "no part 'X9'"},
        {R"("part_rules": [{"ref": "C1", "attach_to_pin": "D1.1", "max_distance_mm": 3}])", "part_rules[0].max_distance_mm", "ambiguous"},
        {R"("part_rules": [{"ref": "C1", "attach_to_pin": "U1.99", "max_distance_mm": 3}])", "part_rules[0].max_distance_mm", "no pad or net '99'"},
        {R"("connectors": [{"ref": "X9", "edge": "left", "angle_deg": 0}])", "connectors[0].angle_deg", "no part 'X9'"},
        {R"("connectors": [{"ref": "D1", "edge": "left"}])", "connectors[0].edge", "ambiguous"},
        {R"("blocks": [{"name": "b", "refs": ["X9"], "preferred_side": "front"}])", "blocks[0].preferred_side", "no part 'X9'"},
        {R"("blocks": [{"name": "b", "refs": ["D1"]}])", "blocks[0]", "ambiguous"},
        {R"("blocks": [{"name": "b", "ref_globs": ["C*", "Q*"]}])", "blocks[0]", "glob 'Q*' selects no part"},
        {R"("blocks": [{"name": "b", "sheet_names": ["/x/"]}])", "blocks[0]", "sheet name '/x/' selects no part"},
        {R"("blocks": [{"name": "b", "group_names": ["g"]}])", "blocks[0]", "group name 'g' selects no part"},
        {R"("blocks": [{"name": "b"}])", "blocks[0]", "the block has no parts"},
        {R"("blocks": [{"name": "b", "ref_globs": ["Q*"], "hard_fence_exclusive": true,
          "hard_fence_um": {"x0": 0, "y0": -30000, "x1": 9000, "y1": 0}}])", "blocks[0].hard_fence_exclusive", "selects no part"},
        {R"("blocks": [{"name": "a", "refs": ["C1"]}, {"name": "b", "refs": ["X9"]}],
          "keep_away": [{"block_a": "a", "block_b": "b", "min_distance_um": 1, "hard": true}])", "keep_away[0]", "block 'b': the board has no part"},
        {R"("blocks": [{"name": "a", "refs": ["C1"]}, {"name": "b", "refs": ["C1"]}],
          "keep_away": [{"block_a": "a", "block_b": "b", "min_distance_um": 1, "hard": true}])", "keep_away[0]", "only the same part"},
        {R"("channel_arrays": [{"name": "n", "mode": "hard", "auto_discover": false, "roles": [{"role": "r"}],
          "slices": [{"refs": ["C1"]}, {"refs": ["X9"]}]}])", "channel_arrays[0]", "no part 'X9'"},
        {R"("intent": {"crystal_min_edge_mm": {"X9": 1}})", "intent.crystal_min_edge_mm.X9", "no part 'X9'"},
        {R"("intent": {"radio_max_edge_mm": {"D1": 1}})", "intent.radio_max_edge_mm.D1", "ambiguous"},
        {R"("intent": {"chains": [{"name": "c", "refs": ["U1", "C1", "X9"], "max_detour_ratio": 2}]})", "intent.chains[0].max_detour_ratio", "no part 'X9'"},
        {R"("intent": {"chains": [{"name": "c", "refs": ["U1", "C1"], "max_detour_ratio": 2}]})", "intent.chains[0].refs", "three or more parts"},
        {R"("intent": {"hot_loops": [{"name": "h", "max_area_mm2": 5, "contacts": [{"ref": "D1", "net": "A"}]}]})", "intent.hot_loops[0]", "ambiguous"},
        {R"("intent": {"blocks": [{"name": "b", "refs": ["U1", "C1", "E1"], "foreign_refs": ["X9"]}]})", "intent.blocks[0].foreign_refs[0]", "no part 'X9'"},
    };
    for (const auto& [body, rule, reason] : cases) {
        CAPTURE(body);
        const auto report = check(parts, body);
        const auto& r = row(report, rule);
        CHECK(r.state == State::NotChecked);
        CHECK_FALSE(r.measured);
        CHECK_THAT(r.reason, ContainsSubstring(reason));
        CHECK_FALSE(report.ok());  // A hard rule without a result is not a pass.
        CHECK_FALSE(report.hard_rule_broken());
        CHECK(r.hard == (rule != "blocks[0].preferred_side"));
    }
    // Without an outline, only the rules that need it have no result.
    const auto open = check(parts, R"("connectors": [{"ref": "C1", "edge": "left"}], "part_rules": [
        {"ref": "C1", "board_edge": "any", "fixed_point_mm": [10, -10]}])", "");
    CHECK(row(open, "connectors[0].edge").reason == "the board has no closed outline");
    CHECK(row(open, "part_rules[0].board_edge").reason == "the board has no closed outline");
    CHECK(row(open, "part_rules[0].fixed_point_mm").state == State::Met);
}

TEST_CASE("A rule without a limit is not hard and is not met", "[floorplan_check]") {
    const auto report = check({{"U1", 20, 15}, {"C1", 10, 10}, {"E1", 30, 5}}, R"(
        "part_rules": [{"ref": "C1"}, {"ref": "C1", "attach_to_part": "U1"}, {"ref": "C1", "max_distance_mm": 1}],
        "connectors": [{"ref": "U1", "edge": "none"}],
        "blocks": [{"name": "a", "refs": ["U1"]}, {"name": "b", "refs": ["C1"]}],
        "adjacency": [{"block_a": "a", "block_b": "b"}],
        "channel_arrays": [{"name": "n", "mode": "free", "auto_discover": true}],
        "intent": {"hot_loops": [{"name": "h", "contacts": []}],
                   "blocks": [{"name": "i", "refs": ["U1"], "foreign_refs": []}]})");
    for (const auto* rule : {"part_rules[0]", "part_rules[1].max_distance_mm", "part_rules[2].max_distance_mm",
                             "connectors[0].edge", "adjacency[0]", "channel_arrays[0]", "intent.hot_loops[0]",
                             "intent.blocks[0]"}) {
        CAPTURE(rule);
        CHECK(row(report, rule).state == State::NotChecked);
        CHECK_FALSE(row(report, rule).hard);
        CHECK_FALSE(row(report, rule).reason.empty());
    }
    CHECK(report.count(State::Met) == 2);
    CHECK(report.count(State::NotChecked) == 8);
    CHECK(report.count_hard(State::NotChecked) == 0);
    CHECK(report.ok());
    CHECK(report.count(State::Met) + report.count(State::NotMet) + report.count(State::NotChecked) ==
          static_cast<int>(report.rules.size()));
}

TEST_CASE("The state does not depend on the part order", "[floorplan_check]") {
    std::vector<TestPart> parts = {{"U1", 20, 15}, {"C1", 10, 10}, {"C2", 30, 5}, {"C3", 35, 28}};
    const std::string body = R"("blocks": [{"name": "c", "ref_globs": ["c?"], "hard_fence_um":
        {"x0": 0, "y0": -12000, "x1": 25000, "y1": 0}}, {"name": "u", "refs": ["U1"]}],
        "keep_away": [{"block_a": "c", "block_b": "u", "min_distance_um": 30000, "hard": true}])";
    const auto first = check(parts, body);
    CHECK(row(first, "blocks[0].hard_fence_um").parts == std::vector<std::string>{"C2", "C3"});
    CHECK(row(first, "keep_away[0]").parts == std::vector<std::string>{"C1", "C2", "C3", "U1"});
    std::reverse(parts.begin(), parts.end());
    CHECK(check(parts, body).to_json() == first.to_json());
}

TEST_CASE("A block has the same members by reference, glob, sheet and group", "[floorplan_check]") {
    // The other parts are on a different sheet, so the inference has its own opinion of them.
    const std::vector<TestPart> parts = {{"U1", 10, 10, 0, false, false, "/power/"}, {"C11", 13, 10, 0, false, false, "/power/"},
                                         {"C12", 16, 10, 0, false, false, "/power/"}, {"U2", 30, 20, 0, false, false, "/io/", "B"},
                                         {"C21", 33, 20, 0, false, false, "/io/", "B"}};
    const std::string group = kOutline + R"((group "amp" (uuid "00000000-0000-0000-0000-0000000000ff") (members
        "00000000-0000-0000-0000-000000000001" "00000000-0000-0000-0000-000000000002")))";
    const auto pcb = read_kicad_pcb(board_text(parts, group));
    std::vector<std::string> sheets;
    std::set<std::vector<std::string>> members, checked;
    for (const std::string selector : {R"("refs": ["C11", "C12"])", R"("ref_globs": ["c1*"])", R"("group_names": ["amp"])",
                                       R"("refs": ["C12"], "ref_globs": ["C11"])"}) {
        CAPTURE(selector);
        PlaceRouteLoopOptions options;
        options.placement_mode = PlacementMode::All;
        options.floorplan = floorplan(R"("blocks": [{"name": "mine", "hard_fence_um": {"x0": 0, "y0": -2, "x1": 1, "y1": 0}, )" +
                                      selector + "}]");
        const auto preview = preview_floorplan(pcb, options);
        const auto region = std::find_if(preview.regions.regions.begin(), preview.regions.regions.end(),
                                         [](const auto& r) { return r.source == RegionSource::Floorplan; });
        REQUIRE(region != preview.regions.regions.end());
        members.insert(region->member_refs);
        // No inferred region has a part of the block of the user.
        for (const auto& r : preview.regions.regions)
            for (const auto& ref : r.member_refs) CHECK((&r == &*region || (ref != "C11" && ref != "C12")));
        checked.insert(row(check_floorplan_rules(pcb, options.floorplan), "blocks[0].hard_fence_um").parts);
    }
    CHECK(members == std::set<std::vector<std::string>>{{"C11", "C12"}});
    CHECK(checked == std::set<std::vector<std::string>>{{"C11", "C12"}});

    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.floorplan = floorplan(R"("blocks": [{"name": "mine", "sheet_names": ["/POWER/"]}])");
    const auto preview = preview_floorplan(pcb, options);
    const auto region = std::find_if(preview.regions.regions.begin(), preview.regions.regions.end(),
                                     [](const auto& r) { return r.source == RegionSource::Floorplan; });
    REQUIRE(region != preview.regions.regions.end());
    CHECK(region->member_refs == std::vector<std::string>{"C11", "C12", "U1"});
}

TEST_CASE("The intent object is read strictly", "[floorplan_check]") {
    const auto spec = floorplan(R"("intent": {
        "hot_loops": [{"name": "h", "contacts": [{"ref": "C1", "net": "VIN"}, {"ref": "Q1", "net": "SW"}], "max_area_mm2": 12.5}],
        "chains": [{"name": "c", "refs": ["J1", "C1", "U1"], "max_detour_ratio": 1.5}, {"name": "d", "refs": []}],
        "crystal_min_edge_mm": {"Y1": 2, "Y2": 3.5}, "radio_max_edge_mm": {"RF1": 1},
        "blocks": [{"name": "b", "refs": ["U1"], "foreign_refs": ["U2", "U3"]}]})");
    CHECK_FALSE(spec.empty());
    REQUIRE(spec.intent.hot_loops.size() == 1);
    CHECK(spec.intent.hot_loops[0].contacts[1].reference == "Q1");
    CHECK(spec.intent.hot_loops[0].contacts[1].net == "SW");
    CHECK(spec.intent.hot_loops[0].max_area_mm2 == 12.5);
    REQUIRE(spec.intent.chains.size() == 2);
    CHECK(spec.intent.chains[0].references.size() == 3);
    CHECK(spec.intent.chains[1].max_detour_ratio < 0);
    CHECK(spec.intent.crystal_min_edge_mm == std::vector<std::pair<std::string, double>>{{"Y1", 2}, {"Y2", 3.5}});
    CHECK(spec.intent.radio_max_edge_mm.size() == 1);
    CHECK(spec.intent.blocks[0].foreign_parts == std::vector<std::string>{"U2", "U3"});
    CHECK(floorplan(R"("intent": {})").empty());

    for (const std::string bad : {
             R"([])", R"({"loops": []})", R"({"chains": {}})", R"({"chains": [1]})", R"({"chains": [{"refs": []}]})",
             R"({"chains": [{"name": "", "refs": []}]})", R"({"chains": [{"name": "c"}]})",
             R"({"chains": [{"name": "c", "refs": [""]}]})", R"({"chains": [{"name": "c", "refs": [], "max_detour_ratio": -1}]})",
             R"({"chains": [{"name": "c", "refs": [], "limit": 1}]})", R"({"hot_loops": [{"contacts": []}]})",
             R"({"hot_loops": [{"name": "h"}]})", R"({"hot_loops": [{"name": "h", "contacts": [1]}]})",
             R"({"hot_loops": [{"name": "h", "contacts": [{"ref": "C1"}]}]})",
             R"({"hot_loops": [{"name": "h", "contacts": [{"ref": "C1", "net": "A", "pad": "1"}]}]})",
             R"({"hot_loops": [{"name": "h", "contacts": [], "max_area_mm2": "5"}]})",
             R"({"blocks": [{"name": "b", "refs": []}]})", R"({"crystal_min_edge_mm": []})",
             R"({"crystal_min_edge_mm": {"Y1": -1}})", R"({"radio_max_edge_mm": {"": 1}})"}) {
        CAPTURE(bad);
        FloorplanSpec out;
        std::string error;
        CHECK_FALSE(parse_floorplan_json("{\"schema_version\": 1, \"intent\": " + bad + "}", out, &error));
        CHECK_THAT(error, ContainsSubstring("intent"));
    }
}

TEST_CASE("The output board and the rule report agree at one and four threads", "[floorplan_check][item302]") {
    TempDir d;
    const auto input = d.file("board.kicad_pcb", board_text({{"R1", 10, 10}, {"U1", 20, 15}, {"D1", 30, 20}}));
    const auto rules = d.file("rules.json", R"({"schema_version":1,"part_rules":[
        {"ref":"U1","fixed_point_mm":[9.125,-8.125]},
        {"ref":"R1","attach_to_pin":"U1.1","max_distance_mm":3},
        {"ref":"D1","board_edge":"east","edge_margin_mm":1}
    ]})");
    const auto run = [&](const std::string& threads) {
        const auto output = d.at("placed" + threads + ".kicad_pcb");
        const auto report = d.at("place" + threads + ".json");
        const auto placed = cli({"--pcb-in", input, "--place", "all", "--place-only", "--floorplan", rules,
                                  "--threads", threads, "--pcb-out", output, "--place-report", report});
        INFO(placed.err);
        REQUIRE(placed.code == kExitOk);
        CHECK_THAT(placed.err, ContainsSubstring("3 met, 0 not met, 0 not checked"));
        return std::pair(slurp(output), slurp(report));
    };
    const auto one = run("1");
    const auto four = run("4");
    CHECK(one.first == four.first);
    CHECK(one.second == four.second);
    CHECK(one.first != slurp(input));
}

TEST_CASE("Placement without part rules retains the output bytes of 6d53097a", "[floorplan_check][item302]") {
    TempDir d;
    const auto input = d.file("input.kicad_pcb", board_text({{"R1", 10, 10}, {"U1", 20, 15}, {"D1", 30, 20}}));
    const auto output = d.at("placed.kicad_pcb");
    const auto placed = cli({"--pcb-in", input, "--place", "all", "--place-only", "--place-designators", "off",
                              "--pcb-out", output});
    INFO(placed.err);
    REQUIRE(placed.code == kExitOk);
    CHECK(slurp(input) != slurp(output));
    CHECK(input_sha256(slurp(output)) == "9f25c3027935ff07d222c7581f9fefb3ba61671541b4a44580f7cccf5d7d679b");
}

TEST_CASE("cli: an impossible part rule is not met on a real board", "[cli][floorplan_check]") {
    TempDir d;
    const auto rules = d.file("rules.json", kImpossible);
    const auto before = slurp(kUsbBoard);

    // Before item 346, this run gave exit code 0 and "ok": true.
    const auto placed = cli({"--pcb-in", kUsbBoard, "--place", "missing", "--place-only", "--floorplan", rules,
                             "--pcb-out", d.at("out.kicad_pcb"), "--place-report", d.at("place.json")});
    CHECK(placed.code == kExitDrcFailed);
    CHECK_THAT(placed.err, ContainsSubstring("part_rules[0].max_distance_mm: not_met: C1 to J1.A4"));
    const auto report = slurp(d.at("place.json"));
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(report).parse(json, error));
    CHECK_FALSE(json.obj_val.at("ok").bool_val);
    CHECK(json.obj_val.at("legality").obj_val.at("ok").bool_val);  // The placement is legal. The rule is not met.
    CHECK_FALSE(json.obj_val.at("floorplan_rules").obj_val.at("ok").bool_val);

    // The rule changes the report only.
    const auto plain = cli({"--pcb-in", kUsbBoard, "--place", "missing", "--place-only", "--pcb-out",
                            d.at("plain.kicad_pcb"), "--place-report", d.at("plain.json")});
    CHECK(plain.code == kExitOk);
    CHECK(slurp(d.at("plain.kicad_pcb")) == slurp(d.at("out.kicad_pcb")));
    CHECK(slurp(d.at("plain.json")).find("floorplan_rules") == std::string::npos);
    CHECK(plain.err.find("floorplan") == std::string::npos);

    const auto checked = cli({"--pcb-in", kUsbBoard, "--check-floorplan", rules, "--report", d.at("check.json")});
    CHECK(checked.code == kExitDrcFailed);
    CHECK(checked.out.empty());
    CHECK_THAT(slurp(d.at("check.json")), ContainsSubstring("\"state\": \"not_met\""));
    CHECK_THAT(slurp(d.at("check.json")), ContainsSubstring("\"limit\": 0.010000"));
    CHECK(slurp(kUsbBoard) == before);

    // The loop and the layout reuse write the board and give the same exit code.
    const auto small = d.file("small.kicad_pcb", board_text({{"U1", 20, 15, 0, false, true}, {"C1", 10, 10}}));
    const auto near = d.file("near.json", replaced(kImpossible, "J1.A4", "U1.1"));
    const auto loop = cli({"--pcb-in", small, "--place", "missing", "--place-rounds", "1", "--floorplan", near,
                           "--pcb-out", d.at("loop.kicad_pcb")});
    CHECK(loop.code == kExitDrcFailed);
    CHECK_THAT(loop.err, ContainsSubstring("0 met, 1 not met, 0 not checked"));
    CHECK(fs::exists(d.at("loop.kicad_pcb")));
    const auto reuse = cli({"--pcb-in", small, "--reuse-layout", small, "--floorplan", near,
                            "--pcb-out", d.at("reuse.kicad_pcb")});
    CHECK(reuse.code == kExitDrcFailed);
    CHECK_THAT(reuse.err, ContainsSubstring("0 met, 1 not met, 0 not checked"));
    CHECK(fs::exists(d.at("reuse.kicad_pcb")));
}

TEST_CASE("cli: --check-floorplan has an exit code for each result", "[cli][floorplan_check]") {
    TempDir d;
    const auto board = d.file("b.kicad_pcb", board_text({{"U1", 20, 15}, {"C1", 10, 10, 0, false, true}}));
    const auto run = [&](const std::string& body) {
        return cli({"--pcb-in", board, "--check-floorplan", d.file("f.json", "{\"schema_version\": 1, " + body + "}")});
    };
    const auto met = run(R"("part_rules": [{"ref": "C1", "fixed_point_mm": [10, -10]}])");
    CHECK(met.code == kExitOk);
    CHECK(met.err == "floorplan: 1 met, 0 not met, 0 not checked\n");
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(met.out).parse(json, error));
    CHECK(json.obj_val.at("floorplan_rules").obj_val.at("met").num_val == 1);

    CHECK(run(R"("part_rules": [{"ref": "C1", "fixed_point_mm": [11, -10]}])").code == kExitDrcFailed);
    const auto open = run(R"("part_rules": [{"ref": "C9", "fixed_point_mm": [11, -10]}])");
    CHECK(open.code == kExitPartial);
    CHECK_THAT(open.err, ContainsSubstring("not_checked: C9: the board has no part 'C9'"));
    // A soft rule never changes the exit code.
    const auto soft = run(R"("blocks": [{"name": "b", "refs": ["C1"], "preferred_side": "back"}])");
    CHECK(soft.code == kExitOk);
    CHECK_THAT(soft.err, ContainsSubstring("not_met (soft)"));
    CHECK(soft.err.find("measured 1.000, limit <= 0.000 parts") != std::string::npos);

    const auto rules = d.at("f.json");
    const auto usage = [&](std::vector<std::string> args) {
        const auto r = cli(args);
        CAPTURE(r.err);
        CHECK(r.code == kExitUsage);
        CHECK_FALSE(r.err.empty());
    };
    usage({"--check-floorplan", rules});
    usage({"--check-floorplan"});
    usage({"--pcb-in", board, "--check-floorplan", rules, "--check-floorplan", rules});
    usage({"--pcb-in", board, "--pcb-in", board, "--check-floorplan", rules});
    usage({"--pcb-in", board, "--check-floorplan", rules, "--place", "all"});
    usage({"--pcb-in", board, "--check-floorplan", rules, "--pcb-out", d.at("o.kicad_pcb")});
    usage({"--pcb-in", board, "--check-floorplan", rules, "--report", board});
    usage({"--pcb-in", board, "--check-floorplan", rules, "--report", rules});
    usage({"--pcb-in", board, "--check-floorplan", d.file("bad.json", "{}")});
    CHECK(slurp(board) == board_text({{"U1", 20, 15}, {"C1", 10, 10, 0, false, true}}));
    CHECK(cli({"--pcb-in", board, "--check-floorplan", d.at("missing.json")}).code == kExitError);
    CHECK(cli({"--pcb-in", d.at("missing.kicad_pcb"), "--check-floorplan", rules}).code == kExitError);
}

TEST_CASE("cli: a hard rule without a result is not a pass and does not stop a placement", "[cli][floorplan_check]") {
    TempDir d;
    const TestPart anchor{"U1", 20, 15, 0, false, true};
    const auto one = d.file("one.kicad_pcb", board_text({anchor, {"C1", 10, 10, 0, false, true}}));
    const auto two = d.file("two.kicad_pcb", board_text({anchor, {"D1", 10, 10, 0, false, true}, {"D1", 10, 20, 0, false, true}}));
    const auto parsed = [](const std::string& text) {
        detail::JsonValue json;
        std::string error;
        INFO(text << error);
        REQUIRE(detail::StrictJsonParser(text).parse(json, error));
        return json;
    };
    struct Case {
        const char* name;
        std::string board, body;
        int checked;           // exit code of --check-floorplan
        bool ok, broken;       // floorplan_rules.ok, and a hard rule that is not met
        bool refused = false;  // The placement refuses the file before it starts.
    };
    const std::string unknown = R"({"ref": "X9", "fixed_point_mm": [1, 1]})";
    const std::string wrong = R"({"ref": "C1", "fixed_point_mm": [11, -10]})";
    const std::vector<Case> cases = {
        {"unknown part", one, "\"part_rules\": [" + unknown + "]", kExitPartial, false, false},
        {"shared reference", two, R"("part_rules": [{"ref": "D1", "fixed_point_mm": [10, -10]}])", kExitPartial, false, false},
        {"empty glob", one, R"("blocks": [{"name": "b", "ref_globs": ["Q*"]}])", kExitPartial, false, false, true},
        {"block without parts", one, R"("blocks": [{"name": "b"}])", kExitPartial, false, false},
        {"not met and not checked", one, "\"part_rules\": [" + unknown + ", " + wrong + "]", kExitDrcFailed, false, true},
        {"soft rules only", one, R"("blocks": [{"name": "b", "refs": ["C1"], "preferred_side": "back"}, {"name": "u", "refs": ["U1"]}],
          "adjacency": [{"block_a": "b", "block_b": "u"}])", kExitOk, true, false},
    };
    for (const auto& c : cases) {
        CAPTURE(c.name);
        const auto rules = d.file("rules.json", "{\"schema_version\": 1, " + c.body + "}");
        const auto checked = cli({"--pcb-in", c.board, "--check-floorplan", rules});
        CHECK(checked.code == c.checked);
        const auto result = parsed(checked.out).obj_val.at("floorplan_rules");
        CHECK(result.obj_val.at("ok").bool_val == c.ok);
        CHECK((result.obj_val.at("hard_not_met").num_val > 0) == c.broken);
        if (c.name == std::string("soft rules only")) {
            CHECK(result.obj_val.at("not_met").num_val == 1);
            CHECK(result.obj_val.at("not_checked").num_val == 1);
        }

        const std::vector<std::vector<std::string>> runs = {
            {"--place", "missing", "--place-only"}, {"--place", "missing", "--place-rounds", "1"}, {"--reuse-layout", c.board}};
        for (const auto& mode : runs) {
            CAPTURE(mode.front(), mode.back());
            std::vector<std::string> args = {"--pcb-in", c.board, "--place-report", d.at("report.json")};
            args.insert(args.end(), mode.begin(), mode.end());
            const auto plain = cli(args);  // Item 352: a shared reference stops this run also without a file.
            fs::remove(d.at("report.json"));
            args.insert(args.end(), {"--floorplan", rules});
            const auto ruled = cli(args);
            CAPTURE(plain.code, ruled.err);
            CHECK(ruled.code == (c.refused ? kExitError : c.broken ? kExitDrcFailed : plain.code));
            if (c.refused || plain.code == kExitError) continue;
            const auto report = parsed(slurp(d.at("report.json"))).obj_val;
            CHECK(report.at("floorplan_rules").obj_val.at("ok").bool_val == c.ok);
            if (mode.back() == "--place-only")
                CHECK(report.at("ok").bool_val == (ruled.code == kExitOk));
        }
        if (c.board == one) {
            CHECK(cli({"--pcb-in", one, "--place", "missing", "--place-only"}).code == kExitOk);
            CHECK(cli({"--pcb-in", one, "--place", "missing", "--place-rounds", "1"}).code == kExitOk);
            CHECK(cli({"--pcb-in", one, "--reuse-layout", one}).code == kExitOk);
        }
    }
}

TEST_CASE("The loop and the layout reuse report the rules of the user", "[floorplan_check]") {
    const auto text = board_text({{"U1", 20, 15, 0, false, true}, {"C1", 10, 10, 0, false, true}, {"C2", 30, 10}});
    const auto pcb = read_kicad_pcb(text);
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.max_rounds = 1;
    options.write_back_pcb = true;
    const auto plain = run_place_route_verify_loop(pcb, options);
    CHECK(plain.floorplan_rules.rules.empty());
    CHECK(format_place_route_loop_json(plain).find("floorplan_rules") == std::string::npos);

    options.floorplan = floorplan(R"("part_rules": [{"ref": "C1", "fixed_point_mm": [11, -10]}])");
    const auto ruled = run_place_route_verify_loop(pcb, options);
    CHECK(ruled.final_pcb_text == plain.final_pcb_text);
    CHECK(ruled.verdict == LoopVerdict::Uncorrectable);
    CHECK(ruled.recommended_exit_code == 1);
    REQUIRE_FALSE(ruled.unmet_requirements.empty());
    CHECK(ruled.unmet_requirements.back().kind == "floorplan");
    CHECK(ruled.unmet_requirements.back().actual_value == Approx(1.0));
    CHECK(ruled.unmet_requirements.size() == plain.unmet_requirements.size() + 1);
    CHECK_THAT(format_place_route_loop_json(ruled), ContainsSubstring("\"floorplan_rules\":{\"ok\": false"));

    const auto reused = reuse_layout(pcb, pcb, ReuseVariant::Keep, options.floorplan);
    CHECK(reused.ok());
    CHECK_FALSE(reused.floorplan_rules.ok());
    CHECK_THAT(reused.to_json(), ContainsSubstring("\"floorplan_rules\":{\"ok\": false"));
    CHECK(reuse_layout(pcb, pcb, ReuseVariant::Keep).to_json().find("floorplan_rules") == std::string::npos);
}

TEST_CASE("Floorplan check lists conflicting UUIDs for shared refs and accepts UUID selectors",
          "[floorplan_check][item352]") {
    const std::string pcb_txt =
        "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n"
        "\t(layers (0 \"F.Cu\" signal) (39 \"F.CrtYd\" user) (44 \"Edge.Cuts\" user))\n"
        "\t(net 0 \"\") (net 1 \"A\")\n"
        "\t(gr_rect (start 0 0) (end 40 30) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"Test:FP\" (layer \"F.Cu\") (uuid \"uuid-d1-first\") (at 5 5)\n"
        "\t\t(property \"Reference\" \"D1\")\n"
        "\t\t(fp_rect (start -1 -1) (end 1 1) (layer \"F.CrtYd\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"A\"))\n"
        "\t)\n"
        "\t(footprint \"Test:FP\" (layer \"F.Cu\") (uuid \"uuid-d1-second\") (at 25 15)\n"
        "\t\t(property \"Reference\" \"D1\")\n"
        "\t\t(fp_rect (start -1 -1) (end 1 1) (layer \"F.CrtYd\"))\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"A\"))\n"
        "\t)\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(pcb_txt);

    const FloorplanSpec amb = floorplan(R"("part_rules": [{"ref": "D1", "fixed_point_mm": [5, -5]}])");
    const auto rep_amb = check_floorplan_rules(pcb, amb);
    REQUIRE(rep_amb.rules.size() == 1);
    CHECK(rep_amb.rules[0].state == State::NotChecked);
    CHECK_THAT(rep_amb.rules[0].reason, ContainsSubstring("ambiguous"));
    CHECK_THAT(rep_amb.rules[0].reason, ContainsSubstring("uuid-d1-first"));
    CHECK_THAT(rep_amb.rules[0].reason, ContainsSubstring("uuid-d1-second"));

    const FloorplanSpec by_uuid = floorplan(
        R"("part_rules": [{"ref": "uuid-d1-first", "fixed_point_mm": [5, -5]}],
           "blocks": [{"name": "second", "refs": ["uuid-d1-second"],
                       "hard_fence_um": {"x0": 20000, "y0": -20000, "x1": 30000, "y1": -10000}}])");
    const auto rep_uuid = check_floorplan_rules(pcb, by_uuid);
    CHECK(rep_uuid.ok());
    CHECK(std::cmp_equal(rep_uuid.count(State::Met), rep_uuid.rules.size()));
}
