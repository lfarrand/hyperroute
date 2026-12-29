// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ipc_d356a.hpp"
#include "kr/kicad_pcb.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;
using Point = IpcD356aPoint;
using Kind = Point::Kind;

Point land(std::string net, int x, int y, int angle = 0, bool back = false) {
    return {Kind::Surface, std::move(net), "J1", "2", x * 1000LL, y * 1000LL,
            500000, 300000, 0, angle, back ? 2 : 1, back ? 1 : 2};
}

std::string change(std::string text, const std::string& before, const std::string& after) {
    const auto at = text.find(before);
    REQUIRE(at != text.npos);
    return text.replace(at, before.size(), after);
}

TEST_CASE("D356A fixed columns, inch conversion and critical header fields", "[ipc_d356a]") {
    const std::string header = "P  UNITS CUST 0\nP  VER   IPC-D-356A\nP  IMAGE PRIMARY\n";
    const std::string line = "317/CLOCK-RB6       VIA        MD0236PA00X+050250Y+017000X0630Y0000R000 S3      ";
    const auto file = header + line + "\r\n999\r\n";
    const auto result = parse_ipc_d356a(file);
    REQUIRE(result.points.size() == 1);
    const Point expected{Kind::Through, "/CLOCK-RB6", "VIA", "", 127635000, 43180000,
                         1600200, 0, 599440, 0, 0, 3};
    CHECK(result.points.front() == expected);
    CHECK_THROWS_AS(export_ipc_d356a(result), std::invalid_argument);
    const auto metric = export_ipc_d356a({2, {land("GND", 135, -24)}});
    CHECK(metric.find("327GND              J1    -2          A01X+000135Y-000024X0500Y0300R000 S2      \n")
          != metric.npos);
    CHECK_THROWS(parse_ipc_d356a(change(file, "356A", "356B")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "CUST 0", "CUST 2")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "PRIMARY", "NEGATIVE")));
    CHECK_THROWS(parse_ipc_d356a(header + file));
    CHECK_THROWS(parse_ipc_d356a(change(file, "P  UNITS CUST 0\n", "")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "999", "")));
    CHECK_THROWS(parse_ipc_d356a(file + "999\n"));
    CHECK_THROWS(parse_ipc_d356a(change(file, "D0236P", "D0236U")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "+050250", "+05A250")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "317", "357")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "R000", "R360")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "S3", "S4")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "S3", "S")));
}

TEST_CASE("D356A aliases are reversible, deterministic and collision free", "[ipc_d356a]") {
    IpcD356aNetlist input;
    for (const std::string name : {"12345678901234", "12345678901234A", "12345678901234B",
                                   "M0001", "GND return", "N/C", "data", "DATA", ""})
        input.points.push_back(land(name, 10, -20));
    const auto file = export_ipc_d356a(input);
    CHECK(file.find("32712345678901234   J1") != file.npos);
    CHECK(file.find("P  NNAMEM0001 12345678901234A") != file.npos);
    std::reverse(input.points.begin(), input.points.end());
    CHECK(file == export_ipc_d356a(input));
    std::sort(input.points.begin(), input.points.end());
    CHECK(parse_ipc_d356a(file).points == input.points);
    CHECK_THROWS(parse_ipc_d356a(change(file, "327M0001", "327M9999")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "NNAMEM0002", "NNAMEM0001")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "12345678901234B", "12345678901234A")));
    auto& p = input.points.front();
    p.net = std::string(66, 'Z');
    CHECK_NOTHROW(export_ipc_d356a(input));
    p.net += "X";
    CHECK_THROWS(export_ipc_d356a(input));
    p.net = "x\n999";
    CHECK_THROWS(export_ipc_d356a(input));
    p.net = "X";
    p.x_nm = 1000000000;
    CHECK_THROWS(export_ipc_d356a(input));
    p.x_nm = -999999000;
    CHECK_NOTHROW(export_ipc_d356a(input));
    p.pin = "12345";
    CHECK_THROWS(export_ipc_d356a(input));
}

TEST_CASE("D356A four-layer physical sites, slot, mask and via surfaces", "[ipc_d356a]") {
    auto board = read_kicad_pcb(R"pcb((kicad_pcb (version 20260206) (generator "test")
      (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
      (setup (aux_axis_origin 1 2))
      (footprint "Part" (layer "F.Cu") (at 4 5)
        (property "Reference" "U1")
        (pad "1" smd rect (at 0 0) (size 1 2) (layers "F.Cu") (net "DATA"))
        (pad "2" thru_hole circle (at 1 0) (size 1 1) (drill 0.4) (layers "*.Cu" "*.Mask"))
        (pad "" np_thru_hole oval (at 2 0) (size 4 1.5) (drill oval 4 1.5) (layers "*.Cu" "*.Mask")))
      (via blind (at 1 2) (size 0.6) (drill 0.2) (layers "F.Cu" "In1.Cu") (net "DATA"))
      (via blind (at 3 2) (size 0.6) (drill 0.2) (layers "In1.Cu" "In2.Cu") (net "DATA"))
      (via blind (at 5 2) (size 0.6) (drill 0.2) (layers "B.Cu" "In2.Cu") (net "DATA"))
      (via (at 6 2) (size 0.6) (drill 0.2) (layers "F.Cu" "B.Cu") (net "DATA"))))pcb");
    REQUIRE(board.vias.size() == 4);
    board.vias.front().protection.tent_front = ViaFeature::No;
    board.vias.back().protection.tent_back = ViaFeature::No;
    const auto file = export_ipc_d356a(board);
    CHECK(file.find("S2L01L02\n027") != file.npos);
    CHECK(file.find("S3L02L03\n307") != file.npos);
    CHECK(file.find("S3L03L04\n027") != file.npos);
    const auto result = parse_ipc_d356a(file);
    CHECK(result.copper_layers == 4);
    REQUIRE(result.points.size() == 7);
    CHECK(result.points[0].width_nm == 600000);
    CHECK(result.points[1].width_nm == 0);
    CHECK(result.points[2].access == 2);
    CHECK(result.points[3].net.empty());
    CHECK(result.points[4].mask == 1);
    CHECK(result.points[5].mask == 3);
    CHECK(result.points[5].x_nm == 3000000);
    CHECK(result.points[5].y_nm == -3000000);
    CHECK(result.points[6].drill_nm == 1500000);
    CHECK(result.points[6].width_nm == 4000000);
    CHECK(export_ipc_d356a(result) == file);
    CHECK_THROWS(parse_ipc_d356a(change(file, "027", "307")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "L02L03", "L03L02")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "L01L02", "L01L04")));
    CHECK_THROWS(parse_ipc_d356a(change(file, "L03L04", "L03L05")));
    board.footprints[0].pads[2].drill_size_um.x += 1;
    CHECK_THROWS(export_ipc_d356a(board));
}

TEST_CASE("D356A heterogeneous two by two panel and localized faults", "[ipc_d356a]") {
    const IpcD356aNetlist a{4, {land("SIG", 1000, 2000), land("GND", 2000, 2000)}};
    const Point via{Kind::ViaSpan, "DATA", "VIA", "", 3000000, 2000000, 600000, 0,
                    200000, 0, 1, 2, 1, 2};
    const IpcD356aNetlist b{4, {land("DATA", 1000, 2000, 30), via}};
    std::vector<PanelCamInstance> instances{
        {"A", a}, {"B", b, 10000000, 0, 90}, {"C", a, 0, 10000000, 180},
        {"D", b, 10000000, 10000000, 270, true}};
    Point via_b = via;
    via_b.net = "B/DATA";
    via_b.x_nm = 8000000;
    via_b.y_nm = 3000000;
    const Point via_d{Kind::ViaSpan, "D/DATA", "VIA", "", 12000000, 13000000,
                      600000, 0, 200000, 0, 2, 1, 3, 4};
    IpcD356aNetlist panel{4, {
        land("A/SIG", 1000, 2000), land("A/GND", 2000, 2000),
        land("B/DATA", 8000, 1000, 300), via_b,
        land("C/SIG", -1000, 8000, 180), land("C/GND", -2000, 8000, 180),
        land("D/DATA", 12000, 11000, 240, true), via_d}};
    auto& sites = panel.points;
    const auto ok = verify_panel_cam_equivalence(instances, parse_ipc_d356a(export_ipc_d356a(panel)));
    REQUIRE(ok.errors.empty());
    CHECK(ok.matched == 8);
    SECTION("short between boards") { sites[6].net = "B/DATA"; }
    SECTION("case-sensitive net") { sites[6].net = "D/data"; }
    SECTION("open") { sites[6].net.clear(); }
    SECTION("deleted accessible pad") { sites.erase(sites.begin() + 6); }
    SECTION("via span") { sites[7].first_layer = 2; }
    SECTION("plating") { sites[7].kind = Kind::Tooling; }
    SECTION("masked over") { sites[6].mask = 3; }
    SECTION("shifted drill") { ++sites[7].x_nm; }
    SECTION("wrong tool") { sites[7].drill_nm += 1000; }
    SECTION("flipped coordinate") { sites[6].x_nm *= -1; }
    SECTION("wrong face") { sites[6].access = 1; }
    SECTION("wrong angle") { ++sites[6].rotation; }
    SECTION("wrong transform") { instances[3].rotation = 0; }
    SECTION("bad transform") { instances[3].rotation = 45; }
    SECTION("duplicate") { sites.push_back(sites[6]); }
    SECTION("swapped nets") {
        std::swap(sites[0].net, sites[1].net);
        const auto audit = verify_panel_cam_equivalence(instances, panel);
        CHECK_FALSE(audit.equivalent());
        CHECK(audit.matched == 6);
        return;
    }
    SECTION("unaccounted coupon") {
        sites.push_back(land("A/SIG", 23000, 4000));
        CHECK_FALSE(verify_panel_cam_equivalence(instances, panel).equivalent());
        return;
    }
    const auto audit = verify_panel_cam_equivalence(instances, panel);
    CHECK_FALSE(audit.equivalent());
    CHECK(std::any_of(audit.errors.begin(), audit.errors.end(),
                      [](const auto& message) { return message.find("D:") != message.npos; }));
}

TEST_CASE("D356A ambiguous ownership and isolated repeated sites", "[ipc_d356a]") {
    const auto site = land("", 0, 0);
    const IpcD356aNetlist list{2, {site, site}};
    const PanelCamInstance a{"A", list};
    CHECK(verify_panel_cam_equivalence({a}, list).matched == 2);
    CHECK_FALSE(verify_panel_cam_equivalence({a}, {2, {site}}).equivalent());
    CHECK_FALSE(verify_panel_cam_equivalence({a, a}, list).equivalent());
    CHECK_FALSE(verify_panel_cam_equivalence({a, {"B", list}}, list).equivalent());
    CHECK_FALSE(verify_panel_cam_equivalence({}, {}).equivalent());
    CHECK_FALSE(verify_panel_cam_equivalence({a}, {4, {site}}).equivalent());
}

// Run explicitly from a directory with the two demo boards and independent
// CUST 0 exports, using the lowercase stems below and .kicad_pcb / .net.
TEST_CASE("D356A matches independent pic_programmer and StickHub site records",
          "[.ipc_d356a_live]") {
    for (const std::string stem : {"pic_programmer", "stickhub"}) {
        CAPTURE(stem);
        const auto board = read_kicad_pcb_file(stem + ".kicad_pcb");
        const auto text = export_ipc_d356a(board);
        auto actual = parse_ipc_d356a(text);
        CHECK(export_ipc_d356a(actual) == text);
        std::ifstream file(stem + ".net");
        REQUIRE(file);
        std::ostringstream buffer;
        buffer << file.rdbuf();
        const auto reference = parse_ipc_d356a(buffer.str());
        REQUIRE(reference.points.size() == (stem == "pic_programmer" ? 253u : 361u));
        REQUIRE(actual.points.size() == reference.points.size());
        // Independent nearest-grid rounding: half an inch-grid unit plus
        // half a metric-grid unit. No tolerance applies to panel comparisons.
        for (const auto& ref : reference.points) {
            CAPTURE(ref.reference, ref.pin, ref.x_nm, ref.y_nm);
            auto it = std::find_if(actual.points.begin(), actual.points.end(), [&](const Point& p) {
                return p.reference == ref.reference && p.pin == ref.pin && p.kind == ref.kind &&
                       std::abs(p.x_nm - ref.x_nm) <= 1770 && std::abs(p.y_nm - ref.y_nm) <= 1770;
            });
            REQUIRE(it != actual.points.end());
            // The independent exporter uppercases direct names and preserves
            // alias values. Keep that conversion out of the production code.
            auto oracle_name = it->net;
            if (oracle_name.size() <= 14)
                for (char& c : oracle_name)
                    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            CHECK(oracle_name == ref.net);
            CHECK(it->rotation == ref.rotation);
            CHECK(it->mask == ref.mask);
            CHECK(it->access == ref.access);
            CHECK(std::abs(it->width_nm - ref.width_nm) <= 1770);
            CHECK(std::abs(it->height_nm - ref.height_nm) <= 1770);
            CHECK(std::abs(it->drill_nm - ref.drill_nm) <= 1770);
            actual.points.erase(it);
        }
        CHECK(actual.points.empty());
    }
}

}  // namespace
