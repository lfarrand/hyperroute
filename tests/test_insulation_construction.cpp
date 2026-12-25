// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/finding_order.hpp"
#include "kr/insulation.hpp"
#include "kr/insulation_construction.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

// Synthetic values. They come from no standard.
const std::string kFields =
    R"("working_voltage_v":400,"peak_voltage_v":565.5,"insulation_type":"reinforced","pollution_degree":2,)"
    R"("material_group":"IIIa","standard":"EXAMPLE-1","edition":"2025","supplied_by":"A. Designer",)";
const std::string kBaseDistances = R"("min_clearance_mm":8,"min_creepage_mm":8)";

std::string pair_json(const std::string& body, const std::string& between = R"(["HV","LV"])") {
    return "{\"between\":" + between + (body.empty() ? "" : ",") + body + "}";
}

std::string spec_json(const std::string& pairs,
                      const std::string& top_extra = "",
                      const std::string& domains = R"("HV":["HV1"],"LV":["LV"])") {
    return R"({"schema_version":1,)" + (top_extra.empty() ? "" : top_extra + ",") + R"("domains":{)" + domains +
           R"(},"pairs":[)" + pairs + "]}";
}

// Four-layer board. Pads J1-1 (HV1) and J2-1 (LV) sit on F.Cu with a 5 mm edge-to-edge gap
// (centers at x=10 and x=17, pad width 2 mm -> edges at x=11 and x=16 -> 5 mm gap).
std::string four_layer_board(const std::string& extra = "", bool with_mask_layers = false) {
    const std::string layers =
        with_mask_layers
            ? R"((0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal)
                 (25 "Edge.Cuts" user) (37 "F.Mask" user) (39 "B.Mask" user))"
            : R"((0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal)
                 (25 "Edge.Cuts" user))";
    const std::string stackup =
        with_mask_layers
            ? R"((setup (stackup
                   (layer "F.Mask" (type "Top Solder Mask") (thickness 0.02) (epsilon_r 3.8))
                   (layer "F.Cu" (type "copper") (thickness 0.035))
                   (layer "dielectric 1" (type "prepreg") (thickness 0.2) (epsilon_r 4.2))
                   (layer "In1.Cu" (type "copper") (thickness 0.035))
                   (layer "dielectric 2" (type "core") (thickness 1.0) (epsilon_r 4.2))
                   (layer "In2.Cu" (type "copper") (thickness 0.035))
                   (layer "dielectric 3" (type "prepreg") (thickness 0.2) (epsilon_r 4.2))
                   (layer "B.Cu" (type "copper") (thickness 0.035))
                   (layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.02) (epsilon_r 3.8)))))"
            : "";
    const std::string pad_layers = with_mask_layers ? R"("F.Cu" "F.Paste" "F.Mask")" : R"("F.Cu")";
    const std::string mask_draw =
        with_mask_layers
            ? R"((gr_rect (start 5 5) (end 25 15) (stroke (width 0.1) (type solid)) (layer "F.Mask"))
                 (gr_rect (start 5 5) (end 25 15) (stroke (width 0.1) (type solid)) (layer "B.Mask")))"
            : "";
    return "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           "  (layers " + layers + ")\n" + stackup + "\n"
           "  (net 0 \"\") (net 1 \"HV1\") (net 2 \"LV\") (net 3 \"X\")\n"
           "  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
           "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"J1\")\n"
           "    (pad \"1\" smd rect (at 0 0) (size 2 2) (layers " + pad_layers + ") (net 1 \"HV1\")))\n"
           "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 17 10) (property \"Reference\" \"J2\")\n"
           "    (pad \"1\" smd rect (at 0 0) (size 2 2) (layers " + pad_layers + ") (net 2 \"LV\")))\n" +
           mask_draw + extra + "\n)";
}

}  // namespace

TEST_CASE("Insulation construction: strict parser accepts valid records and rejects invalid ones", "[insulation]") {
    const auto board_con = parse_insulation_construction_json(
        R"({"outer_surface":"coated","inner_layer":"laminate","coating_type":"qualified_type1","qualifying_document":"QUAL-2026-01"})");
    CHECK(board_con.outer_surface == "coated");
    CHECK(board_con.inner_layer == "laminate");
    CHECK(board_con.coating_type == "qualified_type1");
    CHECK(board_con.qualifying_document == "QUAL-2026-01");
    CHECK(is_qualified_construction(board_con));

    CHECK(is_qualified_coating_type("qualified_type1"));
    CHECK(is_qualified_coating_type("qualified_type2"));
    CHECK(is_qualified_coating_type("qualified_coating"));
    CHECK_FALSE(is_qualified_coating_type("none"));
    CHECK_FALSE(is_qualified_coating_type("ordinary_solder_mask"));
    CHECK_FALSE(is_qualified_coating_type("unqualified_coating"));
    CHECK_FALSE(is_qualified_coating_type("unknown"));

    // Null construction parses as empty.
    CHECK(parse_insulation_construction_json("null").empty());
    CHECK_FALSE(is_qualified_construction(InsulationConstruction{}));

    // Malformed construction JSON, empty qualifying document, and contradictory coating claims fail strictly.
    const std::vector<std::string> bad_construction = {
        "",
        "[]",
        "\"coated\"",
        "123",
        R"({"unknown_key":"x"})",
        R"({"outer_surface":"paint"})",
        R"({"outer_surface":""})",
        R"({"outer_surface":1})",
        R"({"inner_layer":"air"})",
        R"({"inner_layer":""})",
        R"({"coating_type":"solder_mask_qualified"})",
        R"({"coating_type":""})",
        R"({"qualifying_document":""})",
        R"({"qualifying_document":"   "})",
        R"({"qualifying_document":"\n"})",
        R"({"qualifying_document":42})",
        // Contradictions: ordinary solder mask or uncoated surface cannot claim a qualified coating or document.
        R"({"outer_surface":"uncoated","coating_type":"unqualified_coating"})",
        R"({"outer_surface":"uncoated","coating_type":"qualified_type1"})",
        R"({"outer_surface":"solder_mask","coating_type":"qualified_type1"})",
        R"({"outer_surface":"solder_mask","coating_type":"qualified_type2"})",
        R"({"outer_surface":"solder_mask","coating_type":"qualified_coating"})",
        R"({"outer_surface":"coated","coating_type":"ordinary_solder_mask"})",
        R"({"outer_surface":"potted","coating_type":"ordinary_solder_mask"})",
        R"({"outer_surface":"solder_mask","coating_type":"ordinary_solder_mask","qualifying_document":"MASK-DOC-1"})",
        R"({"outer_surface":"solder_mask","qualifying_document":"MASK-DOC-1"})",
        R"({"outer_surface":"uncoated","qualifying_document":"UNCOATED-DOC-1"})",
        R"({"outer_surface":"coated","coating_type":"unqualified_coating","qualifying_document":"DOC-1"})",
        R"({"outer_surface":"coated","coating_type":"none","qualifying_document":"DOC-1"})",
    };
    for (const auto& text : bad_construction) {
        CAPTURE(text);
        CHECK_THROWS_AS(parse_insulation_construction_json(text), std::invalid_argument);
    }

    // Reduced distances must be positive and strictly less than their base distances.
    const std::vector<std::string> bad_specs = {
        spec_json(pair_json(kFields + kBaseDistances + R"(,"reduced_clearance_mm":0)")),
        spec_json(pair_json(kFields + kBaseDistances + R"(,"reduced_clearance_mm":-1)")),
        spec_json(pair_json(kFields + kBaseDistances + R"(,"reduced_clearance_mm":8)")),
        spec_json(pair_json(kFields + kBaseDistances + R"(,"reduced_clearance_mm":9)")),
        spec_json(pair_json(kFields + kBaseDistances + R"(,"reduced_creepage_mm":8)")),
        spec_json(pair_json(kFields + kBaseDistances + R"(,"reduced_creepage_mm":10)")),
        spec_json(pair_json(kFields + kBaseDistances + R"(,"min_inner_clearance_mm":0)")),
        spec_json(pair_json(kFields + kBaseDistances + R"(,"min_inner_clearance_mm":"2")")),
        spec_json(pair_json(kFields + kBaseDistances), R"("construction":"coated")"),
        spec_json(pair_json(kFields + kBaseDistances), R"("construction":{"qualifying_document":""})"),
        spec_json(pair_json(kFields + kBaseDistances + R"(,"construction":{"qualifying_document":""})")),
    };
    for (const auto& text : bad_specs) {
        CAPTURE(text);
        CHECK_THROWS_AS(parse_insulation_json(text), std::invalid_argument);
    }
}

TEST_CASE("Insulation construction: ordinary solder mask gets zero credit, only qualified coating uses reduced value",
          "[insulation]") {
    const auto pcb = read_kicad_pcb(four_layer_board("", true));
    const std::string reduced = R"(,"reduced_clearance_mm":3,"reduced_creepage_mm":3)";

    // Fixture 1: ordinary solder mask with a reduced distance request.
    const std::string mask_construction =
        R"("construction":{"outer_surface":"solder_mask","inner_layer":"laminate","coating_type":"ordinary_solder_mask","qualifying_document":null})";
    const auto mask_spec = parse_insulation_json(
        spec_json(pair_json(kFields + kBaseDistances + reduced), mask_construction));
    const auto mask_report = audit_insulation(pcb, mask_spec);
    REQUIRE(mask_report.pairs.size() == 1);
    const auto& mask_pair = mask_report.pairs[0];
    CHECK(mask_pair.air_distance_mm == 5);
    CHECK(mask_pair.coating_credit.requested);
    CHECK_FALSE(mask_pair.coating_credit.qualified);
    CHECK(mask_pair.coating_credit.refused);
    CHECK_FALSE(mask_pair.coating_credit.applied_clearance);
    CHECK_FALSE(mask_pair.coating_credit.applied_creepage);
    CHECK_FALSE(mask_pair.coating_credit.qualifying_document.has_value());
    // Clearance must still enforce the unreduced 8 mm requirement and fail at 5 mm.
    REQUIRE(mask_pair.checks.size() == 3);
    CHECK(mask_pair.checks[0].requirement == "clearance");
    CHECK(mask_pair.checks[0].required_mm == 8);
    CHECK(mask_pair.checks[0].base_required_mm == 8);
    CHECK_FALSE(mask_pair.checks[0].reduced_applied);
    CHECK_FALSE(mask_pair.checks[0].qualifying_document.has_value());
    CHECK(mask_pair.checks[0].result == InsulationResult::Fail);
    CHECK(mask_pair.checks[0].finding == InsulationFindingKind::ClearanceLow);
    CHECK(mask_pair.checks[1].requirement == "creepage");
    CHECK(mask_pair.checks[1].required_mm == 8);
    CHECK_FALSE(mask_pair.checks[1].reduced_applied);
    // Structured refusal finding emitted for unqualified coating.
    CHECK(mask_pair.checks[2].requirement == "coating_credit");
    CHECK(mask_pair.checks[2].result == InsulationResult::Unknown);
    CHECK(mask_pair.checks[2].finding == InsulationFindingKind::UnqualifiedCoating);
    CHECK(mask_pair.result == InsulationResult::Fail);
    CHECK(mask_report.count_reduced_applied() == 0);
    CHECK(mask_report.count_unqualified_coating() == 1);

    // Fixture 2: change ONLY the construction to a qualified coating with a qualifying document.
    const std::string qual_construction =
        R"("construction":{"outer_surface":"coated","inner_layer":"laminate","coating_type":"qualified_type1","qualifying_document":"QUAL-COAT-2026-01"})";
    const auto qual_spec = parse_insulation_json(
        spec_json(pair_json(kFields + kBaseDistances + reduced), qual_construction));
    const auto qual_report = audit_insulation(pcb, qual_spec);
    REQUIRE(qual_report.pairs.size() == 1);
    const auto& qual_pair = qual_report.pairs[0];
    CHECK(qual_pair.coating_credit.requested);
    CHECK(qual_pair.coating_credit.qualified);
    CHECK_FALSE(qual_pair.coating_credit.refused);
    CHECK(qual_pair.coating_credit.applied_clearance);
    CHECK(qual_pair.coating_credit.applied_creepage);
    CHECK(qual_pair.coating_credit.qualifying_document == "QUAL-COAT-2026-01");
    REQUIRE(qual_pair.checks.size() == 2);
    for (const auto& c : qual_pair.checks) {
        CHECK(c.required_mm == 3);
        CHECK(c.base_required_mm == 8);
        CHECK(c.reduced_applied);
        CHECK(c.qualifying_document == "QUAL-COAT-2026-01");
        CHECK(c.result == InsulationResult::Pass);
        CHECK_FALSE(c.finding.has_value());
    }
    CHECK(qual_pair.result == InsulationResult::Pass);
    CHECK(qual_report.count_reduced_applied() == 2);
    CHECK(qual_report.count_unqualified_coating() == 0);

    // Every reduced distance in JSON, HTML and text reports names its qualifying document.
    const auto qual_json = format_insulation_json(qual_report);
    CHECK_THAT(qual_json, ContainsSubstring(R"("qualifying_document":"QUAL-COAT-2026-01")"));
    CHECK_THAT(qual_json, ContainsSubstring(R"("reduced_applied":true)"));
    CHECK_THAT(qual_json, ContainsSubstring(R"("base_required_mm":8)"));
    const auto qual_text = format_insulation_text(qual_report);
    CHECK_THAT(qual_text, ContainsSubstring("qualifying_document=QUAL-COAT-2026-01"));
    CHECK_THAT(qual_text, ContainsSubstring("reduced from 8 mm"));

    UnifiedAuditOptions uopt;
    uopt.board_audit.insulation = qual_spec;
    const auto qual_unified = run_unified_board_audit(pcb, nullptr, uopt);
    const auto qual_html = render_unified_audit_html(qual_unified);
    CHECK_THAT(qual_html, ContainsSubstring("QUAL-COAT-2026-01"));
    CHECK_THAT(qual_html, ContainsSubstring("3 (reduced from 8)"));

    // Qualified coating WITHOUT a user-supplied reduced value still uses the unreduced 8 mm.
    const auto no_reduced_spec = parse_insulation_json(
        spec_json(pair_json(kFields + kBaseDistances), qual_construction));
    const auto no_reduced_report = audit_insulation(pcb, no_reduced_spec);
    CHECK(no_reduced_report.pairs[0].checks[0].required_mm == 8);
    CHECK_FALSE(no_reduced_report.pairs[0].checks[0].reduced_applied);
    CHECK(no_reduced_report.pairs[0].checks[0].result == InsulationResult::Fail);
    CHECK(no_reduced_report.count_reduced_applied() == 0);
    CHECK(no_reduced_report.count_unqualified_coating() == 0);
}

TEST_CASE("Insulation construction: unqualified coating variants refuse credit", "[insulation]") {
    // Pads 10 mm apart (passes unreduced 8 mm), so credit refusal alone must prevent a Pass.
    const std::string wide_board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (37 "F.Mask" user) (39 "B.Mask" user))
      (net 0 "") (net 1 "HV1") (net 2 "LV")
      (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "Test:Pad" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu" "F.Mask") (net 1 "HV1")))
      (footprint "Test:Pad" (layer "F.Cu") (at 22 10) (property "Reference" "J2")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu" "F.Mask") (net 2 "LV")))))";
    const auto pcb = read_kicad_pcb(wide_board);
    const std::string reduced = R"(,"reduced_creepage_mm":3)";

    const std::vector<std::pair<std::string, std::string>> unqualified_cases = {
        {"", "No construction record is present."},
        {R"("construction":{"outer_surface":"uncoated","inner_layer":"none","coating_type":"none","qualifying_document":null})",
         "An uncoated outer surface cannot use a reduced distance."},
        {R"("construction":{"outer_surface":"coated","inner_layer":"laminate","coating_type":"unqualified_coating","qualifying_document":null})",
         "An unqualified coating cannot use a reduced distance."},
        {R"("construction":{"outer_surface":"coated","inner_layer":"laminate","coating_type":"qualified_type1","qualifying_document":null})",
         "The construction record does not specify qualifying_document."},
        {R"("construction":{"outer_surface":"coated","coating_type":"qualified_type2","qualifying_document":"QUAL-DOC-2"})",
         "The construction record does not specify inner_layer."},
    };
    for (const auto& [con, expected_reason] : unqualified_cases) {
        CAPTURE(con);
        const auto parsed = parse_insulation_json(spec_json(pair_json(kFields + kBaseDistances + reduced), con));
        const auto rep = audit_insulation(pcb, parsed);
        REQUIRE(rep.pairs.size() == 1);
        const auto& pair = rep.pairs[0];
        CHECK(pair.coating_credit.refused);
        CHECK(pair.result == InsulationResult::Unknown);
        CHECK(pair.checks[1].required_mm == 8);
        CHECK_FALSE(pair.checks[1].reduced_applied);
        REQUIRE(pair.checks.size() == 3);
        CHECK(pair.checks[2].requirement == "coating_credit");
        CHECK(pair.checks[2].finding == InsulationFindingKind::UnqualifiedCoating);
        std::string all;
        for (const auto& r : pair.checks[2].reasons) all += r + " ";
        CHECK_THAT(all, ContainsSubstring(expected_reason));
    }

    // Reduced distance that still fails clearance must name the qualifying document in the finding reason.
    const auto pcb_close = read_kicad_pcb(four_layer_board("", true));
    const auto close_spec = parse_insulation_json(spec_json(
        pair_json(kFields + kBaseDistances + R"(,"reduced_clearance_mm":6,"reduced_creepage_mm":6)"),
        R"("construction":{"outer_surface":"potted","inner_layer":"potted","coating_type":"qualified_type2","qualifying_document":"POT-QUAL-99"})"));
    const auto close_rep = audit_insulation(pcb_close, close_spec);
    REQUIRE(close_rep.pairs.size() == 1);
    CHECK(close_rep.pairs[0].checks[0].result == InsulationResult::Fail);
    CHECK(close_rep.pairs[0].checks[0].required_mm == 6);
    CHECK(close_rep.pairs[0].checks[0].reduced_applied);
    CHECK(close_rep.pairs[0].checks[0].qualifying_document == "POT-QUAL-99");
    std::string fail_reasons;
    for (const auto& r : close_rep.pairs[0].checks[0].reasons) fail_reasons += r + " ";
    CHECK_THAT(fail_reasons, ContainsSubstring("POT-QUAL-99"));
}

TEST_CASE("Insulation construction: presence of solder mask layers changes zero distances", "[insulation]") {
    const auto pcb_no_mask = read_kicad_pcb(four_layer_board("", false));
    const auto pcb_with_mask = read_kicad_pcb(four_layer_board("", true));
    const auto parsed = parse_insulation_json(spec_json(pair_json(kFields + kBaseDistances)));

    const auto rep_no_mask = audit_insulation(pcb_no_mask, parsed);
    const auto rep_with_mask = audit_insulation(pcb_with_mask, parsed);

    CHECK(rep_no_mask.pairs[0].air_distance_mm == rep_with_mask.pairs[0].air_distance_mm);
    CHECK(rep_no_mask.pairs[0].inner_layer_distance_mm == rep_with_mask.pairs[0].inner_layer_distance_mm);
    CHECK(rep_no_mask.pairs[0].lower_bound_mm == rep_with_mask.pairs[0].lower_bound_mm);
    CHECK(rep_no_mask.pairs[0].checks[0].required_mm == rep_with_mask.pairs[0].checks[0].required_mm);
    CHECK(rep_no_mask.pairs[0].checks[1].required_mm == rep_with_mask.pairs[0].checks[1].required_mm);
    CHECK(rep_no_mask.pairs[0].result == rep_with_mask.pairs[0].result);
    CHECK(format_insulation_json(rep_no_mask) == format_insulation_json(rep_with_mask));
}

TEST_CASE("Insulation construction: inner-layer distances are reported separately from outer-surface distances",
          "[insulation]") {
    // Outer surface (F.Cu): J1-1 and J2-1 are 5 mm apart.
    // Inner layer In1.Cu: HV1 track ends at x=12.5 (12+0.5), LV track starts at x=14.5 (15-0.5) -> 2 mm apart.
    // Inner layer In2.Cu: HV1 track ends at x=11.5 (11+0.5), LV track starts at x=15.5 (16-0.5) -> 4 mm apart.
    const std::string inner_copper = R"(
      (segment (start 10 10) (end 12 10) (width 1) (layer "In1.Cu") (net 1))
      (segment (start 15 10) (end 17 10) (width 1) (layer "In1.Cu") (net 2))
      (segment (start 10 12) (end 11 12) (width 1) (layer "In2.Cu") (net 1))
      (segment (start 16 12) (end 17 12) (width 1) (layer "In2.Cu") (net 2))
    )";
    const auto pcb = read_kicad_pcb(four_layer_board(inner_copper, true));

    // Inner requirement = 2.5 mm -> In1.Cu (2 mm) fails inner_clearance while outer surface is 5 mm.
    const auto fail_spec = parse_insulation_json(spec_json(
        pair_json(kFields + kBaseDistances + R"(,"min_inner_clearance_mm":2.5)"),
        R"("construction":{"outer_surface":"solder_mask","inner_layer":"laminate","coating_type":"ordinary_solder_mask","qualifying_document":null})"));
    const auto fail_rep = audit_insulation(pcb, fail_spec);
    REQUIRE(fail_rep.pairs.size() == 1);
    const auto& row = fail_rep.pairs[0];

    // Outer surface distance is separate from inner layer distances.
    CHECK(row.air_distance_mm == 5);
    REQUIRE(row.outer_surface_distances.size() == 1);
    CHECK(row.outer_surface_distances[0].layer == "F.Cu");
    CHECK(row.outer_surface_distances[0].distance_mm == 5);

    CHECK(row.inner_layer_distance_mm == 2);
    CHECK(row.inner_layer_name == "In1.Cu");
    REQUIRE(row.inner_layer_between.size() == 2);
    CHECK_THAT(row.inner_layer_between[0], ContainsSubstring("In1.Cu"));
    CHECK_THAT(row.inner_layer_between[1], ContainsSubstring("In1.Cu"));
    REQUIRE(row.inner_layer_distances.size() == 2);
    CHECK(row.inner_layer_distances[0].layer == "In1.Cu");
    CHECK(row.inner_layer_distances[0].distance_mm == 2);
    CHECK(row.inner_layer_distances[1].layer == "In2.Cu");
    CHECK(row.inner_layer_distances[1].distance_mm == 4);
    CHECK(row.inner_lower_bound_mm == 2);

    REQUIRE(row.checks.size() == 3);
    CHECK(row.checks[2].requirement == "inner_clearance");
    CHECK(row.checks[2].required_mm == 2.5);
    CHECK(row.checks[2].result == InsulationResult::Fail);
    CHECK(row.checks[2].finding == InsulationFindingKind::InnerClearanceLow);
    CHECK_THAT(row.checks[2].reasons.at(0), ContainsSubstring("In1.Cu"));
    CHECK_THAT(row.checks[2].reasons.at(0), ContainsSubstring("2 mm"));

    // JSON, HTML, text, and finding_order all carry inner-layer distance separately.
    const auto json = format_insulation_json(fail_rep);
    CHECK_THAT(json, ContainsSubstring(R"("outer_surface_distances":[{"between":["pad J1-1 on F.Cu","pad J2-1 on F.Cu"],"distance_mm":5,"layer":"F.Cu"}])"));
    CHECK_THAT(json, ContainsSubstring(R"("inner_layer_distance_mm":2)"));
    CHECK_THAT(json, ContainsSubstring(R"("inner_layer_name":"In1.Cu")"));
    CHECK_THAT(json, ContainsSubstring(R"("code":"insulation.inner-clearance-low")"));

    const auto text = format_insulation_text(fail_rep);
    CHECK_THAT(text, ContainsSubstring("Outer surface distance: 5 mm"));
    CHECK_THAT(text, ContainsSubstring("Inner layer distance: 2 mm on In1.Cu"));

    UnifiedAuditOptions uopt;
    uopt.board_audit.insulation = fail_spec;
    const auto unified = run_unified_board_audit(pcb, nullptr, uopt);
    const auto html = render_unified_audit_html(unified);
    CHECK_THAT(html, ContainsSubstring("<td>Outer surface</td><td>F.Cu</td><td>5</td>"));
    CHECK_THAT(html, ContainsSubstring("<td>Inner layer</td><td>In1.Cu</td><td>2</td>"));
    CHECK_THAT(html, ContainsSubstring("<td>Inner layer</td><td>In2.Cu</td><td>4</td>"));
    CHECK_THAT(html, ContainsSubstring("<td>insulation.inner-clearance-low</td>"));

    const auto order = build_finding_order(unified, pcb, 0, 0);
    bool saw_inner = false;
    for (const auto& frow : order.rows) {
        for (const auto& f : frow.findings) {
            if (f.code == "insulation.inner-clearance-low") {
                saw_inner = true;
                CHECK(f.layer == "In1.Cu");
                CHECK(f.measured == 2);
                CHECK(f.limit == 2.5);
            }
        }
    }
    CHECK(saw_inner);

    // Passing inner_clearance when inner copper >= min_inner_clearance_mm.
    const auto pass_inner_spec = parse_insulation_json(spec_json(
        pair_json(kFields + R"("min_clearance_mm":1.5,"min_creepage_mm":1.5,"min_inner_clearance_mm":2)")));
    const auto pass_inner = audit_insulation(pcb, pass_inner_spec);
    CHECK(pass_inner.pairs[0].checks[2].requirement == "inner_clearance");
    CHECK(pass_inner.pairs[0].checks[2].result == InsulationResult::Pass);

    // Floating inner copper between HV and LV makes inner_clearance Unknown (NotMeasured).
    const auto bridge_pcb = read_kicad_pcb(four_layer_board(
        inner_copper + R"((segment (start 13.4 10) (end 13.6 10) (width 0.4) (layer "In1.Cu") (net 3)))", true));
    const auto bridge_rep = audit_insulation(bridge_pcb, pass_inner_spec);
    CHECK(bridge_rep.pairs[0].checks[2].result == InsulationResult::Unknown);
    CHECK(bridge_rep.pairs[0].checks[2].finding == InsulationFindingKind::NotMeasured);
    CHECK_THAT(bridge_rep.pairs[0].checks[2].reasons.at(0), ContainsSubstring("Other inner-layer copper"));

    // Copper on different inner layers (In1.Cu vs In2.Cu) within min_inner_clearance_mm gives Unknown.
    const auto cross_inner_pcb = read_kicad_pcb(four_layer_board(
        R"((segment (start 10 10) (end 13 10) (width 1) (layer "In1.Cu") (net 1))
           (segment (start 14 10) (end 17 10) (width 1) (layer "In2.Cu") (net 2)))",
        true));
    const auto cross_rep = audit_insulation(cross_inner_pcb, pass_inner_spec);
    CHECK_FALSE(cross_rep.pairs[0].inner_layer_distance_mm.has_value());
    CHECK(cross_rep.pairs[0].checks[2].result == InsulationResult::Unknown);
    CHECK(cross_rep.pairs[0].checks[2].finding == InsulationFindingKind::NotMeasured);
    CHECK_THAT(cross_rep.pairs[0].checks[2].reasons.at(0), ContainsSubstring("different inner layers"));
}

TEST_CASE("Insulation construction: pair conflicts and CLI end-to-end reporting", "[insulation][cli]") {
    const auto pcb_text = four_layer_board("", true);
    const auto pcb = read_kicad_pcb(pcb_text);

    // Two records for the same pair disagreeing on construction must report RecordConflict and apply zero credit.
    const std::string p1 = pair_json(
        kFields + kBaseDistances + R"(,"reduced_clearance_mm":3,"construction":{"outer_surface":"coated","inner_layer":"laminate","coating_type":"qualified_type1","qualifying_document":"DOC-A"})");
    const std::string p2 = pair_json(
        kFields + kBaseDistances + R"(,"reduced_clearance_mm":3,"construction":{"outer_surface":"solder_mask","inner_layer":"laminate","coating_type":"ordinary_solder_mask","qualifying_document":null})");
    const auto conflict_rep = audit_insulation(pcb, parse_insulation_json(spec_json(p1 + "," + p2)));
    REQUIRE(conflict_rep.pairs.size() == 1);
    CHECK(conflict_rep.pairs[0].result == InsulationResult::Unknown);
    CHECK(conflict_rep.pairs[0].checks[0].finding == InsulationFindingKind::RecordConflict);
    CHECK_FALSE(conflict_rep.pairs[0].checks[0].reduced_applied);

    // CLI test: qualified coating passes with exit 0 and reports insulation_reduced=2;
    // ordinary solder mask fails with exit 3 and reports insulation_unqualified_coating=1.
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_insulation_item250_cli";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto at = [&](const char* name) { return (dir / name).string(); };
    const auto write = [&](const char* name, const std::string& content) {
        std::ofstream f(at(name), std::ios::binary);
        f << content;
    };
    const auto read = [&](const char* name) {
        std::ifstream f(at(name), std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    };
    write("board.kicad_pcb", pcb_text);
    write("qual.json", spec_json(
        pair_json(kFields + kBaseDistances + R"(,"reduced_clearance_mm":3,"reduced_creepage_mm":3)"),
        R"("construction":{"outer_surface":"coated","inner_layer":"laminate","coating_type":"qualified_type1","qualifying_document":"QUAL-CLI-250"})"));
    write("mask.json", spec_json(
        pair_json(kFields + kBaseDistances + R"(,"reduced_clearance_mm":3,"reduced_creepage_mm":3)"),
        R"("construction":{"outer_surface":"solder_mask","inner_layer":"laminate","coating_type":"ordinary_solder_mask","qualifying_document":null})"));

    std::ostringstream out, err;
    CHECK(run_cli({"--pcb-in", at("board.kicad_pcb"), "--insulation-domains", at("qual.json"), "--audit-json",
                   at("qual_audit.json"), "--report-html", at("qual_audit.html")}, out, err) == kExitOk);
    CHECK_THAT(out.str(), ContainsSubstring("insulation_passed=1, insulation_failed=0, insulation_unknown=0, insulation_reduced=2"));
    CHECK_THAT(read("qual_audit.json"), ContainsSubstring("QUAL-CLI-250"));
    CHECK_THAT(read("qual_audit.html"), ContainsSubstring("QUAL-CLI-250"));

    out.str("");
    err.str("");
    CHECK(run_cli({"--pcb-in", at("board.kicad_pcb"), "--insulation-domains", at("mask.json"), "--audit-json",
                   at("mask_audit.json"), "--report-html", at("mask_audit.html")}, out, err) == kExitDrcFailed);
    CHECK_THAT(out.str(), ContainsSubstring("insulation_unqualified_coating=1"));
    CHECK_THAT(read("mask_audit.json"), ContainsSubstring("insulation.unqualified-coating"));
    CHECK_THAT(read("mask_audit.html"), ContainsSubstring("insulation.unqualified-coating"));

    fs::remove_all(dir);
}

TEST_CASE("Insulation construction: inner-layer edge branches, conflicts and escaping", "[insulation]") {
    // Exercise equality and direct struct qualification checks (missing outer_surface, missing coating_type,
    // unknown values constructed in C++, and JSON escaping of quotes and backslashes).
    InsulationConstruction a{"coated", "laminate", "qualified_coating", R"(DOC\"1")"};
    InsulationConstruction b = a;
    CHECK(a == b);
    CHECK(is_qualified_construction(a));
    const auto escaped_json = format_insulation_construction_json(a);
    CHECK_THAT(escaped_json, ContainsSubstring(R"(DOC\\\"1\")"));

    InsulationConstruction missing_fields;
    missing_fields.inner_layer = "laminate";
    const auto miss_dec = evaluate_coating_credit(missing_fields, true, false);
    CHECK(miss_dec.refused);
    std::string miss_all;
    for (const auto& r : miss_dec.refusal_reasons) miss_all += r + " ";
    CHECK_THAT(miss_all, ContainsSubstring("outer_surface"));
    CHECK_THAT(miss_all, ContainsSubstring("coating_type"));

    InsulationConstruction custom_bad{"other_surface", "laminate", "other_coating", "DOC-X"};
    CHECK_FALSE(is_qualified_construction(custom_bad));

    // Inner-layer check branches: no inner copper (Pass), missing base field (InputMissing),
    // unmeasured copper (NotMeasured), and record conflicts on inner/reduced distances (RecordConflict).
    const auto pcb = read_kicad_pcb(four_layer_board("", true));
    const auto no_inner_rep = audit_insulation(
        pcb, parse_insulation_json(spec_json(pair_json(kFields + R"("min_clearance_mm":4,"min_creepage_mm":4,"min_inner_clearance_mm":2)"))));
    REQUIRE(no_inner_rep.pairs[0].checks.size() == 3);
    CHECK(no_inner_rep.pairs[0].checks[2].requirement == "inner_clearance");
    CHECK(no_inner_rep.pairs[0].checks[2].result == InsulationResult::Pass);

    const auto missing_inner_rep = audit_insulation(
        pcb, parse_insulation_json(spec_json(pair_json(R"("min_clearance_mm":4,"min_creepage_mm":4,"min_inner_clearance_mm":2)"))));
    REQUIRE(missing_inner_rep.pairs[0].checks.size() == 3);
    CHECK(missing_inner_rep.pairs[0].checks[2].finding == InsulationFindingKind::InputMissing);

    const auto unmeasured_pcb = read_kicad_pcb(four_layer_board(R"((gr_text "LOGO" (at 30 30) (layer "F.Cu")))", true));
    const auto unmeasured_inner_rep = audit_insulation(
        unmeasured_pcb,
        parse_insulation_json(spec_json(pair_json(kFields + R"("min_clearance_mm":4,"min_creepage_mm":4,"min_inner_clearance_mm":2)"))));
    REQUIRE(unmeasured_inner_rep.pairs[0].checks.size() == 3);
    CHECK(unmeasured_inner_rep.pairs[0].checks[2].finding == InsulationFindingKind::NotMeasured);

    const std::string c1 = pair_json(kFields + kBaseDistances + R"(,"min_inner_clearance_mm":2,"reduced_clearance_mm":3,"reduced_creepage_mm":4)");
    const std::string c2 = pair_json(kFields + kBaseDistances + R"(,"min_inner_clearance_mm":1,"reduced_clearance_mm":2,"reduced_creepage_mm":3)");
    const auto conflict_rep = audit_insulation(pcb, parse_insulation_json(spec_json(c1 + "," + c2)));
    REQUIRE(conflict_rep.pairs[0].checks.size() == 3);
    CHECK(conflict_rep.pairs[0].checks[2].finding == InsulationFindingKind::RecordConflict);

    // Text formatting when there is no outer-face pair on the same face.
    auto split_faces_pcb = read_kicad_pcb(four_layer_board("", false));
    split_faces_pcb.footprints[1].pads[0].copper_layers = {"B.Cu"};
    const auto split_rep = audit_insulation(
        split_faces_pcb, parse_insulation_json(spec_json(pair_json(kFields + R"("min_clearance_mm":4,"min_creepage_mm":4)"))));
    CHECK_THAT(format_insulation_text(split_rep), ContainsSubstring("none on same outer face"));
}
