// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "fixtures.hpp"
#include "route_checks.hpp"
#include "router_surface.hpp"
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

    // On a flat surface with no slot, surface distance equals air distance (8 mm), so 8.000001 fails creepage.
    const auto surface = check("", spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":8.000001)")));
    CHECK(surface.result == InsulationResult::Fail);
    CHECK(surface.surface_distance_mm == 8);
    CHECK(surface.checks[0].result == InsulationResult::Pass);
    CHECK(surface.checks[1].result == InsulationResult::Fail);
    CHECK(surface.checks[1].finding == InsulationFindingKind::CreepageLow);
    CHECK(surface.checks[1].witness_path.size() == 2);
    CHECK_THAT(surface.checks[1].reasons.at(0), ContainsSubstring("surface distance"));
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
        pad("(fp_text user \"CU\" (at 0 0) (layer \"F.Cu\"))", "10 30"),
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
        CHECK(row.checks[1].result == InsulationResult::Fail);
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
        R"((gr_text "TOP" (at 30 30) (layer "F.SilkS")))",
        R"((zone (net 0) (net_name "") (layer "F.Cu") (keepout (tracks not_allowed)) (polygon (pts (xy 14 9) (xy 16 9) (xy 16 11)))))"};
    for (const auto& extra : no_copper) {
        CAPTURE(extra);
        CHECK(check(extra).result == InsulationResult::Pass);
    }
    for (const auto& hole : {
             pad(R"((pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu" "*.Mask")))"),
             pad(R"((pad "" np_thru_hole oval (at 0 0) (size 2 3) (drill oval 2 3) (layers "*.Cu" "*.Mask")))")}) {
        const auto row = check(hole);
        CHECK(row.lower_bound_mm == 8);
        check_unknown(row, InsulationFindingKind::InputMissing, "X1 hole 1");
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
             {"insulation.creepage-low", record(fields + R"("min_clearance_mm":8,"min_creepage_mm":9)")},
             {"insulation.input-missing", ""},
             {"insulation.record-conflict", record(fields + distances) + "," + record(low)}}) {
        CAPTURE(code);
        const auto result = run(spec(pairs));
        CHECK_THAT(format_unified_audit_json(result), ContainsSubstring("{\"code\":\"" + code + "\""));
        CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("<td>" + code + "</td>"));
        CHECK_THAT(format_unified_audit_json(pass), !ContainsSubstring(code));
        CHECK_THAT(render_unified_audit_html(pass), !ContainsSubstring(code));
    }
    // Check insulation.not-measured in both reports using an inner-layer track closer than required.
    {
        const auto inner_pcb = read_kicad_pcb(
            board(R"((segment (start 10 10) (end 16 10) (width 1) (layer "In1.Cu") (net 1)))"));
        UnifiedAuditOptions uopt;
        uopt.board_audit.insulation = parse_insulation_json(complete);
        const auto unmeasured_res = run_unified_board_audit(inner_pcb, nullptr, uopt);
        CHECK_THAT(format_unified_audit_json(unmeasured_res), ContainsSubstring(R"({"code":"insulation.not-measured")"));
        CHECK_THAT(render_unified_audit_html(unmeasured_res), ContainsSubstring("<td>insulation.not-measured</td>"));
        CHECK_THAT(format_unified_audit_json(pass), !ContainsSubstring("insulation.not-measured"));
        CHECK_THAT(render_unified_audit_html(pass), !ContainsSubstring("insulation.not-measured"));
    }

    BoardAuditOptions options;
    options.insulation = parse_insulation_json(spec(""));
    options.verdict_input = BoardVerdictInput{};
    const auto direct = audit_board(pcb, nullptr, options);
    REQUIRE(direct.verdict);
    CHECK(direct.verdict->verdict == BoardVerdict::Incomplete);

    CHECK(std::string(insulation_finding_kind_name(InsulationFindingKind::CreepageLow)) == "insulation.creepage-low");
    CHECK(std::string(insulation_finding_kind_name(InsulationFindingKind::RecordConflict)) == "insulation.record-conflict");
    CHECK(std::string(insulation_finding_kind_name(InsulationFindingKind::NotMeasured)) == "insulation.not-measured");
}

namespace {
const std::string mount = R"((general (thickness 1.6))
    (footprint "Test:MountingHole" (layer "F.Cu") (at 8 10) (property "Reference" "MH1")
      (pad "1" thru_hole circle (at 1 0) (size 4 4) (drill 2) (layers "*.Cu") (net 1 "HV1"))))";
const std::string washer = R"("name":"Washer","reference":"MH1","hole":1,"layer":"F.Cu","outline":{"diameter_mm":6})";

std::string hardware_spec(const std::string& entries, std::string json = complete) {
    json.pop_back();
    return json + R"(,"hardware":[)" + entries + "]}";
}
}  // namespace

TEST_CASE("Insulation hardware: the washer reaches the barrier before the pad", "[insulation]") {
    const auto missing = check(mount);
    CHECK(missing.air_distance_mm == 8);
    CHECK(missing.surface_distance_mm == 8);
    check_unknown(missing, InsulationFindingKind::InputMissing, "MH1 hole 1");
    const auto limits = spec(record(fields + R"("min_clearance_mm":7,"min_creepage_mm":7)"));
    const auto measured = [&](const std::string& tolerance) {
        return check(mount, hardware_spec("{" + washer + R"(,"potential":"HV","position_tolerance_mm":)" +
                                          tolerance + "}", limits));
    };
    const auto nominal = measured("0");
    CHECK(nominal.result == InsulationResult::Pass);
    CHECK(nominal.air_distance_mm == 7);
    CHECK(nominal.surface_distance_mm == 7);
    const auto shifted = measured("0.25");
    CHECK(shifted.air_distance_mm == 6.75);
    CHECK(shifted.surface_distance_mm == 6.75);
    CHECK_THAT(shifted.air_between.at(0), ContainsSubstring("Washer (MH1 hole 1)"));
    CHECK(shifted.surface_between == shifted.air_between);
    CHECK(shifted.checks[0].finding == InsulationFindingKind::ClearanceLow);
    CHECK(shifted.checks[1].finding == InsulationFindingKind::CreepageLow);
    for (const auto& c : shifted.checks) {
        REQUIRE(c.witness_path.size() == 2);
        CHECK(c.witness_path.front().pos_um.x == 12250);
        CHECK_THAT(c.reasons.at(0), ContainsSubstring("Washer"));
    }
    check_unknown(measured("null"), InsulationFindingKind::InputMissing, "position tolerance");

    const std::string npth = R"((footprint "Test:MountingHole" (layer "F.Cu") (at 7 10) (property "Reference" "MH1")
        (pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu" "*.Mask"))))";
    const auto rim = check(npth, hardware_spec("{" + washer + R"(,"potential":"HV","position_tolerance_mm":1.25})"));
    CHECK(rim.air_distance_mm == 7.75);
    CHECK(rim.surface_distance_mm == 7.75);
    CHECK(rim.checks[1].result == InsulationResult::Fail);

    // The slot changes the surface path. The air path stays straight.
    const std::string slot =
        R"((gr_rect (start 14 6) (end 16 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))";
    const auto barriers = spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10,"min_slot_width_mm":1)"));
    const auto around = check(mount + slot, hardware_spec("{" + washer +
        R"(,"potential":"HV","position_tolerance_mm":0})", barriers));
    CHECK(around.air_distance_mm == 7);
    REQUIRE(around.surface_distance_mm);
    CHECK(std::abs(*around.surface_distance_mm - (std::sqrt(41.) - 3 + 2 + std::sqrt(18.))) < 0.001);
    CHECK(around.checks[0].result == InsulationResult::Fail);
    CHECK(around.checks[1].result == InsulationResult::Fail);
    CHECK(around.checks[1].witness_path.size() == 4);
    CHECK_THAT(around.surface_between.at(0), ContainsSubstring("Washer"));
}

TEST_CASE("Insulation hardware: an unknown potential keeps both measurements", "[insulation]") {
    for (const std::string potential : {"", ",\"potential\":null"}) {
        const auto json = hardware_spec("{" + washer + potential + R"(,"position_tolerance_mm":0})");
        const auto report = audit_insulation(read_kicad_pcb(board(mount)), parse_insulation_json(json));
        const auto& row = report.pairs.at(0);
        REQUIRE(row.checks.size() == 6);
        CHECK(row.lower_bound_mm == 7);
        CHECK(row.checks[2].measured_mm == 0);
        CHECK(row.checks[3].measured_mm == 0);
        CHECK(row.checks[4].measured_mm == 7);
        CHECK(row.checks[5].measured_mm == 7);
        CHECK(row.result == InsulationResult::Unknown);
        for (const auto& c : row.checks) CHECK(c.result == InsulationResult::Unknown);
        CHECK_THAT(format_insulation_json(report), ContainsSubstring("\"potential\":null"));
        CHECK_THAT(format_insulation_text(report), ContainsSubstring("potential unknown"));
    }
}

TEST_CASE("Insulation hardware: each mounting hole needs its own envelope", "[insulation]") {
    const std::string holes = R"((footprint "Test:MountingHole" (layer "F.Cu") (at 5 20)
        (property "Reference" "MH1")
        (pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu"))
        (pad "" np_thru_hole circle (at 0 10) (size 2 2) (drill 2) (layers "*.Cu"))))";
    const auto first = "{" + washer + R"(,"potential":"HV","position_tolerance_mm":0})";
    const auto second = R"({"name":"Screw","reference":"MH1","hole":2,"layer":"B.Cu",)"
                        R"("outline":{"diameter_mm":4},"potential":"HV","position_tolerance_mm":0.1})";
    check_unknown(check(holes, hardware_spec(first)), InsulationFindingKind::InputMissing, "MH1 hole 2");
    const auto both = audit_insulation(read_kicad_pcb(board(holes)), parse_insulation_json(hardware_spec(first + "," + second)));
    CHECK(both.pairs.at(0).result == InsulationResult::Pass);
    REQUIRE(both.envelopes.size() == 2);
    CHECK(both.envelopes[1].center_um.y == 30000);
    const auto output = format_insulation_json(both);
    CHECK_THAT(output, ContainsSubstring(R"(},{"name":"Screw","reference":"MH1","hole":2,"layer":"B.Cu")"));
}

TEST_CASE("Insulation hardware: a package body follows the part rotation", "[insulation]") {
    const std::string body = pad(R"((property "ConductiveHardware" "yes"))", "10 10 90");
    check_unknown(check(body), InsulationFindingKind::InputMissing, "X1 body");
    const std::string sink = R"({"name":"Sink","reference":"X1","layer":"F.Cu","potential":"HV",)"
                             R"("outline":{"width_mm":2,"height_mm":6},"position_tolerance_mm":0.5})";
    const auto json = hardware_spec(sink);
    const auto report = audit_insulation(read_kicad_pcb(board(body)), parse_insulation_json(json));
    CHECK(report.pairs.at(0).air_distance_mm == 5.5);
    CHECK(report.pairs.at(0).surface_distance_mm == 5.5);
    CHECK_THAT(format_insulation_json(report), ContainsSubstring(R"("width_mm":2,"height_mm":6)"));
    CHECK_THAT(format_insulation_text(report), ContainsSubstring("Sink (X1 body)"));
    check_unknown(check("", json), InsulationFindingKind::InputMissing, "No part or hole");
    check_unknown(check(body + body, json), InsulationFindingKind::InputMissing, "No unique position");
    const auto chassis = hardware_spec(sink, spec(record(fields + distances), R"("HV":[],"LV":["LV"])"));
    CHECK(check(body, chassis).checks[0].result == InsulationResult::Fail);
    // Only the tolerance crosses the board edge. The two pads still fail at 9 mm.
    const auto edge = pad("", "3.25 30 90");
    const auto strict = spec(record(fields + R"("min_clearance_mm":9,"min_creepage_mm":9)"));
    const auto outside = check(edge, hardware_spec(sink, strict));
    CHECK_FALSE(outside.surface_uncovered.empty());
    CHECK(outside.checks[1].result == InsulationResult::Fail);
    CHECK(outside.checks[1].measured_mm == 8);
    const auto with_slot = body + R"((gr_rect (start 13.25 5) (end 14 15) (layer "Edge.Cuts")))";
    const auto clipped = check(with_slot, hardware_spec(sink, spec(record(fields + distances + R"(,"min_slot_width_mm":0.5)"))));
    CHECK_FALSE(clipped.surface_uncovered.empty());
    CHECK(clipped.checks[1].result == InsulationResult::Unknown);
    CHECK_THROWS_AS(parse_insulation_json(hardware_spec(sink + "," + sink)), std::invalid_argument);
    for (const std::string bad : {R"("hole":0)", R"("layer":"In1.Cu")", R"("potential":"ghost")",
                                  R"("position_tolerance_mm":-1)", R"("outline":{"diameter_mm":0})",
                                  R"("outline":{"width_mm":1})", R"("unexpected":true)"}) {
        CHECK_THROWS_AS(parse_insulation_json(hardware_spec(R"({"name":"X","reference":"X1",)" + bad + "}")),
                        std::invalid_argument);
    }
    CHECK_THROWS_AS(parse_insulation_json(hardware_spec("{}")), std::invalid_argument);
    CHECK_THROWS_AS(parse_insulation_json(complete.substr(0, complete.size() - 1) + R"(,"hardware":{}})"),
                    std::invalid_argument);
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
    write("board.kicad_pcb", board(mount));
    CHECK(run({"--pcb-in", pcb, "--insulation-domains", at("pass.json"), "--audit-json", at("missing.json")}) ==
          kExitPartial);
    CHECK_THAT(read("missing.json"), ContainsSubstring("No hardware envelope for MH1 hole 1"));
    write("hardware.json", hardware_spec("{" + washer + R"(,"potential":"HV","position_tolerance_mm":0.25})"));
    for (const std::string threads : {"1", "4"}) {
        CHECK(run({"--pcb-in", pcb, "--insulation-domains", at("hardware.json"), "--threads", threads,
                   "--audit-json", at((threads + ".json").c_str()), "--report-html", at((threads + ".html").c_str())}) ==
              kExitDrcFailed);
    }
    CHECK(read("1.json") == read("4.json"));
    CHECK(read("1.html") == read("4.html"));
    CHECK_THAT(read("1.json"), ContainsSubstring(R"("hardware":[{"name":"Washer")"));
    CHECK_THAT(read("1.html"), ContainsSubstring("Washer (MH1 hole 1)"));
    CHECK_THAT(read("1.html"), ContainsSubstring("position tolerance 0.25 mm"));
    fs::remove_all(dir);
}

TEST_CASE("Insulation surface: analytical fixtures match hand values within 1 um", "[insulation]") {
    constexpr double kTolMm = 0.001;  // 1 um

    // 1. Flat surface: 8 mm gap between J1-1 (x=11) and J2-1 (x=19).
    {
        const auto flat = check("", spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":9,"min_slot_width_mm":1)")));
        REQUIRE(flat.air_distance_mm);
        REQUIRE(flat.surface_distance_mm);
        CHECK(std::abs(*flat.air_distance_mm - 8.0) < kTolMm);
        CHECK(std::abs(*flat.surface_distance_mm - 8.0) < kTolMm);
        CHECK(flat.checks[0].result == InsulationResult::Pass);
        CHECK(flat.checks[1].result == InsulationResult::Fail);
        CHECK(flat.checks[1].finding == InsulationFindingKind::CreepageLow);
        REQUIRE(flat.checks[1].witness_path.size() == 2);
        CHECK(flat.checks[1].witness_path[0].layer == "F.Cu");
        CHECK(std::abs(flat.checks[1].witness_path[0].pos_um.x - 11000.0) < 1.0);
        CHECK(std::abs(flat.checks[1].witness_path[1].pos_um.x - 19000.0) < 1.0);
    }

    // 2. Around a slot end: 2 mm wide Edge.Cuts rectangular cutout x in [14, 16], y in [6, 14].
    // Hand solution: (11,9) -> (14,6) -> (16,6) -> (19,9) = 3*sqrt(2) + 2 + 3*sqrt(2) = 2 + 6*sqrt(2) mm.
    {
        const std::string slot =
            R"((gr_rect (start 14 6) (end 16 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))";
        const double hand_mm = 2.0 + 6.0 * std::sqrt(2.0);
        const auto pass_both =
            check(slot, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10.4,"min_slot_width_mm":1)")));
        REQUIRE(pass_both.air_distance_mm);
        REQUIRE(pass_both.surface_distance_mm);
        CHECK(std::abs(*pass_both.air_distance_mm - 8.0) < kTolMm);
        CHECK(std::abs(*pass_both.surface_distance_mm - hand_mm) < kTolMm);
        CHECK(pass_both.checks[0].result == InsulationResult::Pass);
        CHECK(pass_both.checks[1].result == InsulationResult::Pass);
        CHECK(pass_both.result == InsulationResult::Pass);

        // Air check stays independent: a slot does not increase straight air clearance.
        const auto air_fail =
            check(slot, spec(record(fields + R"("min_clearance_mm":8.5,"min_creepage_mm":10.4,"min_slot_width_mm":1)")));
        CHECK(air_fail.checks[0].result == InsulationResult::Fail);
        CHECK(air_fail.checks[0].finding == InsulationFindingKind::ClearanceLow);
        CHECK(air_fail.checks[1].result == InsulationResult::Pass);

        // Creepage fails above hand_mm and returns waypoints around the slot end.
        const auto creep_fail =
            check(slot, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10.5,"min_slot_width_mm":1)")));
        CHECK(creep_fail.checks[0].result == InsulationResult::Pass);
        CHECK(creep_fail.checks[1].result == InsulationResult::Fail);
        CHECK(creep_fail.checks[1].finding == InsulationFindingKind::CreepageLow);
        REQUIRE(creep_fail.checks[1].witness_path.size() == 4);
        CHECK(std::abs(creep_fail.checks[1].witness_path[1].pos_um.x - 14000.0) < 1.0);
        CHECK(std::abs(creep_fail.checks[1].witness_path[2].pos_um.x - 16000.0) < 1.0);

        // Oval np_thru_hole slot (2 mm x 8 mm vertical at (15, 10)):
        // Semicircle centers at (15, 7) and (15, 13) with radius 1 mm.
        // Vector from center (15, 7) to corner (11, 9) is (-4, +2), distance d = sqrt(20).
        // Tangent length = sqrt(20 - 1) = sqrt(19).
        // Angle from straight up (0, -1) to (-4, +2) is atan2(4, -2); half-arc = atan2(4, -2) - acos(1 / sqrt(20)).
        const std::string oval_slot =
            pad(R"((pad "" np_thru_hole oval (at 0 0) (size 2 8) (drill oval 2 8) (layers "*.Cu" "*.Mask")))");
        const double d_c = std::sqrt(20.0);
        const double hand_oval_mm =
            2.0 * std::sqrt(d_c * d_c - 1.0) + 2.0 * 1.0 * (std::atan2(4.0, -2.0) - std::acos(1.0 / d_c));
        const auto oval_res =
            check(oval_slot, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10.5,"min_slot_width_mm":1)")));
        REQUIRE(oval_res.surface_distance_mm);
        CHECK(std::abs(*oval_res.surface_distance_mm - hand_oval_mm) < kTolMm);
        CHECK(oval_res.checks[1].result == InsulationResult::Fail);
        CHECK(oval_res.checks[1].witness_path.size() >= 4);
    }

    // 3. Narrow slot below minimum width: 0.8 mm wide cutout x in [14.6, 15.4], y in [6, 14].
    {
        const std::string narrow_slot =
            R"((gr_rect (start 14.6 6) (end 15.4 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))";
        // Below min_slot_width_mm (1.0 mm): bridged straight across -> 8.000 mm, no creepage credit.
        const auto bridged =
            check(narrow_slot, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":9,"min_slot_width_mm":1)")));
        REQUIRE(bridged.surface_distance_mm);
        CHECK(std::abs(*bridged.surface_distance_mm - 8.0) < kTolMm);
        CHECK(bridged.checks[0].result == InsulationResult::Pass);
        CHECK(bridged.checks[1].result == InsulationResult::Fail);
        CHECK(bridged.checks[1].finding == InsulationFindingKind::CreepageLow);
        REQUIRE(bridged.checks[1].witness_path.size() == 2);

        // At min_slot_width_mm (0.8 mm): qualifies -> 0.8 + 2*sqrt(3.6^2 + 3^2) = 0.8 + 2*sqrt(21.96) mm.
        const double hand_open_mm = 0.8 + 2.0 * std::sqrt(3.6 * 3.6 + 3.0 * 3.0);
        const auto credited =
            check(narrow_slot, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":9,"min_slot_width_mm":0.8)")));
        REQUIRE(credited.surface_distance_mm);
        CHECK(std::abs(*credited.surface_distance_mm - hand_open_mm) < kTolMm);
        CHECK(credited.checks[1].result == InsulationResult::Pass);

        // Without min_slot_width_mm: unknown when passing depends on slot credit, fail if even open fails.
        const auto missing_x =
            check(narrow_slot, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":9)")));
        CHECK(missing_x.checks[1].result == InsulationResult::Unknown);
        CHECK(missing_x.checks[1].finding == InsulationFindingKind::InputMissing);
        CHECK_THAT(missing_x.checks[1].reasons.at(0), ContainsSubstring("min_slot_width_mm"));

        const auto fail_without_x =
            check(narrow_slot, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":11)")));
        CHECK(fail_without_x.checks[1].result == InsulationResult::Fail);
        CHECK(fail_without_x.checks[1].finding == InsulationFindingKind::CreepageLow);
    }

    // 4. Unplated hole between two pads: np_thru_hole circle at (15, 10).
    {
        // Diameter 4 mm (R = 2 mm) >= min_slot_width_mm (1 mm):
        // Tangent from (11, 9) to circle (15, 10), R=2: d = sqrt(17), t = sqrt(13),
        // half-arc angle = atan2(4, 1) - acos(2 / sqrt(17)).
        const std::string hole4 =
            pad(R"((pad "" np_thru_hole circle (at 0 0) (size 4 4) (drill 4) (layers "*.Cu" "*.Mask")))");
        const double d = std::sqrt(17.0);
        const double hand_hole_mm =
            2.0 * std::sqrt(d * d - 4.0) + 4.0 * (std::atan2(4.0, 1.0) - std::acos(2.0 / d));
        const auto hole_pass =
            check(hole4, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":8.2,"min_slot_width_mm":1)")));
        REQUIRE(hole_pass.air_distance_mm);
        REQUIRE(hole_pass.surface_distance_mm);
        CHECK(std::abs(*hole_pass.air_distance_mm - 8.0) < kTolMm);
        CHECK(std::abs(*hole_pass.surface_distance_mm - hand_hole_mm) < kTolMm);
        check_unknown(hole_pass, InsulationFindingKind::InputMissing, "X1 hole 1");

        const auto hole_fail =
            check(hole4, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":8.3,"min_slot_width_mm":1)")));
        CHECK(hole_fail.checks[1].result == InsulationResult::Fail);
        CHECK(hole_fail.checks[1].finding == InsulationFindingKind::CreepageLow);
        CHECK(hole_fail.checks[1].witness_path.size() >= 4);

        // Narrow unplated hole (diameter 0.8 mm < 1.0 mm) gets no credit -> 8.000 mm.
        const std::string hole08 =
            pad(R"((pad "" np_thru_hole circle (at 0 0) (size 0.8 0.8) (drill 0.8) (layers "*.Cu" "*.Mask")))");
        const auto narrow_hole =
            check(hole08, spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":8.1,"min_slot_width_mm":1)")));
        REQUIRE(narrow_hole.surface_distance_mm);
        CHECK(std::abs(*narrow_hole.surface_distance_mm - 8.0) < kTolMm);
        CHECK(narrow_hole.checks[1].result == InsulationResult::Fail);
    }

    // 5. Board edge wrap-around: opposite outer faces (F.Cu and B.Cu) with board thickness 1.6 mm.
    {
        auto wrap_board = [](const std::string& j2_at, const std::string& thickness) {
            return "(kicad_pcb (version 20260206) (generator \"pcbnew\")" + thickness + R"(
              (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
              (net 0 "") (net 1 "HV1") (net 2 "LV")
              (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
              (footprint "Test:Pad" (layer "F.Cu") (at 10 3) (property "Reference" "J1")
                (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
              (footprint "Test:Pad" (layer "B.Cu") (at )" + j2_at + R"() (property "Reference" "J2")
                (pad "1" smd rect (at 0 0) (size 2 2) (layers "B.Cu") (net 2 "LV")))
            ))";
        };
        // 5a. Directly opposite near top edge y=0: 2.0 (F.Cu) + 1.6 (edge) + 2.0 (B.Cu) = 5.600 mm.
        const auto opp_pcb = read_kicad_pcb(wrap_board("10 3", "(general (thickness 1.6))"));
        const auto opp_pass = audit_insulation(
            opp_pcb, parse_insulation_json(spec(record(fields + R"("min_clearance_mm":4,"min_creepage_mm":5.5)")))).pairs.at(0);
        REQUIRE(opp_pass.surface_distance_mm);
        CHECK(std::abs(*opp_pass.surface_distance_mm - 5.6) < kTolMm);
        CHECK(opp_pass.checks[0].result == InsulationResult::Unknown);
        CHECK(opp_pass.checks[1].result == InsulationResult::Pass);

        const auto opp_fail = audit_insulation(
            opp_pcb, parse_insulation_json(spec(record(fields + R"("min_clearance_mm":4,"min_creepage_mm":6.0)")))).pairs.at(0);
        CHECK(opp_fail.checks[1].result == InsulationResult::Fail);
        CHECK(opp_fail.checks[1].finding == InsulationFindingKind::CreepageLow);
        REQUIRE(opp_fail.checks[1].witness_path.size() == 4);
        CHECK(opp_fail.checks[1].witness_path.front().layer == "F.Cu");
        CHECK(opp_fail.checks[1].witness_path.back().layer == "B.Cu");

        // 5b. Offset along top edge y=0: J1 at (10,3) [right-top (11,2)], J2 at (16,3) [left-top (15,2)].
        // Exact unfolded geodesic: sqrt((15-11)^2 + (2 + 1.6 + 2)^2) = sqrt(16 + 31.36) = sqrt(47.36) mm.
        const auto off_pcb = read_kicad_pcb(wrap_board("16 3", "(general (thickness 1.6))"));
        const auto off_res = audit_insulation(
            off_pcb, parse_insulation_json(spec(record(fields + R"("min_clearance_mm":3,"min_creepage_mm":6.8)")))).pairs.at(0);
        REQUIRE(off_res.surface_distance_mm);
        CHECK(std::abs(*off_res.surface_distance_mm - std::sqrt(47.36)) < kTolMm);
        CHECK(off_res.checks[0].result == InsulationResult::Pass);
        CHECK(off_res.checks[1].result == InsulationResult::Pass);

        // 5c. Missing board thickness refuses to pass cross-face creepage.
        const auto no_thick_pcb = read_kicad_pcb(wrap_board("10 3", ""));
        const auto no_thick = audit_insulation(
            no_thick_pcb, parse_insulation_json(spec(record(fields + R"("min_clearance_mm":4,"min_creepage_mm":5.5)")))).pairs.at(0);
        CHECK(no_thick.checks[1].result == InsulationResult::Unknown);
        CHECK(no_thick.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_THAT(no_thick.checks[1].reasons.at(0), ContainsSubstring("Board thickness"));
    }
}

TEST_CASE("Insulation surface: uncovered geometries refuse a pass with explicit reasons", "[insulation]") {
    const auto req = spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10,"min_slot_width_mm":1)"));

    // Missing Edge.Cuts outline.
    {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV")
          (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
          (footprint "Test:Pad" (layer "F.Cu") (at 20 10) (property "Reference" "J2")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))
        ))");
        const auto row = audit_insulation(pcb, parse_insulation_json(req)).pairs.at(0);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK(row.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_FALSE(row.surface_uncovered.empty());
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("Edge.Cuts"));
    }

    // Open Edge.Cuts line (unclosed slot).
    {
        const auto row = check(
            R"((gr_line (start 15 6) (end 15 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))", req);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK(row.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("open or non-manifold"));
    }

    // Overlapping unplated holes.
    {
        const auto row = check(
            pad(R"((pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu" "*.Mask")))", "15 10") +
            pad(R"((pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu" "*.Mask")))", "15 11.5"),
            req);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK(row.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("overlap"));
    }

    // Mixed-width stepped cutout (lower arm 0.5 mm < 1.0 mm, upper arm 2.0 mm >= 1.0 mm).
    {
        const auto row = check(
            R"((gr_poly (pts (xy 14 6) (xy 16 6) (xy 16 10) (xy 15.25 10) (xy 15.25 14) (xy 14.75 14) (xy 14.75 10) (xy 14 10))
               (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))",
            req);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK(row.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("narrow and wide"));
    }

    // Narrow notch in outer board outline (width 0.5 mm < 1.0 mm).
    {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV")
          (gr_poly (pts (xy 0 0) (xy 14.75 0) (xy 14.75 15) (xy 15.25 15) (xy 15.25 0) (xy 40 0) (xy 40 40) (xy 0 40))
            (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
          (footprint "Test:Pad" (layer "F.Cu") (at 20 10) (property "Reference" "J2")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))
        ))");
        const auto row = audit_insulation(pcb, parse_insulation_json(req)).pairs.at(0);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK(row.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("notch"));
    }

    // Copper outside board outline.
    {
        const auto row = check(
            R"((segment (start 10 10) (end -5 10) (width 1) (layer "F.Cu") (net 1)))", req);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK(row.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("outside the board outline"));
    }

    // Multiple outer outlines.
    {
        const auto row = check(
            R"((gr_rect (start 50 0) (end 70 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))", req);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("multiple outer outlines"));
    }

    // Nested contour inside a cutout.
    {
        const auto row = check(
            R"((gr_rect (start 13 5) (end 17 15) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
               (gr_rect (start 14 8) (end 16 12) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))", req);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("nested contours"));
    }

    // Unplated hole crossing the outer board edge.
    {
        const auto row = check(
            pad(R"((pad "" np_thru_hole circle (at 0 0) (size 4 4) (drill 4) (layers "*.Cu" "*.Mask")))", "0 10"), req);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("crosses the board outline"));
    }
}

TEST_CASE("Insulation surface: circular cutouts, tracks, vias, multi-hole paths and hole-wall wrap-around", "[insulation]") {
    constexpr double kTolMm = 0.001;
    const auto req_10 = spec(record(fields + R"("min_clearance_mm":5,"min_creepage_mm":10,"min_slot_width_mm":1)"));

    // Circular Edge.Cuts cutout (diameter 4 mm at (15, 10)) between two circular vias/pads and tracks.
    {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (gr_circle (center 15 10) (end 17 10) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
            (pad "1" smd circle (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
          (footprint "Test:Pad" (layer "F.Cu") (at 20 10) (property "Reference" "J2")
            (pad "1" smd circle (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))
        ))");
        // Radial from circle (10,10) r=1 to hole (15,10) R=2: center dist d=5, tangent from center=sqrt(21),
        // trimmed by r=1 -> sqrt(21)-1 on each side; half-arc = pi/2 - acos(2/5) = asin(2/5).
        const double hand_mm = 2.0 * (std::sqrt(21.0) - 1.0) + 4.0 * std::asin(2.0 / 5.0);
        const auto row = audit_insulation(pcb, parse_insulation_json(req_10)).pairs.at(0);
        REQUIRE(row.air_distance_mm);
        REQUIRE(row.surface_distance_mm);
        CHECK(std::abs(*row.air_distance_mm - 8.0) < kTolMm);
        CHECK(std::abs(*row.surface_distance_mm - hand_mm) < kTolMm);
        CHECK(row.checks[1].result == InsulationResult::Fail);
    }

    // Two unplated holes between two tracks (exercises capsule copper and circle-circle bitangents).
    {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (segment (start 8 10) (end 10 10) (width 2) (layer "F.Cu") (net 1))
          (segment (start 22 10) (end 24 10) (width 2) (layer "F.Cu") (net 2))
          (footprint "Test:H1" (layer "F.Cu") (at 14 10) (property "Reference" "H1")
            (pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu" "*.Mask")))
          (footprint "Test:H2" (layer "F.Cu") (at 18 10) (property "Reference" "H2")
            (pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu" "*.Mask")))
        ))");
        // External bitangent between equal-radius holes at (14,10) and (18,10), R=1.5:
        // center (10,10) to H1 (14,10): d=4, tangent = sqrt(16-2.25)-1 = sqrt(13.75)-1,
        // quarter-arc around H1 + 4.0 straight bitangent + quarter-arc around H2 + symmetric exit.
        const double t_seg = std::sqrt(16.0 - 2.25) - 1.0;
        const double arc_each = 1.5 * std::asin(1.5 / 4.0);
        const double hand_mm = 2.0 * t_seg + 2.0 * arc_each + 4.0;
        const auto row = audit_insulation(pcb, parse_insulation_json(req_10)).pairs.at(0);
        REQUIRE(row.surface_distance_mm);
        CHECK(std::abs(*row.surface_distance_mm - hand_mm) < kTolMm);
    }

    // Opposite-face wrap-around through an unplated hole wall between F.Cu and B.Cu pads.
    {
        // Case A: J1 (F.Cu) and J2 (B.Cu) directly opposite at (15, 20), hole R=1 at (20, 20), T=1.6 mm.
        // Shortest path goes straight to hole rim (19, 20) [3 mm], down hole wall [1.6 mm], back [3 mm] = 7.600 mm.
        const auto pcb_same = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Test:Pad" (layer "F.Cu") (at 15 20) (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
          (footprint "Test:Pad" (layer "B.Cu") (at 15 20) (property "Reference" "J2")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "B.Cu") (net 2 "LV")))
          (footprint "Test:Hole" (layer "F.Cu") (at 20 20) (property "Reference" "H1")
            (pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu" "*.Mask")))
        ))");
        const auto row_same = audit_insulation(pcb_same, parse_insulation_json(req_10)).pairs.at(0);
        REQUIRE(row_same.surface_distance_mm);
        CHECK(std::abs(*row_same.surface_distance_mm - 7.6) < kTolMm);
        CHECK(row_same.checks[1].result == InsulationResult::Fail);

        // Case B: J1 (F.Cu) at (15, 20) and J2 (B.Cu) at (25, 20) on opposite sides of hole R=1 at (20, 20).
        // Exact cylinder geodesic minimizes 2*(4 - sin(phi)) + hypot(2*phi, 1.6) over phi in [0, pi/2],
        // solving cos(phi) = 2*phi / hypot(2*phi, 1.6) -> phi ~= 0.790988 rad, L ~= 8.827936 mm.
        const auto pcb_opp = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Test:Pad" (layer "F.Cu") (at 15 20) (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
          (footprint "Test:Pad" (layer "B.Cu") (at 25 20) (property "Reference" "J2")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "B.Cu") (net 2 "LV")))
          (footprint "Test:Hole" (layer "F.Cu") (at 20 20) (property "Reference" "H1")
            (pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu" "*.Mask")))
        ))");
        // Solve cos(phi) = 2*phi / hypot(2*phi, 1.6) by bisection to machine precision.
        double lo = 0.0, hi = 1.5707963267948966;
        for (int it = 0; it < 60; ++it) {
            const double mid = 0.5 * (lo + hi);
            if (std::cos(mid) > (2.0 * mid) / std::hypot(2.0 * mid, 1.6)) lo = mid;
            else hi = mid;
        }
        const double phi = 0.5 * (lo + hi);
        const double hand_mm = 2.0 * (4.0 - std::sin(phi)) + std::hypot(2.0 * phi, 1.6);
        const auto row = audit_insulation(pcb_opp, parse_insulation_json(req_10)).pairs.at(0);
        REQUIRE(row.surface_distance_mm);
        CHECK(std::abs(*row.surface_distance_mm - hand_mm) < kTolMm);
        CHECK(row.checks[1].result == InsulationResult::Fail);
    }

    // Concave outer board outline with wide edge notch (width 4 mm >= 1 mm): path goes around the notch end.
    {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV")
          (gr_poly (pts (xy 0 0) (xy 13 0) (xy 13 14) (xy 17 14) (xy 17 0) (xy 40 0) (xy 40 40) (xy 0 40))
            (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
          (footprint "Test:Pad" (layer "F.Cu") (at 20 10) (property "Reference" "J2")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))
        ))");
        // Path goes below notch end: (11,11) -> (13,14) -> (17,14) -> (19,11) = 4 + 2*sqrt(4 + 9) = 4 + 2*sqrt(13) mm.
        const double hand_mm = 4.0 + 2.0 * std::sqrt(13.0);
        const auto row = audit_insulation(pcb, parse_insulation_json(req_10)).pairs.at(0);
        REQUIRE(row.surface_distance_mm);
        CHECK(std::abs(*row.surface_distance_mm - hand_mm) < kTolMm);
        CHECK(row.checks[1].result == InsulationResult::Pass);
    }
}

TEST_CASE("Insulation surface: failure draws path on item 170 board picture and is deterministic", "[insulation][cli]") {
    const std::string slot =
        R"((gr_rect (start 14 6) (end 16 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))";
    const auto pcb = read_kicad_pcb(board(slot));
    const auto fail_json = spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":11,"min_slot_width_mm":1)"));
    UnifiedAuditOptions uopt;
    uopt.board_audit.insulation = parse_insulation_json(fail_json);
    const auto res = run_unified_board_audit(pcb, nullptr, uopt);
    CHECK(res.verdict.exit_code == kExitDrcFailed);

    // Item 170 witness bundle links the insulation failure and carries exact waypoints.
    const FindingWitness* creep_w = nullptr;
    for (const auto& w : res.finding_witnesses.witnesses) {
        if (w.rule_id == "insulation.creepage-low") {
            creep_w = &w;
            break;
        }
    }
    REQUIRE(creep_w != nullptr);
    CHECK(creep_w->geometry_state == WitnessGeometryState::Linked);
    CHECK(creep_w->highlight_allowed);
    CHECK(creep_w->path_um.size() == 4);

    // JSON witness bundle includes path_mm, and HTML draws the path polyline on the item 170 SVG picture.
    const auto wjson = format_finding_witness_bundle_json(res.finding_witnesses);
    CHECK_THAT(wjson, ContainsSubstring("\"rule_id\":\"insulation.creepage-low\""));
    CHECK_THAT(wjson, ContainsSubstring("\"path_mm\":["));

    const auto html = render_unified_audit_html(res);
    CHECK_THAT(html, ContainsSubstring(R"(<polyline class="hr-w-path" data-rule-id="insulation.creepage-low")"));
    CHECK_THAT(html, ContainsSubstring("14.0000,6.0000 16.0000,6.0000") ||
                         ContainsSubstring("14.0000,14.0000 16.0000,14.0000"));

    // Determinism across 1 and 4 threads on the slot board.
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_insulation_item247";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto at = [&](const char* name) { return (dir / name).string(); };
    {
        std::ofstream(at("board.kicad_pcb"), std::ios::binary) << board(slot);
        std::ofstream(at("spec.json"), std::ios::binary) << fail_json;
    }
    std::ostringstream out, err;
    CHECK(run_cli({"--pcb-in", at("board.kicad_pcb"), "--insulation-domains", at("spec.json"),
                   "--threads", "1", "--audit-json", at("1.json"), "--report-html", at("1.html")},
                  out, err) == kExitDrcFailed);
    CHECK(run_cli({"--pcb-in", at("board.kicad_pcb"), "--insulation-domains", at("spec.json"),
                   "--threads", "4", "--audit-json", at("4.json"), "--report-html", at("4.html")},
                  out, err) == kExitDrcFailed);
    auto read = [&](const char* name) {
        std::ifstream f(at(name), std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    };
    CHECK(read("1.json") == read("4.json"));
    CHECK(read("1.html") == read("4.html"));
    fs::remove_all(dir);
}

TEST_CASE("Insulation surface: review handback regressions (intermediate copper, edge notch, oval NPTH wrap, zone SVG)",
          "[insulation]") {
    constexpr double kTolMm = 0.001;

    // Defect 1A: same-face slot bypass by third-net intermediate copper must never return Pass.
    {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV") (net 3 "MID")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (gr_rect (start 14 6) (end 16 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
          (footprint "Test:Pad" (layer "F.Cu") (at 20 10) (property "Reference" "J2")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 2 "LV")))
          (footprint "Test:TP" (layer "F.Cu") (at 15 5) (property "Reference" "TP1")
            (pad "1" smd rect (at 0 0) (size 4 1) (layers "F.Cu") (net 3 "MID")))
        ))");
        const auto row = audit_insulation(
            pcb, parse_insulation_json(spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10,"min_slot_width_mm":1)"))))
                             .pairs.at(0);
        CHECK(row.checks[0].result == InsulationResult::Pass);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK(row.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("net MID"));
    }

    // Defect 1B: opposite-face bridge by a third-net plated via must never return Pass.
    {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV") (net 3 "MID")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "HV1")))
          (footprint "Test:Pad" (layer "B.Cu") (at 10 10) (property "Reference" "J2")
            (pad "1" smd rect (at 0 0) (size 2 2) (layers "B.Cu") (net 2 "LV")))
          (via (at 14 10) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu") (net 3))
        ))");
        const auto row = audit_insulation(
            pcb, parse_insulation_json(spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10,"min_slot_width_mm":1)"))))
                             .pairs.at(0);
        CHECK(row.checks[1].result == InsulationResult::Unknown);
        CHECK(row.checks[1].finding == InsulationFindingKind::NotMeasured);
        CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("net MID"));
    }

    // Defect 2: narrow outer-edge notch when min_slot_width_mm is omitted (with and without an unrelated opening).
    {
        const auto req_no_slot_w = spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10)"));
        for (const std::string& extra_hole : {
                 std::string(""),
                 pad(R"((pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu" "*.Mask")))", "35 35")}) {
            const auto pcb = read_kicad_pcb(
                "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
                "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
                "  (net 0 \"\") (net 1 \"HV1\") (net 2 \"LV\")\n"
                "  (gr_poly (pts (xy 0 0) (xy 14.9 0) (xy 14.9 14) (xy 15.1 14) (xy 15.1 0) (xy 40 0) (xy 40 40) (xy 0 40))\n"
                "    (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
                "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"J1\")\n"
                "    (pad \"1\" smd rect (at 0 0) (size 2 2) (layers \"F.Cu\") (net 1 \"HV1\")))\n"
                "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"J2\")\n"
                "    (pad \"1\" smd rect (at 0 0) (size 2 2) (layers \"F.Cu\") (net 2 \"LV\")))\n" +
                extra_hole + ")");
            const auto row = audit_insulation(pcb, parse_insulation_json(req_no_slot_w)).pairs.at(0);
            CHECK(row.checks[0].result == (extra_hole.empty() ? InsulationResult::Pass : InsulationResult::Unknown));
            CHECK(row.checks[1].result == InsulationResult::Unknown);
            CHECK(row.checks[1].finding == InsulationFindingKind::InputMissing);
            CHECK_THAT(row.checks[1].reasons.at(0), ContainsSubstring("min_slot_width_mm"));
        }
    }

    // Defect 3: opposite-face wrap-around through an oval NPTH semicircular end matches analytical optimum within 1 um.
    {
        // Horizontal oval NPTH (6 x 2 mm) at (15, 20): right semicircle center (17, 20), r = 1 mm, T = 1.6 mm.
        // 1 mm circular pads (r_pad = 0.5 mm) at (17 + 3*cos(+/-45 deg), 20 + 3*sin(+/-45 deg)).
        // Analytical geodesic minimizes L(phi) = 2*(sqrt(10 - 6*cos(pi/4 - phi)) - 0.5) + hypot(2*phi, 1.6)
        // over phi in [0, pi/4], giving L ~= 4.999441 mm.
        const double kPi = 3.14159265358979323846;
        auto eval_L = [&](double phi) {
            return 2.0 * (std::sqrt(10.0 - 6.0 * std::cos(0.25 * kPi - phi)) - 0.5) + std::hypot(2.0 * phi, 1.6);
        };
        double a = 0.0, b = 0.25 * kPi;
        for (int it = 0; it < 60; ++it) {
            const double m1 = a + (b - a) / 3.0;
            const double m2 = b - (b - a) / 3.0;
            if (eval_L(m1) < eval_L(m2)) b = m2;
            else a = m1;
        }
        const double hand_mm = eval_L(0.5 * (a + b));
        const double dx = 3.0 * std::cos(0.25 * kPi);
        const double dy = 3.0 * std::sin(0.25 * kPi);
        std::ostringstream pcb_ss;
        pcb_ss.precision(12);
        pcb_ss << "(kicad_pcb (version 20260206) (generator \"pcbnew\") (general (thickness 1.6))\n"
               << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
               << "  (net 0 \"\") (net 1 \"HV1\") (net 2 \"LV\")\n"
               << "  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
               << "  (footprint \"Test:Slot\" (layer \"F.Cu\") (at 15 20) (property \"Reference\" \"H1\")\n"
               << "    (pad \"\" np_thru_hole oval (at 0 0) (size 6 2) (drill oval 6 2) (layers \"*.Cu\" \"*.Mask\")))\n"
               << "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at " << (17.0 + dx) << " " << (20.0 + dy)
               << ") (property \"Reference\" \"J1\")\n"
               << "    (pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"HV1\")))\n"
               << "  (footprint \"Test:Pad\" (layer \"B.Cu\") (at " << (17.0 + dx) << " " << (20.0 - dy)
               << ") (property \"Reference\" \"J2\")\n"
               << "    (pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"B.Cu\") (net 2 \"LV\")))\n"
               << ")";
        const auto pcb = read_kicad_pcb(pcb_ss.str());
        const auto row = audit_insulation(
            pcb, parse_insulation_json(spec(record(fields + R"("min_clearance_mm":3,"min_creepage_mm":5.1,"min_slot_width_mm":1)"))))
                             .pairs.at(0);
        REQUIRE(row.surface_distance_mm);
        CHECK(std::abs(*row.surface_distance_mm - hand_mm) < kTolMm);
        CHECK(row.checks[1].result == InsulationResult::Fail);
        CHECK(row.checks[1].finding == InsulationFindingKind::CreepageLow);
    }

    // Defect 4: zone-to-zone insulation failure links to zone geometry and draws SVG witness path in HTML.
    {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 0 "") (net 1 "HV1") (net 2 "LV")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
          (zone (net 1) (net_name "HV1") (layer "F.Cu") (name "HV_POUR") (min_thickness 0.25) (fill yes)
            (polygon (pts (xy 5 8) (xy 11 8) (xy 11 12) (xy 5 12)))
            (filled_polygon (layer "F.Cu") (pts (xy 5 8) (xy 11 8) (xy 11 12) (xy 5 12))))
          (zone (net 2) (net_name "LV") (layer "F.Cu") (name "LV_POUR") (min_thickness 0.25) (fill yes)
            (polygon (pts (xy 19 8) (xy 25 8) (xy 25 12) (xy 19 12)))
            (filled_polygon (layer "F.Cu") (pts (xy 19 8) (xy 25 8) (xy 25 12) (xy 19 12))))
        ))");
        UnifiedAuditOptions uopt;
        uopt.board_audit.insulation = parse_insulation_json(
            spec(record(fields + R"("min_clearance_mm":8,"min_creepage_mm":10,"min_slot_width_mm":1)")));
        const auto res = run_unified_board_audit(pcb, nullptr, uopt);
        CHECK(res.verdict.exit_code == kExitDrcFailed);
        const FindingWitness* creep_w = nullptr;
        for (const auto& w : res.finding_witnesses.witnesses) {
            if (w.rule_id == "insulation.creepage-low") {
                creep_w = &w;
                break;
            }
        }
        REQUIRE(creep_w != nullptr);
        CHECK(creep_w->geometry_state == WitnessGeometryState::Linked);
        CHECK(creep_w->highlight_allowed);
        CHECK(creep_w->path_um.size() == 2);
        const auto html = render_unified_audit_html(res);
        CHECK_THAT(html, ContainsSubstring(R"(<polyline class="hr-w-path" data-rule-id="insulation.creepage-low")"));
        CHECK_THAT(html, ContainsSubstring("11.0000,8.0000 19.0000,8.0000"));
    }
}

namespace {
const std::string barrier = R"((gr_rect (start 5 -4.5) (end 15 -3.5)
    (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))";
const std::string surface_values = R"("min_clearance_mm":0.5,"min_creepage_mm":5.5,"min_slot_width_mm":0.8)";
const std::string surface_rule = R"((version 1)
    (rule "HV" (condition "A.NetName == 'HV1'") (constraint creepage (min 5.5mm))))";

std::string surface_pcb(const std::string& slot) {
    return R"((kicad_pcb (version 20241229) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
      (net 0 "") (net 1 "HV1") (net 2 "LV")
      (gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "Test:Pad" (layer "F.Cu") (at 3 -2) (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 1 "HV1")))
      (footprint "Test:Pad" (layer "F.Cu") (at 10 -6) (property "Reference" "J2")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 2 "LV")))
      (footprint "Test:Pad" (layer "F.Cu") (at 17 -2) (property "Reference" "J3")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 1 "HV1")))
    )" + slot + ")";
}

std::string surface_dsn(bool slot) {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "J1", 3000, 2000}, {"SMD1", "J2", 10000, 6000}, {"SMD1", "J3", 17000, 2000}};
    s.nets = {{"HV1", {"J1-1", "J3-1"}}, {"LV", {"J2-1"}}};
    if (slot) s.extra_structure = R"((keepout "" (polygon signal 0 5000 3500 15000 3500 15000 4500 5000 4500 5000 3500)))";
    s.with_via = false;
    return krtest::make_dsn(s);
}

std::string surface_session(const Board& b, const RouteResult& result) {
    std::ostringstream out;
    write_ses(out, b, result, "out.ses", "test.dsn");
    return out.str();
}
}  // namespace

TEST_CASE("The surface check accepts a front track only with a qualifying slot", "[item249][insulation]") {
    const bool slot = GENERATE(false, true);
    auto b = read_dsn(surface_dsn(slot));
    const auto pcb = read_kicad_pcb(surface_pcb(slot ? barrier : ""));
    const auto contract = parse_insulation_json(spec(record(fields + surface_values)));
    RouterOptions opt;
    opt.threads = 1;
    const auto ordinary = route_board(b, opt);
    REQUIRE(ordinary.connections_routed == 1);
    auto radius = b;
    radius.nets[0].clearance = 5500;
    CHECK(route_board(radius, opt).connections_routed == 0);
    detail::SurfaceRouting check(b, pcb, contract, {}, surface_rule, opt);
    const auto result = route_board(b, opt);
    CHECK(check.queries > 0);
    CHECK((check.rejections == 0) == slot);
    CHECK(result.connections_routed == (slot ? 1 : 0));
    CHECK(krtest::copper_connected(b, result, 0) == slot);
    CHECK(verify_routes(b, result, opt).empty());
    if (!slot) {
        CHECK(result.nets[0].wires.empty());
        CHECK_THROWS_WITH(check.check_output(b, opt, result, surface_session(b, ordinary), pcb),
                          ContainsSubstring("final copper"));
    }
    RouterOptions off;
    off.threads = 4;
    CHECK(surface_session(b, ordinary) == surface_session(b, route_board(b, off)));
}

TEST_CASE("Surface routing refuses incomplete records and unsafe copper", "[item249][insulation]") {
    auto b = read_dsn(surface_dsn(true));
    const auto pcb = read_kicad_pcb(surface_pcb(barrier));
    const auto contract = parse_insulation_json(spec(record(fields + surface_values)));
    RouterOptions opt;
    CHECK_THROWS_WITH(detail::SurfaceRouting(b, pcb, parse_insulation_json(spec(record(fields + distances))), {}, "", opt),
                      ContainsSubstring("minimum slot width"));
    CHECK_THROWS_WITH(detail::SurfaceRouting(b, pcb, parse_insulation_json(spec(record(surface_values))), {}, "", opt),
                      ContainsSubstring("audit"));
    for (const std::string rule : {R"((rule "long" (constraint creepage (min 6mm))))",
                                   R"((rule "bad" (constraint creepage (min x))))",
                                   R"((rule "gap" (constraint clearance (max 2mm))))",
                                   R"((rule "other" (constraint hole_clearance (min 1mm))))"}) {
        CAPTURE(rule);
        CHECK_THROWS_AS(detail::SurfaceRouting(b, pcb, contract, {}, rule, opt), std::invalid_argument);
    }
    CHECK_THROWS_WITH(detail::SurfaceRouting(b, read_kicad_pcb(surface_pcb(barrier + barrier)), contract, {}, "", opt),
                      ContainsSubstring("surface"));
    CHECK_THROWS_WITH(detail::SurfaceRouting(read_dsn(surface_dsn(false)), pcb, contract, {}, surface_rule, opt),
                      ContainsSubstring("openings differ"));
    auto narrow = contract;
    narrow.pairs[0].record.min_slot_width_mm = 1.1;
    RouterOptions narrow_opt;
    detail::SurfaceRouting bridged(b, pcb, narrow, {}, surface_rule, narrow_opt);
    CHECK(route_board(b, narrow_opt).connections_routed == 0);
    CHECK(bridged.rejections > 0);
    auto mismatch = b;
    mismatch.pads[0].pin = "2";
    CHECK_THROWS_WITH(detail::SurfaceRouting(mismatch, pcb, contract, {}, "", opt), ContainsSubstring("DSN pad"));
    opt.min_clearance_um = 1000;
    detail::SurfaceRouting check(b, pcb, contract, {},
        surface_rule + R"((rule "air" (constraint clearance (min 2mm))))", opt);
    CHECK(opt.min_clearance_um == 2000);
    NetRoute path, other;
    path.wires.push_back({0, 250, {{3000, 2000}, {17000, 2000}}});
    REQUIRE(check.accepts(0, path, {{}, other}));
    other.wires.push_back({0, 250, {{3000, 5000}, {3500, 5000}}});
    CHECK_FALSE(check.accepts(0, path, {{}, other}));
    other.wires.clear();
    path.wires[0].pts.push_back({3000, 6000});
    CHECK_FALSE(check.accepts(0, path, {{}, other}));
    path.wires[0].pts = {{3000, 3400}, {17000, 3400}};
    CHECK_FALSE(check.accepts(0, path, {{}, other}));
    path.wires[0].layer = 1;
    CHECK_FALSE(check.accepts(0, path, {{}, other}));
    CHECK(check.rejections == 4);
    CHECK(check.queries == 6);
    // Opposite faces require a thickness, even if the plan-view lower bound is safe.
    path.wires[0].pts = {{1500, 8000}, {2000, 8000}};
    CHECK_FALSE(check.accepts(0, path, {{}, {}}));
}

TEST_CASE("Surface routing checks the rule files before it writes a session", "[item249][insulation][cli]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_insulation_item249";
    fs::create_directories(dir);
    const auto at = [&](const char* name) { return (dir / name).string(); };
    std::ofstream(at("input.dsn")) << surface_dsn(false);
    std::ofstream(at("input.kicad_pro")) << "{}";
    std::ofstream(at("input.kicad_dru")) << surface_rule;
    std::ofstream(at("board.kicad_pcb")) << surface_pcb("");
    std::ofstream(at("board.kicad_pro")) << "{}";
    std::ofstream(at("pair.json")) << spec(record(fields + surface_values));
    std::ofstream(at("out.ses")) << "previous";
    const auto read = [&](const char* name) {
        std::ifstream input(at(name));
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    std::ostringstream out, err;
    std::vector<std::string> args{"--route-surface", "--input", at("input.dsn"), "--output", at("out.ses"),
                                  "--pcb-in", at("board.kicad_pcb"), "--report", at("route.json")};
    CHECK(run_cli(args, out, err) == kExitUsage);
    args.insert(args.end(), {"--insulation-domains", at("pair.json")});
    std::ofstream(at("board.kicad_dru")) << "(version 1)";
    CHECK(run_cli(args, out, err) == kExitError);
    CHECK_THAT(err.str(), ContainsSubstring("custom rules differ"));
    CHECK(read("out.ses") == "previous");
    std::ofstream(at("board.kicad_dru")) << surface_rule;
    args.push_back("--checkpoint");
    CHECK(run_cli(args, out, err) == kExitUsage);
    CHECK(read("out.ses") == "previous");
    args.pop_back();
    args.push_back("--stop-on-ignored-rule");
    const int code = run_cli(args, out, err);
    INFO(err.str());
    CHECK(code == kExitPartial);
    const auto report = read("route.json");
    CHECK_THAT(report, ContainsSubstring("\"connections_routed\": 0"));
    CHECK_THAT(report, ContainsSubstring("\"surface_queries\": 1"));
    CHECK_THAT(report, ContainsSubstring("\"surface_rejections\": 1"));
    CHECK(read("out.ses").find("(wire ") == std::string::npos);
    fs::remove_all(dir);
}

TEST_CASE("Surface routing enforces project width on candidate and final copper", "[item249][insulation]") {
    const auto b = read_dsn(surface_dsn(true));
    const auto pcb = read_kicad_pcb(surface_pcb(barrier));
    const auto contract = parse_insulation_json(spec(record(fields + surface_values)));
    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 250;
    RouterOptions opt;
    detail::SurfaceRouting check(b, pcb, contract, rules, surface_rule, opt);
    const auto result = route_board(b, opt);
    REQUIRE(result.connections_routed == 1);
    REQUIRE(krtest::copper_connected(b, result, 0));
    REQUIRE(verify_routes(b, result, opt).empty());
    rules.board_rules.min_clearance_um = 3400;
    RouterOptions strong_opt;
    detail::SurfaceRouting strong(b, pcb, contract, rules, surface_rule, strong_opt);
    CHECK(strong_opt.min_clearance_um == 3400);
    // The lower edge of the track is at 2600 um. The opposite pad starts at 5500 um.
    NetRoute close;
    close.wires.push_back({0, 250, {{3000, 2475}, {17000, 2475}}});
    REQUIRE(check.accepts(0, close, {{}, {}}));
    CHECK_FALSE(strong.accepts(0, close, {{}, {}}));

    auto thin = result;
    REQUIRE_FALSE(thin.nets[0].wires.empty());
    thin.nets[0].wires[0].width = 200;
    CHECK_FALSE(check.accepts(0, thin.nets[0], {{}, thin.nets[1]}));
    CHECK_FALSE(check.accepts(1, thin.nets[1], {thin.nets[0], {}}));
    CHECK_THROWS_WITH(check.check_output(b, opt, result, surface_session(b, thin), pcb),
                      ContainsSubstring("final copper"));
    auto written = pcb;
    auto& track = written.segments.emplace_back();
    track.layer = "F.Cu";
    track.net_name = "HV1";
    track.width_um = 200;
    CHECK_THROWS_WITH(check.check_output(b, opt, result, surface_session(b, result), written),
                      ContainsSubstring("min_track_width"));
}

TEST_CASE("Direct surface routes require matching project files and legal track widths", "[item249][insulation][cli]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_insulation_item249_project";
    fs::create_directories(dir);
    const auto at = [&](const char* name) { return (dir / name).string(); };
    std::ofstream(at("input.dsn")) << surface_dsn(true);
    std::ofstream(at("board.kicad_pcb")) << surface_pcb(barrier);
    std::ofstream(at("pair.json")) << spec(record(fields + surface_values));
    const auto project = [](const std::string& width, const std::string& air) {
        return R"({"board":{"design_settings":{"rules":{"min_track_width":)" + width +
               R"(,"min_clearance":)" + air + "}}}}";
    };
    const auto run = [&](bool active, int expected, const std::string& reason) {
        fs::remove(at("out.ses"));
        fs::remove(at("out.kicad_pcb"));
        std::vector<std::string> args{"--input", at("input.dsn"), "--output", at("out.ses"),
                                      "--pcb-in", at("board.kicad_pcb"), "--pcb-out", at("out.kicad_pcb")};
        if (active) args.insert(args.end(), {"--route-surface", "--insulation-domains", at("pair.json")});
        std::ostringstream out, err;
        const int code = run_cli(args, out, err);
        INFO(err.str());
        REQUIRE(code == expected);
        if (!reason.empty()) CHECK_THAT(err.str(), ContainsSubstring(reason));
        CHECK(fs::exists(at("out.ses")) == (expected == kExitOk));
        CHECK(fs::exists(at("out.kicad_pcb")) == (expected == kExitOk));
    };
    const auto limit = project("0.25", "0.1");
    std::ofstream(at("board.kicad_pro")) << limit;
    fs::remove(at("input.kicad_pro"));
    run(true, kExitError, "input.kicad_pro");
    std::ofstream(at("input.kicad_pro")) << project("0.25", "3.4");
    run(true, kExitError, "project files differ");
    for (const auto& width : {"0.3", R"("0.3")"}) {
        const auto invalid = project(width, "0.1");
        std::ofstream(at("board.kicad_pro")) << invalid;
        std::ofstream(at("input.kicad_pro")) << invalid;
        run(true, kExitError, "min_track_width");
    }
    for (const auto& invalid : {R"({"net_settings":{"classes":[{"name":"Default","clearance":"3.4"}]}})",
                                R"({"board":{"design_settings":{"rules":{"min_groove_width":1.1}}}})"}) {
        std::ofstream(at("board.kicad_pro")) << invalid;
        std::ofstream(at("input.kicad_pro")) << invalid;
        run(true, kExitError, "Cannot enforce project minimum");
    }
    std::ofstream(at("input.kicad_pro")) << limit;
    std::ofstream(at("board.kicad_pro")) << limit;
    run(true, kExitOk, "");
    std::ofstream(at("input.kicad_pro")) << project("0.3", "3.4");
    run(false, kExitOk, "");
    fs::remove_all(dir);
}

TEST_CASE("531 Insulation measures board and footprint drawings on the correct face", "[insulation]") {
    for (const auto& drawing : std::vector<std::string>{
             R"((gr_line (start 10 10) (end 14 10) (stroke (width 1) (type solid)) (layer "F.Cu") (net 1)))",
             R"((gr_rect (start 12 9) (end 14 11) (width 1) (fill none) (layer "F.Cu") (net "HV1")))",
             R"((gr_poly (pts (xy 12 9) (xy 14.5 10) (xy 12 11)) (width 0) (fill yes) (layer "F.Cu") (net 1)))",
             R"((gr_arc (start 10 14) (mid 14 10) (end 10 6) (width 1) (layer "F.Cu") (net 1)))",
             pad(R"((fp_line (start 0 0) (end 0 4) (width 1) (layer "F.Cu") (net 1)))", "10 10 90"),
             pad(R"((fp_poly (pts (xy 1 2) (xy 0 4.5) (xy -1 2)) (fill solid) (layer "F.Cu") (net 1)))", "10 10 90"),
             pad(R"((fp_rect (start -1 2) (end 1 4.5) (width 0) (fill yes) (layer "F.Cu") (net 1)))", "10 10 90"),
             pad(R"((fp_arc (start -4 0) (mid 0 4) (end 4 0) (width 1) (layer "F.Cu") (net 1)))", "10 10 90")}) {
        CAPTURE(drawing);
        const auto row = check(drawing);
        REQUIRE(row.air_distance_mm);
        REQUIRE(row.surface_distance_mm);
        CHECK(std::abs(*row.air_distance_mm - 4.5) < 0.001);
        CHECK(std::abs(*row.surface_distance_mm - 4.5) < 0.001);
        CHECK(row.result == InsulationResult::Fail);
    }
    CHECK(check(R"((gr_line (start 30 30) (end 31 30) (width 1) (layer "B.Cu")))").result == InsulationResult::Pass);
    const auto named = check(R"((gr_line (start 10 10) (end 14 10) (width 1) (layer "F.Cu") (net "BUS")))",
                             spec(record(fields + distances), R"("HV":["BUS"],"LV":["LV"])"));
    CHECK(named.air_distance_mm == 4.5);
    CHECK(named.result == InsulationResult::Fail);
    const auto floating = check(R"((gr_line (start 13 10) (end 17 10) (width 1) (layer "F.Cu")))");
    CHECK(floating.lower_bound_mm == 3);
    CHECK(floating.result == InsulationResult::Unknown);
}

TEST_CASE("531 Insulation measures the cut corner and the wide end after rotation", "[insulation]") {
    auto gap = [](const std::string& shape, const std::string& angle, const std::string& data, double expected) {
        const auto row = check(pad("(pad \"1\" smd " + shape + " (at 0 0 " + angle +
                                   ") (size 2 2) (layers \"F.Cu\") (net 1 \"HV1\") " + data + ")"));
        REQUIRE(row.air_distance_mm);
        REQUIRE(row.surface_distance_mm);
        CHECK(std::abs(*row.air_distance_mm - expected) < 1e-6);
        CHECK(std::abs(*row.surface_distance_mm - expected) < 1e-6);
    };
    const std::string cut = "(chamfer_ratio 0.25) (chamfer bottom_right)";
    gap("roundrect", "45", "(roundrect_rratio 0.1) " + cut, 4 - 1.5 / std::sqrt(2.0));
    gap("chamfered", "45", cut, 4 - 1.5 / std::sqrt(2.0));
    gap("roundrect", "-45", "(roundrect_rratio 0.1) " + cut, 4 - 0.8 * std::sqrt(2.0) - 0.2);
    gap("trapezoid", "90", "(rect_delta 0.8 0)", 2.6);
    gap("trapezoid", "0", "(rect_delta 0 -0.6)", 2.7);
}

TEST_CASE("531 Insulation does not infer missing copper geometry", "[insulation]") {
    for (const auto& extra : std::vector<std::string>{
             R"((gr_arc (start 1 1) (mid 2 2) (end 3 3) (width 1) (layer "F.Cu")))",
             R"((gr_line (start 1 1) (end 2 2) (width -1) (layer "F.Cu")))",
             R"((gr_line (start 1 1) (end 2 2) (width 1) (layer "F.Cu") (net 97)))",
             R"((gr_poly (pts (xy 1 1) (xy 2 2)) (width 0) (fill yes) (layer "F.Cu")))",
             pad(R"((pad "1" smd trapezoid (at 0 0) (size 1 1) (layers "F.Cu") (rect_delta 2 0)))", "30 30"),
             pad(R"((pad "1" smd roundrect (at 0 0) (size 1 1) (layers "F.Cu") (chamfer top_left)))", "30 30"),
             pad(R"((pad "1" smd chamfered (at 0 0) (size 1 1) (layers "F.Cu") (chamfer_ratio 1) (chamfer top_left)))", "30 30"),
             pad(R"((pad "1" smd chamfered (at 0 0) (size 1 1) (layers "F.Cu") (chamfer_ratio .2) (chamfer bad)))", "30 30")}) {
        CAPTURE(extra);
        check_unknown(check(extra), InsulationFindingKind::NotMeasured, "cannot measure");
    }
}

TEST_CASE("Surface routing checks all domains, inner tracks and through vias", "[route_surface][insulation]") {
    krtest::BoardSpec s;
    s.layers = 4;
    s.h = 18000;
    s.comps = {{"SMD1", "J1", 3000, 2000}, {"SMD1", "J2", 10000, 6000},
               {"SMD1", "J3", 17000, 2000, "back"}, {"SMD1", "J4", 3000, 15000}};
    s.nets = {{"AUX", {"J4-1"}}, {"LV", {"J2-1"}}, {"HV1", {"J1-1", "J3-1"}}};
    s.extra_structure = R"((keepout "" (polygon signal 0 5000 3500 15000 3500 15000 4500 5000 4500 5000 3500)))";
    auto b = read_dsn(krtest::make_dsn(s));
    const auto text = R"((kicad_pcb (version 20241229) (generator "pcbnew")
      (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
      (net 0 "") (net 1 "HV1") (net 2 "LV") (net 3 "AUX")
      (gr_rect (start 0 -18) (end 20 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "Test:Pad" (layer "F.Cu") (at 3 -2) (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 1 "HV1")))
      (footprint "Test:Pad" (layer "F.Cu") (at 10 -6) (property "Reference" "J2")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 2 "LV")))
      (footprint "Test:Pad" (layer "B.Cu") (at 17 -2) (property "Reference" "J3")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "B.Cu") (net 1 "HV1")))
      (footprint "Test:Pad" (layer "F.Cu") (at 3 -15) (property "Reference" "J4")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 3 "AUX")))
    )" + barrier;
    const auto pcb = read_kicad_pcb(text + ")");
    const std::string values = fields + surface_values + R"(,"min_inner_clearance_mm":1)";
    auto contract = parse_insulation_json(spec(record(values) + "," + record(values, R"(["AUX","HV"])") + "," +
                                               record(values, R"(["AUX","LV"])"),
                                               R"("AUX":["AUX"],"HV":["HV1"],"LV":["LV"])"));
    RouterOptions opt;
    const int hv = b.net_index("HV1");
    REQUIRE(hv == 2);
    REQUIRE(b.vias.size() == 1);

    SECTION("A layer change reaches the back pad at either requested thread count") {
        opt.threads = GENERATE(1, 4);
        detail::SurfaceRouting check(b, pcb, contract, {}, surface_rule, opt);
        const auto result = route_board(b, opt);
        REQUIRE(result.connections_routed == 1);
        REQUIRE(result.nets[hv].vias.size() == 1);
        CHECK(krtest::copper_connected(b, result, hv));
        CHECK(verify_routes(b, result, opt).empty());
        CHECK(check.rejections == 0);
        CHECK(check.queries > 0);
    }
    SECTION("An inner track cannot borrow the slot credit of the outer track") {
        detail::SurfaceRouting check(b, pcb, contract, {}, surface_rule, opt);
        std::vector<NetRoute> live(3);
        NetRoute path;
        path.wires.push_back({0, 250, {{3000, 2000}, {17000, 2000}}});
        REQUIRE(check.accepts(hv, path, live));
        path.wires.front().layer = 1;
        CHECK_FALSE(check.accepts(hv, path, live));
        path.wires.front().pts = {{3000, 2000}, {3500, 2000}};
        REQUIRE(check.accepts(hv, path, live));
        // A live third-domain route invalidates a previously legal candidate.
        live[0].wires.push_back({1, 250, {{3000, 3000}, {3500, 3000}}});
        CHECK_FALSE(check.accepts(hv, path, live));
        live[0].wires.clear();
        path.wires.clear();
        path.vias.push_back({0, {4000, 2000}});
        REQUIRE(check.accepts(hv, path, live));
        path.vias.front().pos = {10000, 8000};
        CHECK_FALSE(check.accepts(hv, path, live));
        path.vias.front().pos = {10000, 4000};
        CHECK_FALSE(check.accepts(hv, path, live));
        path.vias.front().padstack = -1;
        CHECK_FALSE(check.accepts(hv, path, live));
    }
    SECTION("The solid insulation limit can exceed both outer limits") {
        for (auto& pair : contract.pairs) pair.record.min_creepage_mm = 0.6;
        detail::SurfaceRouting check(b, pcb, contract, {}, "", opt);
        std::vector<NetRoute> live(3);
        live[0].vias.push_back({0, {6000, 13000}});
        NetRoute path;
        path.vias.push_back({0, {7400, 13000}});
        // The 0.8 mm gap clears air and creepage, but violates 1 mm on both inner layers.
        CHECK_FALSE(check.accepts(hv, path, live));
        path.vias.front().pos.x = 7700;
        CHECK(check.accepts(hv, path, live));
    }
    SECTION("Two nets may share a potential") {
        auto shared = parse_insulation_json(spec(record(values), R"("HV":["HV1","AUX"],"LV":["LV"])"));
        detail::SurfaceRouting check(b, pcb, shared, {}, surface_rule, opt);
        std::vector<NetRoute> live(3);
        live[0].vias.push_back({0, {6000, 13000}});
        NetRoute path;
        path.vias.push_back({0, {7400, 13000}});
        CHECK(check.accepts(hv, path, live));
    }
    SECTION("Check the rounded session padstack and the actual native via") {
        detail::SurfaceRouting check(b, pcb, contract, {}, surface_rule, opt);
        RouteResult result;
        result.nets.resize(3);
        result.nets[hv].wires = {{0, 250, {{3000, 2000}, {4000, 2000}}},
                                 {3, 250, {{4000, 2000}, {17000, 2000}}}};
        result.nets[hv].vias.push_back({0, {4000, 2000}});
        auto written = read_kicad_pcb(text + R"(
          (segment (start 3 -2) (end 4 -2) (width 0.25) (layer "F.Cu") (net 1))
          (segment (start 4 -2) (end 17 -2) (width 0.25) (layer "B.Cu") (net 1))
          (via (at 4 -2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))))");
        const auto ses = surface_session(b, result);
        REQUIRE_NOTHROW(check.check_output(b, opt, result, ses, written));
        auto wrong = b;
        wrong.vias.front().diameter = 800;
        CHECK_THROWS_WITH(check.check_output(b, opt, result, surface_session(wrong, result), written),
                          ContainsSubstring("session via"));
        written.vias.front().position_um = {10000, -8000};
        CHECK_THROWS_WITH(check.check_output(b, opt, result, ses, written), ContainsSubstring("native copper"));
        written.vias.front().size_um = 700;
        CHECK_THROWS_WITH(check.check_output(b, opt, result, ses, written), ContainsSubstring("native via"));
    }
    SECTION("Incomplete constraints cannot enable multilayer routing") {
        auto missing = contract;
        missing.pairs.pop_back();
        CHECK_THROWS_AS(detail::SurfaceRouting(b, pcb, missing, {}, "", opt), std::invalid_argument);
        contract.pairs.front().record.min_inner_clearance_mm.reset();
        CHECK_THROWS_WITH(detail::SurfaceRouting(b, pcb, contract, {}, "", opt), ContainsSubstring("inner"));
    }
}
