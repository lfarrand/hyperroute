// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 332: KiCad gap rules for the placer. The expected results are from KiCad 10.0.9.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/channel_arrays.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_heights.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/placement_reuse.hpp"
#include "kr/placement_rules.hpp"
#include "kr/placer.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

struct Fp {
    std::string ref;
    double x = 0, y = 0;      // mm
    std::string extra = {};   // more child nodes
    std::string side = "F";
    double angle = 0;
    double w = 2, h = 2;
    bool locked = false;
};

std::string footprint(const Fp& f) {
    std::ostringstream o;
    o << "(footprint \"L:P\" " << (f.locked ? "(locked yes) " : "") << "(layer \"" << f.side << ".Cu\") (uuid \"u-"
      << f.ref << "\") (at " << f.x << " " << f.y << " " << f.angle << ") "
      << "(property \"Reference\" \"" << f.ref << "\" (at 0 0 0) (layer \"" << f.side << ".Fab\")) "
      << "(property \"Value\" \"v\" (at 0 0 0) (layer \"" << f.side << ".Fab\")) (attr smd) " << f.extra
      << " (fp_rect (start " << -f.w / 2 << " " << -f.h / 2 << ") (end " << f.w / 2 << " " << f.h / 2
      << ") (stroke (width 0.05) (type solid)) (fill no) (layer \"" << f.side << ".CrtYd\")) "
      << "(pad \"1\" smd rect (at 0 0 " << f.angle << ") (size 0.5 0.5) (layers \"" << f.side
      << ".Cu\") (net 1 \"N\")))\n";
    return o.str();
}

std::string pcb_text(const std::vector<Fp>& parts, const std::string& extra = "", double size = 60) {
    std::ostringstream o;
    o << "(kicad_pcb (version 20260206) (generator \"test\") (general (thickness 1.6))\n"
      << "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user) (31 \"F.CrtYd\" user) "
      << "(29 \"B.CrtYd\" user) (35 \"F.Fab\" user) (33 \"B.Fab\" user))\n(net 0 \"\") (net 1 \"N\")\n"
      << "(gr_rect (start 0 0) (end " << size << " " << size
      << ") (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\"))\n";
    for (const auto& p : parts) o << footprint(p);
    o << extra << ")\n";
    return o.str();
}

KiCadDesignRules dru(const std::string& text) {
    KiCadDesignRules rules;
    rules.placement_rules = parse_placement_rules("(version 1)\n" + text);
    return rules;
}

std::string rule(const std::string& kind, const std::string& min, const std::string& condition = "",
                 const std::string& name = "r", const std::string& extra = "") {
    return "(rule \"" + name + "\" " + extra + " (constraint " + kind + " (min " + min + "))" +
           (condition.empty() ? "" : " (condition \"" + condition + "\")") + ")\n";
}
// The same rule with (max ...) or (opt ...) and no minimum.
std::string without_min(std::string text) {
    const auto at = text.find("(min ");
    return text.replace(at, 5, "(max ");
}
const std::string kCy = "courtyard_clearance";
const std::string kPhys = "physical_clearance";
const std::string kPair = "A.Reference == 'R1' && B.Reference == 'R2'";

PlacementLegalityReport check(const std::vector<Fp>& parts, const std::string& rules, const std::string& extra = "") {
    const auto r = dru(rules);
    return check_placement_legality(extract_placement_board_from_text(pcb_text(parts, extra)), &r);
}

int count(const PlacementLegalityReport& rep, PlacementViolationKind kind) {
    return static_cast<int>(std::count_if(rep.violations.begin(), rep.violations.end(),
                                          [&](const auto& v) { return v.kind == kind; }));
}

// The result for two parts with a distance of 0.5 mm: the rule applies, it does not, or it has no result.
enum class Hit { Yes, No, Unknown };
Hit hit(const PlacementLegalityReport& rep) {
    if (count(rep, PlacementViolationKind::RuleNotEvaluated)) return Hit::Unknown;
    return count(rep, PlacementViolationKind::CourtyardGap) + count(rep, PlacementViolationKind::EdgeGap) ? Hit::Yes
                                                                                                          : Hit::No;
}

double box_gap(const Box& a, const Box& b) {
    return std::hypot(std::max({0.0, a.x0 - b.x1, b.x0 - a.x1}), std::max({0.0, a.y0 - b.y1, b.y0 - a.y1}));
}

PlacerBoard placer_board(const std::string& text, const KiCadDesignRules& rules) {
    const auto pcb = read_kicad_pcb(text);
    return build_placer_board_from_placement(extract_placement_board(pcb), pcb, &rules);
}

}  // namespace

TEST_CASE("Gap rules: the reader keeps the source order and names each rule that it cannot use",
          "[placement_rules]") {
    const auto rules = parse_placement_rules(
        "(version 1)\n"
        "(rule other (constraint clearance (min 1mm)))\n"
        "(rule a (constraint courtyard_clearance (min 1mm)) (constraint physical_clearance (min 10mil)))\n"
        "(rule b (layer \"F.Cu\") (severity warning) (condition \"A.Type == 'Footprint'\")"
        " (constraint courtyard_clearance (min -0.1in)))\n"
        "(rule zero (constraint courtyard_clearance (min 0)))\n"
        "(rule no_unit (constraint courtyard_clearance (min 1)))\n"
        "(rule bad_unit (constraint courtyard_clearance (min 100um)))\n"
        "(rule sum (constraint courtyard_clearance (min \"0.5mm + 0.4mm\")))\n"
        "(rule node (when x) (constraint courtyard_clearance (min 1mm)))\n");
    REQUIRE(rules.size() == 7);
    CHECK(rules[0].name == "a");
    CHECK(rules[0].courtyard_um.value() == Approx(1000));
    CHECK(rules[0].physical_um.value() == Approx(254));
    CHECK(rules[0].severity == "error");
    CHECK(rules[1].layer == "F.Cu");
    CHECK(rules[1].severity == "warning");
    CHECK(rules[1].condition == "A.Type == 'Footprint'");
    CHECK(rules[1].courtyard_um.value() == Approx(-2540));
    CHECK_FALSE(rules[1].physical_um);
    CHECK(rules[2].courtyard_um.value() == 0.0);
    for (int i = 0; i < 3; ++i) CHECK(rules[static_cast<std::size_t>(i)].problem.empty());
    for (std::size_t i = 3; i < 7; ++i) {
        INFO(rules[i].name);
        CHECK_FALSE(rules[i].problem.empty());
    }
    CHECK(PlacementRuleTable::build(extract_placement_board_from_text(pcb_text({})),
                                    dru("(rule c (constraint clearance (min 1mm)))")) == nullptr);
}

TEST_CASE("Gap rules: a pair on each side of the limit", "[placement_rules]") {
    const auto pair = [](double gap) { return std::vector<Fp>{{"R1", 20, 20}, {"R2", 22 + gap, 20}}; };
    const std::string one = rule(kCy, "1mm");
    CHECK(check(pair(0.991), one).legal);
    const auto rep = check(pair(0.989), one);
    CHECK_FALSE(rep.legal);
    REQUIRE(rep.violations.size() == 1);
    CHECK(rep.violations[0].kind == PlacementViolationKind::CourtyardGap);
    CHECK(rep.violations[0].part_ref == "R1");
    CHECK(rep.violations[0].other_ref == "R2");
    CHECK(rep.violations[0].rule == "r");
    CHECK_THAT(rep.violations[0].detail, ContainsSubstring("rule 'r'") && ContainsSubstring("0.989 mm") &&
                                             ContainsSubstring("1.000 mm"));
    CHECK_THAT(rep.to_json(), ContainsSubstring("courtyard_gap"));

    // Without the rule, the same pair is legal.
    CHECK(check(pair(0.989), "").legal);
    // An overlap has its own kind.
    const auto over = check(pair(-0.5), one);
    REQUIRE(over.violations.size() == 1);
    CHECK(over.violations[0].kind == PlacementViolationKind::CourtyardOverlap);
    // KiCad compares the parts on one side only.
    CHECK(check({{"R1", 20, 20}, {"R2", 22.1, 20, "", "B"}}, one).legal);
    CHECK_FALSE(check({{"R1", 20, 20, "", "B"}, {"R2", 22.1, 20, "", "B"}}, one).legal);
    // A turned part: KiCad measures the true outline (0.0979 mm - 0.010 mm).
    CHECK_FALSE(check({{"R1", 20, 20, "", "F", 45}, {"R2", 22.5, 20}}, rule(kCy, "0.2mm")).legal);
    CHECK(check({{"R1", 20, 20, "", "F", 45}, {"R2", 22.5, 20}}, rule(kCy, "0.09mm")).legal);
}

TEST_CASE("Gap rules: a gap of 0 permits contact and refuses an overlap", "[placement_rules]") {
    for (const std::string& text : {std::string(), rule(kCy, "0"), rule(kCy, "0mm")}) {
        CHECK(check({{"R1", 20, 20}, {"R2", 22, 20}}, text).legal);
        CHECK(count(check({{"R1", 20, 20}, {"R2", 21.9, 20}}, text), PlacementViolationKind::CourtyardOverlap) == 1);
    }
    // KiCad has no finding for a physical rule of 0 mm.
    CHECK(check({{"R1", 20, 20}, {"R2", 21.9, 20}}, rule(kCy, "-1mm") + rule(kPhys, "0mm", kPair)).legal);
    // A negative value permits the overlap in KiCad.
    CHECK(check({{"R1", 20, 20}, {"R2", 21.9, 20}}, rule(kCy, "-0.1mm")).legal);
    CHECK(check({{"R1", 20, 20}, {"R2", 21.9, 20}}, rule(kCy, "1mm", "", "r", "(severity ignore)")).legal);
    const auto warn = check({{"R1", 20, 20}, {"R2", 22.5, 20}}, rule(kCy, "1mm", "", "r", "(severity warning)"));
    REQUIRE(warn.violations.size() == 1);
    CHECK(warn.violations[0].severity == "warning");
    CHECK(warn.legal);
}

TEST_CASE("Gap rules: a rule for one pair or one component class", "[placement_rules]") {
    const std::vector<Fp> parts{{"R1", 20, 20, "(component_classes (class \"HV\"))"}, {"R2", 22.5, 20}, {"R3", 25, 20}};
    const auto pair = check(parts, rule(kCy, "1mm", "A.Reference == 'R3' && B.Reference == 'R2'"));
    REQUIRE(pair.violations.size() == 1);
    CHECK(pair.violations[0].part_ref == "R2");
    CHECK(pair.violations[0].other_ref == "R3");
    const auto cls = check(parts, rule(kCy, "1mm", "A.hasComponentClass('HV')"));
    REQUIRE(cls.violations.size() == 1);
    CHECK(cls.violations[0].part_ref == "R1");
    CHECK(cls.violations[0].other_ref == "R2");

    // The later rule applies, also if it is smaller.
    const std::string big = rule(kCy, "1mm", "", "big"), small = rule(kCy, "0.2mm", "A.Reference == 'R1'", "small");
    CHECK(count(check(parts, big + small), PlacementViolationKind::CourtyardGap) == 1);
    CHECK(count(check(parts, small + big), PlacementViolationKind::CourtyardGap) == 2);

    // The project can give a class to the part. The board file does not show it.
    auto rules = dru(rule(kCy, "1mm", "A.hasComponentClass('PWR')"));
    const auto board = extract_placement_board_from_text(pcb_text(parts));
    CHECK(check_placement_legality(board, &rules).legal);
    rules.project_component_classes = {"PWR"};
    const auto unknown = check_placement_legality(board, &rules);
    REQUIRE(unknown.violations.size() == 1);
    CHECK(unknown.violations[0].kind == PlacementViolationKind::RuleNotEvaluated);
    CHECK_THAT(unknown.violations[0].detail, ContainsSubstring("2 cases"));
    rules.project_component_classes.clear();
    rules.sheet_component_classes = true;
    CHECK(count(check_placement_legality(board, &rules), PlacementViolationKind::RuleNotEvaluated) == 1);
}

TEST_CASE("Gap rules: conditions give the same result as KiCad", "[placement_rules]") {
    struct Case {
        std::string condition;
        Hit expected;
        std::string extra = {};  // child nodes of R1
        std::string rule_extra = {};
    };
    const std::string sheet = "(sheetname \"/top/kid/\") (sheetfile \"a.kicad_sch\")";
    const std::string hv = "(component_classes (class \"HV\"))";
    const std::string two = "(component_classes (class \"HV\") (class \"X\"))";
    const std::vector<Case> cases{
        {"", Hit::Yes},
        {"A.Reference == 'R1'", Hit::Yes},
        {"'R1' == A.Reference", Hit::Yes},
        {"A.Reference == 'r?'", Hit::Yes},
        {"A.Reference == 'R1' && B.Reference == 'R1'", Hit::No},
        {"A.Reference == 'R9' || B.Reference == 'R2'", Hit::Yes},
        {"(A.Reference == 'R1') && !(B.Reference == 'R1')", Hit::Yes},
        {"!(A.Reference == 'R1') && B.Reference == 'R1'", Hit::Yes},
        {"A.Reference != 'R*'", Hit::No},
        {"1 == 1", Hit::Yes},
        {"A.Type == 'footprint'", Hit::Yes},
        {"A.Type == 'Graphic'", Hit::No},
        {"A.Layer == 'F.Cu'", Hit::Yes},
        {"A.Layer == 'F.CrtYd'", Hit::No},
        {"A.Layer == B.Layer", Hit::Yes},
        {"A.existsOnLayer('F.Cu')", Hit::Yes},
        {"A.existsOnLayer('F.CrtYd')", Hit::No},
        {"A.hasComponentClass('HV')", Hit::Yes, hv},
        {"A.hasComponentClass('hv')", Hit::No, hv},
        {"A.ComponentClass == 'hv'", Hit::Yes, hv},
        {"A.ComponentClass == 'HV'", Hit::No, two},
        {"A.ComponentClass == 'HV,X'", Hit::Yes, two},
        {"A.ComponentClass == 'X,HV'", Hit::Unknown, two},
        {"A.ComponentClass == B.ComponentClass", Hit::Yes},
        {"A.ComponentClass == B.ComponentClass", Hit::No, hv},
        {"A.ComponentClass != B.ComponentClass", Hit::Yes, hv},
        {"A.memberOfFootprint('R1')", Hit::No},
        {"A.NetClass == 'Default'", Hit::No},
        {"A.NetName != 'N'", Hit::No},
        {"A.hasNetclass('Default')", Hit::No},
        {"!A.hasNetclass('Default')", Hit::Yes},
        {"A.Library_Link == 'L:*'", Hit::Yes},
        {"A.getField('Value') == 'v'", Hit::Yes},
        {"A.getField('Reference') == 'R1'", Hit::Yes},
        {"A.getField('MPN') == 'X'", Hit::Yes, "(property \"MPN\" \"X\" (at 0 0 0) (layer \"F.Fab\"))"},
        {"A.getField('Value') == B.getField('Value')", Hit::Yes},
        {"A.memberOfSheetOrChildren('/top')", Hit::Yes, sheet},
        {"A.memberOfSheet('/top')", Hit::No, sheet},
        {"A.memberOfSheet('/top/kid')", Hit::Yes, sheet},
        {"A.memberOfSheet('/top*')", Hit::Yes, sheet},
        {"A.memberOfGroup('grp*')", Hit::Yes},
        {"A.memberOfGroup('other')", Hit::No},
        {"", Hit::Yes, "", "(layer F.Cu)"},
        {"", Hit::Yes, "", "(layer outer)"},
        {"", Hit::No, "", "(layer inner)"},
        {"", Hit::No, "", "(layer B.Cu)"},
        {"", Hit::No, "", "(layer F.CrtYd)"},
        {"", Hit::No, "", "(layer F.Courtyard)"},
        // This reader has no result for these. It reports the rule.
        {"A.Orientation == 0 deg", Hit::Unknown},
        {"A.Thickness > 3", Hit::Unknown},
        {"A.intersectsArea('x')", Hit::Unknown},
        {"A.Description == 'x'", Hit::Unknown},
        {"A.getField('None') == 'x'", Hit::Unknown},
        {"A.existsOnLayer('Top')", Hit::Unknown},
        {"A.Reference", Hit::Unknown},
        {"A.Reference == ", Hit::Unknown},
        {"(A.Reference == 'R1'", Hit::Unknown},
        {"C.Reference == 'R1'", Hit::Unknown},
        {"A.memberOfSheet('')", Hit::Unknown},
        // A part of a condition can be sufficient.
        {"A.Orientation == 0 deg", Hit::Unknown},
        {"A.Reference == 'R9' && A.intersectsArea('x')", Hit::No},
        {"A.Type == 'Footprint' || A.intersectsArea('x')", Hit::Yes},
    };
    const std::string group = "(group \"grpX\" (uuid \"g\") (members \"u-R1\"))";
    for (const auto& c : cases) {
        INFO(c.condition << " " << c.extra << " " << c.rule_extra);
        const auto rep = check({{"R1", 20, 20, c.extra}, {"R2", 22.5, 20}},
                               rule(kCy, "1mm", c.condition, "r", c.rule_extra), group);
        CHECK(static_cast<int>(hit(rep)) == static_cast<int>(c.expected));
        CHECK(rep.legal == (c.expected == Hit::No));
    }
    const std::string deep = std::string(80, '(') + "1 == 1" + std::string(80, ')');
    CHECK(static_cast<int>(hit(check({{"R1", 20, 20}, {"R2", 22.5, 20}}, rule(kCy, "1mm", deep)))) ==
          static_cast<int>(Hit::Unknown));
    // The rule has no result for each pair, but the gap is sufficient.
    CHECK(check({{"R1", 20, 20}, {"R2", 23.5, 20}}, rule(kCy, "1mm", "A.intersectsArea('x')")).legal);
    // It is not known if the rule permits this overlap.
    CHECK(static_cast<int>(hit(check({{"R1", 20, 20}, {"R2", 21, 20}},
                                     rule(kCy, "-1mm", "A.intersectsArea('x')")))) == static_cast<int>(Hit::Unknown));
    // A rule that the reader cannot use gives a message for each board.
    const auto broken = check({{"R1", 20, 20}}, rule(kCy, "1"));
    REQUIRE(broken.violations.size() == 1);
    CHECK(broken.violations[0].kind == PlacementViolationKind::RuleNotEvaluated);
    CHECK_FALSE(broken.legal);
}

TEST_CASE("Gap rules: a part near a straight edge, a curved edge and a cutout", "[placement_rules]") {
    const std::string to_edge = "B.Layer == 'Edge.Cuts'";
    const auto near = [&](double gap, const std::string& condition, const std::string& extra = "",
                          const std::string& min = "3mm") {
        return hit(check({{"R1", 1 + gap, 30}}, rule(kPhys, min, condition, "r", extra)));
    };
    // Half of the edge line (0.05 mm) and, for the courtyard line, its half width (0.025 mm) count.
    CHECK(near(3.076, to_edge) == Hit::No);
    CHECK(near(3.074, to_edge) == Hit::Yes);
    CHECK(near(3.046, to_edge + " && A.Type == 'Footprint'") == Hit::No);
    CHECK(near(3.044, to_edge + " && A.Type == 'Footprint'") == Hit::Yes);
    CHECK(near(1, to_edge, "(layer F.CrtYd)") == Hit::Yes);
    CHECK(near(1, to_edge, "(layer F.Courtyard)") == Hit::Yes);
    CHECK(near(1, to_edge, "(layer B.CrtYd)") == Hit::No);
    CHECK(near(1, "A.Layer == 'F.CrtYd' && " + to_edge) == Hit::Yes);
    CHECK(near(1, "A.memberOfFootprint('R1') && " + to_edge) == Hit::Yes);
    CHECK(near(1, "B.Type == 'Graphic'") == Hit::Yes);
    CHECK(near(1, "B.Type == 'Shape'") == Hit::No);
    CHECK(near(1, "B.Layer == 'Edge*'") == Hit::Yes);
    CHECK(near(1, "A.Reference == 'R1' && B.Reference != 'R9'") == Hit::No);
    CHECK(near(1, "A.Reference == 'R1' && L == 'Edge.Cuts'") == Hit::No);
    CHECK(near(1, to_edge, "", "-1mm") == Hit::No);
    CHECK(near(1, "A.existsOnLayer('Edge.Cuts') && B.memberOfGroup('x')") == Hit::Unknown);
    CHECK(hit(check({{"R1", 2, 30, "", "B"}}, rule(kPhys, "3mm", to_edge, "r", "(layer B.CrtYd)"))) == Hit::Yes);
    const auto rep = check({{"R1", 2, 30}}, rule(kPhys, "3mm", to_edge));
    REQUIRE(rep.violations.size() == 1);
    CHECK(rep.violations[0].kind == PlacementViolationKind::EdgeGap);
    CHECK_THAT(rep.violations[0].detail, ContainsSubstring("'R1'") && ContainsSubstring("board edge"));

    // A round cutout: the center is 5 mm from the part, the radius is 2 mm, the gap is 2 mm.
    const std::string circle = "(gr_circle (center 30 25) (end 30 27) (stroke (width 0.1) (type solid)) "
                               "(fill no) (layer \"Edge.Cuts\"))";
    CHECK(hit(check({{"R1", 30, 20}}, rule(kPhys, "2.1mm", to_edge), circle)) == Hit::Yes);
    CHECK(hit(check({{"R1", 30, 20}}, rule(kPhys, "1.9mm", to_edge), circle)) == Hit::No);
    // A square cutout, and a cutout with a curved side toward the part.
    const std::string square = "(gr_rect (start 28 23) (end 32 27) (stroke (width 0.1) (type solid)) "
                               "(fill no) (layer \"Edge.Cuts\"))";
    CHECK(hit(check({{"R1", 30, 20}}, rule(kPhys, "2.1mm", to_edge), square)) == Hit::Yes);
    CHECK(hit(check({{"R1", 30, 20}}, rule(kPhys, "1.9mm", to_edge), square)) == Hit::No);
    const std::string arc =
        "(gr_arc (start 28 25) (mid 30 23) (end 32 25) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))"
        "(gr_line (start 32 25) (end 28 25) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))";
    CHECK(hit(check({{"R1", 30, 20}}, rule(kPhys, "2.1mm", to_edge), arc)) == Hit::Yes);
    CHECK(hit(check({{"R1", 30, 20}}, rule(kPhys, "1.9mm", to_edge), arc)) == Hit::No);

    // The rule also compares two courtyards, in the four combinations of footprint and line.
    const std::string ab = "A.Reference == 'R1' && B.Reference == 'R2'";
    const auto two = [&](double gap, const std::string& condition) {
        return hit(check({{"R1", 20, 20}, {"R2", 22 + gap, 20}}, rule(kPhys, "1mm", condition)));
    };
    CHECK(two(1.051, ab) == Hit::No);
    CHECK(two(1.049, ab) == Hit::Yes);
    CHECK(two(0.991, ab + " && A.Type == 'Footprint' && B.Type == 'Footprint'") == Hit::No);
    CHECK(two(0.989, ab + " && A.Type == 'Footprint' && B.Type == 'Footprint'") == Hit::Yes);
    CHECK(two(1.021, ab + " && A.Type == 'Footprint'") == Hit::No);
    CHECK(two(1.019, ab + " && A.Type == 'Footprint'") == Hit::Yes);
}

TEST_CASE("Gap rules: a part near a round corner of the board", "[placement_rules][placer]") {
    // The corner has a radius of 20 mm and its center at (20, 20). The courtyard corner at (9, 9) is 4.444 mm
    // from this arc and 9 mm from the straight sides.
    const std::string rect = "(gr_rect (start 0 0) (end 60 60) (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\"))";
    const auto outline = [](const std::string& width) {
        const std::string end = " (stroke (width " + width + ") (type solid)) (layer \"Edge.Cuts\"))";
        const auto line = [](const std::string& a, const std::string& b) {
            return "(gr_line (start " + a + ") (end " + b + ") (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))";
        };
        return std::vector<std::string>{
            "(gr_rect (start 0 0) (end 60 60) (radius 20) (fill no)" + end,
            "(gr_poly (pts (arc (start 0 20) (mid 5.857864 5.857864) (end 20 0)) (xy 60 0) (xy 60 60) (xy 0 60)) (fill no)" + end,
            "(gr_curve (pts (xy 0 20) (xy 0 8.954305) (xy 8.954305 0) (xy 20 0))" + end + line("20 0", "60 0") +
                line("60 0", "60 60") + line("60 60", "0 60") + line("0 60", "0 20")};
    };
    const auto with = [&](const std::string& shape) {
        std::string text = pcb_text({{"R1", 10, 10}});
        const auto at = text.find(rect);
        REQUIRE(at != std::string::npos);
        return text.replace(at, rect.size(), shape);
    };
    const auto result = [&](const std::string& text, const std::string& min) {
        const auto rules = dru(rule(kPhys, min, "B.Layer == 'Edge.Cuts'"));
        const bool legal = check_placement_legality(extract_placement_board_from_text(text), &rules).legal;
        CHECK(verify_placement_legality(placer_board(text, rules), {}, {}).ok == legal);
        return legal;
    };
    CHECK(result(with(rect), "8.9mm"));
    for (const std::string& shape : outline("0.1")) {
        INFO(shape);
        CHECK(result(with(shape), "4.36mm"));
        CHECK_FALSE(result(with(shape), "4.38mm"));
        CHECK(extract_placement_board_from_text(with(shape)).edge_line_width_um == Approx(100));
    }
    // Half of the line width of each shape counts.
    for (const std::string& shape : outline("0.5")) {
        INFO(shape);
        CHECK(extract_placement_board_from_text(with(shape)).edge_line_width_um == Approx(500));
        CHECK(result(with(shape), "4.16mm"));
        CHECK_FALSE(result(with(shape), "4.18mm"));
    }
}

TEST_CASE("Gap rules: the placer and its final check use the same gap for a pair", "[placement_rules][placer]") {
    std::vector<Fp> parts;
    for (int i = 0; i < 12; ++i) parts.push_back({"R" + std::to_string(i + 1), 8.0 + 2.5 * (i % 4), 8.0 + 2.5 * (i / 4)});
    parts[0].extra = "(component_classes (class \"HV\"))";
    const std::string cond = "A.hasComponentClass('HV')";
    const auto rules = dru(rule(kCy, "2mm", cond, "hv") + rule(kPhys, "1.5mm", "B.Layer == 'Edge.Cuts'", "rim"));
    const std::string text = pcb_text(parts, "", 30);
    const auto board = placer_board(text, rules);
    REQUIRE(board.rules);
    for (const double option : {0.0, 100.0, 250.0, 3000.0}) {
        PlacerOptions opt;
        opt.courtyard_margin_um = option;
        const double hv = std::max(option, 2000.0);
        CHECK(placer_pair_gap_um(board, board.parts[0], board.parts[1], opt) == Approx(hv).margin(1e-6));
        CHECK(placer_pair_gap_um(board, board.parts[2], board.parts[1], opt) == option);
        CHECK(placer_edge_rule_um(board, board.parts[3]) == Approx(1580.0));
        auto back = board.parts[1];
        back.side = PlacerSide::Back;
        CHECK(placer_pair_gap_um(board, board.parts[0], back, opt) == option);
        if (option > 250.0) continue;
        const auto placed = place_board(board, {}, opt);
        INFO(placed.report.to_json());
        REQUIRE(placed.ok);
        opt.fast_legalize = true;
        const auto fast = place_board(board, {}, opt);
        REQUIRE(fast.ok);
        CHECK(fast.report.to_json() == placed.report.to_json());
        for (std::size_t i = 0; i < parts.size(); ++i) {
            CHECK(fast.board.parts[i].pos_um.x == placed.board.parts[i].pos_um.x);
            CHECK(fast.board.parts[i].pos_um.y == placed.board.parts[i].pos_um.y);
            CHECK(fast.board.parts[i].angle_deg == placed.board.parts[i].angle_deg);
            CHECK(fast.board.parts[i].side == placed.board.parts[i].side);
            const Box a = placer_part_courtyard_world(placed.board.parts[i]);
            // The placer has Y up: the board is from y = -30000 to y = 0.
            CHECK(std::min({a.x0, -a.y1, 30000 - a.x1, 30000 + a.y0}) >= 1580.0 - 0.1);
            for (std::size_t j = i + 1; j < parts.size(); ++j) {
                CHECK(box_gap(a, placer_part_courtyard_world(placed.board.parts[j])) >=
                      (i == 0 ? hv : option) - 0.1);
            }
        }
        CHECK(placed.report.spacing.gap_um == option);
        CHECK(placed.report.spacing.board_rules.size() == 2);
        CHECK_THAT(placed.report.to_json(), ContainsSubstring("\"courtyard_clearance_um\": 2000") &&
                                                ContainsSubstring("\"physical_clearance_um\": 1500") &&
                                                ContainsSubstring("\"gap_source\": \"default\""));
    }

    // The final check refuses each position that the search cannot make. The messages differ.
    PlacerOptions opt;
    auto two = board;
    two.parts.resize(2);
    const auto at = [&](double gap, double y = -15000) {
        two.parts[0].pos_um = {10000, y};
        two.parts[1].pos_um = {12000 + gap, y};
        return verify_placement_legality(two, {}, opt);
    };
    CHECK(at(2000).ok);
    const auto near = at(1998);
    REQUIRE(near.violations.size() == 1);
    CHECK(near.violations[0].kind == PlacerViolationKind::CourtyardGap);
    CHECK(near.courtyard_gap_count == 1);
    CHECK(near.courtyard_overlap_count == 0);
    CHECK_THAT(near.violations[0].detail, ContainsSubstring("less than 2.000 mm (rule 'hv')"));
    const auto over = at(-100);
    REQUIRE(over.violations.size() == 1);
    CHECK(over.violations[0].kind == PlacerViolationKind::CourtyardOverlap);
    CHECK_THAT(over.violations[0].detail, ContainsSubstring("overlap"));
    CHECK(at(2000, -2578).out_of_bounds_count == 2);
    CHECK(at(2000, -2582).ok);
    opt.courtyard_margin_um = 2500;
    opt.courtyard_margin_source = "option";
    CHECK_THAT(at(2400).violations.at(0).detail, ContainsSubstring("less than 2.500 mm (option)"));

    // A cutout.
    opt = {};
    two.cutouts_um.push_back({{14000, -12000}, {16000, -12000}, {16000, -10000}, {14000, -10000}});
    two.parts.resize(1);
    two.parts[0].pos_um = {15000, -14578};
    CHECK(verify_placement_legality(two, {}, opt).cutout_collision_count == 1);
    two.parts[0].pos_um = {15000, -14582};
    CHECK(verify_placement_legality(two, {}, opt).ok);
}

TEST_CASE("Gap rules: fixed parts that break a rule stay and get a message", "[placement_rules][placer]") {
    const std::vector<Fp> parts{{"R1", 10, 10, "", "F", 0, 2, 2, true},
                                {"R2", 12.5, 10, "", "F", 0, 2, 2, true},
                                {"R3", 1.5, 20, "", "F", 0, 2, 2, true},
                                {"R4", 20, 20}};
    const auto rules = dru(rule(kCy, "1mm", "", "gap") + rule(kPhys, "1mm", "B.Layer == 'Edge.Cuts'", "rim"));
    const auto pcb = read_kicad_pcb(pcb_text(parts, "", 30));
    PlaceRouteLoopOptions opt;
    opt.design_rules = rules;
    opt.placer_options.mode = PlacerMode::All;
    const auto res = run_place_only(pcb, opt);
    CHECK_FALSE(res.ok);
    const auto placed = extract_placement_board_from_text(res.placed_pcb_text);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(placed.parts[i].x_um == Approx(parts[i].x * 1000));
        CHECK(placed.parts[i].y_um == Approx(parts[i].y * 1000));
    }
    const auto& findings = res.placer.report.spacing.board_rule_findings;
    REQUIRE(findings.size() == 2);
    CHECK_THAT(findings[0], ContainsSubstring("rule 'gap'") && ContainsSubstring("'R1' and 'R2'"));
    CHECK_THAT(findings[1], ContainsSubstring("rule 'rim'") && ContainsSubstring("'R3'"));

    // The audit gives the same findings.
    const auto audit = audit_placement_rules(pcb, rules);
    CHECK(audit.rule_count == 2);
    CHECK(audit.failed() == 2);
    CHECK(audit.not_evaluated() == 0);
    const auto report = format_board_audit_json(audit_board(pcb, &rules));
    CHECK_THAT(report, ContainsSubstring("\"placement_rules\"") && ContainsSubstring("\"code\":\"edge_gap\""));
    CHECK(format_board_audit_json(audit_board(pcb)).find("placement_rules") == std::string::npos);
    CHECK(audit_placement_rules(pcb, {}).findings.empty());

    const auto unified = run_unified_board_audit(pcb, &rules);
    CHECK_THAT(format_unified_audit_json(unified), ContainsSubstring("\"code\":\"courtyard_gap\""));
    CHECK_THAT(render_unified_audit_html(unified), ContainsSubstring("Gap rules of the board") &&
                                                       ContainsSubstring("<code>edge_gap</code></td><td>R3"));
    CHECK(render_unified_audit_html(run_unified_board_audit(pcb)).find("Gap rules of the board") == std::string::npos);
    const auto unread = dru(rule(kCy, "1"));
    CHECK_THAT(format_unified_audit_json(run_unified_board_audit(pcb, &unread)),
               ContainsSubstring("rule_not_evaluated") && ContainsSubstring("\"placement_rules\""));
}

TEST_CASE("Gap rules: a negative rule permits an overlap of fixed parts only", "[placement_rules][placer]") {
    std::vector<Fp> parts{{"R1", 10, 10, "", "F", 0, 2, 2, true}, {"R2", 11.5, 10, "", "F", 0, 2, 2, true}, {"R3", 20, 20}};
    const auto rules = dru(rule(kCy, "-1mm"));
    auto board = placer_board(pcb_text(parts, "", 30), rules);
    PlacerOptions opt;
    opt.courtyard_margin_um = 0;
    CHECK(placer_pair_gap_um(board, board.parts[0], board.parts[1], opt) < 0);
    CHECK(placer_pair_gap_um(board, board.parts[0], board.parts[2], opt) == 0);
    CHECK(verify_placement_legality(board, {}, opt).ok);
    board.parts[2].pos_um = board.parts[1].pos_um;
    CHECK(verify_placement_legality(board, {}, opt).courtyard_overlap_count >= 1);
}

TEST_CASE("Gap rules: the board, the rules and the project files give the options and the classes",
          "[placement_rules][cli]") {
    const auto dir = std::filesystem::temp_directory_path() / "kr_item332_cli";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto write = [&](const char* name, const std::string& text) {
        std::ofstream(dir / name, std::ios::binary) << text;
    };
    write("b.kicad_pcb", pcb_text({{"R1", 10, 10, "", "F", 0, 2, 2, true}, {"R2", 12.5, 10, "", "F", 0, 2, 2, true},
                                   {"R3", 20, 20}}, "", 30));
    write("b.kicad_dru", "(version 1)\n" + rule(kCy, "1mm", "A.hasComponentClass('PWR')", "pwr"));
    write("b.kicad_pro", R"({"component_class_settings": {"assignments": [{"component_class": "PWR"}],
                            "sheet_component_classes": {"enabled": false}}})");
    const std::string pcb = (dir / "b.kicad_pcb").string();
    const auto rules = load_kicad_design_rules(pcb);
    CHECK(rules.placement_rules.size() == 1);
    CHECK(rules.project_component_classes == std::vector<std::string>{"PWR"});
    CHECK_FALSE(rules.sheet_component_classes);

    const auto run = [&](std::vector<std::string> args, std::string& text) {
        std::ostringstream out, err;
        const int rc = run_cli(args, out, err);
        text = out.str() + err.str();
        return rc;
    };
    std::string text;
    const std::string report = (dir / "r.json").string();
    // The two fixed parts can have the class. The placer cannot find out, and it says so.
    CHECK(run({"--pcb-in", pcb, "--place", "all", "--place-only", "--place-report", report, "--place-gap-um", "100",
               "--place-grid-um", "50"}, text) == kExitDrcFailed);
    CHECK_THAT(text, ContainsSubstring("cannot evaluate rule 'pwr'"));
    std::stringstream json;
    json << std::ifstream(report).rdbuf();
    CHECK_THAT(json.str(), ContainsSubstring("\"gap_um\": 100") && ContainsSubstring("\"gap_source\": \"option\"") &&
                               ContainsSubstring("\"grid_um\": 50") && ContainsSubstring("\"grid_source\": \"option\"") &&
                               ContainsSubstring("\"board_rule_findings\": [\"HyperRoute cannot evaluate"));
    run({"--pcb-in", pcb, "--audit-board"}, text);
    CHECK_THAT(text, ContainsSubstring("gap_rule_failures=0, gap_rules_without_result=1"));
    CHECK(run({"--pcb-in", pcb, "--place", "all", "--place-gap-um", "-1"}, text) == kExitUsage);
    CHECK(run({"--pcb-in", pcb, "--place", "all", "--place-grid-um", "0"}, text) == kExitUsage);
    CHECK(run({"--pcb-in", pcb, "--place-grid-um", "50"}, text) == kExitUsage);
    std::filesystem::remove_all(dir);
}

namespace {

const std::string kWarn = "(severity warning)";
const std::string kIgnore = "(severity ignore)";
const std::string kEdge = "A.Reference == 'R1' && B.Layer == 'Edge.Cuts' && A.Type == 'Footprint'";

// Two rules, the distance of the parts (or of R1 to the edge), and the result.
struct VerdictCase {
    std::string name, rules;
    double gap;
    bool edge;
    int audit_exit;
    std::string verdict;
    std::set<std::string> findings;  // "rule severity code"
};

std::vector<VerdictCase> verdict_cases() {
    const std::string to_edge = "A.Reference == 'R1' && B.Layer == 'Edge.Cuts' && A.Type == ";
    std::vector<VerdictCase> cases{
        {"warning rule with a larger gap", rule(kCy, "0.25mm", "", "cy") + rule(kPhys, "1mm", kPair, "wide", kWarn), 0.1,
         false, kExitDrcFailed, "drc-failed", {"cy error courtyard_gap", "wide warning courtyard_gap"}},
        {"warning rule for the courtyards", rule(kCy, "2mm", "", "cy", kWarn) + rule(kPhys, "1mm", kPair, "phys"), 0.5,
         false, kExitDrcFailed, "drc-failed", {"cy warning courtyard_gap", "phys error courtyard_gap"}},
        {"rule without a result can change the severity",
         rule(kPhys, "1mm", kPair, "phys") + rule(kPhys, "0.2mm", kPair, "outer", "(layer outer) " + kWarn), 0.1, false,
         kExitPartial, "incomplete", {"outer error rule_not_evaluated"}},
        {"edge, a rule for each item",
         rule(kPhys, "2mm", to_edge + "'Footprint'", "part") + rule(kPhys, "3mm", to_edge + "'Graphic'", "line", kWarn), 1,
         true, kExitDrcFailed, "drc-failed", {"part error edge_gap", "line warning edge_gap"}},
        {"edge, rule without a result", rule(kPhys, "2mm", to_edge + "'Footprint'", "part") +
             rule(kPhys, "3mm", to_edge + "'Footprint'", "outer", "(layer outer) " + kWarn), 1,
         true, kExitPartial, "incomplete", {"outer error rule_not_evaluated"}},
        {"warning only", rule(kCy, "1mm", "", "cy", kWarn), 0.5, false, kExitOk, "complete-clean",
         {"cy warning courtyard_gap"}},
        {"error only", rule(kCy, "40mil", "", "cy"), 0.5, false, kExitDrcFailed, "drc-failed", {"cy error courtyard_gap"}},
        {"overlap, warning", rule(kCy, "1mm", "", "cy", kWarn), -0.3, false, kExitOk, "complete-clean",
         {"cy warning courtyard_overlap"}},
        {"overlap, warning with 0", rule(kCy, "0mm", "", "cy", kWarn), -0.3, false, kExitOk, "complete-clean",
         {"cy warning courtyard_overlap"}},
        {"overlap, error", rule(kCy, "1mm", "", "cy"), -0.3, false, kExitDrcFailed, "drc-failed",
         {"cy error courtyard_overlap"}},
        {"overlap, rule for other parts", rule(kCy, "1mm", "A.Reference == 'R9'", "cy", kWarn), -0.3, false,
         kExitDrcFailed, "drc-failed", {" error courtyard_overlap"}},
        {"overlap, permitted for the courtyards only", rule(kCy, "-1mm", "", "cy") + rule(kPhys, "1mm", kPair, "phys"), -0.3,
         false, kExitDrcFailed, "drc-failed", {"phys error courtyard_overlap"}},
        {"overlap, rule without a result", rule(kCy, "1mm", "A.intersectsArea('x')", "area", kWarn), -0.3, false,
         kExitPartial, "incomplete", {"area error rule_not_evaluated"}},
        {"edge, then a rule that ignores the courtyards", rule(kPhys, "2mm", kEdge, "first") + rule(kCy, "0.2mm", "", "off", kIgnore),
         1, true, kExitDrcFailed, "drc-failed", {"first error edge_gap"}},
        {"edge, a later rule without a minimum",
         rule(kPhys, "2mm", kEdge, "first", kWarn) + without_min(rule(kPhys, "5mm", kEdge, "later")), 1, true,
         kExitDrcFailed, "drc-failed", {"later error edge_gap"}},
        {"a rule with a result for one of its two types",
         "(rule both (layer outer) (constraint courtyard_clearance (min 1mm)) (constraint physical_clearance (min 1mm)))",
         0.4, false, kExitDrcFailed, "drc-failed", {"both error courtyard_gap"}},
    };
    // Each type, with a rule for the other type.
    for (const std::string& own : {kCy, kPhys}) {
        const std::string& other = own == kCy ? kPhys : kCy;
        const auto add = [&](const std::string& name, const std::string& rules, double gap, int code,
                                        std::set<std::string> findings) {
            const std::string verdict = code == kExitOk ? "complete-clean" : code == kExitPartial ? "incomplete" : "drc-failed";
            cases.push_back({own + ", " + name, rules, gap, false, code, verdict, std::move(findings)});
        };
        const auto first = [&](const std::string& severity) { return rule(own, "1mm", kPair, "first", severity); };
        const auto later = [&](const std::string& severity, const std::string& condition = kPair) {
            return without_min(rule(own, "5mm", condition, "later", severity));
        };
        const std::string unknown = "A.intersectsArea('x')";
        const std::string gap = " courtyard_gap", overlap = " courtyard_overlap";
        add("then the other type is ignored", first("") + rule(other, "0.2mm", "", "off", kIgnore), 0.4, kExitDrcFailed,
            {"first error" + gap});
        add("then the other type is ignored without a minimum", first("") + without_min(rule(other, "5mm", "", "off", kIgnore)),
            0.4, kExitDrcFailed, {"first error" + gap});
        add("one rule ignores the two types", first("") + "(rule off (severity ignore) (constraint " + own +
            " (max 5mm)) (constraint " + other + " (min 1mm)))", 0.4, kExitOk, {});
        add("a later rule ignores it", first("") + later(kIgnore), 0.4, kExitOk, {});
        add("warning, then an error rule without a minimum", first(kWarn) + later(""), 0.4, kExitDrcFailed,
            {"later error" + gap});
        add("error, then a warning rule without a minimum", first("") + later(kWarn), 0.4, kExitOk, {"later warning" + gap});
        add("ignored, then an error rule without a minimum", first(kIgnore) + later(""), 0.4, kExitDrcFailed,
            {"later error" + gap});
        add("warning, then an unknown error rule without a minimum", first(kWarn) + later("", unknown), 0.4, kExitPartial,
            {"later error rule_not_evaluated"});
        add("error, then an unknown warning rule without a minimum", first("") + later(kWarn, unknown), 0.4, kExitPartial,
            {"later error rule_not_evaluated"});
        add("error, then an unknown error rule without a minimum", first("") + later("", unknown), 0.4, kExitDrcFailed,
            {"first error" + gap});
        add("an unknown rule gives the minimum of a later rule",
            rule(own, "1mm", unknown, "area") + later(""), 0.4, kExitPartial, {"area error rule_not_evaluated"});
        add("no minimum", later(""), 0.4, kExitOk, {});
        add("overlap, only the other type is ignored", rule(other, "0.2mm", "", "off", kIgnore), -0.3,
            own == kCy ? kExitDrcFailed : kExitOk,
            own == kCy ? std::set<std::string>{" error" + overlap} : std::set<std::string>{});
        // KiCad has a courtyard rule of 0 mm on each board. A later rule can change its severity.
        add("overlap, a warning rule without a minimum", later(kWarn), -0.3, own == kCy ? kExitOk : kExitDrcFailed,
            {own == kCy ? "later warning" + overlap : " error" + overlap});
    }
    return cases;
}

std::string two_parts(const VerdictCase& c) {
    std::vector<Fp> parts{{"R1", 20, 20, "", "F", 0, 2, 2, true}, {"R2", 22 + c.gap, 20, "", "F", 0, 2, 2, true}};
    if (c.edge) parts = {{"R1", 1 + c.gap, 20, "", "F", 0, 2, 2, true}, {"R2", 40, 40, "", "F", 0, 2, 2, true}};
    std::string text = pcb_text(parts);
    // Pads without a net: the board has no open connection, so only the gap rules change the verdict.
    const std::string net = " (net 1 \"N\")))";
    for (std::size_t at; (at = text.find(net)) != std::string::npos;) text.replace(at, net.size(), "))");
    return text;
}

}  // namespace

TEST_CASE("Gap rules: each check has its own severity in the verdict and the exit code", "[placement_rules][cli]") {
    const auto dir = std::filesystem::temp_directory_path() / "kr_item332_verdict";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string pcb = (dir / "b.kicad_pcb").string(), report = (dir / "r.json").string();
    const auto run = [&](std::vector<std::string> args, std::string& err_text) {
        std::ostringstream out, err;
        const int rc = run_cli(args, out, err);
        err_text = err.str();
        return rc;
    };
    const auto read = [&] {
        std::stringstream s;
        s << std::ifstream(report).rdbuf();
        return s.str();
    };
    for (const auto& c : verdict_cases()) {
        INFO(c.name);
        const std::string text = two_parts(c);
        std::ofstream(pcb, std::ios::binary) << text;
        std::ofstream(dir / "b.kicad_dru", std::ios::binary) << "(version 1)\n" << c.rules;

        const auto rules = dru(c.rules);
        const auto audit = audit_placement_rules(read_kicad_pcb(text), rules);
        std::set<std::string> found;
        for (const auto& f : audit.findings) {
            found.insert(f.rule + " " + f.severity + " " + placement_violation_kind_to_string(f.kind));
        }
        CHECK(found == c.findings);
        CHECK(audit.findings.size() == c.findings.size());

        std::string messages;
        CHECK(run({"--pcb-in", pcb, "--audit-board", "--audit-json", report}, messages) == c.audit_exit);
        const std::string json = read();
        CHECK_THAT(json, ContainsSubstring("\"" + c.verdict + "\""));
        const auto at = json.find("\"checks_not_run\"");
        REQUIRE(at != std::string::npos);
        CHECK((json.substr(at, json.find(']', at) - at).find("placement_rules") != std::string::npos) ==
              (audit.not_evaluated() > 0));

        // The placer keeps the two locked parts and gives the same result.
        CHECK(run({"--pcb-in", pcb, "--place", "all", "--place-only", "--place-report", report}, messages) ==
              (c.audit_exit == kExitOk ? kExitOk : kExitDrcFailed));
        for (const auto& f : audit.findings) CHECK_THAT(messages, ContainsSubstring(f.detail));
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("Gap rules: a rule with an unknown severity does not pass", "[placement_rules]") {
    const auto rep = check({{"R1", 20, 20}, {"R2", 30, 20}}, rule(kCy, "1mm", "", "bad", "(severity high)"));
    REQUIRE(rep.violations.size() == 1);
    CHECK(rep.violations[0].kind == PlacementViolationKind::RuleNotEvaluated);
    CHECK_THAT(rep.violations[0].detail, ContainsSubstring("KiCad does not know the severity 'high'"));
}

TEST_CASE("Gap rules: the placer keeps the gap that KiCad needs after all the rules", "[placement_rules][placer]") {
    const auto gap = [](const std::string& rules) {
        const auto board = placer_board(pcb_text({{"R1", 20, 20}, {"R2", 30, 20}}), dru(rules));
        return placer_pair_gap_um(board, board.parts[0], board.parts[1], {});
    };
    CHECK(gap(rule(kCy, "1mm", "", "wide", kWarn)) == Approx(1000));  // A warning is also a finding of KiCad.
    CHECK(gap(rule(kCy, "1mm") + rule(kPhys, "0.2mm", "", "off", kIgnore)) == Approx(1000));
    CHECK(gap(rule(kPhys, "1mm", kPair) + rule(kCy, "0.2mm", "", "off", kIgnore)) == Approx(1060));
    CHECK(gap(rule(kCy, "1mm") + without_min(rule(kCy, "5mm", "", "later", kWarn))) == Approx(1000));
    CHECK(gap(rule(kCy, "1mm") + without_min(rule(kCy, "5mm", "", "off", kIgnore))) == 250);
    // A rule without a result can apply or not. The larger gap is safe.
    const std::string unknown = "A.Orientation == 90 deg";
    CHECK(gap(rule(kCy, "1mm") + rule(kCy, "3mm", unknown)) == Approx(3000));
    CHECK(gap(rule(kCy, "3mm") + rule(kCy, "1mm", unknown)) == Approx(3000));
}

TEST_CASE("Gap rules: the widest Edge.Cuts line can be in a footprint", "[placement_rules]") {
    const std::string line = "(fp_line (start -1 5) (end 1 5) (stroke (width 0.4) (type solid)) (layer \"Edge.Cuts\"))";
    CHECK(extract_placement_board_from_text(pcb_text({{"R1", 20, 20}})).edge_line_width_um == Approx(100));
    CHECK(extract_placement_board_from_text(pcb_text({{"R1", 20, 20, line}})).edge_line_width_um == Approx(400));
}

TEST_CASE("Gap rules: the message names the rule that has no result", "[placement_rules]") {
    const std::vector<Fp> parts{{"R1", 20, 20}, {"R2", 22.5, 20}};
    for (const std::string& extra : {std::string(), std::string("(severity ignore)")}) {
        const auto rep = check(parts, rule(kCy, "1mm", "", "good") +
                                          rule(kCy, "0.2mm", "A.Orientation == 0 deg", "unreadable", extra));
        REQUIRE(rep.violations.size() == 1);
        CHECK(rep.violations[0].rule == "unreadable");
        CHECK(rep.violations[0].detail ==
              "HyperRoute cannot evaluate rule 'unreadable' in 1 case: the gap between the courtyards of 'R1' and "
              "'R2' is 0.500 mm, KiCad can need 1.000 mm");
        CHECK_FALSE(rep.legal);
    }
    const auto unreadable = [](const std::string& min, const std::string& extra = "") {
        return rule(kCy, min, "A.Orientation == 0 deg", "unreadable", extra);
    };
    // The result is the same with and without the later rule, so the first rule is sufficient.
    const auto same = check(parts, rule(kCy, "1mm", "", "good") + unreadable("2mm"));
    REQUIRE(same.violations.size() == 1);
    CHECK(same.violations[0].rule == "good");
    CHECK(same.violations[0].kind == PlacementViolationKind::CourtyardGap);
    // A later rule that applies removes the rule without a result.
    CHECK(check(parts, unreadable("2mm") + rule(kCy, "0.2mm")).legal);
    // An overlap.
    const auto over = check({{"R1", 20, 20}, {"R2", 21, 20}}, rule(kCy, "1mm", "", "good") + unreadable("-1mm"));
    REQUIRE(over.violations.size() == 1);
    CHECK_THAT(over.violations[0].detail, ContainsSubstring("rule 'unreadable'") && ContainsSubstring("overlap"));
}

TEST_CASE("Gap rules: the table of the placer is small and keeps different fields apart", "[placement_rules][placer]") {
    std::vector<Fp> parts;
    for (int i = 0; i < 40; ++i) parts.push_back({"R" + std::to_string(i + 1), 4.0 + 5 * (i % 10), 4.0 + 5 * (i / 10)});
    // Each part has its own class. All courtyards are on one side.
    const auto rules = dru(rule(kCy, "1mm", "A.Reference != B.Reference"));
    const auto table = PlacementRuleTable::build(extract_placement_board_from_text(pcb_text(parts)), rules);
    REQUIRE(table);
    CHECK(table->part_class(39) == 39);
    CHECK(table->pair_entries() == 2 * 40 * 40);  // One entry for each pair and each side of the board.
    CHECK(table->pair_values() == 2);             // A pair, and a part with itself.
    CHECK(table->pair_gap_um(0, 39, false) == Approx(1000));
    CHECK(table->pair_gap_um(39, 0, true) == Approx(1000));

    const auto mpn = [](const std::string& v) { return "(property \"MPN\" \"" + v + "\" (at 0 0 0) (layer \"F.Fab\"))"; };
    const auto fields = dru(rule(kCy, "1mm", "A.getField('MPN') == B.getField('MPN')"));
    const auto board = placer_board(pcb_text({{"R1", 10, 10, mpn("X")}, {"R2", 20, 10, mpn("X")}, {"R3", 30, 10, mpn("Y")}}),
                                    fields);
    CHECK(placer_pair_gap_um(board, board.parts[0], board.parts[1], {}) == Approx(1000));
    CHECK(placer_pair_gap_um(board, board.parts[0], board.parts[2], {}) == 250);
    CHECK(placer_pair_gap_um(board, board.parts[2], board.parts[1], {}) == 250);
}

TEST_CASE("Gap rules: the closed loop and the layout reuse check the placed board", "[placement_rules][place_route_loop][reuse]") {
    const auto pcb = read_kicad_pcb(pcb_text({{"R1", 10, 10, "", "F", 0, 2, 2, true}, {"R2", 12.5, 10, "", "F", 0, 2, 2, true},
                                              {"R3", 20, 20}}, "", 30));
    for (const bool warning : {false, true}) {
        PlaceRouteLoopOptions opt;
        opt.placement_mode = PlacementMode::All;
        opt.max_rounds = 1;
        opt.design_rules = dru(rule(kCy, "1mm", "", "gap", warning ? kWarn : ""));
        const auto res = run_place_route_verify_loop(pcb, opt);
        const std::string json = format_place_route_loop_json(res);
        INFO(json);
        REQUIRE(res.rounds.size() == 1);
        CHECK(res.rounds[0].placement_legal == warning);
        CHECK(res.rounds[0].placement_violations == (warning ? 0 : 1));
        const auto& unmet = res.rounds[0].unmet;
        CHECK(std::any_of(unmet.begin(), unmet.end(), [](const auto& u) {
                  return u.detail.find("rule 'gap'") != std::string::npos;
              }) == !warning);
        CHECK_THAT(json, ContainsSubstring("\"spacing\":{\"gap_um\": 250") &&
                             ContainsSubstring("\"board_rule_findings\": [\"rule 'gap'"));
    }

    const auto old = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/reuse-reference.kicad_pcb");
    const auto target = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/reuse-target.kicad_pcb");
    // J1 and J2 are locked, with a distance of 30 mm between their origins.
    const std::string locked = "A.Reference == 'J1' && B.Reference == 'J2'";
    const auto error = dru(rule(kCy, "40mm", locked, "far")), warn = dru(rule(kCy, "40mm", locked, "far", kWarn));
    const auto refused = reuse_layout(old, target, ReuseVariant::Keep, {}, &error);
    CHECK_FALSE(refused.ok());
    CHECK_THAT(refused.error, ContainsSubstring("rule 'far'"));
    CHECK(refused.pcb_text.empty());
    CHECK(reuse_layout(old, target, ReuseVariant::Keep, {}, &warn).ok());
}

TEST_CASE("Gap rules: an edge rule is stronger than the assumed edge of a connector", "[placement_rules][placer]") {
    const std::string text = pcb_text({{"J1", 15, 15}, {"R1", 20, 20}}, "", 30);
    PlacerOptions opt;
    CHECK(place_board(placer_board(text, {}), {}, opt).report.connectors.size() == 1);
    const auto placed = place_board(placer_board(text, dru(rule(kPhys, "3mm", "B.Layer == 'Edge.Cuts'"))), {}, opt);
    INFO(placed.report.to_json());
    CHECK(placed.ok);
    CHECK(placed.report.connectors.empty());
    const Box j = placer_part_courtyard_world(placed.board.parts[0]);
    CHECK(std::min({j.x0, -j.y1, 30000 - j.x1, 30000 + j.y0}) >= 3000);
}

TEST_CASE("Gap rules: an overlap on the side opposite to the footprint has a message", "[placement_rules][cli]") {
    const auto dir = std::filesystem::temp_directory_path() / "kr_item332_sides";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string both = "(fp_rect (start -1 -1) (end 1 1) (stroke (width 0.05) (type solid)) (fill no) (layer \"B.CrtYd\"))";
    const std::string pcb = (dir / "b.kicad_pcb").string();
    std::ofstream(pcb, std::ios::binary) << pcb_text({{"R1", 10, 10, both, "F", 0, 2, 2, true},
                                                      {"R2", 11, 10, "", "B", 0, 2, 2, true}}, "", 30);
    std::ostringstream out, err;
    CHECK(run_cli({"--pcb-in", pcb, "--place", "all", "--place-only"}, out, err) == kExitDrcFailed);
    CHECK_THAT(err.str(), ContainsSubstring("back courtyards of 'R1' and 'R2' overlap"));
    std::filesystem::remove_all(dir);
}

TEST_CASE("Part heights use the field, part data and model in that order", "[height345]") {
    const auto pcb = read_kicad_pcb(pcb_text({
        {"Z1", 5, 10, R"((property "Height" " 2.5 mm ") (property "MPN" "P") (model "a.step"))"},
        {"A1", 10, 10, R"((property "Height" "4 mil") (property "MPN" "P") (model "a.step"))"},
        {"B1", 15, 10, R"((model "a.step") (model "b.step" (scale (xyz 1 1 2)) (offset (xyz 0 0 1))))"},
        {"C1", 20, 10, R"((model "a.step") (model "missing.step"))"},
        {"D1", 25, 10, R"((model "a.step" (rotate (xyz 90 0 0))))"},
        {"E1", 30, 10, R"((property "Height" "nan") (model "a.step" (hide yes)))"},
        {"F1", 35, 10, R"((property "Height_mm" "3.2"))"},
        {"G1", 40, 10, R"((model "a.step" (scale (xy 1 1))))"}
    }));
    const auto plan = parse_height_plan(R"({"parts_mm":{"P":4},"model_top_mm":{"a.step":5,"b.step":3}})");
    auto placement = extract_placement_board(pcb);
    REQUIRE_THROWS_AS(resolve_part_heights(pcb, placement, plan), std::invalid_argument);
    placement.parts.pop_back();
    const auto heights = resolve_part_heights(pcb, placement, plan);
    REQUIRE(heights.parts.size() == 7);
    CHECK(heights.parts[0].mm == 2.5);
    CHECK(heights.parts[0].source == "field:Height");
    CHECK(heights.parts[1].mm == 4);
    CHECK(heights.parts[1].source == "parts_mm:P");
    CHECK(heights.parts[2].mm == 7);
    CHECK(heights.parts[2].source == "model_top_mm:b.step");
    for (std::size_t i = 3; i <= 5; ++i) {
        CHECK_FALSE(heights.parts[i].mm);
        CHECK(heights.parts[i].source == "unknown");
    }
    CHECK(heights.parts[6].mm == 3.2);
    const auto board = build_placer_board_from_placement(placement, pcb);
    REQUIRE(board.parts.front().ref == "A1");
    CHECK(heights.at(board.parts.front()).mm == 4);
    CHECK_FALSE(heights.at(PlacerPart{}).mm);
}

TEST_CASE("Height limits apply to the whole rotated part on its own side", "[height345]") {
    const auto pcb = read_kicad_pcb(pcb_text({
        {"A", 10, 10, R"((property "Height" "4"))"},
        {"B", 15, 10, R"((property "Height" "3"))"},
        {"C", 20, 10, R"((property "Height" "2"))"},
        {"D", 25, 10, R"((property "Height" "2"))", "B"},
        {"E", 30, 10}
    }));
    const auto p = extract_placement_board(pcb);
    auto board = build_placer_board_from_placement(p, pcb);
    const auto plan = parse_height_plan(R"({"areas":[
        {"side":"Front","box_mm":[10.5,9,32,11],"max_mm":3},
        {"side":"Back","box_mm":[10.5,9,32,11],"max_mm":1}]})");
    const auto h = resolve_part_heights(pcb, p, plan);
    REQUIRE(board.parts.size() == 5);
    CHECK_FALSE(height_pose_allowed(board.parts[0], h));
    CHECK(height_pose_allowed(board.parts[1], h));
    CHECK(height_pose_allowed(board.parts[2], h));
    CHECK_FALSE(height_pose_allowed(board.parts[3], h));
    CHECK_FALSE(height_pose_allowed(board.parts[4], h));
    CHECK(verify_placement_legality(board).ok);
    PlacerOptions opt;
    opt.height_limits = std::make_shared<PartHeights>(h);
    CHECK(verify_placement_legality(board, {}, opt).hard_fence_violation_count == 3);
    const auto before = board;
    REQUIRE(legalize_placement(board, {}, opt, before));
    CHECK(verify_placement_legality(board, {}, opt).ok);
    auto part = before.parts[0];
    part.local_body_um = {-800, -100, 800, 100};
    part.angle_deg = 90;
    CHECK(height_pose_allowed(part, h));
    part.angle_deg = 0;
    CHECK_FALSE(height_pose_allowed(part, h));
    part.side = PlacerSide::Back;
    CHECK_FALSE(height_area_applies(part, h.areas[0]));
}

TEST_CASE("The height plan rejects invalid limits and keys", "[height345]") {
    for (const auto* text : {
             "[", "[]", R"({"area":[]})", R"({"areas":[{}]})", R"({"areas":[],"areas":[]})",
             R"({"parts_mm":{"P":0}})", R"({"model_top_mm":{"P":"4"}})",
             R"({"areas":[{"side":"Both","box_mm":[0,0,1,1],"max_mm":2}]})",
             R"({"areas":[{"side":"Back","box_mm":[2,0,1,1],"max_mm":2}]})",
             R"({"areas":[{"side":"Back","box_mm":[0,0,1,1],"max_mm":-1}]})"})
        CHECK_THROWS_AS(parse_height_plan(text), std::invalid_argument);
}

TEST_CASE("The height report lists each excess and each unknown height", "[height345][cli]") {
    const auto dir = std::filesystem::temp_directory_path() / "kr_height345";
    std::filesystem::create_directories(dir);
    const auto file = (dir / "input.kicad_pcb").string();
    const auto plan = (dir / "limits.json").string();
    std::ofstream(file) << pcb_text({{"A", 10, 10, R"((property "Height" "4"))", "F", 0, 2, 2, true},
                                     {"B", 20, 10, "", "B"}});
    std::ofstream(plan) << R"({"areas":[{"side":"Front","box_mm":[5,5,25,15],"max_mm":2},
        {"side":"Front","box_mm":[5,5,25,15],"max_mm":3},{"side":"Back","box_mm":[5,5,25,15],"max_mm":0}]})";
    std::ostringstream out, err;
    CHECK(run_cli({"--pcb-in", file, "--check-heights", plan}, out, err) == kExitDrcFailed);
    CHECK_THAT(out.str(), ContainsSubstring(R"("above":2)") && ContainsSubstring(R"("known":1)") &&
                          ContainsSubstring(R"("height_mm":null)") && ContainsSubstring(R"("result":"unknown")"));
    CHECK(run_cli({"--pcb-in", file, "--place-heights", plan}, out, err) == kExitUsage);
    CHECK(run_cli({"--pcb-in", file, "--place", "all", "--place-only", "--place-heights", plan}, out, err)
          == kExitDrcFailed);
    std::ofstream(plan) << R"({"areas":[{"side":"Back","box_mm":[5,5,25,15],"max_mm":1}]})";
    CHECK(run_cli({"--pcb-in", file, "--check-heights", plan}, out, err) == kExitPartial);
    std::ofstream(plan) << "{}";
    CHECK(run_cli({"--pcb-in", file, "--check-heights", plan}, out, err) == kExitOk);
    std::ofstream(plan) << "{";
    CHECK(run_cli({"--pcb-in", file, "--check-heights", plan}, out, err) == kExitError);
    CHECK(run_cli({"--pcb-in", file, "--place", "all", "--place-only", "--place-heights", plan}, out, err)
          == kExitUsage);
    CHECK(run_cli({"--check-heights"}, out, err) == kExitUsage);
    std::filesystem::remove(file);
    std::filesystem::remove(plan);
}
