// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_spatial_tools.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {
using namespace kr;
using namespace kr::ai_spatial;
using Catch::Approx;
using Json = detail::JsonValue;
using Object = std::map<std::string, Json>;

Snapshot view(const Board& b) {
    return {b, input_sha256("fixture")};
}

Object read(const std::string& json, const std::string& tool) {
    INFO(json);
    Json value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(value, error));
    auto& obj = value.obj_val;
    CHECK(obj.at("schema_version").int_val == 1);
    CHECK(obj.at("board_sha256").str_val == input_sha256("fixture"));
    CHECK(obj.at("tool_name").str_val == tool);
    REQUIRE(obj.contains("status"));
    return obj;
}

Board board(std::initializer_list<std::string> names) {
    Board b;
    b.layers = {{"top"}, {"inner"}, {"bottom"}};
    for (const auto& name : names) {
        Net n;
        n.name = name;
        b.nets.push_back(n);
    }
    ViaPadstack via;
    via.diameter = 600;
    via.drill = 300;
    b.vias.push_back(via);
    return b;
}

void pad(Board& b, const std::string& ref, const std::string& pin, int net, Vec2 at, int layer = 0) {
    if (net >= 0) b.nets[net].pads.push_back(static_cast<int>(b.pads.size()));
    b.pads.push_back({ref, pin, net, at, {{layer, Shape::circle(at, 100)}}});
}

void wire(Board& b, int net, std::vector<Vec2> pts, int layer = 0) {
    b.fixed_wires.push_back({net, layer, 200, std::move(pts)});
}

Board stage(double w, double h) {
    Board b = board({"VIN", "SW", "GND"});
    pad(b, "C_in", "1", 0, {0, 0});
    pad(b, "C_in", "2", 2, {0, h});
    pad(b, "U1", "1", 0, {w, 0});
    pad(b, "U1", "2", 2, {w, h});
    pad(b, "U1", "3", 1, {w, h / 2});
    pad(b, "L1", "1", 1, {w + 2000, h / 2});
    wire(b, 0, {{w, 0}, {0, 0}});
    wire(b, 1, {{w, h / 2}, {w + 2000, h / 2}});
    wire(b, 2, {{w, h}, {0, h}});
    return b;
}
const PowerStage buck{"VIN", "SW", "GND", "C_in", "U1", "L1"};

TEST_CASE("Hot loop excludes the continuous branch and refuses broken closure", "[item757]") {
    auto b = stage(10000, 4000);
    const auto run = [&] {
        auto json = measure_switching_loop_area(view(b), buck);
        CHECK(json == measure_switching_loop_area(view(b), buck));
        return read(json, "measure_switching_loop_area");
    };
    auto result = run();
    REQUIRE(result.at("status").str_val == "Assessed");
    CHECK(std::abs(result.at("area_mm2").num_val - 40) < 1e-6);
    CHECK(result.at("perimeter_mm").num_val == 28);
    CHECK(result.at("polygon").arr_val.size() == 4);
    CHECK(result.at("analytical_estimate").obj_val.at("inductance_nh").num_val > 0);
    auto longest = result.at("offenders").arr_val.at(0).obj_val;
    CHECK(longest.at("length_mm").num_val == 10);
    CHECK(longest.at("from_ref").str_val == "U1");
    CHECK(longest.at("end").obj_val.at("x_mm").num_val == 0);
    b = stage(2000, 2000);
    CHECK(run().at("area_mm2").num_val * 10 == result.at("area_mm2").num_val);
    b.fixed_wires.pop_back();
    auto broken = run();
    CHECK(broken.at("status").str_val == "Unassessed");
    CHECK_FALSE(broken.contains("area_mm2"));
    b.fixed_wires.clear();
    CHECK(run().at("status").str_val == "Unassessed");
}

TEST_CASE("Loop follows actual T junctions, vias and a discrete low switch", "[item757]") {
    auto b = stage(10000, 4000);
    b.fixed_wires[0].pts = {{0, 0}, {5000, 0}, {5000, 500}};
    wire(b, 0, {{5000, 0}, {10000, 0}}, 2);
    b.pads[2].copper[0].layer = 2;
    b.fixed_vias.push_back({0, 0, {5000, 0}});
    b.pads[3].ref = "Q2";
    pad(b, "Q2", "2", 1, {11000, 2000});
    auto spec = buck;
    spec.low_switch = "Q2";
    auto run = [&] {
        return read(measure_switching_loop_area(view(b), spec), "measure_switching_loop_area");
    };
    CHECK(run().at("area_mm2").num_val == Approx(41));
    b.fixed_vias[0].layer_from = 0;
    b.fixed_vias[0].layer_to = 1;
    CHECK(run().at("status").str_val == "Unassessed");
    b = stage(10000, 4000);
    spec = buck;
    wire(b, 0, {{5000, -1000}, {5000, 1000}});
    wire(b, 0, {{2000, 0}, {3000, 0}});
    CHECK(run().at("area_mm2").num_val == 40);
    b.fixed_wires[0].pts = {{0, 0}, {5000, 5000}, {10000, 0}};
    CHECK(run().at("status").str_val == "Unassessed");
}

std::vector<Vec2> box(double left, double right, double bottom = -3000, double top = 3000) {
    return Shape::rect(left, bottom, right, top).pts;
}
const Reference signal{"SIG", "GND", 0, 1};

TEST_CASE("Plane union clipping finds the gap and a clear via on reference copper", "[item757]") {
    auto b = board({"SIG", "GND"});
    wire(b, 0, {{0, 0}, {10000, 0}});
    b.planes = {{1, 1, box(-1000, 3500), {}}, {1, 1, box(6500, 11000), {}}};
    b.boundaries = {box(-1000, 11000)};
    pad(b, "R1", "1", 0, {3250, -750});
    b.fixed_vias.push_back({1, 0, {3000, 750}});
    auto run = [&] {
        auto json = find_return_path_splits(view(b), signal);
        CHECK(json == find_return_path_splits(view(b), signal));
        return read(json, "find_return_path_splits").at("splits").arr_val;
    };
    auto splits = run();
    REQUIRE(splits.size() == 1);
    auto row = splits.at(0).obj_val;
    CHECK(row.at("span_mm").num_val == Approx(3));
    CHECK(row.at("midpoint").obj_val.at("x_mm").num_val == 5);
    CHECK(row.at("midpoint").obj_val.at("y_mm").num_val == 0);
    CHECK(row.at("nearest_edge").obj_val.at("x_mm").num_val == Approx(3.5));
    CHECK(row.at("estimated_detour_mm").num_val == Approx(3));
    auto via = row.at("recommended_via").obj_val;
    Vec2 p{via.at("via_x_mm").num_val * 1000, via.at("via_y_mm").num_val * 1000};
    CHECK(point_in_polygon(p, b.planes[0].outline));
    CHECK(dist_point_segment(p, {0, 0}, {10000, 0}) >= 550);
    CHECK(norm(p - b.pads[0].pos) >= 550);
    CHECK(norm(p - b.fixed_vias[0].pos) >= 750);
    b.planes.push_back({1, 1, box(3400, 6600), {}});
    CHECK(run().empty());
    b.planes.clear();
    auto open = run().at(0).obj_val;
    CHECK(open.at("span_mm").num_val == 10);
    CHECK(open.at("recommended_via").kind == Json::Kind::Null);
    CHECK(open.at("nearest_edge").kind == Json::Kind::Null);
    b.fixed_wires.clear();
    CHECK(read(find_return_path_splits(view(b), signal), "find_return_path_splits").at("status").str_val ==
          "Unassessed");
}

TEST_CASE("Windows, overlapping keepouts and diagonal crossings are clipped without sampling", "[item757]") {
    auto b = board({"SIG", "GND"});
    wire(b, 0, {{0, 0}, {10000, 10000}});
    b.planes = {{1, 1, box(-1000, 11000, -1000, 11000), {box(1000, 2000)}}};
    Keepout k;
    k.layer = 1;
    k.shape = Shape::rect(1500, 1000, 2500, 3000);
    b.keepouts.push_back(k);
    b.cutouts.push_back(Shape::circle({5000, 5000}, 500));
    b.cutouts.push_back(Shape::capsule({8000, 7900}, {8000, 8100}, 50));
    auto query = signal;
    query.via_diameter_mm = 20;
    auto result = read(find_return_path_splits(view(b), query), "find_return_path_splits");
    auto rows = result.at("splits").arr_val;
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].obj_val.at("span_mm").num_val == Approx(1.5 * std::sqrt(2.)));
    CHECK(rows[1].obj_val.at("span_mm").num_val == Approx(1));
    CHECK(rows[2].obj_val.at("span_mm").num_val == Approx(.1 * std::sqrt(2.)));
    CHECK(rows[0].obj_val.at("recommended_via").kind == Json::Kind::Null);
    query.via_diameter_mm = .5;
    auto landed =
        read(find_return_path_splits(view(b), query), "find_return_path_splits").at("splits").arr_val;
    CHECK(landed.at(0).obj_val.at("recommended_via").kind == Json::Kind::Object);
    CHECK(landed.at(2).obj_val.at("estimated_detour_mm").num_val == Approx(.1));
    query.signal_layer = 1;
    CHECK(read(find_return_path_splits(view(b), query), "find_return_path_splits").at("status").str_val ==
          "Unassessed");
}

TEST_CASE("Eight pins show escapes, nearest blocked exit and both routed bypass paths", "[item757]") {
    auto b = board({"VCC", "GND", "VDD", "IO", "OTHER"});
    pad(b, "U1", "1", 0, {0, 0});
    pad(b, "U1", "2", 1, {0, 2000});
    pad(b, "U1", "3", 2, {0, 4000});
    for (int i = 4; i <= 8; ++i) pad(b, "U1", std::to_string(i), 3, {0, i * 2000.});
    pad(b, "C1", "1", 0, {1200, 0});
    pad(b, "C1", "2", 1, {1200, 2000});
    pad(b, "C2", "1", 1, {-8500, 2000});
    pad(b, "C2", "2", 2, {-8500, 4000}, 2);
    wire(b, 0, {{0, 0}, {1200, 0}});
    wire(b, 1, {{-8500, 2000}, {0, 2000}, {1200, 2000}});
    wire(b, 2, {{0, 4000}, {-4500, 4000}});
    wire(b, 2, {{-4500, 4000}, {-8500, 4000}}, 2);
    b.fixed_vias.push_back({2, 0, {-4500, 4000}});
    b.fixed_vias.push_back({0, 0, {500, 0}});
    b.fixed_vias.push_back({0, 0, {1200, 0}});
    b.fixed_vias.push_back({3, 0, {0, 16000}});
    pad(b, "J1", "1", 4, {250, 8000});
    Fanout f{"U1", {"VCC", "VDD"}, {"GND"}};
    auto run = [&] {
        auto json = inspect_pad_fanout(view(b), f);
        CHECK(json == inspect_pad_fanout(view(b), f));
        return read(json, "inspect_pad_fanout");
    };
    auto result = run();
    const auto& pins = result.at("pins").arr_val;
    REQUIRE(pins.size() == 8);
    CHECK(pins[0].obj_val.at("state").str_val == "Escaped");
    CHECK(pins[3].obj_val.at("state").str_val == "Blocked");
    CHECK(pins[3].obj_val.at("blocker").obj_val.at("id").str_val == "J1.1");
    CHECK(pins[4].obj_val.at("state").str_val == "Unrouted");
    CHECK(pins[7].obj_val.at("state").str_val == "Escaped");
    const auto& pairs = result.at("decoupling").arr_val;
    REQUIRE(pairs.size() == 2);
    CHECK(pairs[0].obj_val.at("distance_mm").num_val == Approx(1.2));
    CHECK_FALSE(pairs[0].obj_val.at("flagged").bool_val);
    CHECK(pairs[0].obj_val.at("via_count").int_val == 0);
    CHECK(pairs[1].obj_val.at("distance_mm").num_val == Approx(8.5));
    CHECK(pairs[1].obj_val.at("flagged").bool_val);
    CHECK(pairs[1].obj_val.at("via_count").int_val == 1);
    CHECK(pairs[1].obj_val.at("analytical_estimate").obj_val.at("placement_inductance_nh").num_val > 0);
    f.threshold_mm = 8.5;
    CHECK_FALSE(run().at("decoupling").arr_val.at(1).obj_val.at("flagged").bool_val);
    b.fixed_vias.clear();
    CHECK(run().at("decoupling").arr_val.at(1).obj_val.at("status").str_val == "Unassessed");
    f.threshold_mm = -1;
    CHECK(run().at("status").str_val == "Unassessed");
    f = Fanout{"U2"};
    CHECK(run().at("status").str_val == "Unassessed");
}

TEST_CASE("Shortest routed path beats physical proximity and respects a ground T junction", "[item757]") {
    auto b = board({"VCC", "GND"});
    pad(b, "U1", "1", 0, {0, 0});
    pad(b, "U1", "2", 1, {0, 3000});
    pad(b, "C1", "1", 0, {500, 0});
    pad(b, "C1", "2", 1, {500, 3000});
    pad(b, "C2", "1", 0, {-1500, 0});
    pad(b, "C2", "2", 1, {-1500, 3000});
    wire(b, 0, {{-1500, 0}, {0, 0}, {0, -2000}, {500, -2000}, {500, 0}});
    wire(b, 1, {{-1500, 3000}, {500, 3000}});
    const auto result = read(inspect_pad_fanout(view(b), Fanout{"U1"}), "inspect_pad_fanout");
    auto pair = result.at("decoupling").arr_val.at(0).obj_val;
    CHECK(pair.at("capacitor").str_val == "C2");
    CHECK(pair.at("distance_mm").num_val == Approx(1.5));
}

TEST_CASE("Physical throat and geometric deficit give ranked unblock actions", "[item757]") {
    auto b = board({"SIG", "LEFT", "RIGHT"});
    pad(b, "U1", "1", 0, {0, 0});
    pad(b, "U2", "1", 0, {10000, 0});
    wire(b, 1, {{3000, 240}, {7500, 240}});
    wire(b, 2, {{7500, -240}, {3000, -240}});
    Connection c{0, 1, "SIG", .15, .15};
    auto run = [&] {
        auto json = explain_unrouted_bottleneck(view(b), c);
        CHECK(json == explain_unrouted_bottleneck(view(b), c));
        return read(json, "explain_unrouted_bottleneck");
    };
    auto row = run();
    CHECK(row.at("gap_mm").num_val == Approx(.28));
    CHECK(row.at("required_pitch_mm").num_val == Approx(.45));
    CHECK(row.at("deficit_mm").num_val == Approx(.17));
    CHECK(row.at("blockers").arr_val.size() == 2);
    CHECK(row.at("blockers").arr_val.at(0).obj_val.at("net").str_val == "RIGHT");
    auto actions = row.at("suggestions").arr_val;
    REQUIRE(actions.size() == 2);
    CHECK(actions.at(0).obj_val.at("action").str_val == "WidenCorridor");
    CHECK(actions.at(1).obj_val.at("action").str_val == "LayerChange");
    CHECK(actions.at(1).obj_val.at("deficit_mm").num_val == Approx(.17));
    b.fixed_wires[0].pts = {{-1000, 210}, {11000, 210}};
    b.fixed_wires[1].pts = {{-2000, -270}, {12000, -270}};
    b.planes.push_back({1, 1, box(500, 9500), {}});
    row = run();
    CHECK(row.at("gap_mm").num_val == Approx(.28));
    CHECK(row.at("blockers").arr_val.size() == 2);
    CHECK(row.at("suggestions").arr_val.at(1).obj_val.at("layer").int_val == 2);
    b.planes.clear();
    b.fixed_wires.clear();
    CHECK(run().at("suggestions").arr_val.empty());
    pad(b, "U1", "2", 2, {0, 3000});
    c.alternate_start_pad = 2;
    b.vias[0].diameter = 900;
    b.fixed_vias.push_back({1, 0, {4000, 590}});
    pad(b, "P1", "1", 2, {4000, -240});
    row = run();
    CHECK(row.at("gap_mm").num_val == Approx(.28));
    actions = row.at("suggestions").arr_val;
    REQUIRE(actions.size() == 3);
    CHECK(actions.at(1).obj_val.at("action").str_val == "ViaDownsize");
    CHECK(actions.at(1).obj_val.at("diameter_mm").num_val == Approx(.56));
    CHECK(actions.at(2).obj_val.at("action").str_val == "PinSwap");
    wire(b, 1, {{5000, 1500}});
    CHECK(run().at("suggestions").arr_val.size() == 2);
    b.fixed_wires.clear();
    b.vias[0].drill = 600;
    CHECK(run().at("suggestions").arr_val.size() == 2);
    b.fixed_vias.clear();
    CHECK(run().at("gap_mm").num_val == Approx(.28));
    b.pads.back().copper[0].shape = Shape::rect(3000, -100, 4000, 100);
    CHECK(run().at("gap_mm").num_val == 0);
    c.start_pad = -1;
    CHECK(run().at("status").str_val == "Unassessed");
    c.start_pad = 1;
    CHECK(run().at("status").str_val == "Unassessed");
}

TEST_CASE("SPICE RC slice is deterministic and exposes an unmodeled pin as a port", "[item757]") {
    auto b = board({"IN", "OUT", "GND"});
    pad(b, "R1", "1", 0, {0, 0});
    pad(b, "R1", "2", 1, {1000, 0});
    pad(b, "C1", "1", 1, {1000, 1000});
    pad(b, "C1", "2", 2, {2000, 1000});
    Slice q{{"R1"}, 1, {{"R1", 1000}, {"C1", 1e-7}}};
    auto run = [&] {
        return read(extract_subcircuit_spice_slice(view(b), q), "extract_subcircuit_spice_slice");
    };
    auto rc = run();
    CHECK(rc.at("netlist").str_val ==
          ".subckt local_slice n0 n2\nC1 n1 n2 1e-07\nR1 n0 n1 1000\n.ends local_slice\n");
    CHECK(rc.at("ports").arr_val.size() == 2);
    pad(b, "U1", "4", 1, {2000, 0});
    pad(b, "U1", "5", -1, {3000, 0});
    q.seeds = {"R1", "C1"};
    const auto text = extract_subcircuit_spice_slice(view(b), q);
    std::reverse(q.seeds.begin(), q.seeds.end());
    std::reverse(b.pads.begin(), b.pads.end());
    CHECK(text == extract_subcircuit_spice_slice(view(b), q));
    auto result = run();
    REQUIRE(result.at("stubs").arr_val.size() == 1);
    const auto stub = result.at("stubs").arr_val.at(0).obj_val;
    CHECK(stub.at("status").str_val == "unmodeled_behavioral_stub");
    CHECK(stub.at("pins").arr_val.at(0).obj_val.at("node").str_val == "n1");
    CHECK(result.at("ports").arr_val.size() == 3);
    q.max_parts = 2;
    CHECK(run().at("truncated").bool_val);
    q.hops = 3;
    CHECK(run().at("status").str_val == "Unassessed");
    q = Slice{{"X"}};
    CHECK(run().at("status").str_val == "Unassessed");
    pad(b, "X", "1", -1, {0, 0});
    CHECK(run().at("status").str_val == "Unassessed");
}

TEST_CASE("Two hops preserve polarity and keep board text out of the deck", "[item757]") {
    auto b = board({"A", "B", "C", "D\"\n.end"});
    pad(b, "V1", "2", 0, {});
    pad(b, "V1", "1", 1, {});
    pad(b, "L1", "1", 1, {});
    pad(b, "L1", "2", 2, {});
    pad(b, "D1\n.end", "1", 2, {});
    pad(b, "D1\n.end", "2", 3, {});
    Slice q{{"V1"}, 1, {{"V1", -5}, {"L1", .001}}};
    auto run = [&] {
        return read(extract_subcircuit_spice_slice(view(b), q), "extract_subcircuit_spice_slice");
    };
    CHECK(run().at("netlist").str_val.find("Dlocal") == std::string::npos);
    q.hops = 2;
    auto deck = run().at("netlist").str_val;
    CHECK(deck.find("V1 n1 n0 -5\n") != std::string::npos);
    CHECK(deck.find("L1 n1 n2 0.001\n") != std::string::npos);
    CHECK(deck.find("D_part_1 n2 n3 Dlocal\n") != std::string::npos);
    CHECK(deck.find("\n.end\n") == std::string::npos);
}
}  // namespace
