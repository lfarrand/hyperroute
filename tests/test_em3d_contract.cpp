// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <string>

#include "fixtures.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/em3d_contract.hpp"
#include "kr/gui_options.hpp"
#include "kr/live_view.hpp"
#include "strict_json.hpp"

namespace {

using namespace kr;
using Json = detail::JsonValue;

// Synthetic KiCad boards use the same two copper layers and two dielectric plies.
std::string board(std::string_view copper) {
    return R"((kicad_pcb (version 20260206)
      (layers (0 "F.Cu" signal) (2 "B.Cu" power))
      (setup (stackup
        (layer "F.Cu" (type "copper") (thickness 0.0175))
        (layer "dielectric 1" (type "core") (material "FR4")
          (thickness 0.12) (epsilon_r 4.1) (loss_tangent 0.018)
          addsublayer (thickness 0.2) (epsilon_r 3.9) (loss_tangent 0))
        (layer "B.Cu" (type "copper") (thickness 0.035))))
      (footprint "Launch" (layer "F.Cu") (at 1 1)
        (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 0.4 0.2) (layers "F.Cu") (net "SIG"))
        (pad "2" smd roundrect (at 0 1) (size 0.4 0.2) (roundrect_rratio 0.25)
          (layers "F.Cu") (net "GND")))
    )" + std::string(copper) + ")";
}

Em3dCutout request() {
    Em3dCutout r;
    r.box_um = Box{0, 0, 6000, 3000};
    r.margin_um = 50;
    r.boundary_padding_um = 2000;
    r.plating_um = 21;
    r.ports.push_back({"input", {{"J1", "1"}, "F.Cu", "SIG"}, {{"J1", "2"}, "F.Cu", "GND"}});
    return r;
}

Json parse(const std::string& data) {
    Json result;
    std::string error;
    const bool ok = detail::StrictJsonParser(data).parse(result, error);
    INFO(error);
    REQUIRE(ok);
    return result;
}

Json twice(const std::string& pcb, const Em3dCutout& r) {
    const auto data = export_em3d_cutout(pcb, r);
    REQUIRE(data == export_em3d_cutout(pcb, r));
    auto root = parse(data);
    CHECK(root.obj_val.at("schema_version").int_val == 1);
    CHECK(root.obj_val.at("units").str_val == "nm");
    CHECK(root.obj_val.at("board_sha256").str_val == input_sha256(pcb));
    const auto offset = data.find("\"request\":") + 10;
    const auto bytes = data.substr(offset, data.find(",\"clip_nm\"") - offset);
    CHECK(root.obj_val.at("request_sha256").str_val == input_sha256(bytes));
    return root;
}

TEST_CASE("The layered cutout binds component nets and hashes each placement", "[927][em3d_contract]") {
    const auto pcb = board(R"(
      (segment (start -1 1) (end 1 1) (width 0.1) (layer F.Cu) (net SIG))
      (via (at 1 2) (size 0.15) (drill 0.08) (layers F.Cu B.Cu) (net GND))
      (zone (layer B.Cu) (net GND)
        (polygon (pts (xy 0 0) (xy 4 0) (xy 4 3) (xy 0 3)))
        (polygon (pts (xy 2 1) (xy 2.2 1) (xy 2.2 1.2) (xy 2 1.2)))
        (filled_polygon (layer B.Cu) (pts (xy 3 2) (xy 3 2.1) (xy 3.1 2.1)
          (xy 3.1 2) (xy 3 2) (xy 0 0) (xy 4 0) (xy 4 3) (xy 0 3) (xy 0 0))))
    )");
    auto r = request();
    layered::Instance contact{{{-5000, -5000, -20000}, {5000, 5000, 0}},
                              {900000, 1000000, 0},
                              {{layered::rectangle(-5000, -5000, 5000, 5000), -20000, 0, 5, 1, 3}}};
    r.layered_mesh = Em3dLayered{{"SIG", "GND"}, {contact, contact}};
    auto& second = r.layered_mesh->components.back();
    second.translation[0] += 200000;
    second.quarter_turns = 1;
    auto root = twice(pcb, r).obj_val;
    CHECK(root.at("cache_hits").int_val == 1);
    const auto& layered = root.at("request").obj_val.at("layered").obj_val;
    const auto& components = layered.at("components").arr_val;
    CHECK(components.at(0).obj_val.at("key_sha256").str_val ==
          components.at(1).obj_val.at("key_sha256").str_val);
    CHECK(components.at(1).obj_val.at("quarter_turns").int_val == 1);
    CHECK(layered.at("nets").arr_val.at(1).str_val == "GND");
    const auto& mesh = root.at("mesh").obj_val;
    CHECK(mesh.at("interfaces").int_val > 0);
    CHECK(mesh.at("schema").str_val == "kr.em3d.mesh");
    const auto& nodes = mesh.at("nodes").arr_val;
    int holes[2]{}, copper = 0;
    for (const auto& tet : mesh.at("tetrahedra").arr_val) {
        long long x = 0, y = 0, z = 0;
        for (int k = 0; k < 4; ++k) {
            const auto& point = nodes.at(tet.arr_val[k].int_val).arr_val;
            x += point[0].int_val;
            y += point[1].int_val;
            z += point[2].int_val;
        }
        if (z <= 4 * 337500 || z >= 4 * 372500) continue;
        if (x > 4 * 1500000 && x < 4 * 1900000 && y > 0 && y < 4 * 3000000) {
            CHECK(tet.arr_val[5].int_val == 2);
            ++copper;
        }
        auto check = [&](int i, int u, int v, int w) {
            if (x > 4 * u && x < 4 * (u + w) && y > 4 * v && y < 4 * (v + w)) {
                CHECK(tet.arr_val[5].int_val == 0);
                ++holes[i];
            }
        };
        check(0, 2000000, 1000000, 200000);
        check(1, 3000000, 2000000, 100000);
    }
    CHECK(copper > 0);
    CHECK(holes[0] > 0);
    CHECK(holes[1] > 0);
    second.translation[0] += 10;
    CHECK(parse(export_em3d_cutout(pcb, r)).obj_val.at("request_sha256").str_val !=
          root.at("request_sha256").str_val);
    second.translation = contact.translation;
    second.solids[0].material++;
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "conflicting same-priority overlapping materials or nets");
}

TEST_CASE("Layered board input rejects ambiguous geometry before export", "[927][em3d_contract]") {
    auto r = request();
    r.layered_mesh = Em3dLayered{};
    const auto pcb = board(R"(
      (footprint "H" (layer "F.Cu") (at 3 1) (property "Reference" "H1")
        (pad "" np_thru_hole oval (at 0 0 90) (size 0.3 0.2) (drill oval 0.3 0.2) (layers "*.Cu")))
    )");
    CHECK(twice(pcb, r).obj_val.at("cache_hits").int_val == 0);
    r.boundary_padding_um = 0;
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.mesh_padding");
    r.boundary_padding_um = 2000;
    CHECK_THROWS_WITH(
        export_em3d_cutout(board("(arc (start 1 1) (mid 2 0) (end 3 1) (width 0.1) (layer F.Cu) (net SIG))"),
                           r),
        "em.mesh_shape");
    CHECK_THROWS_WITH(
        export_em3d_cutout(board("(segment (start 1 1) (end 2 1) (width 0.100001) (layer F.Cu) (net SIG))"),
                           r),
        "em.mesh_off_grid");
    r.layered_mesh->names = {"SIG", "SIG"};
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.mesh_net");
    r.layered_mesh->names.clear();
    r.layered_mesh->components.push_back(
        {{{0, 0, 0}, {10, 10, 10}}, {0, 0, 0}, {{layered::rectangle(0, 0, 10, 10), 0, 10, 99, 0, 3}}});
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.mesh_binding");
    r.layered_mesh->components.back().solids[0].material = 4;
    r.layered_mesh->materials = {{2.1, 0.002}};
    auto output = twice(pcb, r);
    const auto& materials = output.obj_val.at("request").obj_val.at("layered").obj_val.at("materials");
    CHECK(materials.arr_val.at(0).obj_val.at("dk").num_val == 2.1);
    r.layered_mesh->materials[0].df = -1;
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.mesh_material");
}

TEST_CASE("The two-port line keeps the stackup, port order and exact dimensions", "[em3d_contract]") {
    const auto pcb = board(R"(
      (footprint "Launch" (layer "F.Cu") (at 5 1)
        (property "Reference" "J2")
        (pad "1" smd rect (at 0 0) (size 0.4 0.2) (layers "F.Cu") (net "SIG"))
        (pad "2" smd circle (at 0 1) (size 0.4 0.4) (layers "F.Cu") (net "GND")))
      (segment (start 1 1) (end 5 1) (width 0.123456) (layer "F.Cu") (net "SIG"))
      (segment (start -2 2) (end 7 2) (width 0.2) (layer "F.Cu") (net "GND"))
      (segment (start 7 0) (end 8 1) (width 0.1) (layer "B.Cu") (net "NOISE"))
    )");
    auto r = request();
    r.ports.push_back({"out\"\\\n", {{"J2", "1"}, "F.Cu", "SIG"}, {{"J2", "2"}, "F.Cu", "GND"}});
    const auto root = twice(pcb, r).obj_val;
    const auto& stack = root.at("stackup").arr_val;
    REQUIRE(stack.size() == 4);
    CHECK(stack[0].obj_val.at("thickness_nm").int_val == 17500);
    CHECK(stack[1].obj_val.at("height_nm").int_val == 120000);
    CHECK(stack[1].obj_val.at("dk").num_val == 4.1);
    CHECK(stack[1].obj_val.at("df").num_val == 0.018);
    CHECK(stack[2].obj_val.at("df").num_val == 0);
    CHECK(stack[3].obj_val.at("copper").str_val == "B.Cu");
    const auto& options = root.at("request").obj_val;
    const auto& ports = options.at("ports").arr_val;
    REQUIRE(ports.size() == 2);
    CHECK(ports[1].obj_val.at("name").str_val == r.ports[1].name);
    CHECK(ports[1].obj_val.at("return").obj_val.at("net").str_val == "GND");
    CHECK(ports[0].obj_val.at("signal").obj_val.at("pad").obj_val.at("ref").str_val == "J1");
    CHECK(options.at("boundary_padding_nm").int_val == 2000000);
    CHECK(root.at("geometry").arr_val.at(0).obj_val.at("width_nm").int_val == 123456);
    CHECK(root.at("clip_nm").arr_val.at(0).int_val == -50000);
    CHECK(root.at("included").arr_val.size() == 6);
    CHECK(root.at("included").arr_val.at(1).int_val == 1);
    REQUIRE(root.at("excluded").arr_val.size() == 2);
    CHECK(root.at("excluded").arr_val.at(0).int_val == 1);
    CHECK(root.at("excluded").arr_val.at(1).int_val == 2);
    CHECK(root.at("excluded_nets").arr_val.at(1).str_val == "NOISE");
    r.boundary_padding_um += 1;
    const auto changed = parse(export_em3d_cutout(pcb, r));
    CHECK(changed.obj_val.at("request_sha256").str_val != root.at("request_sha256").str_val);
}

TEST_CASE("The switch loop keeps return vias, curved copper and zone holes", "[em3d_contract]") {
    const auto pcb = board(R"(
      (arc (start 1 1) (mid 2 0) (end 3 1) (width 0.1) (layer "F.Cu") (net "SIG"))
      (via (at 1 2) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND"))
      (via (at 3 2) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND"))
      (footprint "Switch" (layer "F.Cu") (at 3 1) (property "Reference" "Q1")
        (pad "1" smd oval (at 0 0) (size 0.3 0.4) (layers "F.Cu") (net "SIG"))
        (pad "2" smd circle (at 0 1) (size 0.4 0.4) (layers "F.Cu") (net "GND")))
      (zone (layer "B.Cu") (net "GND")
        (polygon (pts (xy 0 0) (xy 4 0) (xy 4 3) (xy 0 3)))
        (polygon (pts (xy 2 1) (arc (start 2 1) (mid 2.1 1.1) (end 2 1.2)) (xy 1.8 1.1)))
        (polygon (pts (xy 2 2) (xy 2.1 2) (xy 2.1 2.1)))
        (filled_polygon (layer "B.Cu") (pts (xy 0 1.5) (xy 1.5 1.5) (xy 1.5 3) (xy 0 3)))
        (filled_polygon (layer "B.Cu") (island) (pts (xy 2.5 1.5) (xy 4 1.5) (xy 4 3) (xy 2.5 3))))
    )");
    auto r = request();
    r.box_um.reset();
    r.pads = {{"J1", "1"}, {"J1", "2"}, {"Q1", "1"}, {"Q1", "2"}};
    r.margin_um = 900;
    const auto root = twice(pcb, r).obj_val;
    const auto& items = root.at("geometry").arr_val;
    REQUIRE(items.size() == 8);
    CHECK(root.at("included").arr_val.size() == 8);
    CHECK(root.at("request").obj_val.at("plating_nm").int_val == 21000);
    CHECK(items[0].obj_val.at("mid").arr_val.at(0).int_val == 2000000);
    for (unsigned i : {1u, 2u}) {
        const auto& via = items[i].obj_val;
        CHECK(via.at("kind").str_val == "via");
        CHECK(via.at("net").str_val == "GND");
        CHECK(via.at("drill_nm").int_val == 200000);
        CHECK(via.at("layers").arr_val.at(1).str_val == "B.Cu");
    }
    const auto& zone = items.back().obj_val;
    REQUIRE(zone.at("cutouts").arr_val.size() == 2);
    const auto& arc = zone.at("cutouts").arr_val.at(0).arr_val.at(1).obj_val;
    CHECK(arc.at("mid").arr_val.at(0).int_val == 2100000);
    CHECK(zone.at("cutouts").arr_val.at(1).arr_val.size() == 3);
    REQUIRE(zone.at("fills").arr_val.size() == 2);
    CHECK(zone.at("fills").arr_val.at(1).obj_val.at("island").bool_val);
    CHECK(zone.at("fills").arr_val.at(0).obj_val.at("points").arr_val.size() == 4);
}

TEST_CASE("A connector selects the complete footprint and the edge of a return via", "[em3d_contract]") {
    const auto pcb = board(R"(
      (footprint "Socket" (layer "F.Cu") (at 1 1 90) (property "Reference" "J3")
        (pad "1" thru_hole oval (at 0 0 90) (size 1 1.5) (drill oval 0.3 0.6)
          (layers "*.Cu") (net "SIG"))
        (pad "2" thru_hole circle (at -1 0) (size 1 1) (drill 0.5) (layers "*.Cu") (net "GND")))
      (via (at 1.9 2) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND"))
    )");
    auto r = request();
    r.box_um.reset();
    r.pads = {{"J3", ""}};
    r.ports = {{"socket", {{"J3", "1"}, "B.Cu", "SIG"}, {{"J3", "2"}, "B.Cu", "GND"}}};
    auto root = twice(pcb, r).obj_val;
    CHECK(root.at("clip_nm").arr_val.at(2).int_val == 1800000);
    CHECK(root.at("included").arr_val.at(0).int_val == 0);
    CHECK(root.at("excluded").arr_val.at(0).int_val == 0);
    const auto& pad = root.at("geometry").arr_val.at(3).obj_val;
    CHECK(pad.at("drill").arr_val.at(1).int_val == 600000);
    CHECK(pad.at("rotation_deg").int_val == 90);
}

TEST_CASE("The contract refuses incomplete material and port data", "[em3d_contract]") {
    const auto pcb = board("");
    auto r = request();
    for (std::string field : {"(thickness 0.12)", "(epsilon_r 3.9)", "(loss_tangent 0)", "(thickness 0.035)"}) {
        auto incomplete = pcb;
        incomplete.erase(incomplete.find(field), field.size());
        CHECK_THROWS_WITH(export_em3d_cutout(incomplete, r), "em.stackup_missing");
    }
    auto& port = r.ports.front();
    port.return_conductor.net = " \t";
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.port_return_missing");
    port.return_conductor.net = "SIG";
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.port_return_missing");
    port.return_conductor.net = "GND";
    port.return_conductor.layer = "B.Cu";
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.port_return_missing");
    port.return_conductor.layer = "F.Cu";
    r.box_um->y1 = 1500;
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.port_return_missing");
    r.box_um->y1 = 3000;
    port.signal.pad.number = "3";
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.port_signal_missing");
    port.signal.pad.number = "1";
    r.ports.push_back(port);
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.port_invalid");
    r.ports.clear();
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.port_missing");
}

TEST_CASE("The contract refuses an invalid region or a loss of copper", "[em3d_contract]") {
    auto r = request();
    const auto pcb = board("");
    r.pads = {{"X", ""}};
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.region_invalid");
    r.box_um.reset();
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.pad_missing");
    r = request();
    r.box_um->x1 = 0;
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.region_invalid");
    r = request();
    r.boundary_padding_um = std::numeric_limits<double>::infinity();
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.dimension_invalid");
    r.boundary_padding_um = 0.0004;
    CHECK_THROWS_WITH(export_em3d_cutout(pcb, r), "em.dimension_invalid");
    r = request();
    CHECK_THROWS_WITH(export_em3d_cutout(board("(zone (layer B.Cu) (polygon (pts (xy 1 2))))"), r),
                      "em.zone_invalid");
    CHECK_THROWS_WITH(export_em3d_cutout(board("(footprint F (pad 1 smd custom (size 1 1) (layers F.Cu)))"), r),
                      "em.pad_unsupported");
    CHECK_THROWS_WITH(export_em3d_cutout(board("(via (at 1 1) (size 1) (layers F.Cu B.Cu))"), r),
                      "em.via_invalid");
    CHECK_THROWS_WITH(export_em3d_cutout(board("(via (at 1 1) (size 1) (drill 0.3) (layers F.Cu B.Cu) (padstack))"), r),
                      "em.via_unsupported");
    r.plating_um.reset();
    CHECK_THROWS_WITH(export_em3d_cutout(board("(via (at 1 1) (size 1) (drill 0.3) (layers F.Cu B.Cu))"), r),
                      "em.plating_missing");
    CHECK(parse(export_em3d_cutout(pcb, r)).obj_val.at("request").obj_val.at("plating_nm").kind == Json::Kind::Null);
}

TEST_CASE("Every copper layer must exist in the stackup", "[em3d_contract]") {
    const auto r = request();
    const auto track = board("(segment (start 1 2) (end 2 2) (width 0.2) (layer In1.Cu))");
    CHECK_THROWS_WITH(export_em3d_cutout(track, r), "em.track_invalid");
    const auto via = board("(via (at 1 2) (size 0.5) (drill 0.2) (layers F.Cu In1.Cu))");
    CHECK_THROWS_WITH(export_em3d_cutout(via, r), "em.via_invalid");
    const auto pad = board("(footprint F (pad 1 smd rect (size 1 1) (layers In1.Cu)))");
    CHECK_THROWS_WITH(export_em3d_cutout(pad, r), "em.pad_invalid");
    const auto zone = board(R"((zone (layer B.Cu) (polygon (pts (xy 1 1) (xy 1 3) (xy 3 3)))
        (filled_polygon (layer In1.Cu) (pts (xy 1 1) (xy 1 3) (xy 3 3)))))");
    CHECK_THROWS_WITH(export_em3d_cutout(zone, r), "em.zone_unsupported");
    const auto stack = board("(footprint F (pad 1 thru_hole circle (size 1 1) (layers *.Cu) (padstack)))");
    CHECK_THROWS_WITH(export_em3d_cutout(stack, r), "em.pad_unsupported");
}

TEST_CASE("Mask and silkscreen zones do not add copper", "[em3d_contract]") {
    const auto pcb = board(R"(
      (zone (layer F.Mask) (polygon (pts (xy 1 1) (xy 1 3) (xy 3 3))))
      (zone (layers F.SilkS B.SilkS) (polygon (pts (xy 1 1) (xy 1 3) (xy 3 3)))
        (filled_polygon (layer F.SilkS) (pts (xy 1 1) (xy 1 3) (xy 3 3))))
      (footprint F (zone (layer B.Mask) (polygon (pts (xy 1 1) (xy 1 3) (xy 3 3)))))
    )");
    const auto root = twice(pcb, request()).obj_val;
    CHECK(root.at("geometry").arr_val.size() == 2);
    CHECK(root.at("excluded").arr_val.empty());
    const auto unknown = board(R"((zone (layer In1.Cu) (polygon (pts (xy 1 1) (xy 1 3) (xy 3 3)))
        (filled_polygon (layer B.Cu) (pts (xy 1 1) (xy 1 3) (xy 3 3)))))");
    CHECK_THROWS_WITH(export_em3d_cutout(unknown, request()), "em.zone_unsupported");
    const auto bad_fill = board("(zone (layer F.Mask) (filled_polygon (layer In1.Cu)))");
    CHECK_THROWS_WITH(export_em3d_cutout(bad_fill, request()), "em.zone_unsupported");
    const auto footprint = board("(footprint F (zone (layers *.Cu)))");
    CHECK_THROWS_WITH(export_em3d_cutout(footprint, request()), "em.zone_unsupported");
}

TEST_CASE("Board and footprint graphics on copper prevent export", "[em3d_contract]") {
    const auto pcb = board(R"(
      (gr_line (start 1 1) (end 2 2) (layer Edge.Cuts))
      (gr_text "Label" (at 1 1) (layer F.SilkS))
      (footprint F (fp_rect (start 0 0) (end 1 1) (layer F.CrtYd)))
    )");
    CHECK(twice(pcb, request()).obj_val.at("geometry").arr_val.size() == 2);
    const auto line = board("(gr_line (start 10 10) (end 11 11) (layer F.Cu))");
    CHECK_THROWS_WITH(export_em3d_cutout(line, request()), "em.graphic_unsupported");
    const auto text = board("(footprint F (fp_text user Label (at 1 1) (layer B.Cu)))");
    CHECK_THROWS_WITH(export_em3d_cutout(text, request()), "em.graphic_unsupported");
}

TEST_CASE("The loss tangent uses one representation for both signs of zero", "[em3d_contract]") {
    auto pcb = board("");
    constexpr std::string_view field = "(loss_tangent 0)";
    pcb.replace(pcb.find(field), field.size(), "(loss_tangent -0.0)");
    const auto data = export_em3d_cutout(pcb, request());
    CHECK(data.find("\"df\":0}") != std::string::npos);
    CHECK(data.find("\"df\":-0") == std::string::npos);
}

TEST_CASE("An arc can cross the box with both ends outside or both ends inside", "[em3d_contract]") {
    const auto pcb = board(R"(
      (arc (start -1 4) (mid 3 0) (end 7 4) (width 0.1) (layer F.Cu) (net SIG))
      (arc (start 1 1) (mid 3 -1) (end 5 1) (width 0.1) (layer F.Cu) (net SIG))
      (arc (start 1 6) (mid 3 4) (end 5 6) (width 0.1) (layer F.Cu) (net GND))
    )");
    const auto root = twice(pcb, request()).obj_val;
    const auto& included = root.at("included").arr_val;
    REQUIRE(included.size() == 4);
    CHECK(included[0].int_val == 0);
    CHECK(included[1].int_val == 1);
    CHECK(included[2].int_val == 3);
    CHECK(root.at("excluded").arr_val.size() == 3);
}

namespace fs = std::filesystem;

struct CutoutFiles {
    fs::path dir = fs::temp_directory_path() / ("kr-em-" + std::to_string(std::random_device{}()));
    std::string pcb = (dir / "board.kicad_pcb").string();
    std::string spec = (dir / "request.json").string();
    std::string report = (dir / "cutout.json").string();
    std::string html = (dir / "cutout.html").string();
    std::ostringstream out, err;

    CutoutFiles() { REQUIRE(fs::create_directory(dir)); }
    ~CutoutFiles() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    int run(const std::vector<std::string>& args) {
        out.str("");
        err.str("");
        return run_cli(args, out, err);
    }
};

const std::string ports = R"("ports":[{"name":"input",
    "signal":{"pad":{"ref":"J1","number":"1"},"layer":"F.Cu","net":"SIG"},
    "return":{"pad":{"ref":"J1","number":"2"},"layer":"F.Cu","net":"GND"}}])";

TEST_CASE("EM CLI exports the contract and the same offline viewer payload twice", "[em3d_contract][cli]") {
    const auto* option = gui_find_option_by_flag("--em-cutout");
    REQUIRE(option);
    CHECK(option->type == GuiOptionType::FilePath);
    CHECK_FALSE(option->is_output_path);
    CutoutFiles f;
    const auto pcb = board(R"(
        (via (at 1 2) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND"))
        (segment (start -2 2) (end 7 2) (width 0.2) (layer "F.Cu") (net "GND"))
    )");
    std::ofstream(f.pcb, std::ios::binary) << pcb;
    std::ofstream(f.spec) << R"({"box_nm":[-0,0,6000000,3000000],"margin_nm":50000,
        "boundary_padding_nm":2000000,"plating_nm":21000,)" << ports << "}";
    const auto expected = export_em3d_cutout(pcb, request());
    const std::vector<std::string> args{"--pcb-in", f.pcb, "--em-cutout", f.spec,
                                        "--report", f.report, "--report-html", f.html};
    REQUIRE(f.run(args) == kExitOk);
    CHECK(f.out.str().empty());
    CHECK(f.err.str().empty());
    const auto html = read_file(f.html);
    CHECK(read_file(f.report) == expected);
    CHECK(html.find("id=\"em-data\">" + expected + "</script>") != std::string::npos);
    CHECK(html.find("https://") == std::string::npos);
    const auto live = LiveViewServer::index_html();
    for (const auto* token : {"em-stack", "em-outside", "data.excluded : data.included",
                              "data.stackup.map", "p.return", "ctx.clip('evenodd')"}) {
        CHECK(html.find(token) != std::string::npos);
        CHECK(live.find(token) != std::string::npos);
    }
    REQUIRE(f.run(args) == kExitOk);
    CHECK(read_file(f.report) == expected);
    CHECK(read_file(f.html) == html);
    CHECK(read_file(f.pcb) == pcb);
}

TEST_CASE("EM CLI selects a connector and quotes port text in offline HTML", "[em3d_contract][cli]") {
    CutoutFiles f;
    const auto pcb = board("");
    std::ofstream(f.pcb, std::ios::binary) << pcb;
    auto r = request();
    r.box_um.reset();
    r.pads = {{"J1", ""}};
    r.plating_um.reset();
    r.margin_um = r.boundary_padding_um = 0;
    r.ports[0].name = "</script><b>";
    auto names = ports;
    names.replace(names.find("input"), 5, r.ports[0].name);
    std::ofstream(f.spec) << R"({"pads":[{"ref":"J1"}],)" << names << "}";
    REQUIRE(f.run({"--em-cutout", f.spec, "--report-html", f.html, "--pcb-in", f.pcb}) == kExitOk);
    CHECK(f.out.str() == export_em3d_cutout(pcb, r));
    const auto html = read_file(f.html);
    CHECK(html.find(r.ports[0].name) == std::string::npos);
    CHECK(html.find(R"(\u003c/script>\u003cb>)") != std::string::npos);
}

TEST_CASE("EM CLI refuses conflicting paths and invalid requests before output", "[em3d_contract][cli]") {
    CutoutFiles f;
    const auto pcb = board("");
    std::ofstream(f.pcb, std::ios::binary) << pcb;
    std::ofstream(f.report) << "keep";
    const std::vector<std::string> args{"--pcb-in", f.pcb, "--em-cutout", f.spec};
    CHECK(f.run({"--em-cutout"}) == kExitUsage);
    CHECK(f.run({"--em-cutout", f.spec}) == kExitUsage);
    for (const auto& extra : std::vector<std::vector<std::string>>{
             {"--em-cutout", f.spec}, {"--report", f.pcb}, {"--report-html", f.spec},
             {"--output", f.report}, {"--report", f.html, "--report-html", f.html},
             {"--report", ""}, {"--report", "--pcb-in"}}) {
        auto invalid = args;
        invalid.insert(invalid.end(), extra.begin(), extra.end());
        CHECK(f.run(invalid) == kExitUsage);
        CHECK_FALSE(f.err.str().empty());
    }
    const auto refuse = [&](const std::string& bytes, const std::string& code) {
        CAPTURE(bytes);
        std::ofstream(f.spec) << bytes;
        CHECK(f.run({"--pcb-in", f.pcb, "--em-cutout", f.spec, "--report", f.report,
                     "--report-html", f.html}) == kExitError);
        CHECK(f.err.str().find(code) != std::string::npos);
        CHECK(f.out.str().empty());
        CHECK_FALSE(fs::exists(f.html));
        CHECK(read_file(f.report) == "keep");
    };
    refuse("{", "em.request_invalid");
    refuse("[]", "em.request_invalid");
    refuse(R"({"margin_mm":2})", "em.request_invalid");
    refuse(R"({"box_nm":[0,1]})", "em.region_invalid");
    refuse(R"({"pads":{}})", "em.region_invalid");
    refuse(R"({"pads":[{"ref":"J1","number":2}]})", "em.request_invalid");
    refuse(R"({"margin_nm":0.5})", "em.dimension_invalid");
    refuse(R"({"pads":[{"ref":"J1"}],"ports":[{"name":"in","signal":{"pad":{}}}]})", "em.port_return_missing");
    refuse(R"({"box_nm":[0,0,3000000,1500000],)" + ports + "}", "em.port_return_missing");
    refuse(R"({"pads":[{"ref":"J1"}]})", "em.port_missing");
    std::ofstream(f.spec) << R"({"pads":[{"ref":"J1"}],)" << ports << "}";
    const auto unwritable = (f.dir / "absent" / "report").string();
    for (const auto* option : {"--report", "--report-html"}) {
        CHECK(f.run({"--pcb-in", f.pcb, "--em-cutout", f.spec, option, unwritable}) == kExitError);
        CHECK(f.err.str().find("cannot create a temporary file") != std::string::npos);
    }
#ifdef _WIN32
    CHECK(f.run({"--pcb-in", f.pcb, "--em-cutout", f.spec, "--report", f.pcb + "."}) == kExitUsage);
#endif
    std::ofstream(f.pcb) << "(kicad_pcb)";
    refuse(R"({"pads":[{"ref":"J1"}],)" + ports + "}", "em.stackup_missing");
}

TEST_CASE("EM export leaves the default CLI session byte identical", "[em3d_contract][cli]") {
    CutoutFiles f;
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-2", "R2-1"}}};
    const auto dsn = (f.dir / "board.dsn").string(), ses = (f.dir / "board.ses").string();
    std::ofstream(dsn) << krtest::make_dsn(s);
    const std::vector<std::string> route{"--input", dsn, "--output", ses};
    REQUIRE(f.run(route) == kExitOk);
    const auto before = read_file(ses);
    REQUIRE_FALSE(before.empty());
    std::ofstream(f.pcb) << board("");
    std::ofstream(f.spec) << R"({"pads":[{"ref":"J1"}],)" << ports << "}";
    REQUIRE(f.run({"--pcb-in", f.pcb, "--em-cutout", f.spec}) == kExitOk);
    REQUIRE(f.run(route) == kExitOk);
    CHECK(read_file(ses) == before);
}

}  // namespace
