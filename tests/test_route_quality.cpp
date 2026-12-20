// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "route_quality.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

using namespace kr;

TEST_CASE("Quality counts turns across wires and separates classes and tree vias", "[route_quality]") {
    Board b;
    b.nets.resize(2);
    b.nets[0].name = "A";
    b.nets[0].pads = {0, 1};
    b.nets[0].class_name = "kicad_default";
    b.nets[1].name = "B";
    b.nets[1].class_name = "Clock";
    b.nets[1].pads = {2, 3, 4, 5};
    RouteResult r;
    r.nets.resize(2);
    auto& a = r.nets[0];
    a.connections_routed = 1;
    a.vias.resize(3);
    a.wires = {{0, 200, {{0, 0}, {1000, 0}, {1000, 0}}},
               {0, 200, {{2000, 400}, {1000, 400}, {1000, 0}}}};
    auto& tree = r.nets[1];
    tree.connections_routed = 3;
    tree.connections_existing = 1;
    tree.vias.resize(3);
    tree.wires = {{1, 100, {{0, 0}, {1000, 0}, {0, 1000}}}};
    const auto quality = detail::route_quality(b, r);
    const auto& q = quality.board;
    CHECK(q.connections == 3);
    CHECK(q.bends == 3);
    CHECK(q.right == 2);
    CHECK(q.acute == 1);
    CHECK(q.jogs == 1);
    CHECK(q.segments == 5);
    CHECK(q.two_pad_vias.at(3) == 1);
    CHECK(q.via_bins == std::array<int, 4>{0, 0, 2, 1});
    CHECK(quality.classes.at("Clock").acute == 1);
    const auto& def = quality.classes.at("Default");
    CHECK(def.wrong == Catch::Approx(400));
    CHECK(def.length == Catch::Approx(2400));
    CHECK(def.bus_length == 0);
    CHECK(def.pair_length == 0);
    CHECK(a.wires[0].pts.size() == 3);
    const auto json = detail::quality_json(quality);
    CHECK(json.find("\"segments_per_connection\": 1.66666666667") != std::string::npos);
    CHECK(json.find("\"bends_per_connection\": 1,") != std::string::npos);
    CHECK(json.find("\"two_pad_vias\": {\"3\": 1}") != std::string::npos);
    CHECK(json.find("\"wrong_way_share\": 0.166666666667") != std::string::npos);
    CHECK(json.find("\"bus_coherence\": null") != std::string::npos);
    CHECK(json.find("\"pair_uncoupled_mm\": null") != std::string::npos);
}

TEST_CASE("Quality ignores branch turns and checks adjacent bus order and pair overlap", "[route_quality]") {
    Board b;
    RouteResult r;
    for (const char* name : {"D[0]", "D[1]", "USB_P", "USB_N", "T", "A00", "A01", "X+", "X-"}) {
        b.nets.emplace_back().name = name;
        r.nets.emplace_back();
    }
    r.nets[0].wires = {{0, 100, {{0, 0}, {2000, 0}}}};
    r.nets[1].wires = {{0, 100, {{0, 300}, {1000, 300}}},
                       {0, 100, {{2000, -300}, {1000, -300}}}};
    r.nets[2].wires = r.nets[0].wires;
    r.nets[3].wires = {{0, 100, {{0, 300}, {800, 300}}},
                       {0, 100, {{500, 300}, {1000, 300}}},
                       {1, 100, {{1000, 300}, {2000, 300}}}};
    r.nets[4].wires = {{0, 100, {{0, 0}, {0, 500}, {0, 1000}}}, {0, 100, {{0, 500}, {500, 500}}}};
    r.nets[5].wires = {{1, 100, {{0, 1000}, {0, 0}}}};
    r.nets[6].wires = {{1, 100, {{300, 0}, {300, 1000}}}};
    r.nets[7].wires = r.nets[5].wires;
    r.nets[8].wires = {{1, 100, {{700, 0}, {700, 1000}}}};
    b.nets[0].class_name = "Bus\"A";
    const auto quality = detail::route_quality(b, r);
    const auto& q = quality.board;
    const auto json = detail::quality_json(quality);
    CHECK(json.find("\"Bus\\\"A\"") != std::string::npos);
    CHECK(json.find("\"bus_coherence\": 0.666666666667") != std::string::npos);
    CHECK(json.find("\"pair_uncoupled_mm\": 4") != std::string::npos);
    CHECK(json.find("\"bends_per_connection\": null") != std::string::npos);
    CHECK(q.bends == 0);
    CHECK(q.bus_length == Catch::Approx(6000));
    CHECK(q.bus_ordered == Catch::Approx(4000));
    CHECK(q.pair_length == Catch::Approx(6300));
    CHECK(q.pair_uncoupled == Catch::Approx(4000));
    CHECK(q.via_bins == std::array<int, 4>{});
    CHECK(detail::route_quality({}, {}).classes.empty());
}

TEST_CASE("Quality rejects non-jog collinear short spans and non-bus names", "[route_quality]") {
    Board b;
    RouteResult r;
    for (const char* name : {"0", "N1234567890", "A1]", "COL", "SKEW"}) {
        b.nets.emplace_back().name = name;
        r.nets.emplace_back();
    }
    b.nets[0].pads = {0, 1};
    r.nets[0].connections_routed = 2;
    r.nets[0].vias.resize(1);
    // Collinear short span: both outer arms align with the short segment.
    r.nets[3].wires = {{0, 100, {{-1000, 0}, {0, 0}, {100, 0}, {1100, 0}}}};
    // Short span (0,0)->(100,0) with u at +5.5 deg (> 5 deg) and v at 180+3 deg (within 5 deg).
    r.nets[4].wires = {{0, 100, {{995.396, 95.846}, {0, 0}, {100, 0}, {-898.630, -52.336}}}};
    const auto quality = detail::route_quality(b, r);
    const auto& q = quality.board;
    CHECK(q.two_pad_vias.empty());
    CHECK(q.jogs == 0);
    CHECK(q.bus_length == 0);
    CHECK(q.pair_length == 0);
}
