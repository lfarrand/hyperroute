// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_input.hpp"
#include "kr/cross_format.hpp"
#include "kr/easyeda_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;

namespace {

namespace fs = std::filesystem;
using F = InputFact;
using Op = InputOperation;
using S = InputState;
using detail::JsonValue;
using detail::StrictJsonParser;

fs::path easyeda_fixture_dir() { return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "easyeda"; }

std::string slurp_file(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

JsonValue parse_json_doc(std::string_view text) {
    JsonValue v;
    std::string err;
    REQUIRE(StrictJsonParser(text).parse(v, err));
    return v;
}

bool op_allowed(const Board& board, Op op) {
    REQUIRE(board.input.has_value());
    return eligibility(*board.input, op).allowed();
}

std::string make_complete_easyeda_json(std::string extra_shape = {}, std::string drc_rule_block = {}) {
    std::ostringstream os;
    os << R"({
  "head": {"docType": "3", "editorVersion": "6.5.44", "x": 4000, "y": 3000, "c_para": {"name": "complete_std"}},
  "canvas": "CA~1000~1000~#000000~yes~#FFFFFF~10~1000~1000~line~0.5~mm~1~45~visible~0.5~4000~3000~0~yes",
  "layers": [
    "1~TopLayer~#FF0000~true~true~true~",
    "2~BottomLayer~#0000FF~true~false~true~",
    "3~TopSilkLayer~#FFCC00~true~false~true~",
    "4~BottomSilkLayer~#66CC33~true~false~true~",
    "10~BoardOutLine~#FF00FF~true~false~true~",
    "11~Multi-Layer~#C0C0C0~true~false~true~",
    "21~Inner1~#999966~true~false~true~Signal",
    "22~Inner2~#008000~true~false~true~Plane"
  ],
  "shape": [
    "RECT~4000~2920~100~80~10~gge_rect_ol",
    "LIB~4020~2960~package`SMD-2~0~~gge_u1~11111111111111111111111111111111~~0#@$TEXT~P~4020~2960~0.5~0~~3~~4~U1#@$PAD~RECT~4020~2970~6~4~1~SIG_A~1~0~~0~gge_u1_p1~0~~Y~0#@$PAD~RECT~4020~2950~6~4~1~SIG_B~2~0~~0~gge_u1_p2~0~~Y~0",
    "LIB~4080~2960~package`SMD-2-BOT~0~~gge_u2~22222222222222222222222222222222~~0#@$TEXT~P~4080~2960~0.5~0~~4~~4~U2#@$PAD~RECT~4080~2970~6~4~2~SIG_A~1~0~~0~gge_u2_p1~0~~Y~0#@$PAD~RECT~4080~2950~6~4~2~SIG_B~2~0~~0~gge_u2_p2~0~~Y~0",
    "COPPERAREA~1~22~GND~M 4005 2995 L 4095 2995 L 4095 2925 L 4005 2925 Z~1~solid~gge_pour1~spoke~no~M 4005 2995 L 4095 2995 L 4095 2925 L 4005 2925 Z~0",
    "SOLIDREGION~22~~M 4040 2970 L 4060 2970 L 4060 2950 L 4040 2950 Z~cutout~gge_cut1~0")";
    if (!extra_shape.empty()) {
        os << ",\n    " << extra_shape;
    }
    os << "\n  ]";
    if (!drc_rule_block.empty()) {
        os << ",\n  " << drc_rule_block;
    }
    os << "\n}\n";
    return os.str();
}

}  // namespace

TEST_CASE("easyeda: identify document type before conversion and reject Pro and schematic files", "[easyeda]") {
    // EasyEDA Pro ZIP archive (.epro magic PK\x03\x04)
    const std::string pro_zip("PK\x03\x04" "fake-easyeda-pro-project-archive", 36);
    const auto chk_zip = identify_easyeda_document(pro_zip);
    CHECK(chk_zip.kind == EasyEdaDocumentKind::ProProject);
    CHECK(std::string(easyeda_document_name(chk_zip.kind)) == "easyeda_pro");
    CHECK_THAT(chk_zip.reason, ContainsSubstring("Pro"));

    const auto res_zip = read_easyeda_input(pro_zip, "board.epro");
    CHECK(op_allowed(res_zip.board, Op::Inspect));
    CHECK_FALSE(op_allowed(res_zip.board, Op::Connectivity));
    CHECK_FALSE(op_allowed(res_zip.board, Op::Route));
    CHECK(res_zip.board.pads.empty());
    CHECK(res_zip.board.layers.empty());

    // EasyEDA Pro JSON document
    const std::string pro_json = R"({"epro": true, "proVersion": "2.2.0", "boards": []})";
    const auto chk_pro = identify_easyeda_document(pro_json);
    CHECK(chk_pro.kind == EasyEdaDocumentKind::ProProject);
    const auto res_pro = read_easyeda_input(pro_json, "board_pro.json");
    CHECK_FALSE(op_allowed(res_pro.board, Op::Route));
    CHECK(res_pro.board.input->states.at(F::Geometry) == S::Unsupported);

    // EasyEDA Pro via editorVersion / doctype
    CHECK(identify_easyeda_document(R"({"head":{"docType":"3","editorVersion":"2.2.0 Pro"}})").kind ==
          EasyEdaDocumentKind::ProProject);
    CHECK(identify_easyeda_document(R"({"doctype":"PCB","shapes":[]})").kind ==
          EasyEdaDocumentKind::ProProject);
    CHECK(identify_easyeda_document(R"({"editor":"EasyEDA Pro","data":[]})").kind ==
          EasyEdaDocumentKind::ProProject);

    // EasyEDA Standard schematic documents (docType 1, 2, 5, and schematics wrapper)
    for (const char* sch_json : {
             R"({"head":{"docType":"1","editorVersion":"6.5.44"},"shape":[]})",
             R"({"head":{"docType":1,"editorVersion":"6.5.44"},"shape":[]})",
             R"({"head":{"docType":"2","editorVersion":"6.5.44"},"shape":[]})",
             R"({"head":{"docType":"5","editorVersion":"6.5.44"},"shape":[]})",
             R"({"doctype":"SCH","shapes":[]})",
             R"({"schematics":[{"title":"Sheet1"}]})"}) {
        CAPTURE(sch_json);
        const auto chk = identify_easyeda_document(sch_json);
        CHECK(chk.kind == EasyEdaDocumentKind::Schematic);
        CHECK(std::string(easyeda_document_name(chk.kind)) == "easyeda_schematic");
        const auto res = read_easyeda_input(sch_json, "sheet.json");
        CHECK(op_allowed(res.board, Op::Inspect));
        CHECK_FALSE(op_allowed(res.board, Op::Connectivity));
        CHECK_FALSE(op_allowed(res.board, Op::Route));
        CHECK(res.board.pads.empty());
    }

    // EasyEDA footprint library (docType 4)
    const auto chk_fp = identify_easyeda_document(R"({"head":{"docType":"4","editorVersion":"6.5.44"},"shape":[]})");
    CHECK(chk_fp.kind == EasyEdaDocumentKind::FootprintLibrary);
    CHECK(std::string(easyeda_document_name(chk_fp.kind)) == "easyeda_footprint_library");

    // Unknown document & malformed JSON (trailing garbage, duplicate keys, empty)
    CHECK(identify_easyeda_document(R"({"hello":"world"})").kind == EasyEdaDocumentKind::Unknown);
    CHECK(identify_easyeda_document("").kind == EasyEdaDocumentKind::MalformedJson);
    CHECK(identify_easyeda_document("{not valid json").kind == EasyEdaDocumentKind::MalformedJson);
    CHECK(identify_easyeda_document(R"({"head":{"docType":"3"},"head":{"docType":"3"}})").kind ==
          EasyEdaDocumentKind::MalformedJson);
    CHECK(identify_easyeda_document("[1,2,3]").kind == EasyEdaDocumentKind::MalformedJson);

    // Budget limit exceeded before JSON parsing
    InputBudget tiny;
    tiny.bytes = 16;
    const auto over = read_easyeda_input(make_complete_easyeda_json(), "big.json", tiny);
    CHECK_FALSE(op_allowed(over.board, Op::Route));
    CHECK(over.board.layers.empty());
}

TEST_CASE("easyeda: committed review fixture matches independent manifest and reports every exact loss",
          "[easyeda]") {
    const fs::path board_path = easyeda_fixture_dir() / "easyeda_std_review.json";
    const fs::path manifest_path = easyeda_fixture_dir() / "easyeda_std_review.manifest.json";
    REQUIRE(fs::exists(board_path));
    REQUIRE(fs::exists(manifest_path));

    const EasyEdaInput loaded = read_easyeda_file(board_path);
    const EasyEdaBoard& rec = loaded.records;
    const Board& board = loaded.board;
    const JsonValue m = parse_json_doc(slurp_file(manifest_path));
    const auto& mo = m.obj_val;

    // Document identification & scale
    CHECK(std::string(easyeda_document_name(rec.doc_check.kind)) == mo.at("document_kind").str_val);
    CHECK(rec.doc_check.doc_type == mo.at("doc_type").str_val);
    CHECK(rec.doc_check.editor_version == mo.at("editor_version").str_val);
    CHECK_THAT(rec.origin_raw.x, WithinAbs(mo.at("origin_raw").arr_val.at(0).num_val, 1e-6));
    CHECK_THAT(rec.origin_raw.y, WithinAbs(mo.at("origin_raw").arr_val.at(1).num_val, 1e-6));
    REQUIRE(board.input.has_value());
    CHECK(board.input->unit == "mil");
    CHECK_THAT(board.input->precision_um, WithinAbs(kEasyEdaPrecisionUm, 1e-9));
    CHECK(board.input->y_down);

    // Copper stackup (unconfigured Inner3 excluded, Inner2 marked as plane)
    const auto& exp_layers = mo.at("copper_layers").arr_val;
    REQUIRE(rec.copper_layers.size() == exp_layers.size());
    REQUIRE(board.layers.size() == exp_layers.size());
    for (std::size_t i = 0; i < exp_layers.size(); ++i) {
        CHECK(rec.copper_layers[i] == exp_layers[i].str_val);
        CHECK(board.layers[i].name == exp_layers[i].str_val);
    }
    CHECK_FALSE(board.layers[0].power);
    CHECK_FALSE(board.layers[1].power);
    CHECK(board.layers[2].power);  // In2.Cu is Plane
    CHECK_FALSE(board.layers[3].power);

    // Board outline & board cutout
    const Box obb = board.outline_bbox();
    const auto& exp_obb = mo.at("outline_bbox_um").arr_val;
    CHECK_THAT(obb.x0, WithinAbs(exp_obb.at(0).num_val, 1e-6));
    CHECK_THAT(obb.y0, WithinAbs(exp_obb.at(1).num_val, 1e-6));
    CHECK_THAT(obb.x1, WithinAbs(exp_obb.at(2).num_val, 1e-6));
    CHECK_THAT(obb.y1, WithinAbs(exp_obb.at(3).num_val, 1e-6));

    REQUIRE(board.cutouts.size() == 1);
    const Box cbb = board.cutouts[0].bbox();
    const auto& exp_cbb = mo.at("board_cutout_bboxes_um").arr_val.at(0).arr_val;
    CHECK_THAT(cbb.x0, WithinAbs(exp_cbb.at(0).num_val, 1e-6));
    CHECK_THAT(cbb.y0, WithinAbs(exp_cbb.at(1).num_val, 1e-6));
    CHECK_THAT(cbb.x1, WithinAbs(exp_cbb.at(2).num_val, 1e-6));
    CHECK_THAT(cbb.y1, WithinAbs(exp_cbb.at(3).num_val, 1e-6));

    // Components: front U1, back U2, TH J1, and unresolved remote U9 (MUST NOT VANISH!)
    const auto& exp_comps = mo.at("components").arr_val;
    REQUIRE(rec.components.size() == exp_comps.size());
    for (std::size_t i = 0; i < exp_comps.size(); ++i) {
        const auto& ec = exp_comps[i].obj_val;
        const auto& ac = rec.components[i];
        CAPTURE(ac.designator);
        CHECK(ac.designator == ec.at("designator").str_val);
        CHECK(ac.g_id == ec.at("g_id").str_val);
        CHECK(ac.layer == ec.at("layer").str_val);
        CHECK(ac.mirrored == ec.at("mirrored").bool_val);
        CHECK(ac.resolved == ec.at("resolved").bool_val);
        CHECK_THAT(ac.pos_um.x, WithinAbs(ec.at("pos_um").arr_val.at(0).num_val, 1e-6));
        CHECK_THAT(ac.pos_um.y, WithinAbs(ec.at("pos_um").arr_val.at(1).num_val, 1e-6));
        if (ec.count("remote_reference")) {
            CHECK(ac.remote_reference == ec.at("remote_reference").str_val);
        }
    }

    // Pads: front, back, through-hole, and slotted pad J1-1
    const auto& exp_pads = mo.at("pads").arr_val;
    REQUIRE(rec.pads.size() == exp_pads.size());
    for (std::size_t i = 0; i < exp_pads.size(); ++i) {
        const auto& ep = exp_pads[i].obj_val;
        const auto& ap = rec.pads[i];
        CAPTURE(ap.component, ap.number);
        CHECK(ap.component == ep.at("component").str_val);
        CHECK(ap.number == ep.at("number").str_val);
        CHECK(ap.g_id == ep.at("g_id").str_val);
        CHECK(ap.net == ep.at("net").str_val);
        CHECK_THAT(ap.pos_um.x, WithinAbs(ep.at("pos_um").arr_val.at(0).num_val, 1e-6));
        CHECK_THAT(ap.pos_um.y, WithinAbs(ep.at("pos_um").arr_val.at(1).num_val, 1e-6));
        CHECK_THAT(ap.width_um, WithinAbs(ep.at("width_um").num_val, 1e-6));
        CHECK_THAT(ap.height_um, WithinAbs(ep.at("height_um").num_val, 1e-6));
        CHECK(ap.is_slot == ep.at("is_slot").bool_val);
        CHECK_THAT(ap.hole_radius_um, WithinAbs(ep.at("hole_radius_um").num_val, 1e-6));
        CHECK_THAT(ap.hole_length_um, WithinAbs(ep.at("hole_length_um").num_val, 1e-6));
        CHECK(ap.plated == ep.at("plated").bool_val);
        const auto& elayers = ep.at("layers").arr_val;
        REQUIRE(ap.copper_layers.size() == elayers.size());
        for (std::size_t li = 0; li < elayers.size(); ++li) {
            CHECK(ap.copper_layers[li] == elayers[li].str_val);
        }
        if (ap.is_slot) {
            CHECK_THAT(ap.slot_start_um.x, WithinAbs(ep.at("slot_start_um").arr_val.at(0).num_val, 1e-6));
            CHECK_THAT(ap.slot_start_um.y, WithinAbs(ep.at("slot_start_um").arr_val.at(1).num_val, 1e-6));
            CHECK_THAT(ap.slot_end_um.x, WithinAbs(ep.at("slot_end_um").arr_val.at(0).num_val, 1e-6));
            CHECK_THAT(ap.slot_end_um.y, WithinAbs(ep.at("slot_end_um").arr_val.at(1).num_val, 1e-6));
        }
    }
    // Slotted pad and NPTH mounting hole both appear in Board::pad_clearances.
    REQUIRE(board.pad_clearances.size() == 2);
    CHECK(std::any_of(board.pad_clearances.begin(), board.pad_clearances.end(), [](const PadClearance& pc) {
        return pc.uuid == "gge_j1_p1" && pc.holes.size() == 1 && pc.holes[0].kind == Shape::Kind::Capsule;
    }));
    CHECK(std::any_of(board.pad_clearances.begin(), board.pad_clearances.end(), [](const PadClearance& pc) {
        return pc.uuid == "gge_mh1" && pc.net == -1 && pc.holes.size() == 1 && pc.holes[0].kind == Shape::Kind::Circle;
    }));

    // Holes, tracks, arcs, vias
    REQUIRE(rec.holes.size() == 1);
    CHECK(rec.holes[0].g_id == "gge_mh1");
    CHECK_THAT(rec.holes[0].radius_um, WithinAbs(1016.0, 1e-6));

    REQUIRE(rec.tracks.size() == 1);
    CHECK(rec.tracks[0].g_id == "gge_tr1");
    CHECK(rec.tracks[0].net == "SIG_A");
    CHECK(rec.tracks[0].layer == "F.Cu");
    CHECK(rec.tracks[0].locked);
    CHECK_THAT(rec.tracks[0].width_um, WithinAbs(254.0, 1e-6));
    CHECK_THAT(rec.tracks[0].pts_um.front().x, WithinAbs(5080.0, 1e-6));
    CHECK_THAT(rec.tracks[0].pts_um.back().x, WithinAbs(10160.0, 1e-6));

    REQUIRE(rec.arcs.size() == 1);
    CHECK(rec.arcs[0].g_id == "gge_arc1");
    CHECK(rec.arcs[0].layer == "F.Cu");
    CHECK_THAT(rec.arcs[0].center_um.x, WithinAbs(10160.0, 1e-3));
    CHECK_THAT(rec.arcs[0].center_um.y, WithinAbs(10160.0, 1e-3));
    CHECK_THAT(rec.arcs[0].radius_um, WithinAbs(2540.0, 1e-3));
    CHECK(rec.arcs[0].chord_pts_um.size() >= 5);

    REQUIRE(rec.vias.size() == 1);
    CHECK(rec.vias[0].g_id == "gge_via1");
    CHECK(rec.vias[0].net == "SIG_A");
    CHECK(rec.vias[0].locked);
    CHECK_THAT(rec.vias[0].diameter_um, WithinAbs(762.0, 1e-6));
    CHECK_THAT(rec.vias[0].drill_um, WithinAbs(381.0, 1e-6));

    // Copper pour & attached plane cutout window
    REQUIRE(rec.pours.size() == 1);
    CHECK(rec.pours[0].g_id == "gge_pour_gnd");
    CHECK(rec.pours[0].net == "GND");
    CHECK(rec.pours[0].layer == "In2.Cu");
    CHECK(rec.pours[0].has_actual_fill);
    REQUIRE(rec.pours[0].cutouts_um.size() == 1);
    REQUIRE(board.planes.size() == 1);
    REQUIRE(board.planes[0].windows.size() == 1);
    Box pcut_bb;
    for (const Vec2& p : board.planes[0].windows[0]) pcut_bb.add(p);
    CHECK_THAT(pcut_bb.x0, WithinAbs(10160.0, 1e-6));
    CHECK_THAT(pcut_bb.y0, WithinAbs(7620.0, 1e-6));
    CHECK_THAT(pcut_bb.x1, WithinAbs(15240.0, 1e-6));
    CHECK_THAT(pcut_bb.y1, WithinAbs(12700.0, 1e-6));

    // Unknown shape, unresolved remote part, missing rules: exact loss reporting!
    REQUIRE(rec.unknown_shapes.size() == 1);
    CHECK(rec.unknown_shapes[0].command == "CUSTOMSPIRAL");
    CHECK(rec.unknown_shapes[0].g_id == "gge_unk1");

    REQUIRE(rec.unresolved_parts.size() == 1);
    CHECK(rec.unresolved_parts[0].designator == "U9");
    CHECK(rec.unresolved_parts[0].g_id == "gge_u9");
    CHECK(rec.unresolved_parts[0].remote_reference ==
          "https://easyeda.com/api/components/000000000000000000000000deadbeef");

    REQUIRE(rec.rules.missing_rules.size() == 4);

    // Inspection-only eligibility (routing and connectivity refused!)
    CHECK(op_allowed(board, Op::Inspect));
    CHECK_FALSE(op_allowed(board, Op::Connectivity));
    CHECK_FALSE(op_allowed(board, Op::Thermal));
    CHECK_FALSE(op_allowed(board, Op::Route));
    CHECK_THROWS_AS(require_routing_input(board), std::invalid_argument);
    CHECK_THROWS_AS(route_board(board, {}), std::invalid_argument);

    const auto ses_el = check_ses_eligibility(board);
    CHECK_FALSE(ses_el.allowed);
    CHECK(ses_el.refusal_code == "ses.inspection_only");

    // Canonical reference_pads() sorted in source frame
    const auto rpads = loaded.reference_pads();
    REQUIRE(rpads.size() == 6);
    CHECK(std::is_sorted(rpads.begin(), rpads.end()));

    // Deterministic JSON inspection summary parses strictly and reports all losses
    const std::string insp_json = format_easyeda_inspection_json(loaded);
    const JsonValue ij = parse_json_doc(insp_json);
    CHECK(ij.obj_val.at("counts").obj_val.at("unresolved_parts").int_val == 1);
    CHECK(ij.obj_val.at("counts").obj_val.at("unknown_shapes").int_val == 1);
    CHECK(ij.obj_val.at("operation_allowed").obj_val.at("inspect").bool_val);
    CHECK_FALSE(ij.obj_val.at("operation_allowed").obj_val.at("route").bool_val);
}

TEST_CASE("easyeda: kill criteria — missing rules, unsupported rules, unknown shapes, or remote parts block routing",
          "[easyeda]") {
    const std::string valid_rules =
        R"("DRCRULE": {"unit": "mm", "trackWidth": 0.2, "clearance": 0.2, "viaDiameter": 0.6, "viaHoleDiameter": 0.3})";

    SECTION("missing DRCRULE permits inspection only and blocks routing with preflight.rules") {
        const auto in = read_easyeda_input(make_complete_easyeda_json(), "no_rules.json");
        CHECK(op_allowed(in.board, Op::Inspect));
        CHECK(op_allowed(in.board, Op::Connectivity));
        CHECK_FALSE(op_allowed(in.board, Op::Route));
        CHECK_THROWS_WITH(require_routing_input(in.board), ContainsSubstring("preflight.rules"));
    }

    SECTION("partial DRCRULE missing clearance blocks routing") {
        const auto in = read_easyeda_input(
            make_complete_easyeda_json(
                "", R"("DRCRULE": {"unit": "mm", "trackWidth": 0.2, "viaDiameter": 0.6, "viaHoleDiameter": 0.3})"),
            "partial_rules.json");
        CHECK(op_allowed(in.board, Op::Inspect));
        CHECK_FALSE(op_allowed(in.board, Op::Route));
        REQUIRE(in.records.rules.missing_rules.size() == 1);
        CHECK(in.records.rules.missing_rules[0] == "clearance");
        CHECK_THROWS_WITH(require_routing_input(in.board), ContainsSubstring("preflight.rules"));
    }

    SECTION("unsupported DRCRULE constraint blocks routing with ses.unsupported_constraint") {
        const auto in = read_easyeda_input(
            make_complete_easyeda_json(
                "",
                R"("DRCRULE": {"unit": "mm", "trackWidth": 0.2, "clearance": 0.2, "viaDiameter": 0.6, "viaHoleDiameter": 0.3, "diffPairGap": 0.15})"),
            "unsupported_rule.json");
        CHECK(op_allowed(in.board, Op::Inspect));
        CHECK_FALSE(op_allowed(in.board, Op::Route));
        REQUIRE(in.records.rules.unsupported_rules.size() == 1);
        CHECK(in.records.rules.unsupported_rules[0] == "diffPairGap");
        CHECK(check_ses_eligibility(in.board).refusal_code == "ses.unsupported_constraint");
    }

    SECTION("unknown shape inside LIB never crashes and blocks routing") {
        const auto in = read_easyeda_input(
            make_complete_easyeda_json(
                R"("LIB~4050~2960~package`X~0~~gge_x~~~0#@$TEXT~P~4050~2960~0.5~0~~3~~4~X1#@$PAD~RECT~4050~2960~4~4~1~GND~1~0~~0~gge_xp1~0~~Y~0#@$MYSTERYSHAPE~1~2~3~4~5~gge_m1")",
                valid_rules),
            "unknown_in_lib.json");
        CHECK(op_allowed(in.board, Op::Inspect));
        CHECK_FALSE(op_allowed(in.board, Op::Route));
        REQUIRE(in.records.unknown_shapes.size() == 1);
        CHECK(in.records.unknown_shapes[0].command == "MYSTERYSHAPE");
        CHECK(in.records.unknown_shapes[0].owner_id == "gge_x");
    }

    SECTION("remote library reference never vanishes and blocks routing even with complete rules") {
        const auto in = read_easyeda_input(
            make_complete_easyeda_json(
                R"("LIB~4050~2930~package`BGA-64`library_url`https://easyeda.com/api/components/abc123~0~~gge_rem~~~0#@$TEXT~P~4050~2930~0.5~0~~3~~4~U7")",
                valid_rules),
            "remote_ref.json");
        CHECK(op_allowed(in.board, Op::Inspect));
        CHECK_FALSE(op_allowed(in.board, Op::Connectivity));
        CHECK_FALSE(op_allowed(in.board, Op::Route));
        REQUIRE(in.records.unresolved_parts.size() == 1);
        CHECK(in.records.unresolved_parts[0].designator == "U7");
        CHECK(std::any_of(in.records.components.begin(), in.records.components.end(), [](const EasyEdaComponent& c) {
            return c.designator == "U7" && !c.resolved;
        }));
    }

    SECTION("complete board with supported rules confirms routing eligibility and routes with zero DRC") {
        const auto in = read_easyeda_input(make_complete_easyeda_json("", valid_rules), "complete.json");
        CHECK(op_allowed(in.board, Op::Inspect));
        CHECK(op_allowed(in.board, Op::Connectivity));
        CHECK_FALSE(op_allowed(in.board, Op::Thermal));  // EasyEDA has no thermal conductivity
        REQUIRE(op_allowed(in.board, Op::Route));
        CHECK(check_ses_eligibility(in.board).allowed);

        RouterOptions opt;
        opt.threads = 1;
        const RouteResult res = route_board(in.board, opt);
        CHECK(res.connections_routed == res.connections);
        CHECK(verify_routes(in.board, res, opt).empty());
        for (std::size_t ni = 0; ni < in.board.nets.size(); ++ni) {
            if (in.board.nets[ni].pads.size() >= 2) {
                CHECK(krtest::copper_connected(in.board, res, static_cast<int>(ni)));
            }
        }
        std::ostringstream ses_os;
        CHECK_NOTHROW(write_ses(ses_os, in.board, res, "complete.ses", "complete.dsn"));
        CHECK_FALSE(ses_os.str().empty());
    }
}

TEST_CASE("easyeda: declaration-order shuffling keeps reference pads and canonical facts identical", "[easyeda]") {
    const std::string raw = slurp_file(easyeda_fixture_dir() / "easyeda_std_review.json");
    const EasyEdaInput first = read_easyeda_input(raw, "first.json");

    // Reverse the shape array order.
    const JsonValue root = parse_json_doc(raw);
    const auto& shapes = root.obj_val.at("shape").arr_val;
    std::ostringstream rev;
    rev << R"({"head":{"docType":"3","editorVersion":"6.5.44","x":4000,"y":3000},"canvas":")"
        << root.obj_val.at("canvas").str_val << R"(","layers":[)";
    const auto& layers = root.obj_val.at("layers").arr_val;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (i) rev << ",";
        rev << "\"" << layers[i].str_val << "\"";
    }
    rev << R"(],"shape":[)";
    for (std::size_t i = shapes.size(); i-- > 0;) {
        if (i + 1 < shapes.size()) rev << ",";
        // Escape any embedded double quotes safely.
        rev << "\"";
        for (char c : shapes[i].str_val) {
            if (c == '"' || c == '\\') rev << '\\';
            rev << c;
        }
        rev << "\"";
    }
    rev << "]}";

    const EasyEdaInput second = read_easyeda_input(rev.str(), "second.json");
    CHECK(first.reference_pads() == second.reference_pads());
    CHECK(format_easyeda_inspection_json(first) == format_easyeda_inspection_json(second));
}

TEST_CASE("easyeda: cross-format loader integrates EasyEDA Standard inspection cleanly", "[easyeda][cross-format]") {
    const fs::path board_path = easyeda_fixture_dir() / "easyeda_std_review.json";
    const CrossFormatRunReport rep = run_cross_format_pipeline(board_path);
    CHECK(rep.facts.format == BoardFormatKind::EasyEdaStandard);
    CHECK(rep.facts.format_key == "easyeda_std");
    CHECK(rep.facts.components.size() == 4);  // U1, U2, J1, and unresolved U9
    CHECK(rep.facts.pads.size() == 6);
    CHECK(rep.facts.operation_allowed.at("inspect"));
    CHECK_FALSE(rep.facts.operation_allowed.at("route"));
    CHECK_FALSE(rep.routed);
    CHECK(rep.facts.ses_eligibility.refusal_code == "ses.inspection_only");

    bool saw_unknown_loss = false;
    bool saw_unresolved_loss = false;
    bool saw_rules_loss = false;
    for (const auto& loss : rep.facts.expected_losses) {
        if (loss.category == "unknown_shapes") saw_unknown_loss = true;
        if (loss.category == "unresolved_parts") saw_unresolved_loss = true;
        if (loss.category == "rules") saw_rules_loss = true;
    }
    CHECK(saw_unknown_loss);
    CHECK(saw_unresolved_loss);
    CHECK(saw_rules_loss);
}

TEST_CASE("easyeda: additional edge cases — circular outline, polygon pad, NPTH pad, unfilled pour, and missing file",
          "[easyeda]") {
    // Missing file returns refusal cleanly without throwing.
    const auto missing = read_easyeda_file(easyeda_fixture_dir() / "does_not_exist.json");
    CHECK(op_allowed(missing.board, Op::Inspect));
    CHECK_FALSE(op_allowed(missing.board, Op::Route));

    // Circular BoardOutLine, POLYGON pad, NPTH slotted pad, SOLIDREGION keepout & solid, unfilled COPPERAREA.
    const std::string doc = R"({
  "head": {"docType": "3", "editorVersion": "6.5.44"},
  "canvas": "CA~1000~1000~#000000~yes~#FFFFFF~10~1000~1000~line~0.5~mil~1~45~visible~0.5~0~0~0~yes",
  "layers": [
    "1~TopLayer~#FF0000~true~true~true~",
    "2~BottomLayer~#0000FF~true~false~true~",
    "10~BoardOutLine~#FF00FF~true~false~true~",
    "11~Multi-Layer~#C0C0C0~true~false~true~"
  ],
  "shape": [
    "CIRCLE~50~-50~40~0.4~10~gge_c1~0",
    "PAD~POLYGON~50~-50~4~4~1~SIG~1~0~48 -48 52 -48 52 -52 48 -52~0~gge_poly1~0~~Y~0",
    "PAD~OVAL~60~-50~6~4~11~~2~1~~0~gge_npth1~4~59 -50 61 -50~N~0",
    "SOLIDREGION~1~~M 30 -30 L 35 -30 L 35 -35 L 30 -35 Z~keepout~gge_ko1~0",
    "SOLIDREGION~2~GND~M 20 -20 L 25 -20 L 25 -25 L 20 -25 Z~solid~gge_sol1~0",
    "COPPERAREA~1~1~GND~M 10 -10 L 90 -10 L 90 -90 L 10 -90 Z~1~solid~gge_unfilled~spoke~no~~0"
  ],
  "DRCRULE": {"trackWidth": "8mil", "clearance": "200um", "viaDiameter": "0.6mm", "viaHoleDiameter": "0.3mm"}
})";
    const auto in = read_easyeda_input(doc, "edge.json");
    CHECK(op_allowed(in.board, Op::Inspect));
    CHECK_FALSE(op_allowed(in.board, Op::Connectivity));  // unfilled COPPERAREA blocks Fills
    CHECK(op_allowed(in.board, Op::Route));               // Route does not require Fills; all other facts supplied!
    CHECK(in.records.outlines_um.size() == 1);
    CHECK(in.records.pads.size() == 2);
    CHECK(in.records.pads[0].shape == EasyEdaPadShape::Polygon);
    CHECK_FALSE(in.records.pads[1].plated);
    CHECK(in.records.pads[1].is_slot);
    CHECK(in.records.pours.size() == 1);
    CHECK_FALSE(in.records.pours[0].has_actual_fill);
    CHECK(in.records.regions.size() == 2);
}

TEST_CASE("easyeda: SVG paths, layers, diagnostics, BOM, vertical slots, and rule units", "[easyeda]") {
    // 1. UTF-8 BOM, full layer set (5..9, 12..15, custom 99), relative SVG paths (m/l/H/h/V/v/A/a/Z),
    // plain point list pour, JSON-array fillData, ARC on BoardOutLine + nested cutout loop,
    // vertical slotted pad (height > width), LIB with HOLE/TRACK/ARC/CIRCLE/RECT/SOLIDREGION/TEXT-N/SVGNODE,
    // and DRCRULE with inch / 10mil / mil / um units.
    const std::string bom_doc = std::string("\xEF\xBB\xBF") + R"({
  "head": {"docType": 3, "editorVersion": "6.5.44", "x": 100, "y": 200},
  "canvas": "CA~1000~1000~#000~yes~#FFF~10~1000~1000~line~0.5~inch~1~45~visible~0.5",
  "layers": [
    "1~TopLayer~#FF0000~true~true~true~",
    "2~BottomLayer~#0000FF~true~false~true~",
    "5~TopPasteMaskLayer~#808080~true~false~true~",
    "6~BottomPasteMaskLayer~#800000~true~false~true~",
    "7~TopSolderMaskLayer~#800080~true~false~true~",
    "8~BottomSolderMaskLayer~#AA00FF~true~false~true~",
    "9~Ratlines~#6464FF~false~false~true~",
    "10~BoardOutLine~#FF00FF~true~false~true~",
    "11~Multi-Layer~#C0C0C0~true~false~true~",
    "12~Document~#FFFFFF~true~false~true~",
    "13~TopAssembly~#33CC99~false~false~true~",
    "14~BottomAssembly~#5555FF~false~false~true~",
    "15~Mechanical~#F022F0~false~false~true~",
    "99~ComponentShapeLayer~#FFFFFF~true~false~true~"
  ],
  "shape": [
    "TRACK~0.4~10~~100 200 180 200~gge_ol1~0",
    "ARC~0.4~10~~M 180 200 A 20 20 0 0 0 200 180~~gge_ol2~0",
    "TRACK~0.4~10~~200 180 200 100 100 100 100 200~gge_ol3~0",
    "RECT~140~140~20~20~10~gge_inner_cut",
    "LIB~120~150~package`VSLOT`side`bottom~0~~gge_vs~~~0#@$TEXT~N~120~150~0.5~0~~4~~4~VAL_X#@$PAD~OVAL~120~150~6~12~11~NET1~1~1.5~~0~gge_vsp1~8~~Y~0#@$HOLE~125~150~2~gge_lh1~0#@$TRACK~0.5~3~~118 148 122 148~gge_ltr~0#@$ARC~0.5~3~~M 118 148 A 2 2 0 0 1 122 148~~gge_larc~0#@$CIRCLE~120~150~3~0.5~3~gge_lcir~0#@$RECT~118~148~4~4~3~gge_lrec~0#@$SOLIDREGION~3~~M 118 148 h 4 v 4 H 118 V 148 Z~solid~gge_lsr~0#@$SVGNODE~{\"gId\":\"gge_3d\"}",
    "COPPERAREA~1~1~NET1~105 195 195 195 195 105 105 105~1~solid~gge_p_arr~spoke~no~[\"m 105 195 l 90 0 l 0 -90 l -90 0 z\"]~0",
    "SOLIDREGION~1~~M 130 160 H 135 V 165 a 2 2 0 0 1 -5 0 Z~cutout~gge_svg_arc_cut~0",
    "SOLIDREGION~11~~M 170 120 L 175 120 L 175 125 L 170 125 Z~keepout~gge_all_ko~0",
    "TRACK~0.5~3~~105 105 110 105~gge_silk_tr~0",
    "ARC~0.5~3~~M 105 105 a 5 5 0 0 1 5 5~~gge_silk_arc~0",
    "TEXT~L~110~110~0.5~0~~3~~4~NOTE"
  ],
  "rules": {"unit": "10mil", "width": "0.01in", "minClearance": "1 10mil", "viaOuter": 2.5, "viaDrill": "0.3mm"}
})";
    const auto ok_bom = read_easyeda_input(bom_doc, "bom_doc.json");
    CHECK(ok_bom.records.doc_check.kind == EasyEdaDocumentKind::StandardPcb);
    CHECK_THAT(ok_bom.records.origin_raw.x, WithinAbs(100.0, 1e-6));
    CHECK_THAT(ok_bom.records.origin_raw.y, WithinAbs(200.0, 1e-6));
    CHECK(ok_bom.records.outlines_um.size() == 1);
    CHECK(ok_bom.records.board_cutouts_um.size() == 1);
    REQUIRE(ok_bom.records.components.size() == 1);
    CHECK(ok_bom.records.components[0].mirrored);
    CHECK(ok_bom.records.components[0].value == "VAL_X");
    REQUIRE(ok_bom.records.pads.size() == 1);
    CHECK(ok_bom.records.pads[0].is_slot);
    CHECK_THAT(ok_bom.records.pads[0].slot_start_um.x, WithinAbs(ok_bom.records.pads[0].slot_end_um.x, 1e-6));
    CHECK(ok_bom.records.pours.size() == 1);
    CHECK(ok_bom.records.pours[0].has_actual_fill);
    CHECK(ok_bom.records.holes.size() == 1);

    // 2. Malformed records, unconfigured layers, duplicate layers, missing canvas/shape, unclosed outline,
    // conflicting pad nets, invalid VIA/DRCRULE unit/drill>=dia, and JSON escaping in inspection output.
    const std::string bad_doc = R"({
  "head": {"docType": "3", "editorVersion": "6.5\"\\\n\t\u0001"},
  "canvas": "BAD_CANVAS",
  "layers": [
    "1~TopLayer~#FF0000~true~true~true~",
    "1~DupTop~#FF0000~true~true~true~",
    "2~BottomLayer~#0000FF~true~false~true~"
  ],
  "shape": [
    123,
    "TRACK~bad",
    "TRACK~1~25~N1~0 0 10 0~gge_t_badlayer~0",
    "TRACK~0~1~N1~0 0 10 0~gge_t_zero~0",
    "TRACK~1~10~~0 0 10 0~gge_unclosed~0",
    "ARC~bad",
    "ARC~1~25~N1~M 0 0 A 5 5 0 0 0 5 5~~gge_a_badlayer~0",
    "ARC~1~1~N1~NOT_AN_ARC~~gge_a_badsvg~0",
    "VIA~bad",
    "VIA~5~5~2~N1~1.2~gge_v_baddrill~0",
    "HOLE~bad",
    "HOLE~5~5~-1~gge_h_neg~0",
    "RECT~bad",
    "CIRCLE~bad",
    "PAD~bad",
    "PAD~STAR~5~5~4~4~1~N1~1~0~~0~gge_p_star~0~~Y~0",
    "PAD~RECT~5~5~4~4~11~N1~1~0~~0~gge_p_nodrill~0~~Y~0",
    "PAD~RECT~5~5~4~4~25~N1~1~0~~0~gge_p_badlayer~0~~Y~0",
    "LIB~5~5~package`DUP~0~~gge_dup~~~0#@$TEXT~P~5~5~0.5~0~~3~~4~D1#@$PAD~RECT~5~5~4~4~1~N1~1~0~~0~gge_p_c1~0~~Y~0#@$PAD~RECT~8~5~4~4~1~N2~1~0~~0~gge_p_c2~0~~Y~0",
    "SOLIDREGION~bad",
    "SOLIDREGION~25~~M 0 0 L 5 0 L 5 5 Z~cutout~gge_sr_badlayer~0",
    "SOLIDREGION~1~~M 0 0 L 5 0 L 5 5 Z~bogustype~gge_sr_bogus~0",
    "COPPERAREA~bad",
    "COPPERAREA~1~25~N1~M 0 0 L 5 0 L 5 5 Z~1~solid~gge_ca_badlayer",
    "LIB~bad"
  ],
  "DRCRULE": {"unit": "furlongs", "trackWidth": -1, "clearance": "badunit", "viaDiameter": "0.4mm", "viaHoleDiameter": "0.5mm"}
})";
    const auto bad_in = read_easyeda_input(bad_doc, "bad.json");
    CHECK(op_allowed(bad_in.board, Op::Inspect));
    CHECK_FALSE(op_allowed(bad_in.board, Op::Connectivity));
    CHECK_FALSE(op_allowed(bad_in.board, Op::Route));
    CHECK(bad_in.records.unknown_shapes.size() >= 3);
    CHECK_FALSE(bad_in.records.rules.unsupported_rules.empty());
    const std::string escaped_json = format_easyeda_inspection_json(bad_in);
    CHECK(parse_json_doc(escaped_json).kind == JsonValue::Kind::Object);

    // 3. Missing canvas, missing layers, missing shape array.
    const auto bare = read_easyeda_input(R"({"head":{"docType":"3"}})", "bare.json");
    CHECK(op_allowed(bare.board, Op::Inspect));
    CHECK_FALSE(op_allowed(bare.board, Op::Route));
    CHECK(bare.board.input->states.at(F::Units) == S::Absent);
    CHECK(bare.board.input->states.at(F::Layers) == S::Absent);
    CHECK(bare.board.input->states.at(F::Geometry) == S::Absent);
}
