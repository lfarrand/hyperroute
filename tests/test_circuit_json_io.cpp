// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/circuit_json_io.hpp"
#include "kr/cli.hpp"
#include "kr/gui_options.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <set>

namespace {
using Json = kr::detail::JsonValue;

Json parse(const std::string& text) {
    Json result;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(result, error));
    return result;
}

const Json& row(const Json& rows, const std::string& type) {
    for (const auto& item : rows.arr_val)
        if (item.obj_val.at("type").str_val == type) return item;
    throw std::runtime_error("Missing " + type);
}

constexpr auto board = R"json([
 {"type":"pcb_board","width":40,"height":30,"center":{"x":20,"y":-15}},
 {"type":"pcb_component","id":"c","source_component_id":"s","center":{"x":15,"y":-10},"rotation":37},
 {"type":"pcb_smtpad","id":"a","pcb_component_id":"c","pcb_port_id":"pp","x":7.123456,"y":-10,
  "shape":"rotated_rect","ccw_rotation":37,"width":1.5,"height":1.2,"layer":"top"},
 {"type":"pcb_plated_hole","pcb_component_id":"c","source_port_id":"p2","x":25.678912,"y":-10,
  "outer_diameter":1.8,"hole_diameter":0.8},
 {"type":"pcb_trace","id":"r","source_trace_id":"t","route":[
   {"route_type":"wire","layer":"top","x":7.123456,"y":-10,"width":0.3,"start_pcb_port_id":"pp"},
   {"route_type":"via","from_layer":"top","to_layer":"bottom","x":16,"y":-10,"outer_diameter":0.8,"hole_diameter":0.4},
   {"route_type":"wire","layer":"bottom","x":25.678912,"y":-10,"width":0.3}]},
 {"type":"pcb_via","pcb_trace_id":"r","x":16,"y":-10,"layers":["top","bottom"],"outer_diameter":0.8,"hole_diameter":0.4},
 {"type":"pcb_silkscreen_text","text":"A \"test\"","layer":"bottom","anchor_position":{"x":16,"y":-5}},
 {"type":"pcb_copper_pour","source_net_id":"p1","layer":"top","shape":"rect",
  "center":{"x":10,"y":-11},"width":10,"height":6,"clearance":0.4},
 {"type":"source_component","id":"s","name":"J1","value":"Conn","footprint":"Header"},
 {"type":"source_trace","id":"t","connected_source_net_ids":["p1"],"connected_source_port_ids":["p1","p2"]},
 {"type":"source_net","id":"p1","name":"SIG"},
 {"type":"source_port","id":"p1","source_component_id":"s","pin_number":1},
 {"type":"source_port","id":"p2","source_component_id":"s","pin_number":2},
 {"type":"pcb_port","id":"pp","source_port_id":"p1"}
])json";
} // namespace

TEST_CASE("Circuit JSON preserves rotated pads, geometry and source connections", "[circuit_json]") {
    auto saved = kr::circuit_json_to_kicad(board);
    CHECK(parse(saved.report).obj_val.at("lossless").bool_val);
    auto root = kr::parse_kicad_sexpr(saved.data);
    REQUIRE(root.find_all("via").size() == 1);
    REQUIRE(root.find_all("segment").size() == 2);
    auto result = kr::kicad_to_circuit_json(saved.data);
    auto rows = parse(result.data);
    CHECK(row(rows, "pcb_board").obj_val.at("width").num_val == 40);
    CHECK(row(rows, "source_component").obj_val.at("name").str_val == "J1");
    CHECK(row(rows, "source_net").obj_val.at("name").str_val == "SIG");
    auto& trace = row(rows, "source_trace").obj_val;
    CHECK(trace.at("connected_source_port_ids").arr_val.size() == 2);
    auto id = trace.at("connected_source_net_ids").arr_val.at(0).str_val;
    CHECK(id == row(rows, "source_net").obj_val.at("source_net_id").str_val);
    for (auto type : {"pcb_smtpad", "pcb_plated_hole", "pcb_trace", "pcb_via", "pcb_copper_pour"})
        CHECK(row(rows, type).obj_val.at("source_net_id").str_val == id);
    auto original = parse(board);
    for (auto type : {"pcb_smtpad", "pcb_plated_hole", "pcb_via"})
        for (auto axis : {"x", "y"})
            CHECK(row(rows, type).obj_val.at(axis).num_val ==
                  Catch::Approx(row(original, type).obj_val.at(axis).num_val).margin(0.001));
    CHECK(row(rows, "pcb_smtpad").obj_val.at("ccw_rotation").num_val == 37);
    CHECK(row(rows, "pcb_copper_pour").obj_val.at("points").arr_val.size() == 4);
    CHECK(row(rows, "pcb_copper_pour").obj_val.at("clearance").num_val == 0.4);
    CHECK(row(rows, "pcb_silkscreen_text").obj_val.at("text").str_val == "A \"test\"");
    auto again = kr::parse_kicad_sexpr(kr::circuit_json_to_kicad(result.data).data);
    for (auto kind : {"segment", "via", "zone"})
        for (auto n : again.find_all(kind)) {
            REQUIRE(n->find("net"));
            CHECK(n->find("net")->atom_at(1) == "SIG");
        }
    CHECK(again.find_all("segment").size() == 2);
    CHECK(again.find_all("via").size() == 1);
    for (int i = 0; i < 2; ++i) {
        CHECK(kr::circuit_json_to_kicad(board).data == saved.data);
        CHECK(kr::kicad_to_circuit_json(saved.data).data == result.data);
        CHECK(kr::kicad_to_circuit_json(saved.data).report == result.report);
    }
}

TEST_CASE("Report every unsupported Circuit JSON element and route gap", "[circuit_json]") {
    auto result = kr::circuit_json_to_kicad(R"([
      {"type":"pcb_board","num_layers":3,"outline":[{"x":0,"y":0,"extra":true},{"x":0,"y":5},{"x":4,"y":1}]},
      {"type":"pcb_future","pcb_future_id":"future1"},{"type":"pcb_future","id":"future2"},
      {"type":"pcb_component","id":"c","center":{"x":0,"y":0}},
      {"type":"pcb_smtpad","id":"orphan"},{"type":"pcb_smtpad","id":"bad","pcb_component_id":"c"},
      {"type":"pcb_port","id":"moved","x":3,"y":3},
      {"type":"source_trace","id":"unresolved","connected_source_port_ids":["absent"]},
      {"type":"pcb_smtpad","id":"custom","pcb_port_id":"moved","shape":"custom","x":2,"y":3,"width":1,"height":2,"layer":"odd","pcb_component_id":"c"},
      {"type":"pcb_plated_hole","id":"slot","layers":["top"],"shape":"slot","x":2,"y":2,"hole_diameter":0.5,"outer_diameter":1,"pcb_component_id":"c"},
      {"type":"pcb_trace","id":"broken","route":[{"x":0,"y":0,"width":1},{"route_type":"jumper"},{"x":1,"y":1,"width":1}]},
      {"type":"pcb_trace","id":"short","route":[]},
      {"type":"pcb_trace","id":"zero","route":[{"x":1,"y":1},{"x":1,"y":1}]},
      {"type":"pcb_trace","id":"invalid","route":[{},{"x":0,"y":0}]},
      {"type":"pcb_via","id":"blind","x":1,"y":1,"layers":["top","inner1"]},
      {"type":"pcb_via","id":"duplicate","x":1,"y":1},
      {"type":"pcb_silkscreen_text","id":"label","x":2,"y":2,"text":"ABC","layer":"other","anchor_alignment":"left"},
      {"type":"pcb_copper_pour","id":"unsupported","shape":"circle"},
      {"type":"pcb_copper_pour","id":"approx","shape":"star","points":[{"x":0,"y":0},{"x":0,"y":1},{"x":1,"y":2}]},
      {"type":"source_component","id":"missing"},{"type":"source_trace","id":"dangling"}
    ])");
    auto report = parse(result.report);
    CHECK_FALSE(report.obj_val.at("lossless").bool_val);
    std::set<std::string> ids;
    auto& losses = report.obj_val.at("losses").arr_val;
    CHECK(report.obj_val.at("skipped").int_val + report.obj_val.at("approximated").int_val ==
          static_cast<long long>(losses.size()));
    for (auto& loss : losses)
        ids.insert(loss.obj_val.at("element_id").str_val);
    for (auto id : {"future1", "future2", "orphan", "bad", "custom", "slot", "broken", "short", "invalid", "blind",
                    "duplicate", "label", "unsupported", "missing", "dangling"})
        CHECK(ids.contains(id));
    CHECK(ids.contains("zero"));
    CHECK(ids.contains("moved"));
    CHECK(ids.contains("unresolved"));
    CHECK(ids.contains("approx"));
    CHECK(result.report.find("Partial plated hole span") != std::string::npos);
    CHECK(result.report.find("jumper") != std::string::npos);
    CHECK(result.data.find("(segment") == std::string::npos);
    for (auto invalid : {"[", "[]", R"([{"type":"pcb_board","id":"b"},{"type":"pcb_board","id":"b"}])",
                         R"([{"type":"pcb_board","outline":[]}])"})
        CHECK_THROWS(kr::circuit_json_to_kicad(invalid));
    CHECK_THROWS(kr::kicad_to_circuit_json("(symbol)"));
}

TEST_CASE("KiCad export keeps net namespaces and reports skipped geometry by UUID", "[circuit_json]") {
    auto result = kr::kicad_to_circuit_json(R"pcb((kicad_pcb
      (layers (0 "F.Cu" signal "front") (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (future))
      (net 1 "123")
      (gr_line (start 0 0)(end 0 20)(layer "Edge.Cuts")(stroke (width 0.05)))
      (gr_line (start 20 0)(end 20 20)(layer "Edge.Cuts"))
      (gr_line (start 0 20)(end 20 20)(layer "Edge.Cuts"))
      (gr_line (start 0 0)(end 20 0)(layer "Edge.Cuts"))
      (gr_circle (layer "Edge.Cuts")(uuid "curve"))
      (gr_poly (pts (arc))(layer "Edge.Cuts")(uuid "curved_ring"))
      (via blind (at 3 3)(size 1)(drill 0.5)(layers "F.Cu" "In1.Cu")(uuid "blind"))
      (footprint "U" (layer "B.Cu")(at 5 5 90)(property "Reference" "U1")(property "Other" "x")
        (pad "A" smd roundrect (at 1 2)(size 1 1)(layers "B.Cu")(net 1)(future_pad (uuid "nested")))
        (pad "B" smd circle (at 2 3)(size 1 1)(layers "In1.Cu")(net "123"))
        (pad "C" thru_hole oval (at 0 2)(size 2 1)(drill oval 0.5 0.8)(layers "*.Cu"))
        (pad "D" np_thru_hole circle (uuid "mechanical")))
      (segment (layer "odd")(uuid "badlayer"))
      (segment (layer "F.Cu")(start 1 1)(end 2 2)(width 0.2)(net 99))
      (zone (layer "F.Cu")(polygon)(polygon)(uuid "cutouts"))
      (zone (keepout)(uuid "keep"))
      (gr_unknown (uuid "unknown"))))pcb");
    for (auto id :
         {"curve", "curved_ring", "blind", "nested", "mechanical", "badlayer", "cutouts", "keep", "unknown"})
        CHECK(result.report.find(std::string("\"element_id\":\"") + id + "\"") != std::string::npos);
    auto rows = parse(result.data);
    CHECK(row(rows, "pcb_board").obj_val.at("num_layers").int_val == 4);
    CHECK(row(rows, "pcb_smtpad").obj_val.at("x").num_val == 7);
    CHECK(row(rows, "pcb_smtpad").obj_val.at("y").num_val == -4);
    auto back = kr::circuit_json_to_kicad(result.data);
    CHECK(back.data.find("(net \"123\")") != std::string::npos);
    CHECK(back.data.find("In1.Cu") != std::string::npos);
    CHECK(back.data.find("(zone") == std::string::npos);
    CHECK(kr::kicad_to_circuit_json("(kicad_pcb (gr_line (layer Edge.Cuts)(start 1 1)(end 2 2)))")
              .report.find("Open") != std::string::npos);
    CHECK(kr::kicad_to_circuit_json("(kicad_pcb (gr_rect (layer Edge.Cuts)(start 0 0)(end 2 2)))")
              .data.find("pcb_board") != std::string::npos);
}

TEST_CASE("Circuit JSON CLI and GUI use distinct board and report files", "[circuit_json]") {
    namespace fs = std::filesystem;
    auto folder = fs::temp_directory_path() /
                  ("kr_circuit_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(folder));
    auto src = (folder / "in.json").string(), dst = (folder / "out.json").string(),
         pcb = (folder / "board.kicad_pcb").string();
    auto report = (folder / "report.json").string();
    std::ofstream(src) << board;
    std::ostringstream out, err;
    for (const auto& args :
         std::vector<std::vector<std::string>>{{"--circuit-json-in", src, "--pcb-out", pcb},
                                               {"--report", report, "--pcb-in", pcb, "--circuit-json-out", dst}}) {
        kr::GuiOptionState state;
        std::vector<std::string> errors;
        REQUIRE(kr::gui_parse_cli_args(args, state, errors));
        CHECK(kr::gui_validate_state(state).empty());
        auto status = kr::run_cli(kr::gui_build_cli_args(state), out, err);
        INFO(err.str());
        REQUIRE(status == kr::kExitOk);
    }
    CHECK(parse(out.str()).obj_val.at("lossless").bool_val);
    CHECK(fs::file_size(report) > 0);
    CHECK(fs::file_size(dst) > 0);
    kr::GuiOptionState state;
    state.set_string("circuit_json_out", dst);
    state.set_string("report", dst);
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    CHECK(kr::run_cli({"--pcb-in", pcb, "--circuit-json-out", dst, "--report", dst}, out, err) == kr::kExitUsage);
    std::ofstream(src) << "[]";
    CHECK(kr::run_cli({"--circuit-json-in", src, "--pcb-out", pcb}, out, err) == kr::kExitError);
    fs::remove_all(folder);
}
