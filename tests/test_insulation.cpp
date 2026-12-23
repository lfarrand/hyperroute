// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/insulation.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

// Synthetic values. They come from no standard.
const std::string fields =
    R"("working_voltage_v":400,"peak_voltage_v":565.5,"insulation_type":"reinforced","pollution_degree":2,)"
    R"("material_group":"IIIa","standard":"EXAMPLE-1","edition":"2025","supplied_by":"A. Designer",)";
const std::string distances = R"("min_clearance_mm":8,"min_creepage_mm":8)";

std::string record(const std::string& values, const std::string& between = R"(["HV","LV"])") {
    return "{\"between\":" + between + (values.empty() ? "" : ",") + values + "}";
}

std::string spec(const std::string& pairs, const std::string& domains = R"("HV":["HV*"],"LV":["LV"])") {
    return R"({"schema_version":1,"domains":{)" + domains + "},\"pairs\":[" + pairs + "]}";
}

const std::string complete = spec(record(fields + distances));

// The two pads have a gap of 8 mm on the front. The board has four copper layers.
std::string board(const std::string& extra = "", const std::string& version = "20260206") {
    return "(kicad_pcb (version " + version + R"() (generator "pcbnew")
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (net 0 "") (net 1 "HV1") (net 2 "LV") (net 3 "X") (net 4 "Y")
      (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
      (footprint "Test:Pad" (layer "F.Cu") (at 20 10) (property "Reference" "J2")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))
    )" + extra + ")";
}

InsulationPairResult check(const std::string& extra, const std::string& json = complete,
                           const std::string& version = "20260206") {
    const auto report = audit_insulation(read_kicad_pcb(board(extra, version)), parse_insulation_json(json));
    REQUIRE(report.pairs.size() == 1);
    REQUIRE(report.pairs[0].checks.size() == 2);
    CHECK(report.pairs[0].checks[0].requirement == "clearance");
    CHECK(report.pairs[0].checks[1].requirement == "creepage");
    return report.pairs[0];
}

void check_unknown(const InsulationPairResult& row, InsulationFindingKind kind, const std::string& reason) {
    CHECK(row.result == InsulationResult::Unknown);
    for (const auto& c : row.checks) {
        CAPTURE(c.requirement);
        CHECK(c.result == InsulationResult::Unknown);
        CHECK(c.finding == kind);
        std::string all;
        for (const auto& text : c.reasons) all += text;
        CHECK_THAT(all, ContainsSubstring(reason));
    }
}

std::string pad(const std::string& body, const std::string& at = "15 10") {
    return "(footprint \"Test:X\" (layer \"F.Cu\") (at " + at + ") (property \"Reference\" \"X1\") " + body + ")";
}

}  // namespace

TEST_CASE("Insulation: the reader accepts only complete keys and possible values", "[insulation]") {
    const auto parsed = parse_insulation_json(spec(record(fields + distances + R"(,"min_slot_width_mm":1)",
                                                          R"(["LV","HV"])")));
    REQUIRE(parsed.domains.size() == 2);
    REQUIRE(parsed.pairs.size() == 1);
    CHECK_FALSE(parsed.empty());
    CHECK(parsed.pairs[0].a == "HV");
    CHECK(parsed.pairs[0].b == "LV");
    const auto& r = parsed.pairs[0].record;
    CHECK(r.working_voltage_v == 400);
    CHECK(r.peak_voltage_v == 565.5);
    CHECK(r.insulation_type == "reinforced");
    CHECK(r.pollution_degree == 2);
    CHECK(r.material_group == "IIIa");
    CHECK(r.standard == "EXAMPLE-1");
    CHECK(r.edition == "2025");
    CHECK(r.supplied_by == "A. Designer");
    CHECK(r.min_clearance_mm == 8);
    CHECK(r.min_creepage_mm == 8);
    CHECK(r.min_slot_width_mm == 1);

    const std::vector<std::string> bad = {
        "", "[]", "{}", complete + "x",
        R"({"schema_version":2,"domains":{"A":["a"],"B":["b"]},"pairs":[]})",
        R"({"schema_version":1,"domains":{"A":["a"],"B":["b"]},"pairs":{}})",
        R"({"schema_version":1,"domains":{"A":["a"],"B":["b"]},"pairs":[],"extra":1})",
        spec("", R"("HV":["HV"])"), spec("", R"("HV":["HV"],"LV":[])"), spec("", R"("HV":["HV"],"LV":"LV")"),
        spec("", R"("HV":["HV"],"LV":[1])"), spec("", R"("HV":["HV"],"LV":[""])"), spec("", R"("HV":["HV"]," ":["LV"])"),
        spec("1"), spec("{}"), spec(record("", R"(["HV"])")), spec(record("", R"(["HV","HV"])")),
        spec(record("", R"(["HV","XX"])")), spec(record("", R"(["HV",1])")),
        spec(record(R"("creepage_mm":8)")), spec(record(R"("creepage_mm":null)")),
        spec(record(R"("working_voltage_v":0)")), spec(record(R"("working_voltage_v":"400")")),
        spec(record(R"("min_clearance_mm":-1)")), spec(record(R"("min_creepage_mm":false)")),
        spec(record(R"("pollution_degree":2.5)")), spec(record(R"("pollution_degree":5)")),
        spec(record(R"("insulation_type":"thick")")), spec(record(R"("material_group":"III")")),
        spec(record(R"("standard":"")")), spec(record(R"("edition":2025)")), spec(record(R"("supplied_by":"\n")")),
        spec(record(R"("working_voltage_v":400,"peak_voltage_v":399)"))};
    for (const auto& text : bad) {
        CAPTURE(text);
        CHECK_THROWS_AS(parse_insulation_json(text), std::invalid_argument);
    }
}

TEST_CASE("Insulation: a complete record passes at the limit and fails below it", "[insulation]") {
    const auto equal = check("");
    CHECK(equal.result == InsulationResult::Pass);
    CHECK(equal.air_distance_mm == 8);
    CHECK(equal.lower_bound_mm == 8);
    CHECK(equal.air_between == std::vector<std::string>{"pad J1-1 on F.Cu", "pad J2-1 on F.Cu"});
    for (const auto& c : equal.checks) {
        CHECK(c.result == InsulationResult::Pass);
        CHECK(c.required_mm == 8);
        CHECK_FALSE(c.finding);
        CHECK(c.reasons.empty());
    }

    const auto low = check("", spec(record(fields + R"("min_clearance_mm":8.000001,"min_creepage_mm":8)")));
    CHECK(low.result == InsulationResult::Fail);
    CHECK(low.checks[0].result == InsulationResult::Fail);
    CHECK(low.checks[0].finding == InsulationFindingKind::ClearanceLow);
    CHECK_THAT(low.checks[0].reasons.at(0), ContainsSubstring("pad J1-1 on F.Cu to pad J2-1 on F.Cu is 8 mm"));
    CHECK(low.checks[1].result == InsulationResult::Pass);

    // A slot can make the surface path longer. The check must not fail or pass this value.
    const auto surface = check("", spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":8.000001)")));
    CHECK(surface.result == InsulationResult::Unknown);
    CHECK(surface.checks[0].result == InsulationResult::Pass);
    CHECK(surface.checks[1].finding == InsulationFindingKind::NotMeasured);
    CHECK_THAT(surface.checks[1].reasons.at(0), ContainsSubstring("along the surface"));
}

TEST_CASE("Insulation: each missing input prevents a pass", "[insulation]") {
    const auto full = parse_insulation_json(complete);
    const auto pcb = read_kicad_pcb(board());
    for (const auto& field : insulation_fields(full.pairs[0].record)) {
        CAPTURE(field.name);
        auto one = full;
        auto& r = one.pairs[0].record;
        const std::string name = field.name;
        if (name == "working_voltage_v") r.working_voltage_v.reset();
        if (name == "peak_voltage_v") r.peak_voltage_v.reset();
        if (name == "insulation_type") r.insulation_type.reset();
        if (name == "pollution_degree") r.pollution_degree.reset();
        if (name == "material_group") r.material_group.reset();
        if (name == "standard") r.standard.reset();
        if (name == "edition") r.edition.reset();
        if (name == "supplied_by") r.supplied_by.reset();
        if (name == "min_clearance_mm") r.min_clearance_mm.reset();
        if (name == "min_creepage_mm") r.min_creepage_mm.reset();
        const auto row = audit_insulation(pcb, one).pairs.at(0);
        if (!field.required) {
            CHECK(row.result == InsulationResult::Pass);
            continue;
        }
        CHECK(row.missing == std::vector<std::string>{name});
        CHECK_FALSE(row.checks[0].required_mm);
        check_unknown(row, InsulationFindingKind::InputMissing, "Missing: " + name);
    }

    // A value that is not known yet is a missing input, also when the distance is too small.
    const auto null_value = check("", spec(record(R"("edition":null,"min_clearance_mm":20)")));
    CHECK(null_value.missing.size() == 9);
    check_unknown(null_value, InsulationFindingKind::InputMissing, "edition");
}

TEST_CASE("Insulation: every pair of declared domains needs a record", "[insulation]") {
    const auto report = audit_insulation(
        read_kicad_pcb(board("(segment (start 30 30) (end 32 30) (width 1) (layer \"F.Cu\") (net 3))")),
        parse_insulation_json(spec(record(fields + distances), R"("PE":["X"],"LV":["LV"],"HV":["HV1"])")));
    REQUIRE(report.pairs.size() == 3);
    CHECK(report.pairs[0].result == InsulationResult::Pass);
    check_unknown(report.pairs[1], InsulationFindingKind::InputMissing, "No record for this pair.");
    check_unknown(report.pairs[2], InsulationFindingKind::InputMissing, "No record for this pair.");
    CHECK(report.count(InsulationResult::Pass) == 1);
    CHECK(report.count(InsulationResult::Unknown) == 2);
    CHECK(report.count(InsulationResult::Fail) == 0);
}

TEST_CASE("Insulation: two records that disagree select no value", "[insulation]") {
    const auto other = record(fields + R"("min_clearance_mm":4,"min_creepage_mm":8)", R"(["LV","HV"])");
    for (const auto& pairs : {record(fields + distances) + "," + other, other + "," + record(fields + distances)}) {
        const auto row = check("", spec(pairs));
        CHECK(row.records.size() == 2);
        CHECK(row.conflicts == std::vector<std::string>{"min_clearance_mm"});
        CHECK_FALSE(row.checks[0].required_mm);
        CHECK_FALSE(row.checks[1].required_mm);
        check_unknown(row, InsulationFindingKind::RecordConflict, "The records disagree on min_clearance_mm.");
    }
    // Neither value can cause a failure.
    const auto high = R"("min_clearance_mm":30,"min_creepage_mm":30)";
    CHECK(check("", spec(record(fields + high) + "," + other)).result == InsulationResult::Unknown);

    // Equal values from two persons agree. An empty field in one record is a missing input.
    auto second = fields;
    second.replace(second.find("A. Designer"), 11, "B. Reviewer");
    CHECK(check("", spec(record(fields + distances) + "," + record(second + distances))).result ==
          InsulationResult::Pass);
    const auto partial = check("", spec(record(fields + distances) + "," + record(distances)));
    CHECK(partial.conflicts.empty());
    check_unknown(partial, InsulationFindingKind::InputMissing, "Missing: edition");
}

TEST_CASE("Insulation: the nets of a domain must be clear", "[insulation]") {
    const auto pair = record(fields + distances);
    check_unknown(check("", spec(pair, R"("HV":["HV1","HV_TYPO"],"LV":["LV"])")),
                  InsulationFindingKind::InputMissing, "No net matches 'HV_TYPO' in domain HV.");
    check_unknown(check("", spec(pair, R"("HV":["hv1"],"LV":["LV"])")),
                  InsulationFindingKind::InputMissing, "No net matches 'hv1'");
    check_unknown(check("", spec(pair, R"("HV":["HV1","L?"],"LV":["LV"])")),
                  InsulationFindingKind::RecordConflict, "Net LV is in domains HV and LV.");
    check_unknown(check("", spec(pair, R"("HV":["Y"],"LV":["LV"])")),
                  InsulationFindingKind::NotMeasured, "Domain HV has no measured copper.");
}

TEST_CASE("Insulation: copper of the other domains cannot shorten a path without a report", "[insulation][cli]") {
    const auto x = [](const std::string& start, const std::string& end, const std::string& net) {
        return "(segment (start " + start + ") (end " + end + ") (width 1) (layer \"F.Cu\") (net " + net + "))";
    };
    const auto low = fields + R"("min_clearance_mm":1.5,"min_creepage_mm":1.5)";
    // The first pair is AUX / HV and the second is AUX / LV.
    const auto json = spec(record(fields + distances) + "," + record(low, R"(["HV","AUX"])") + "," +
                               record(low, R"(["AUX","LV"])"),
                           R"("HV":["HV1"],"AUX":["X"],"LV":["LV"])");
    const auto text = board(x("13.5 10", "16.5 10", "3"));
    const auto report = audit_insulation(read_kicad_pcb(text), parse_insulation_json(json));
    REQUIRE(report.pairs.size() == 3);
    CHECK(report.pairs[0].result == InsulationResult::Pass);
    CHECK(report.pairs[1].result == InsulationResult::Pass);
    const auto& row = report.pairs[2];
    CHECK(row.air_distance_mm == 8);
    CHECK(row.lower_bound_mm == 4);
    CHECK(row.bound_through == std::vector<std::string>{"domain AUX"});
    check_unknown(row, InsulationFindingKind::NotMeasured, "Other copper is between HV and LV: domain AUX.");

    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_insulation_item246_domains";
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::ofstream(dir / "board.kicad_pcb", std::ios::binary) << text;
    std::ofstream(dir / "domains.json", std::ios::binary) << json;
    std::ostringstream out, err;
    CHECK(run_cli({"--pcb-in", (dir / "board.kicad_pcb").string(), "--insulation-domains",
                   (dir / "domains.json").string()}, out, err) == kExitPartial);
    CHECK_THAT(out.str(), ContainsSubstring("insulation_passed=2, insulation_failed=0, insulation_unknown=1"));
    fs::remove_all(dir);

    // The path goes through two other domains. No path through one of them is too short.
    const auto four = audit_insulation(read_kicad_pcb(board(x("13 10", "13 12", "3") + x("17 10", "17 12", "4"))),
                                       parse_insulation_json(spec(record(fields + R"("min_clearance_mm":7,"min_creepage_mm":7)"),
                                                                  R"("HV":["HV1"],"AUX":["X"],"PE":["Y"],"LV":["LV"])")));
    REQUIRE(four.pairs.size() == 6);
    const auto& chain = four.pairs[3];
    CHECK(chain.a == "HV");
    CHECK(chain.b == "LV");
    CHECK(chain.lower_bound_mm == 6);
    CHECK(chain.bound_through == std::vector<std::string>{"domain AUX", "domain PE"});
    check_unknown(chain, InsulationFindingKind::NotMeasured, "domain AUX, domain PE");

    // The zone of the third domain has no fill. The other pads are far from its outline.
    const auto open = audit_insulation(
        read_kicad_pcb(board(R"((zone (net 3) (net_name "X") (layer "F.Cu") (polygon (pts (xy 30 30) (xy 34 30) (xy 34 31)))))")),
        parse_insulation_json(json));
    check_unknown(open.pairs.at(2), InsulationFindingKind::NotMeasured, "The first is zone X without a fill on F.Cu.");
}

TEST_CASE("Insulation: copper with no domain cannot shorten a path without a report", "[insulation]") {
    const auto x = [](const std::string& start, const std::string& end, const std::string& layer = "F.Cu") {
        return "(segment (start " + start + ") (end " + end + ") (width 1) (layer \"" + layer + "\") (net 3))";
    };
    const auto near = check(x("15 10", "16 10"));
    check_unknown(near, InsulationFindingKind::NotMeasured, "Other copper is between HV and LV: net X.");
    CHECK(near.air_distance_mm == 8);
    CHECK(near.lower_bound_mm == 6);
    CHECK(near.bound_through == std::vector<std::string>{"net X"});
    CHECK(check(x("15 10", "16 10", "In1.Cu")).lower_bound_mm == 6);
    CHECK(check(x("15 30", "16 30")).result == InsulationResult::Pass);

    // The path crosses two objects. Each object alone is too far from one domain.
    const auto two = check(x("13 10", "13.5 10") + "(via (at 17 10) (size 1) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 0))");
    CHECK(two.lower_bound_mm == 5.5);
    CHECK(two.bound_through == std::vector<std::string>{"net X", "via at (17, 10) mm with no net"});

    // The same net can have two parts. The check assumes that they connect.
    CHECK(check(x("12 10", "12 12") + x("18 10", "18 12")).lower_bound_mm == 1);
}

TEST_CASE("Insulation: copper on other layers does not pass by the air distance alone", "[insulation]") {
    const auto inner = check(R"((segment (start 10 10) (end 16 10) (width 1) (layer "In1.Cu") (net 1)))");
    CHECK(inner.air_distance_mm == 8);
    CHECK(inner.lower_bound_mm == 2.5);
    CHECK(inner.result == InsulationResult::Unknown);
    CHECK(inner.checks[0].finding == InsulationFindingKind::NotMeasured);
    CHECK_THAT(inner.checks[0].reasons.at(0), ContainsSubstring("different layers"));
    CHECK(inner.checks[1].finding == InsulationFindingKind::NotMeasured);

    const auto back = check(R"((segment (start 10 10) (end 16 10) (width 1) (layer "B.Cu") (net 1))
                               (segment (start 18 10) (end 20 10) (width 1) (layer "B.Cu") (net 2)))");
    CHECK(back.air_distance_mm == 1);
    CHECK(back.checks[0].finding == InsulationFindingKind::ClearanceLow);

    // No outer face has copper of the two domains. The distance in plan view is still sufficient.
    auto pcb = read_kicad_pcb(board());
    pcb.footprints[1].pads[0].copper_layers = {"B.Cu"};
    const auto faces = audit_insulation(pcb, parse_insulation_json(complete)).pairs.at(0);
    CHECK_FALSE(faces.air_distance_mm);
    CHECK(faces.air_between.empty());
    CHECK(faces.result == InsulationResult::Pass);
}

TEST_CASE("Insulation: measure tracks, arcs, vias, zones and custom pads", "[insulation]") {
    CHECK(check(R"((segment (start 10 10) (end 14 10) (width 1) (layer "F.Cu") (net 1)))").air_distance_mm == 4.5);
    CHECK(check(R"((via (at 14 10) (size 1) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1)))").air_distance_mm == 4.5);

    const auto arc = check(R"((arc (start 10 14) (mid 14 10) (end 10 6) (width 1) (layer "F.Cu") (net 1)))");
    REQUIRE(arc.air_distance_mm);
    CHECK(*arc.air_distance_mm <= 4.5);
    CHECK(*arc.air_distance_mm > 4.499);

    const std::string zone = R"((zone (net 1) (net_name "HV1") (layer "F.Cu") (name "BUS") (min_thickness 0.5)
        FLAG (fill yes) (polygon (pts (xy 9 9) (xy 14 9) (xy 14 11) (xy 9 11)))
        (filled_polygon (layer "F.Cu") (pts (xy 9 9) (xy 14 9) (xy 14 11) (xy 9 11)))))";
    auto with = [&](const std::string& flag) { return std::string(zone).replace(zone.find("FLAG"), 4, flag); };
    const auto fill = check(with(""));
    CHECK(fill.air_distance_mm == 5);
    CHECK(fill.air_between.at(0) == "zone BUS on F.Cu");
    CHECK(check(with("(filled_areas_thickness no)"), complete, "20240108").air_distance_mm == 5);
    // An older file draws a stroke of the minimum thickness around the fill.
    CHECK(check(with(""), complete, "20240108").air_distance_mm == 4.75);

    const auto custom = [](const std::string& anchor, const std::string& items) {
        return pad("(pad \"1\" smd custom (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"HV1\") "
                   "(options (clearance outline) (anchor " + anchor + ")) (primitives " + items + "))");
    };
    const auto poly = custom("circle", "(gr_poly (pts (xy 0 0) (xy 2 0) (xy 2 1)) (width 0) (fill yes))");
    CHECK(check(poly).air_distance_mm == 2);
    CHECK(check(custom("rect", "")).air_distance_mm == 3.5);
    CHECK(check(custom("rect", "(gr_line (start 0 0) (end 1 0) (width 0.4))")).air_distance_mm == 2.8);
    CHECK(check(custom("rect", "(gr_circle (center 1 0) (end 2 0) (width 0) (fill yes))")).air_distance_mm == 2);
}

TEST_CASE("Insulation: copper without a measured shape prevents a pass but not a failure", "[insulation]") {
    const std::string smd = "(pad \"1\" smd ", tail = " (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"HV1\")";
    const std::string plated = "(pad \"1\" thru_hole circle (at 0 0) (size 2 2) (net 1 \"HV1\") ";
    const std::string good = R"((filled_polygon (layer "F.Cu") (pts (xy 30 30) (xy 34 30) (xy 34 31))))";
    const auto zone = [](const std::string& layers, const std::string& fill) {
        return "(zone (net 3) (net_name \"X\") " + layers + " (min_thickness 0.2) " + fill + ")";
    };
    const std::vector<std::string> unmeasured = {
        pad(smd + "trapezoid" + tail + ")", "10 30"),
        pad(smd + "custom" + tail + ")", "10 30"),
        pad(smd + "custom" + tail + " (primitives (gr_arc (start 0 0) (mid 1 1) (end 2 0) (width 0.1))))", "10 30"),
        pad(smd + "custom" + tail + " (primitives (gr_line (start 0 0) (width 0.1))))", "10 30"),
        pad(smd + "custom" + tail + " (primitives (gr_circle (center 0 0) (width 0.1))))", "10 30"),
        pad(smd + "custom" + tail + " (primitives (gr_poly (pts (xy 0 0) (arc (start 0 0) (mid 1 1) (end 2 0)) (xy 2 0)))))",
            "10 30"),
        pad("(pad \"1\" smd custom (at 0 0) (size 1 2) (layers \"F.Cu\") (net 1 \"HV1\") (options (anchor circle)) (primitives))",
            "10 30"),
        pad("(fp_line (start 0 0) (end 1 0) (stroke (width 0.1) (type solid)) (layer \"F.Cu\"))", "10 30"),
        pad("(zone (net 0) (net_name \"\") (layers \"F.Cu\") (polygon (pts (xy 0 0) (xy 1 0) (xy 1 1))))", "10 30"),
        R"((gr_text "LOGO" (at 30 30) (layer "B.Cu")))",
        R"((zone (net 3) (net_name "X") (layer "F.Cu") (polygon (pts (xy 30 30) (xy 34 30) (xy 34 31)))))",
        R"((segment (start 30 30) (end 34 30) (width 0) (layer "F.Cu") (net 2)))",
        R"((via (at 30 30) (size 0) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2)))",
        // Tracks, arcs and vias.
        R"((segment (start 30 30) (width 1) (layer "In1.Cu") (net 2)))",
        R"((segment (end 34 30) (width 1) (layer "F.Cu") (net 2)))",
        R"((segment (start 30 30) (end 34 30) (width 1) (layer "F.Cu") (net 9)))",
        R"((arc (start 30 30) (mid 34 30) (end 30 30) (width 1) (layer "F.Cu") (net 2)))",
        R"((via (size 1) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2)))",
        R"((via (at 30 30) (size 1) (layers "F.Cu" "B.Cu") (net 2)))",
        // Pads.
        pad("(pad \"1\" smd)", "10 30"),
        pad("(pad \"1\" smd rect (at 0 0) (size 1 1) (net 1 \"HV1\"))", "10 30"),
        pad("(pad \"1\" smd rect (at 0 0 x) (size 1 1) (layers \"F.Cu\") (net 1 \"HV1\"))", "10 30"),
        pad(smd + "rect" + tail + ")", "10 30 x"),
        "(footprint \"Test:X\" (layer \"F.Cu\") (property \"Reference\" \"X1\") " + smd + "rect" + tail + "))",
        // Custom pads.
        pad(smd + "custom" + tail + " (primitives (gr_line (start 0 0) (end 1 0) (width -1))))", "10 30"),
        pad(smd + "custom" + tail + " (primitives (gr_line (start 0 0) (end 1 0) (width 0))))", "10 30"),
        pad(smd + "custom" + tail + " (primitives (gr_rect (start 0 0) (end 1 1))))", "10 30"),
        pad(smd + "custom" + tail + " (primitives (gr_circle (center 1 0) (end 1 0) (width 0.1))))", "10 30"),
        // Holes and slots.
        pad(plated + "(layers \"*.Cu\"))", "10 30"),
        pad(plated + "(drill 0) (layers \"*.Cu\"))", "10 30"),
        pad(plated + "(drill 1 2) (layers \"*.Cu\"))", "10 30"),
        pad(plated + "(drill oval 1 x) (layers \"*.Cu\"))", "10 30"),
        pad(plated + "(drill 1) (layers \"*.Mask\"))", "10 30"),
        // Zones, also with a fill on one of two layers or with a part of a fill that the reader ignores.
        zone(R"((layers "F.Cu" "In1.Cu"))", good),
        zone(R"((layer "F.Cu"))", good + R"((filled_polygon (layer "F.Cu") (island) (pts (xy 34 34) (xy 35 34) (xy 35 35)
            (arc (start 35 35) (mid 36 34) (end 35 33)))))"),
        zone(R"((layer "F.Cu"))", good + R"((filled_polygon (layer "F.Cu") (island) (pts (xy 34 34) (xy 35 34))))"),
        zone(R"((layer "F.Cu"))", good + R"((fill_segments (layer "F.Cu") (pts (xy 34 34) (xy 35 34))))"),
        zone("", good),
        // Text and drawings.
        R"((gr_text "LOGO" (at 30 30) (layer "In1.Cu")))",
        pad("(fp_text user hide (at 0 0) (layer \"F.Cu\"))", "10 30"),
        pad("(barcode (at 0 0) (layer \"F.Cu\") (size 5 5) (text \"X\") (hide yes))", "10 30"),
        R"((setup (stackup (layer "F.Cu" (type "copper")) (edge_plating yes))))"};
    const auto strict = spec(record(fields + R"("min_clearance_mm":9,"min_creepage_mm":9)"));
    for (const auto& extra : unmeasured) {
        CAPTURE(extra);
        check_unknown(check(extra), InsulationFindingKind::NotMeasured, "The check cannot measure 1 copper object(s)");
        const auto row = check(extra, strict);
        CHECK(row.checks[0].result == InsulationResult::Fail);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
    }

    auto pcb = read_kicad_pcb(board(R"((segment (start 30 30) (end 34 30) (width 1) (layer "F.Cu") (net 2)))"));
    pcb.segments[0].end_um.x = std::numeric_limits<double>::quiet_NaN();
    CHECK(audit_insulation(pcb, parse_insulation_json(complete)).pairs[0].result == InsulationResult::Unknown);

    // The board reader rejects these widths. A different source of the model can supply them.
    auto arcs = read_kicad_pcb(board(R"((arc (start 30 30) (mid 32 32) (end 34 30) (width 1) (layer "F.Cu") (net 2)))"));
    CHECK(audit_insulation(arcs, parse_insulation_json(complete)).pairs[0].result == InsulationResult::Pass);
    for (const double width : {0.0, -1000.0, std::numeric_limits<double>::quiet_NaN()}) {
        CAPTURE(width);
        arcs.arcs[0].width_um = width;
        check_unknown(audit_insulation(arcs, parse_insulation_json(complete)).pairs[0], InsulationFindingKind::NotMeasured,
                      "The first is arc at (30, 30) mm.");
    }
    arcs.arcs[0].width_um = 1000;
    arcs.arcs[0].mid_um.x = std::numeric_limits<double>::quiet_NaN();
    CHECK(audit_insulation(arcs, parse_insulation_json(complete)).pairs[0].result == InsulationResult::Unknown);

    // An older file draws a stroke around the fill. Without its width the size of the copper is not known.
    for (const char* thickness : {"", "(min_thickness -1)", "(min_thickness x)"}) {
        CAPTURE(thickness);
        const auto old = "(zone (net 3) (net_name \"X\") (layer \"F.Cu\") " + std::string(thickness) + good + ")";
        CHECK(check(old).result == InsulationResult::Pass);
        check_unknown(check(old, complete, "20240108"), InsulationFindingKind::NotMeasured, "with an incomplete fill");
    }

    const std::vector<std::string> no_copper = {
        pad("(fp_text user \"X\" (at 0 0) (layer \"F.Cu\") hide)", "10 30"),
        pad("(property \"Value\" \"X\" (at 0 0) (layer \"F.Cu\") (hide yes))", "10 30"),
        pad("(zone (net 0) (net_name \"\") (layers \"F.Cu\") (keepout (tracks not_allowed)) (polygon (pts (xy 0 0) (xy 1 0) (xy 1 1))))",
            "10 30"),
        pad("(pad \"\" smd rect (at 0 0) (size 3 3) (layers \"F.Mask\"))"),
        zone(R"((layer "F.SilkS"))", ""),
        R"((setup (stackup (layer "F.Cu" (type "copper")) (edge_plating no))))",
        pad("(pad \"\" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers \"*.Cu\" \"*.Mask\"))"),
        pad("(pad \"\" np_thru_hole oval (at 0 0) (size 2 3) (drill oval 2 3) (layers \"*.Cu\" \"*.Mask\"))"),
        R"((gr_text "TOP" (at 30 30) (layer "F.SilkS")))",
        R"((zone (net 0) (net_name "") (layer "F.Cu") (keepout (tracks not_allowed)) (polygon (pts (xy 14 9) (xy 16 9) (xy 16 11)))))"};
    for (const auto& extra : no_copper) {
        CAPTURE(extra);
        CHECK(check(extra).result == InsulationResult::Pass);
    }
    // This unplated hole has a ring of copper.
    CHECK(check(pad("(pad \"\" np_thru_hole circle (at 0 0) (size 3 3) (drill 2) (layers \"*.Cu\"))")).lower_bound_mm == 5);
    // KiCad keeps the copper of these unplated pads. The hole does not remove the corners or the offset copper.
    CHECK(check(pad("(pad \"\" np_thru_hole rect (at 0 0) (size 3 3) (drill 3) (layers \"*.Cu\"))")).lower_bound_mm == 5);
    CHECK(check(pad("(pad \"\" np_thru_hole circle (at 0 0) (size 3 3) (drill 3 (offset 0 1)) (layers \"*.Cu\"))"))
              .result == InsulationResult::Unknown);
    // A plated hole is copper, also outside its pad.
    CHECK(check(pad("(pad \"\" thru_hole circle (at 0 0) (size 3 3) (drill 2 (offset 0 20)) (layers \"*.Cu\"))")).lower_bound_mm == 6);
    CHECK(check(pad("(pad \"\" thru_hole oval (at 0 0) (size 1 1) (drill oval 3 1) (layers \"*.Cu\"))")).lower_bound_mm == 5);
    CHECK(check(R"((via (at 15 10) (size 1) (drill 3) (layers "F.Cu" "B.Cu") (net 0)))").lower_bound_mm == 5);
}

TEST_CASE("Insulation: the reports print each record and the verdict refuses a pass", "[insulation]") {
    const auto pcb = read_kicad_pcb(board());
    const auto run = [&](const std::string& json) {
        UnifiedAuditOptions options;
        if (!json.empty()) options.board_audit.insulation = parse_insulation_json(json);
        return run_unified_board_audit(pcb, nullptr, options);
    };
    const auto plain = run("");
    CHECK(plain.verdict.exit_code == 0);
    CHECK_THAT(format_unified_audit_json(plain), !ContainsSubstring("\"insulation\""));
    CHECK_THAT(render_unified_audit_html(plain), !ContainsSubstring("Insulation requirements"));

    const auto pass = run(complete);
    CHECK(pass.verdict.exit_code == 0);
    const auto json = format_insulation_json(pass.board_audit.insulation);
    CHECK_THAT(json, ContainsSubstring(R"("domains":{"HV":["HV1"],"LV":["LV"]})"));
    CHECK_THAT(json, ContainsSubstring(R"("records":[{"working_voltage_v":400,"peak_voltage_v":565.5,)"
                                       R"("insulation_type":"reinforced","pollution_degree":2,"material_group":"IIIa",)"
                                       R"("standard":"EXAMPLE-1","edition":"2025","supplied_by":"A. Designer",)"
                                       R"("min_clearance_mm":8,"min_creepage_mm":8,"min_slot_width_mm":null}])"));
    CHECK_THAT(format_unified_audit_json(pass), ContainsSubstring(json));
    CHECK_THAT(format_board_audit_json(pass.board_audit), ContainsSubstring(json));
    CHECK(format_unified_audit_json(run(complete)) == format_unified_audit_json(pass));

    const auto fail = run(spec(record(fields + R"("min_clearance_mm":9,"min_creepage_mm":8)")));
    CHECK(fail.verdict.exit_code == kExitDrcFailed);
    CHECK(fail.verdict.summary == "Insulation check failed");
    CHECK(fail.verdict.reasons.at(0) == "insulation_failed=1");
    CHECK_THAT(format_insulation_json(fail.board_audit.insulation), ContainsSubstring("insulation.clearance-low"));

    const auto unknown = run(spec(record(R"("supplied_by":"<A & B>")")));
    CHECK(unknown.verdict.exit_code == kExitPartial);
    CHECK(unknown.verdict.summary == "Insulation requirements have unknown results");
    CHECK(unknown.verdict.reasons.at(0) == "insulation_unknown=1");
    const auto html = render_unified_audit_html(unknown);
    CHECK_THAT(html, ContainsSubstring("insulation.input-missing"));
    CHECK_THAT(html, ContainsSubstring("<td>supplied_by</td><td>&lt;A &amp; B&gt;</td>"));
    CHECK_THAT(html, ContainsSubstring("<td>edition</td><td>Not supplied</td>"));

    // Each code is in the two reports.
    const auto low = fields + R"("min_clearance_mm":4,"min_creepage_mm":8)";
    for (const auto& [code, pairs] : {
             std::pair<std::string, std::string>{"insulation.clearance-low",
                                                 record(fields + R"("min_clearance_mm":9,"min_creepage_mm":8)")},
             {"insulation.input-missing", ""},
             {"insulation.record-conflict", record(fields + distances) + "," + record(low)},
             {"insulation.not-measured", record(fields + R"("min_clearance_mm":8,"min_creepage_mm":9)")}}) {
        CAPTURE(code);
        const auto result = run(spec(pairs));
        CHECK_THAT(format_unified_audit_json(result), ContainsSubstring("{\"code\":\"" + code + "\""));
        CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("<td>" + code + "</td>"));
        CHECK_THAT(format_unified_audit_json(pass), !ContainsSubstring(code));
        CHECK_THAT(render_unified_audit_html(pass), !ContainsSubstring(code));
    }

    BoardAuditOptions options;
    options.insulation = parse_insulation_json(spec(""));
    options.verdict_input = BoardVerdictInput{};
    const auto direct = audit_board(pcb, nullptr, options);
    REQUIRE(direct.verdict);
    CHECK(direct.verdict->verdict == BoardVerdict::Incomplete);

    CHECK(std::string(insulation_finding_kind_name(InsulationFindingKind::RecordConflict)) == "insulation.record-conflict");
    CHECK(std::string(insulation_finding_kind_name(InsulationFindingKind::NotMeasured)) == "insulation.not-measured");
}

TEST_CASE("Insulation: the command gives the same bytes for one and four threads", "[insulation][cli]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_insulation_item246";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto at = [&](const char* name) { return (dir / name).string(); };
    const auto write = [&](const char* name, const std::string& text) {
        std::ofstream file(at(name), std::ios::binary);
        file << text;
    };
    const auto read = [&](const char* name) {
        std::ifstream file(at(name), std::ios::binary);
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    };
    std::ostringstream out, err;
    const auto run = [&](const std::vector<std::string>& args) {
        out.str("");
        err.str("");
        return run_cli(args, out, err);
    };
    write("board.kicad_pcb", board());
    write("pass.json", complete);
    write("unknown.json", spec(""));
    write("bad.json", "{}");
    const auto pcb = at("board.kicad_pcb");

    CHECK(run({"--pcb-in", pcb, "--insulation-domains", at("pass.json"), "--threads", "1", "--audit-json", at("1.json"),
               "--report-html", at("1.html")}) == kExitOk);
    INFO(err.str());
    CHECK_THAT(out.str(), ContainsSubstring("insulation_passed=1, insulation_failed=0, insulation_unknown=0"));
    CHECK(run({"--pcb-in", pcb, "--insulation-domains", at("pass.json"), "--threads", "4", "--audit-json", at("4.json"),
               "--report-html", at("4.html")}) == kExitOk);
    CHECK(read("1.json") == read("4.json"));
    CHECK(read("1.html") == read("4.html"));
    CHECK_THAT(read("1.json"), ContainsSubstring("\"insulation\""));
    CHECK(run({"--pcb-in", pcb, "--insulation-domains", at("unknown.json")}) == kExitPartial);
    CHECK_THAT(out.str(), ContainsSubstring("insulation_unknown=1"));

    CHECK(run({"--pcb-in", pcb, "--insulation-domains"}) == kExitUsage);
    CHECK_THAT(err.str(), ContainsSubstring("specify one path for --insulation-domains"));
    CHECK(run({"--insulation-domains", at("pass.json")}) == kExitUsage);
    CHECK(run({"--pcb-in", pcb, "--insulation-domains", at("bad.json")}) == kExitUsage);
    CHECK_THAT(err.str(), ContainsSubstring("Specify only schema_version 1, domains and pairs."));
    CHECK(run({"--pcb-in", pcb, "--insulation-domains", at("absent.json")}) == kExitError);
    CHECK(run({"--pcb-in", pcb, "--insulation-domains", at("pass.json"), "--audit-json", at("pass.json")}) == kExitUsage);
    CHECK(read("pass.json") == complete);
    CHECK(read("board.kicad_pcb") == board());
    fs::remove_all(dir);
}
