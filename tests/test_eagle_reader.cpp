// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>

#include "kr/cross_format.hpp"
#include "kr/eagle_reader.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

const auto fixtures = std::filesystem::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "cross_format";
const auto eagle = fixtures / "eagle" / "offset.brd";

std::string read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    std::ostringstream bytes;
    bytes << file.rdbuf();
    return bytes.str();
}

std::string replace(std::string text, std::string_view before, std::string_view after) {
    const auto at = text.find(before);
    REQUIRE(at != std::string::npos);
    text.replace(at, before.size(), after);
    return text;
}

// Keep only the DATA connection between plated pads. No pour or existing copper.
std::string complete() {
    auto text = read(eagle);
    const auto wire = text.find("<wire", text.find("<signals>"));
    REQUIRE(wire != std::string::npos);
    return text.substr(0, wire) + "</signal></signals></board></drawing></eagle>";
}

void refused(const std::string& xml, InputFact fact, std::string_view object) {
    CAPTURE(object);
    const auto input = read_eagle_input(xml, "board.brd");
    const auto& board = input.board;
    REQUIRE(eligibility(*board.input, InputOperation::Inspect).allowed());
    const auto route = eligibility(*board.input, InputOperation::Route);
    CHECK_FALSE(route.allowed());
    CHECK(std::any_of(route.reasons.begin(), route.reasons.end(), [&](const InputIssue& issue) {
        return issue.fact == fact && issue.object == object;
    }));
    CHECK_FALSE(check_ses_eligibility(board, nullptr).allowed);
    CHECK_THROWS_AS(require_routing_input(board), std::invalid_argument);
}

}  // namespace

TEST_CASE("EAGLE XML matches independent coordinates, rules and losses", "[eagle][cross-format]") {
    const auto truth = parse_expected_truth_json(read(fixtures / "eagle" / "expected_truth.json"));
    const auto loaded = load_cross_format_file(eagle);
    const auto& facts = loaded.facts;
    const auto comparison = compare_facts_against_truth(facts, truth);
    for (const auto& error : comparison.mismatches) UNSCOPED_INFO(error);
    REQUIRE(comparison.passed);
    REQUIRE(facts.pads.size() == 4);
    CHECK(facts.pads[0].source_id == "U1/A");
    CHECK(facts.pads[0].bbox_um.x0 == 5400);
    CHECK(facts.pads[0].bbox_um.y1 == 7300);
    CHECK(facts.pads[2].bbox_um.x0 == 14700);
    CHECK(facts.pads[2].bbox_um.y1 == 6600);
    CHECK(facts.pads[1].plated);
    CHECK(facts.pads[1].drill_um == 400);
    CHECK_FALSE(facts.operation_allowed.at("connectivity"));
    CHECK_FALSE(facts.operation_allowed.at("thermal"));
    REQUIRE(loaded.board.planes.size() == 1);
    const auto& pour = loaded.board.planes.front();
    CHECK(pour.layer == 3);
    CHECK(pour.net == loaded.board.net_index("GND"));
    REQUIRE(pour.outline.size() == 4);
    CHECK(pour.outline[2].x == 19000);
    CHECK(pour.outline[2].y == 11000);
    CHECK_THROWS_AS(route_board(loaded.board, {}), std::invalid_argument);
    const auto report = run_cross_format_pipeline(eagle);
    CHECK_FALSE(report.routed);
    CHECK(report.ses_text.empty());
    CHECK(report.facts.ses_eligibility.refusal_code == "ses.unsupported_constraint");
    CHECK(report.facts.expected_losses.size() == 4);
    CHECK(format_cross_format_report_json(report).find("GND/polygon/3") != std::string::npos);
    CrossFormatLoadOptions options;
    options.supplement_path = "unrelated.extracta.txt";
    CHECK_THROWS_AS(load_cross_format_file(eagle, options), std::invalid_argument);
}

TEST_CASE("EAGLE routes with explicit rules and no new via template", "[eagle]") {
    auto xml = replace(complete(), "DATA", "D&amp;A");
    xml = replace(xml, "round\"", "square\"");
    const auto input = read_eagle_input(xml, "explicit.xml");
    CHECK(input.layer_indices.at(15) == 2);
    CHECK(input.elements.at("U1").package == "OFFSET");
    CHECK(input.parameters.at("msWidth") == "8mil");
    const auto& board = input.board;
    REQUIRE(board.input);
    CHECK(board.input->source.sha256 == input_sha256(xml));
    CHECK(eligibility(*board.input, InputOperation::Connectivity).allowed());
    REQUIRE(eligibility(*board.input, InputOperation::Route).allowed());
    CHECK(check_ses_eligibility(board, nullptr).allowed);
    REQUIRE(board.nets.size() == 1);
    CHECK(board.nets[0].name == "D&A");
    CHECK(board.nets[0].via == -1);
    CHECK(board.nets[0].min_width == 203.2);
    REQUIRE(board.keepouts.size() == 4);
    CHECK(board.keepouts.front().shape.r == 500);
    const auto route = route_board(board, {});
    CHECK(verify_routes(board, route, {}).empty());
    CHECK(krtest::copper_connected(board, route, 0));
}

TEST_CASE("EAGLE checks constraints inside drawing and library metadata", "[eagle]") {
    const auto xml = complete();
    const auto display = replace(xml, "<drawing>", R"(<drawing>
        <settings><setting alwaysvectorfont="no"/><setting verticaltext="up"/></settings>
        <grid distance="0.05" unitdist="inch" unit="inch" style="lines" multiple="1" display="no"
              altdistance="0.01" altunitdist="inch" altunit="inch"/>)");
    const auto metadata = replace(display, "<library name=\"Local\">", R"(<library name="Local" urn="urn:adsk.eagle:library:1">
        <description language="en">Local &amp; reusable</description>)");
    for (const auto& text : {xml, metadata}) {
        const auto input = read_eagle_input(text, "control.brd");
        CHECK(eligibility(*input.board.input, InputOperation::Route).allowed());
        CHECK(check_ses_eligibility(input.board, nullptr).allowed);
        CHECK(input.board.default_clearance == 200);
    }

    const auto rule = InputFact::Rules;
    const std::string constraint = "<constraint clearance='0.6mm'/>";
    refused(replace(xml, "<board>", "<board>" + constraint), rule, "board/constraint");
    refused(replace(xml, "<drawing>", "<drawing><settings>" + constraint + "</settings>"),
            rule, "drawing/settings/constraint");
    refused(replace(xml, "<drawing>", "<drawing><grid>" + constraint + "</grid>"),
            rule, "drawing/grid/constraint");
    refused(replace(xml, "</library>", "<constraints clearance='0.6mm'/></library>"),
            rule, "library/Local/constraints");
    refused(replace(xml, "<library ", "<library clearance='0.6mm' "), rule, "library/Local/@clearance");
    refused(replace(xml, "<packages>", "<packages clearance='0.6mm'>"), rule, "library/Local/packages/@clearance");
    refused(replace(metadata, "<setting ", "<setting clearance='0.6mm' "), rule, "drawing/settings/setting/@clearance");
    refused(replace(metadata, "<grid ", "<grid clearance='0.6mm' "), rule, "drawing/grid/@clearance");
    refused(replace(metadata, "</description>", constraint + "</description>"), rule, "library/Local/description/constraint");
    refused(replace(xml, "<layers>", "<layers clearance='0.6mm'>"), rule, "drawing/layers/@clearance");
    refused(replace(xml, "<package ", "<package clearance='0.6mm' "), rule, "U1/package/@clearance");
    refused(replace(xml, "<package name=\"OFFSET\">", "<package name='OFFSET'><description>" +
                    constraint + "</description>"), rule, "U1/package/description/constraint");
    refused(replace(xml, "<board>", "<board><description>" + constraint + "</description>"),
            rule, "board/description/constraint");
    refused(replace(xml, "</designrules>", "<description>" + constraint + "</description></designrules>"),
            rule, "designrules/description/constraint");
}

TEST_CASE("EAGLE keeps missing intent and unknown rules out of routing", "[eagle]") {
    const auto xml = complete();
    using F = InputFact;
    for (const auto* key : {"msWidth", "mdWireWire", "mdWirePad", "mdWireVia", "mdSmdWire",
                            "mdCopperDimension", "layerSetup"}) {
        const auto start = xml.find("<param name=\"" + std::string(key) + "\"");
        REQUIRE(start != std::string::npos);
        auto copy = xml;
        copy.erase(start, copy.find("/>", start) + 2 - start);
        refused(copy, F::Rules, "designrules/" + std::string(key));
    }
    const auto no_rules = xml.substr(0, xml.find("<designrules")) + xml.substr(xml.find("<elements>"));
    const auto missing = read_eagle_input(no_rules, "test");
    CHECK(missing.board.default_width == 0);
    CHECK(missing.board.default_clearance == 0);
    CHECK(missing.board.input->states.at(F::Rules) == InputState::Absent);
    refused(replace(xml, "</designrules>", "<param name='diffPair' value='1'/></designrules>"),
            F::Rules, "designrules/diffPair");
    refused(replace(xml, "<classes>", "<classes><class number='1' width='0.5'/>"), F::Rules, "class/1");
    refused(replace(xml, "name=\"DATA\"", "name='DATA' class='2'"), F::Rules, "DATA");
    refused(replace(xml, "<signals>", "<constraints/><signals>"), F::Rules, "board/constraints");
    refused(replace(xml, "<drawing>", "<foreign/><drawing>"), F::Rules, "eagle/foreign");
    refused(replace(xml, "<drawing>", "<drawing><foreign/>"), F::Rules, "drawing/foreign");
    refused(replace(xml, "<designrules", "<designrules restrict='yes'"), F::Rules, "designrules/@restrict");
    refused(replace(xml, "</designrules>", "<clearance/></designrules>"), F::Rules, "designrules/clearance");
    refused(replace(xml, "drill=\"0\"/>", "drill='0'><clearance/></class>"), F::Rules, "class/0/clearance");
    refused(replace(xml, "1*2+15*16", "1*16"), F::Layers, "layerSetup");
    refused(replace(xml, "layer=\"20\"", "layer='41'"), F::Outline, "plain/20");
    refused(replace(xml, "pad=\"B\"", "pad='Z'"), F::Nets, "DATA/contactref/1");
    refused(replace(xml, "package=\"OFFSET\"", "package='absent'"), F::Geometry, "U1");
    refused(replace(xml, "diameter=\"1\"", ""), F::Geometry, "U1/B");
    refused(replace(xml, "rot=\"R90\"", "roundness='50'"), F::Geometry, "U2/A");
    refused(replace(xml, "</package>", "<hole/></package>"), F::Geometry, "U1/hole/3");
    refused(replace(xml, "</signal>", "<unknown/></signal>"), F::Geometry, "DATA/unknown/3");
    refused(replace(xml, "rot=\"R90\"", "blocked='yes'"), F::Rules, "U1/A/@blocked");
    refused(replace(read(eagle), "width=\"0.254\"", "curve='90'"), F::Geometry, "DATA/wire/3");
    refused(replace(read(eagle), "diameter=\"0.5\"", ""), F::Geometry, "DATA/via/4");
    refused(replace(xml, "</signal>", "<via x='1' y='2' extent='2-15' diameter='1' drill='0.4'/></signal>"),
            F::Rules, "DATA/via/3");
}

TEST_CASE("EAGLE selects only local board XML and leaves Allegro independent", "[eagle][cross-format]") {
    const auto xml = read(eagle);
    CHECK(detect_board_format("unknown.bin", "\xef\xbb\xbf  " + xml) == BoardFormatKind::EagleXml);
    CHECK(detect_board_format("x.brd", "<!--ALGR--><eagle>") == BoardFormatKind::EagleXml);
    CHECK(detect_board_format("x.xml", "<!--" + std::string(600, '.') + "--><eagle>") == BoardFormatKind::EagleXml);
    CHECK(detect_board_format("x.brd", "<eagle2/>") == BoardFormatKind::Unknown);
    CHECK(detect_board_format("x.brd", "<other><!--<eagle>--></other>") == BoardFormatKind::Unknown);
    CHECK_NOTHROW(read_eagle_input(replace(xml, "<board>", "<board><description>Text &amp; data</description>"), "x"));
    std::string binary(24, '\0');
    binary[0] = '\x10';
    CHECK(detect_board_format("legacy.brd", binary) == BoardFormatKind::Unknown);
    binary.replace(4, 4, "ALGR");
    CHECK(detect_board_format("legacy.brd", binary) == BoardFormatKind::Unknown);
    CHECK_THROWS_AS(read_eagle_input(binary, "legacy.brd"), std::invalid_argument);
    const auto allegro = fixtures / "allegro" / "hr_crossfmt_4l.brd";
    const auto bytes = read(allegro);
    CHECK(detect_board_format(allegro, bytes) == BoardFormatKind::AllegroBrd);
    CHECK_THROWS_AS(read_eagle_input(bytes, "allegro.brd"), std::invalid_argument);
    CHECK_FALSE(eligibility(*read_allegro_input(xml, "eagle.brd").board.input, InputOperation::Route).allowed());
    CrossFormatLoadOptions opts;
    opts.supplement_path = (fixtures / "allegro" / "hr_crossfmt_4l.extracta.txt").string();
    const auto loaded = load_cross_format_file(allegro, opts);
    CHECK(compare_facts_against_truth(loaded.facts, parse_expected_truth_json(read(fixtures / "expected_truth.json"))).passed);
}

TEST_CASE("EAGLE rejects XML resources, malformed dimensions and excessive input", "[eagle]") {
    const auto xml = read(eagle);
    for (const auto* resource : {"<!DOCTYPE eagle SYSTEM 'file:///unavailable'>",
                                 "<!DOCTYPE eagle [<!ENTITY x SYSTEM 'https://example.invalid/x'>]>",
                                 "<?xml-stylesheet href='external'?>", "<!--broken"}) {
        CAPTURE(resource);
        CHECK_THROWS_AS(read_eagle_input(replace(xml, "<eagle", std::string(resource) + "<eagle"), "x"),
                        std::invalid_argument);
    }
    for (const auto& bad : {replace(xml, "<board>", "<board><xi:include href='file.xml'/>"),
                            replace(xml, "DATA", "&remote;"), replace(xml, "DATA", "D\" name=\"D"),
                            replace(xml, "<board>", "<schematic>"), replace(xml, "<drawing>", "<drawing><schematic/>"),
                            replace(xml, "1-2", "1-3"), replace(xml, "1-2", "1-1"), replace(xml, "8mil", "NaN"),
                            replace(xml, "8mil", "0mm"), replace(xml, "8mil", "2inch"), xml + "<eagle/>",
                            replace(xml, "MR90", "R361"), replace(xml, "0.5\"", "0.1\""),
                            replace(xml, "<board>", "<board>invalid"), replace(xml, "Top", "Bottom"),
                            replace(xml, "name=\"A\"", "name='B'"), replace(xml, "GND", "DATA"),
                            replace(xml, "x=\"5\"", "x='2147'"), replace(xml, "dy=\"0.6\"", ""),
                            std::string("<eagle version='9'><drawing><schematic/></drawing></eagle>")}) {
        CHECK_THROWS_AS(read_eagle_input(bad, "x"), std::invalid_argument);
    }
    CHECK_THROWS_AS(read_eagle_input(xml, "x", InputBudget{xml.size() - 1}), std::length_error);
    CHECK_THROWS_AS(read_eagle_input(xml, "x", InputBudget{xml.size(), 1, 10}), std::length_error);
}
