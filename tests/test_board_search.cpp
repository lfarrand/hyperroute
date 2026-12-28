// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board_search.hpp"
#include "kr/gui_document.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace kr;

constexpr const char* kSearchBoardText = R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (4 "In1.Cu" power)
    (25 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "VCC_3V3")
  (net 3 "USB_D+")
  (net 4 "SPI_CLK")
  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "F.Cu") (at 10 20)
    (uuid "11111111-1111-4111-8111-111111111101")
    (property "Reference" "R1")
    (property "Value" "10k")
    (property "MPN" "RC0603FR-0710KL")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu") (net 2 "VCC_3V3") (pinfunction "A") (pintype "passive") (uuid "11111111-1111-4111-8111-111111111201"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu") (net 1 "GND") (pinfunction "B") (pintype "passive") (uuid "11111111-1111-4111-8111-111111111202"))
  )
  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "B.Cu") (at 25.4 50.8)
    (property "Reference" "R1")
    (property "Value" "4.7k")
    (property "MPN" "RC0603FR-074K7L")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "B.Cu") (net 3 "USB_D+"))
    (pad "1" smd rect (at 0.8 0) (size 0.8 0.9) (layers "B.Cu") (net 1 "GND"))
  )
  (footprint "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm" (layer "F.Cu") (at 40 15)
    (uuid "11111111-1111-4111-8111-111111111102")
    (property "Reference" "U1")
    (property "Value" "LM358")
    (property "MPN" "LM358DR")
    (pad "1" thru_hole circle (at -2 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 4 "SPI_CLK") (pinfunction "CLK_OUT") (pintype "output"))
    (pad "2" smd rect (at 2 0) (size 1.2 0.6) (layers "F.Cu") (net 1 "GND") (pinfunction "VSS") (pintype "power_in"))
  )
  (footprint "Capacitor_SMD:C_0402_1005Metric" (layer "F.Cu") (at 12 20)
    (property "Reference" "C7")
    (property "Value" "100nF")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 2 "VCC_3V3"))
  )
  (segment (start 10.8 20) (end 42 15) (width 0.25) (layer "F.Cu") (net 1))
  (arc (start 10 20) (mid 15 25) (end 20 20) (width 0.2) (layer "F.Cu") (net 2))
  (via (at 30 20) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))
  (zone (net 1) (net_name "GND") (layer "In1.Cu") (name "GND_PLANE")
    (polygon (pts (xy 0 0) (xy 60 0) (xy 60 60) (xy 0 60)))
  )
  (zone (net 0) (net_name "") (layer "F.Cu") (name "RF_KEEPOUT")
    (uuid "11111111-1111-4111-8111-111111111301")
    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
    (polygon (pts (xy 45 5) (xy 55 5) (xy 55 15) (xy 45 15)))
  )
))";

constexpr const char* kSampleDruText = R"((version 1)
(rule "HV_Clearance"
  (severity error)
  (layer outer)
  (condition "A.NetClass == 'HighVoltage'")
  (constraint clearance (min 0.5mm))
  (constraint track_width (min 0.2mm) (opt 0.25mm) (max 1.0mm))
)
(rule "No_Microvia_Inner"
  (severity warning)
  (layer inner)
  (condition "A.Type == 'Via'")
  (constraint disallow micro_via)
  (constraint hole_clearance (min 0.3mm))
)
)";

KiCadDesignRules make_sample_rules() {
    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 150.0;
    rules.board_rules.min_clearance_um = 127.0;
    rules.board_rules.min_via_diameter_um = 400.0;
    rules.board_rules.min_via_drill_um = 200.0;
    rules.board_rules.min_via_annular_width_um = 100.0;
    rules.board_rules.min_microvia_diameter_um = 200.0;
    rules.board_rules.min_microvia_drill_um = 100.0;
    rules.board_rules.min_hole_clearance_um = 250.0;
    rules.board_rules.min_hole_to_hole_um = 250.0;
    rules.board_rules.min_copper_edge_clearance_um = 300.0;

    KiCadNetClass nc;
    nc.name = "HighVoltage";
    nc.clearance_um = 500.0;
    nc.track_width_um = 300.0;
    nc.via_diameter_um = 600.0;
    nc.diff_pair_width_um = 200.0;
    nc.diff_pair_gap_um = 150.0;
    rules.net_classes.push_back(nc);
    rules.netclass_assignments.push_back({"VCC_3V3", {"HighVoltage"}});
    rules.netclass_patterns.push_back({"USB_*", "Diff90"});

    KiCadLayerConstraint lc;
    lc.name = "Outer_Width_Floor";
    lc.layer_pattern = "outer";
    lc.net_pattern = "SPI_CLK";
    lc.net_class_pattern = "HighVoltage";
    lc.min_width_um = 200.0;
    lc.min_clearance_um = 200.0;
    lc.min_gap_um = 180.0;
    rules.layer_constraints.push_back(lc);

    KiCadPlacementRule pr;
    pr.name = "Hot_Part_Courtyard";
    pr.layer = "F.Cu";
    pr.condition = "A.Reference == 'U1'";
    pr.severity = "warning";
    pr.courtyard = true;
    pr.courtyard_um = 500.0;
    pr.physical = true;
    pr.physical_um = 250.0;
    rules.placement_rules.push_back(pr);
    return rules;
}

FindingOrder make_sample_finding_order() {
    FindingOrder order;
    JoinedFinding row1;
    row1.number = 1;
    FindingRecord f1;
    f1.code = "copper_spacing_violation";
    f1.check = "fab_board_limits";
    f1.severity = "error";
    f1.object = "R1 pad 1 to C7 pad 1";
    f1.reference = "R1";
    f1.pad = "1";
    f1.net = "VCC_3V3";
    f1.layer = "F.Cu";
    f1.other = "C7.1";
    f1.position_um = Vec2{10000.0, 20000.0};
    f1.end_um = Vec2{12000.0, 20000.0};
    f1.message = "Clearance 0.08mm is below minimum 0.127mm";
    row1.findings.push_back(f1);

    FindingRecord f2;
    f2.code = "copper_spacing_violation";
    f2.check = "fab_board_limits";
    f2.severity = "warning";
    f2.object = "U1 pad 1";
    f2.reference = "U1";
    f2.pad = "1";
    f2.net = "SPI_CLK";
    f2.layer = "F.Cu";
    f2.position_um = Vec2{38000.0, 15000.0};
    f2.message = "Tight spacing near clock pin";
    row1.findings.push_back(f2);
    order.rows.push_back(row1);

    JoinedFinding row2;
    row2.number = 2;
    FindingRecord f3;
    f3.code = "open_pin";
    f3.check = "open_pins";
    f3.severity = "error";
    f3.object = "U1 pin 2";
    f3.reference = "U1";
    f3.pad = "2";
    f3.net = "GND";
    f3.layer = "B.Cu";
    f3.message = "Pad has no connected track";
    row2.findings.push_back(f3);
    order.rows.push_back(row2);
    return order;
}

std::vector<FindingRecord> make_extra_findings() {
    FindingRecord extra;
    extra.code = "via_stub_long";
    extra.check = "via_stubs";
    extra.severity = "warning";
    extra.net = "SPI_CLK";
    extra.layer = "In1.Cu";
    extra.end_um = Vec2{30000.0, 20000.0};
    extra.message = "Via stub exceeds limit";
    return {extra};
}

void require_linear_parity(const BoardSearchIndex& index, const BoardSearchQuery& query) {
    const auto indexed = index.search(query);
    const auto linear = index.search_linear(query);
    CHECK_FALSE(indexed.cancelled);
    CHECK_FALSE(linear.cancelled);
    CHECK(indexed.revision_id == linear.revision_id);
    CHECK(indexed.total_matches == linear.total_matches);
    CHECK(indexed.hits == linear.hits);
    CHECK(indexed.candidates_evaluated <= linear.candidates_evaluated);
}

std::string build_large_synthetic_board(std::size_t part_count) {
    std::string text = "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
                       "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
                       "  (net 0 \"\")\n"
                       "  (net 1 \"GND\")\n";
    for (std::size_t i = 0; i < part_count; ++i) {
        text += "  (net " + std::to_string(i + 2) + " \"SIG_" + std::to_string(i) + "\")\n";
    }
    for (std::size_t i = 0; i < part_count; ++i) {
        const double x = static_cast<double>(i % 40) * 2.5;
        const double y = static_cast<double>(i / 40) * 2.5;
        const std::string layer = (i % 2 == 0) ? "F.Cu" : "B.Cu";
        text += "  (footprint \"Resistor_SMD:R_0603\" (layer \"" + layer + "\") (at " +
                std::to_string(x) + " " + std::to_string(y) + ")\n"
                "    (property \"Reference\" \"R" + std::to_string(i) + "\")\n"
                "    (property \"Value\" \"" + std::to_string((i % 10) + 1) + "k\")\n"
                "    (property \"MPN\" \"MPN-RES-" + std::to_string(i) + "\")\n"
                "    (pad \"1\" smd rect (at -0.5 0) (size 0.6 0.6) (layers \"" + layer +
                "\") (net " + std::to_string(i + 2) + " \"SIG_" + std::to_string(i) + "\"))\n"
                "    (pad \"2\" smd rect (at 0.5 0) (size 0.6 0.6) (layers \"" + layer +
                "\") (net 1 \"GND\"))\n"
                "  )\n";
    }
    text += ")\n";
    return text;
}

void write_bytes(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
    out.close();
    REQUIRE(out.good());
}

}  // namespace

TEST_CASE("Length and coordinate parsers accept millimetres, mils, and micrometres",
          "[board_search][item418]") {
    CHECK(parse_board_length_um("10mm").value() == Catch::Approx(10000.0));
    CHECK(parse_board_length_um(" -12.5 MM ").value() == Catch::Approx(-12500.0));
    CHECK(parse_board_length_um("+100mil").value() == Catch::Approx(2540.0));
    CHECK(parse_board_length_um("1000 mils").value() == Catch::Approx(25400.0));
    CHECK(parse_board_length_um("250um").value() == Catch::Approx(250.0));
    CHECK(parse_board_length_um("250\xc2\xb5m").value() == Catch::Approx(250.0));
    CHECK(parse_board_length_um(".5", BoardLengthUnit::Millimetres).value() == Catch::Approx(500.0));
    CHECK(parse_board_length_um("50", BoardLengthUnit::Mils).value() == Catch::Approx(1270.0));
    CHECK(parse_board_length_um("42", BoardLengthUnit::Micrometres).value() == Catch::Approx(42.0));

    CHECK_FALSE(parse_board_length_um("").has_value());
    CHECK_FALSE(parse_board_length_um("abc").has_value());
    CHECK_FALSE(parse_board_length_um("10in").has_value());
    CHECK_FALSE(parse_board_length_um("1.2.3mm").has_value());
    CHECK_FALSE(parse_board_length_um("mm").has_value());

    std::optional<double> lo;
    std::optional<double> hi;
    REQUIRE(parse_board_axis_range_um("400..800mil", lo, hi));
    CHECK(lo.value() == Catch::Approx(400.0 * 25.4));
    CHECK(hi.value() == Catch::Approx(800.0 * 25.4));

    lo.reset();
    hi.reset();
    REQUIRE(parse_board_axis_range_um("10mm..", lo, hi));
    CHECK(lo.value() == Catch::Approx(10000.0));
    CHECK_FALSE(hi.has_value());

    lo.reset();
    hi.reset();
    REQUIRE(parse_board_axis_range_um("..25mm", lo, hi));
    CHECK_FALSE(lo.has_value());
    CHECK(hi.value() == Catch::Approx(25000.0));

    lo.reset();
    hi.reset();
    REQUIRE(parse_board_axis_range_um(">=500mil", lo, hi));
    CHECK(lo.value() == Catch::Approx(12700.0));
    CHECK_FALSE(hi.has_value());

    lo.reset();
    hi.reset();
    REQUIRE(parse_board_axis_range_um("<=15mm", lo, hi));
    CHECK_FALSE(lo.has_value());
    CHECK(hi.value() == Catch::Approx(15000.0));

    lo.reset();
    hi.reset();
    REQUIRE(parse_board_axis_range_um(">10mm", lo, hi));
    CHECK(lo.value() == Catch::Approx(10000.0));

    lo.reset();
    hi.reset();
    REQUIRE(parse_board_axis_range_um("<20mm", lo, hi));
    CHECK(hi.value() == Catch::Approx(20000.0));

    lo.reset();
    hi.reset();
    REQUIRE(parse_board_axis_range_um("12mm", lo, hi));
    CHECK(lo.value() == Catch::Approx(12000.0));
    CHECK(hi.value() == Catch::Approx(12000.0));

    CHECK_FALSE(parse_board_axis_range_um("", lo, hi));
    CHECK_FALSE(parse_board_axis_range_um("..", lo, hi));
    CHECK_FALSE(parse_board_axis_range_um("bad..10mm", lo, hi));
    CHECK_FALSE(parse_board_axis_range_um("10mm..bad", lo, hi));

    const auto box_dots = parse_board_box_range_um("50,30..10,5mm");
    REQUIRE(box_dots.has_value());
    CHECK(box_dots->min_x_um.value() == Catch::Approx(10000.0));
    CHECK(box_dots->max_x_um.value() == Catch::Approx(50000.0));
    CHECK(box_dots->min_y_um.value() == Catch::Approx(5000.0));
    CHECK(box_dots->max_y_um.value() == Catch::Approx(30000.0));

    const auto box_commas = parse_board_box_range_um("0,0,1000,2000mil");
    REQUIRE(box_commas.has_value());
    CHECK(box_commas->max_x_um.value() == Catch::Approx(25400.0));
    CHECK(box_commas->max_y_um.value() == Catch::Approx(50800.0));

    CHECK_FALSE(parse_board_box_range_um("10,20", BoardLengthUnit::Millimetres).has_value());
    CHECK_FALSE(parse_board_box_range_um("10..20", BoardLengthUnit::Millimetres).has_value());
    CHECK_FALSE(parse_board_box_range_um("a,b..c,d", BoardLengthUnit::Millimetres).has_value());

    const auto pt_mm = parse_board_coord_point_um("@10mm,20mm,2.5mm");
    REQUIRE(pt_mm.has_value());
    CHECK(pt_mm->target_um.x == Catch::Approx(10000.0));
    CHECK(pt_mm->target_um.y == Catch::Approx(20000.0));
    CHECK(pt_mm->radius_um == Catch::Approx(2500.0));

    const auto pt_mil = parse_board_coord_point_um("(1000mil,2000mil)", 500.0);
    REQUIRE(pt_mil.has_value());
    CHECK(pt_mil->target_um.x == Catch::Approx(25400.0));
    CHECK(pt_mil->target_um.y == Catch::Approx(50800.0));
    CHECK(pt_mil->radius_um == Catch::Approx(500.0));

    CHECK_FALSE(parse_board_coord_point_um("@10mm,20mm,-1mm").has_value());
    CHECK_FALSE(parse_board_coord_point_um("U1,U2").has_value());
    CHECK_FALSE(parse_board_coord_point_um("").has_value());

    // Category and kind helpers.
    CHECK(std::string(board_object_kind_name(BoardObjectKind::Part)) == "part");
    CHECK(std::string(board_object_kind_name(BoardObjectKind::Pin)) == "pin");
    CHECK(std::string(board_object_kind_name(BoardObjectKind::Net)) == "net");
    CHECK(std::string(board_object_kind_name(BoardObjectKind::Rule)) == "rule");
    CHECK(std::string(board_object_kind_name(BoardObjectKind::AuditResult)) == "audit_result");
    CHECK(std::string(board_search_category_name(BoardSearchCategory::Mpn)) == "mpn");
    CHECK(std::string(board_search_category_name(BoardSearchCategory::AuditResult)) == "audit_result");
    CHECK(parse_board_search_category("parts") == BoardSearchCategory::Part);
    CHECK(parse_board_search_category("ref") == BoardSearchCategory::Reference);
    CHECK(parse_board_search_category("val") == BoardSearchCategory::Value);
    CHECK(parse_board_search_category("mpn") == BoardSearchCategory::Mpn);
    CHECK(parse_board_search_category("fp") == BoardSearchCategory::Footprint);
    CHECK(parse_board_search_category("net") == BoardSearchCategory::Net);
    CHECK(parse_board_search_category("pad") == BoardSearchCategory::Pin);
    CHECK(parse_board_search_category("dru") == BoardSearchCategory::Rule);
    CHECK(parse_board_search_category("coord") == BoardSearchCategory::Coordinate);
    CHECK(parse_board_search_category("drc") == BoardSearchCategory::AuditResult);
    CHECK_FALSE(parse_board_search_category("unknown").has_value());
}

TEST_CASE("Every search category matches a full linear scan with exact parity",
          "[board_search][item418]") {
    const KiCadPcb pcb = read_kicad_pcb(kSearchBoardText, UnknownBoardToken::Preserve);
    const KiCadDesignRules rules = make_sample_rules();
    const FindingOrder finding_order = make_sample_finding_order();
    const auto extra_findings = make_extra_findings();

    BoardSearchBuildInput build_in;
    build_in.revision_id = 7;
    build_in.pcb = &pcb;
    build_in.rules = &rules;
    build_in.raw_dru_text = kSampleDruText;
    build_in.finding_order = &finding_order;
    build_in.extra_findings = extra_findings;

    const auto index = BoardSearchIndex::build(build_in);
    REQUIRE(index != nullptr);
    CHECK(index->revision_id() == 7);
    CHECK(index->item_count() > 0);

    // Every category has at least one indexed item.
    for (std::size_t c = 0; c < kBoardSearchCategoryCount; ++c) {
        const auto cat = static_cast<BoardSearchCategory>(c);
        INFO("Category: " << board_search_category_name(cat));
        CHECK(index->category_count(cat) > 0);
    }

    // Compare each individual category against linear scan (both blank-filtered and text-filtered).
    const std::vector<std::pair<BoardSearchCategory, std::string>> category_queries = {
        {BoardSearchCategory::Part, "LM358"},
        {BoardSearchCategory::Reference, "R1"},
        {BoardSearchCategory::Value, "10k"},
        {BoardSearchCategory::Mpn, "RC0603FR"},
        {BoardSearchCategory::Footprint, "SOIC-8"},
        {BoardSearchCategory::Net, "USB_D+"},
        {BoardSearchCategory::Pin, "CLK_OUT"},
        {BoardSearchCategory::Rule, "HV_Clearance"},
        {BoardSearchCategory::Coordinate, "25.4mm"},
        {BoardSearchCategory::AuditResult, "copper_spacing_violation"},
    };

    for (const auto& [cat, term] : category_queries) {
        BoardSearchQuery q_all;
        q_all.categories = board_search_category_bit(cat);
        require_linear_parity(*index, q_all);
        CHECK(index->search(q_all).total_matches == index->category_count(cat));

        BoardSearchQuery q_term;
        q_term.categories = board_search_category_bit(cat);
        q_term.text = term;
        require_linear_parity(*index, q_term);
        CHECK(index->search(q_term).total_matches >= 1);
    }

    // Combined filters: category + layer + net + coordinate range in millimetres and mils.
    const std::vector<BoardSearchQuery> combined_queries = {
        BoardSearchQuery{"R1"},
        BoardSearchQuery{"r"},
        BoardSearchQuery{"10"},
        BoardSearchQuery{"RC0603FR-0710KL"},
        BoardSearchQuery{"ref:R1 val:10k"},
        BoardSearchQuery{"ref:R1 layer:B.Cu"},
        BoardSearchQuery{"cat:pin net:GND layer:F.Cu"},
        BoardSearchQuery{"cat:part cat:pin net:VCC_3V3"},
        BoardSearchQuery{"cat:rule layer:outer clearance"},
        BoardSearchQuery{"cat:rule micro_via layer:In1.Cu"},
        BoardSearchQuery{"cat:rule RF_KEEPOUT x:45mm..55mm y:5mm..15mm"},
        BoardSearchQuery{"cat:audit copper_spacing layer:F.Cu net:VCC_3V3"},
        BoardSearchQuery{"cat:audit via_stub_long layer:In1.Cu"},
        BoardSearchQuery{"x:9mm..13mm y:19mm..21mm"},
        BoardSearchQuery{"x:950..1050mil y:1950..2050mil"},
        BoardSearchQuery{"box:0mm,0mm..15mm,25mm layer:F.Cu"},
        BoardSearchQuery{"@10mm,20mm,3mm"},
        BoardSearchQuery{"1000mil, 2000mil"},
        BoardSearchQuery{"\"USB_D+\""},
        BoardSearchQuery{"mpn:LM358 fp:SOIC"},
        BoardSearchQuery{"rule:Hot_Part_Courtyard"},
        BoardSearchQuery{"pin:U1.1"},
        BoardSearchQuery{"audit:open_pin"},
        // Blank, incomplete, and zero-match queries.
        BoardSearchQuery{""},
        BoardSearchQuery{"   "},
        BoardSearchQuery{"x: layer: net: cat:invalid ref:"},
        BoardSearchQuery{"x:bad y:bad box:bad"},
        BoardSearchQuery{"x:30mm..10mm"},
        BoardSearchQuery{"no_such_object_xyz"},
        BoardSearchQuery{"z"},
        BoardSearchQuery{"zz"},
        BoardSearchQuery{"layer:NonExistent.Cu"},
        BoardSearchQuery{"net:NO_SUCH_NET"},
    };

    for (const auto& q : combined_queries) {
        INFO("Query text: '" << q.text << "'");
        require_linear_parity(*index, q);
    }

    // Blank query with include_all_when_blank and max_results top-K parity.
    BoardSearchQuery q_blank_all;
    q_blank_all.include_all_when_blank = true;
    require_linear_parity(*index, q_blank_all);
    CHECK(index->search(q_blank_all).total_matches == index->item_count());

    BoardSearchQuery q_topk;
    q_topk.include_all_when_blank = true;
    q_topk.max_results = 5;
    require_linear_parity(*index, q_topk);
    const auto topk_res = index->search(q_topk);
    CHECK(topk_res.hits.size() == 5);
    CHECK(topk_res.total_matches == index->item_count());

    // Explicit structured filter fields.
    BoardSearchQuery q_struct;
    q_struct.categories = board_search_category_bit(BoardSearchCategory::Part) |
                          board_search_category_bit(BoardSearchCategory::Pin);
    q_struct.layer_filter = "B.Cu";
    q_struct.net_filter = "USB_D+";
    q_struct.coord_range = BoardCoordRange{24000.0, 27000.0, 49000.0, 52000.0};
    q_struct.coord_point = BoardCoordPointQuery{Vec2{25400.0, 50800.0}, 2000.0};
    require_linear_parity(*index, q_struct);
    const auto struct_res = index->search(q_struct);
    REQUIRE(struct_res.total_matches == 2);
    CHECK(struct_res.hits[0].kind == BoardObjectKind::Part);
    CHECK(struct_res.hits[1].kind == BoardObjectKind::Pin);

    // Multi-layer, multi-net, and comma-before-token coordinate queries.
    require_linear_parity(*index, BoardSearchQuery{"layer:.cu net:v"});
    require_linear_parity(*index, BoardSearchQuery{"10mm ,20mm"});

    // Proximity scoring bands at 0%, 20%, 40%, 70%, 90%, and outside 100% of radius.
    for (const double offset_mm : {0.0, 2.0, 4.0, 7.0, 9.0, 12.0}) {
        BoardSearchQuery q_prox;
        q_prox.categories = board_search_category_bit(BoardSearchCategory::Part);
        q_prox.coord_point = BoardCoordPointQuery{Vec2{10000.0 + offset_mm * 1000.0, 20000.0}, 10000.0};
        require_linear_parity(*index, q_prox);
    }

    // Fallback path when custom_rules are supplied via KiCadDesignRules without raw_dru_text.
    KiCadDesignRules rules_with_custom = rules;
    KiCadDruRule custom_rule;
    custom_rule.name = "Skew_Budget";
    custom_rule.layer_filter = "F.Cu";
    custom_rule.condition = "A.Net == 'SPI_CLK'";
    custom_rule.severity = "error";
    KiCadDruConstraint skew_c;
    skew_c.kind = "skew";
    skew_c.min_ps = 5.0;
    skew_c.opt_ps = 10.0;
    skew_c.max_ps = 20.0;
    custom_rule.constraints.push_back(skew_c);
    rules_with_custom.custom_rules.push_back(custom_rule);

    BoardSearchBuildInput custom_in;
    custom_in.revision_id = 8;
    custom_in.pcb = &pcb;
    custom_in.rules = &rules_with_custom;
    const auto custom_index = BoardSearchIndex::build(custom_in);
    require_linear_parity(*custom_index, BoardSearchQuery{"cat:rule Skew_Budget"});
    CHECK(custom_index->search(BoardSearchQuery{"cat:rule Skew_Budget"}).total_matches == 1);

    // Empty category mask returns zero hits.
    BoardSearchQuery q_zero_cat;
    q_zero_cat.categories = 0;
    q_zero_cat.text = "R1";
    require_linear_parity(*index, q_zero_cat);
    CHECK(index->search(q_zero_cat).total_matches == 0);
}

TEST_CASE("Duplicate references keep distinct identities and deterministic tie-break order",
          "[board_search][item418]") {
    const KiCadPcb pcb = read_kicad_pcb(kSearchBoardText, UnknownBoardToken::Preserve);
    BoardSearchBuildInput build_in;
    build_in.revision_id = 3;
    build_in.pcb = &pcb;
    const auto index = BoardSearchIndex::build(build_in);

    BoardSearchQuery q;
    q.categories = board_search_category_bit(BoardSearchCategory::Reference);
    q.text = "R1";
    require_linear_parity(*index, q);

    const auto res = index->search(q);
    REQUIRE(res.hits.size() == 2);
    CHECK(res.hits[0].label == "R1");
    CHECK(res.hits[1].label == "R1");
    CHECK(res.hits[0].score == res.hits[1].score);
    CHECK(res.hits[0].object_key != res.hits[1].object_key);
    CHECK(res.hits[0].object_key < res.hits[1].object_key);
    CHECK(res.hits[0].target.primary_index != res.hits[1].target.primary_index);

    // Duplicate pads named "1" on the second R1 footprint also keep distinct identities.
    BoardSearchQuery q_pads;
    q_pads.categories = board_search_category_bit(BoardSearchCategory::Pin);
    q_pads.layer_filter = "B.Cu";
    q_pads.text = "R1.1";
    require_linear_parity(*index, q_pads);
    const auto pad_res = index->search(q_pads);
    REQUIRE(pad_res.hits.size() == 2);
    CHECK(pad_res.hits[0].object_key != pad_res.hits[1].object_key);
    CHECK(pad_res.hits[0].target.secondary_index != pad_res.hits[1].target.secondary_index);

    // Look up by key and validate selection target guards.
    for (const auto& hit : res.hits) {
        const auto* item = index->find_by_key(hit.object_key);
        REQUIRE(item != nullptr);
        CHECK(item->object_key == hit.object_key);
        const auto resolved = index->resolve_selection(hit);
        REQUIRE(resolved.has_value());
        CHECK(*resolved == hit.target);
    }
    CHECK(index->find_by_key("missing_key") == nullptr);

    // Tampered hit fields must not resolve.
    BoardSearchHit bad_rev = res.hits[0];
    bad_rev.revision_id = 2;
    CHECK_FALSE(index->resolve_selection(bad_rev).has_value());

    BoardSearchHit bad_id = res.hits[0];
    bad_id.item_id = 999999;
    CHECK_FALSE(index->resolve_selection(bad_id).has_value());

    BoardSearchHit bad_key = res.hits[0];
    bad_key.object_key = "wrong_key";
    CHECK_FALSE(index->resolve_selection(bad_key).has_value());

    BoardSearchHit bad_primary = res.hits[0];
    bad_primary.target.primary_index += 1;
    CHECK_FALSE(index->resolve_selection(bad_primary).has_value());
}

TEST_CASE("Incremental keystrokes and cooperative cancellation match linear scan and drop superseded queries",
          "[board_search][item418]") {
    const std::string large_text = build_large_synthetic_board(400);
    const KiCadPcb pcb = read_kicad_pcb(large_text, UnknownBoardToken::Preserve);
    BoardSearchBuildInput build_in;
    build_in.revision_id = 1;
    build_in.pcb = &pcb;
    const auto index = BoardSearchIndex::build(build_in);
    REQUIRE(index->item_count() >= 1200);

    // Incremental keystroke sequence: each step matches linear scan exactly.
    for (const std::string prefix : {"R", "R1", "R12", "R123"}) {
        BoardSearchQuery q;
        q.text = prefix;
        require_linear_parity(*index, q);
    }
    require_linear_parity(*index, BoardSearchQuery{"cat:part layer:F.Cu"});
    require_linear_parity(*index, BoardSearchQuery{"net:sig_1 layer:.cu x:0mm..50mm y:0mm..50mm"});
    const auto selective = index->search(BoardSearchQuery{"MPN-RES-321"});
    const auto linear = index->search_linear(BoardSearchQuery{"MPN-RES-321"});
    REQUIRE(selective.hits.size() == 1);
    CHECK(selective.hits == linear.hits);
    CHECK(selective.candidates_evaluated < linear.candidates_evaluated / 10);

    // Pre-cancelled generation token and stop flag cancel both indexed and linear scans.
    std::atomic<std::uint64_t> active_gen{5};
    BoardSearchCancelToken stale_token{&active_gen, 4, nullptr};
    const auto cancelled_idx = index->search(BoardSearchQuery{"R1"}, &stale_token);
    const auto cancelled_lin = index->search_linear(BoardSearchQuery{"R1"}, &stale_token);
    CHECK(cancelled_idx.cancelled);
    CHECK(cancelled_idx.hits.empty());
    CHECK(cancelled_lin.cancelled);
    CHECK(cancelled_lin.hits.empty());

    std::atomic<bool> stop_flag{true};
    BoardSearchCancelToken stop_token{&active_gen, 5, &stop_flag};
    CHECK(index->search(BoardSearchQuery{"R1"}, &stop_token).cancelled);
    CHECK(index->search_linear(BoardSearchQuery{"R1"}, &stop_token).cancelled);

    // Session cancellation when a newer keystroke supersedes an earlier generation.
    BoardSearchSession session;
    const std::uint64_t gen0 = session.current_generation();
    REQUIRE(session.publish_index(index));
    CHECK(session.current_generation() > gen0);
    const std::uint64_t gen1 = session.begin_query();
    const std::uint64_t gen2 = session.begin_query();
    CHECK(gen2 > gen1);
    CHECK(session.current_generation() == gen2);

    const auto r1 = session.run_query(BoardSearchQuery{"R1"}, gen1);
    CHECK(r1.cancelled);
    CHECK(r1.hits.empty());

    const auto r2 = session.run_query(BoardSearchQuery{"R123"}, gen2);
    CHECK_FALSE(r2.cancelled);
    CHECK_FALSE(r2.stale);
    CHECK(r2.hits.size() >= 1);

    // Concurrent cancellation during repeated queries on the large board.
    std::atomic<bool> saw_cancelled{false};
    std::atomic<bool> done{false};
    std::thread canceller([&] {
        while (!done.load(std::memory_order_acquire)) {
            session.cancel_queries();
            std::this_thread::yield();
        }
    });
    for (int iter = 0; iter < 50 && !saw_cancelled.load(std::memory_order_acquire); ++iter) {
        const auto g = session.begin_query();
        BoardSearchQuery heavy;
        heavy.include_all_when_blank = true;
        const auto res = session.run_query(heavy, g);
        if (res.cancelled) {
            CHECK(res.hits.empty());
            saw_cancelled.store(true, std::memory_order_release);
        }
    }
    done.store(true, std::memory_order_release);
    canceller.join();
    CHECK(saw_cancelled.load(std::memory_order_acquire));
}

TEST_CASE("Rapid edits, undo/redo, and reload invalidate stale hits without disk scans",
          "[board_search][item418]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() /
        ("kr-board-search-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{dir};

    const fs::path board_path = dir / "board.kicad_pcb";
    const fs::path pro_path = dir / "board.kicad_pro";
    const fs::path dru_path = dir / "board.kicad_dru";

    write_bytes(board_path, kSearchBoardText);
    write_bytes(pro_path, R"({"board":{"design_settings":{"rules":{"min_clearance":0.15}}}})");
    write_bytes(dru_path, kSampleDruText);

    GuiDocument doc;
    doc.open(board_path);
    const auto snap1 = doc.snapshot();
    const auto idx1 = BoardSearchIndex::build_from_snapshot(snap1);
    REQUIRE(idx1 != nullptr);
    CHECK(idx1->revision_id() == snap1.revision);

    BoardSearchSession session;
    REQUIRE(session.publish_index(idx1));
    CHECK(session.active_revision() == snap1.revision);
    CHECK(session.active_index() == idx1);

    const auto r1_hits = session.query_latest(BoardSearchQuery{"val:10k"});
    REQUIRE(r1_hits.hits.size() == 1);
    const BoardSearchHit old_hit = r1_hits.hits[0];
    REQUIRE(session.select_hit(old_hit).has_value());

    // Rapid sequential edits: stage and accept a Value change on R1, bumping revision.
    auto edited_board = snap1.design->board;
    const std::size_t val_pos = edited_board.find("\"10k\"");
    REQUIRE(val_pos != std::string::npos);
    edited_board.replace(val_pos, 5, "\"22k\"");

    // Apply via GuiCommand property edit on top-level footprint.
    const KiCadPcb parsed_before = read_kicad_pcb(snap1.design->board, UnknownBoardToken::Preserve);
    const auto& fp0 = parsed_before.footprints[0];
    std::string fp_raw = snap1.design->board.substr(fp0.byte_start, fp0.byte_end - fp0.byte_start);
    const std::size_t local_pos = fp_raw.find("\"10k\"");
    REQUIRE(local_pos != std::string::npos);
    fp_raw.replace(local_pos, 5, "\"22k\"");

    GuiCommand cmd;
    cmd.base_revision = doc.revision();
    cmd.edits.replace_top_level_raw.emplace_back(fp0.top_level_index, std::move(fp_raw));
    doc.stage(cmd);
    doc.accept();

    // Immediately invalidate the session on the new revision before the new index is ready.
    session.invalidate(doc.revision());
    CHECK(session.active_revision() == doc.revision());
    CHECK(session.active_index() == nullptr);
    CHECK_FALSE(session.select_hit(old_hit).has_value());

    // Queries during index rebuild report stale and return zero hits.
    const auto while_rebuilding = session.query_latest(BoardSearchQuery{"R1"});
    CHECK(while_rebuilding.stale);
    CHECK(while_rebuilding.hits.empty());

    // A late background builder from revision 1 is rejected.
    CHECK_FALSE(session.publish_index(idx1));
    CHECK_FALSE(session.publish_index(nullptr));

    // Delete the files on disk before building from snapshot and querying to prove zero disk I/O.
    const auto snap2 = doc.snapshot();
    fs::remove(board_path);
    fs::remove(pro_path);
    fs::remove(dru_path);

    const auto idx2 = BoardSearchIndex::build_from_snapshot(snap2);
    REQUIRE(idx2 != nullptr);
    REQUIRE(session.publish_index(idx2));
    CHECK_FALSE(session.select_hit(old_hit).has_value());

    const auto old_val_after = session.query_latest(BoardSearchQuery{"val:10k"});
    CHECK(old_val_after.hits.empty());
    const auto new_val_after = session.query_latest(BoardSearchQuery{"val:22k"});
    REQUIRE(new_val_after.hits.size() == 1);
    CHECK(session.select_hit(new_val_after.hits[0]).has_value());

    // Undo restores "10k" on a newer revision; previous revision 2 hit cannot select.
    doc.undo();
    session.invalidate(doc.revision());
    CHECK_FALSE(session.select_hit(new_val_after.hits[0]).has_value());
    const auto idx3 = BoardSearchIndex::build_from_snapshot(doc.snapshot());
    REQUIRE(session.publish_index(idx3));
    CHECK(session.query_latest(BoardSearchQuery{"val:10k"}).hits.size() == 1);
    CHECK_FALSE(session.select_hit(new_val_after.hits[0]).has_value());

    // Reload from a modified file on disk invalidates prior revision hits and picks up new parts.
    std::string reloaded_text = kSearchBoardText;
    const std::size_t c7_pos = reloaded_text.find("\"C7\"");
    REQUIRE(c7_pos != std::string::npos);
    reloaded_text.replace(c7_pos, 4, "\"C99\"");
    write_bytes(board_path, reloaded_text);
    // Deliberately write broken JSON in .kicad_pro to verify graceful snapshot indexing fallback.
    write_bytes(pro_path, "{broken");
    doc.open(board_path);
    session.invalidate(doc.revision());
    const auto idx4 = BoardSearchIndex::build_from_snapshot(doc.snapshot());
    REQUIRE(session.publish_index(idx4));
    CHECK(session.query_latest(BoardSearchQuery{"ref:C7"}).hits.empty());
    REQUIRE(session.query_latest(BoardSearchQuery{"ref:C99"}).hits.size() == 1);

    // Closing the board clears active state and rejects all earlier hits.
    session.clear();
    CHECK(session.active_revision() == 0);
    CHECK(session.active_index() == nullptr);
    CHECK_FALSE(session.select_hit(old_hit).has_value());

    // Null design snapshot produces a clean empty revision-tagged index.
    const GuiSnapshot empty_snap{99, nullptr};
    const auto empty_idx = BoardSearchIndex::build_from_snapshot(empty_snap);
    REQUIRE(empty_idx != nullptr);
    CHECK(empty_idx->revision_id() == 99);
    CHECK(empty_idx->item_count() == 0);
}
