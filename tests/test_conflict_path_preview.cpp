// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/bus_router.hpp"
#include "kr/conflict_path_preview.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace {
using namespace kr;
using Kind = PreviewConflict;
using Preview = ConflictPathPreview;

template<class T>
concept Writable = requires { &T::apply; } || requires { &T::commit; } ||
                   requires { &T::write_to_session; } || requires { &T::write_to_board; } ||
                   requires(T& t) { t.apply(); } || requires(T& t) { t.commit(); };

static_assert(!Writable<Preview>);
static_assert(!std::is_convertible_v<Preview, RouteResult>);
static_assert(!std::is_convertible_v<Preview, KiCadEditSet>);
static_assert(!std::is_convertible_v<PreviewVertex, RoutedVia>);

Board fixture(int target_layer = 0, double length = 6000) {
    Board b;
    b.layers = {{"F.Cu"}};
    if (target_layer) b.layers = {{"F.Cu"}, {"In1.Cu", true}, {"B.Cu"}};
    b.default_width = 100;
    b.nets = {{"OPEN", {0, 1}, 0, 100, target_layer ? 0 : -1, ""},
              {"BUS", {}, 100, 100, -1, ""}};
    b.pads = {{"J1", "1", 0, {0, 0}, {{0, Shape::circle({0, 0}, 80)}}},
              {"J2", "3", 0, {length, 0}, {{target_layer, Shape::circle({length, 0}, 80)}}}};
    if (target_layer) b.vias.push_back({"TH", 400, 200, 0, 2});
    return b;
}

void barrier(Board& b, std::string name, Shape shape, int layer = 0, Keepout::Kind kind = Keepout::Kind::All) {
    Keepout k;
    k.name = std::move(name);
    k.layer = layer;
    k.kind = kind;
    k.shape = std::move(shape);
    b.keepouts.push_back(k);
}

const ConflictPathGrid straight{0, 1, {}, {}};

// Independently reconstruct the geometry in test memory only. A pre-existing
// finding must never turn into a marker on the new connection.
void check_path(const Board& b, const RouteResult& r, const Preview& p) {
    REQUIRE_FALSE(p.path.empty());
    auto copy = r;
    copy.nets.resize(b.nets.size());
    auto& n = copy.nets[0];
    for (std::size_t i = 1; i < p.path.size(); ++i) {
        const auto a = p.path[i - 1], z = p.path[i];
        if (a.layer == z.layer) n.wires.push_back({a.layer, 100, {a.position, z.position}});
        else {
            CHECK(norm(a.position - z.position) == 0);
            n.vias.push_back({0, a.position});
        }
    }
    CHECK(krtest::copper_connected(b, copy, 0));
    CHECK(verify_routes(b, copy, {}).size() == verify_routes(b, r, {}).size() + p.markers.size());
}

TEST_CASE("Conflict preview prefers one conflict to a shorter path with two", "[conflict_preview]") {
    Board b = fixture();
    barrier(b, "first", Shape::rect(1800, -500, 2200, 500));
    barrier(b, "second", Shape::rect(3800, -500, 4200, 500));
    barrier(b, "antenna", Shape::rect(2700, 1500, 3300, 2500));
    const auto direct = preview_conflict_path(b, {}, straight);
    REQUIRE(direct.markers.size() == 2);
    check_path(b, {}, direct);
    const auto p = preview_conflict_path(b, {}, {0, 1, {}, {2000}});
    check_path(b, {}, p);
    REQUIRE(p.path.size() == 4);
    CHECK(p.path[1].position.y == 2000);
    REQUIRE(p.markers.size() == 1);
    const auto& m = p.markers.front();
    CHECK(m.kind == Kind::Keepout);
    CHECK(m.object == "antenna");
    CHECK(m.id == "keepout/2");
    CHECK(m.layer == 0);
    CHECK(m.net == -1);
    CHECK(m.position.y == 2000);
    CHECK(std::abs(m.position.x - 2700) < 1e-6);
}

TEST_CASE("Conflict preview takes one longer crossing over a direct track and pad", "[conflict_preview]") {
    Board b = fixture();
    b.pads.push_back({"U3", "7", 1, {2000, 0}, {{0, Shape::circle({2000, 0}, 150)}}});
    b.nets[1].pads.push_back(2);
    RouteResult r;
    r.nets.resize(2);
    r.nets[1].wires.push_back({0, 100, {{4000, -500}, {4000, 500}}});
    r.nets[1].wires.push_back({0, 100, {{3000, 1500}, {3000, 2500}}});
    const auto direct = preview_conflict_path(b, r, straight);
    check_path(b, r, direct);
    REQUIRE(direct.markers.size() == 2);
    CHECK(direct.markers[0].object == "U3-7");
    CHECK(direct.markers[0].id == "pad/2");
    CHECK(direct.markers[0].position.x == 2000);
    CHECK(direct.markers[1].object == "BUS track 0/0");
    CHECK(direct.markers[1].position.x == 4000);
    for (int threads : {1, 4, 8, 1}) {
        RouterOptions options;
        options.threads = threads;
        const auto detour = preview_conflict_path(b, r, {0, 1, {}, {2000}}, options);
        check_path(b, r, detour);
        REQUIRE(detour.path.size() == 4);
        REQUIRE(detour.markers.size() == 1);
        const auto& m = detour.markers[0];
        CHECK(m.object == "BUS track 1/0");
        CHECK(m.net == 1);
        CHECK(m.kind == Kind::Short);
        CHECK(m.position.x == 3000);
        CHECK(m.position.y == 2000);
    }
}

TEST_CASE("Conflict preview names each pin and distinguishes a short from a clearance", "[conflict_preview]") {
    Board b = fixture();
    b.pads.push_back({"U5", "1", 1, {2500, 0}, {{0, Shape::circle({2500, 0}, 150)}}});
    b.pads.push_back({"U5", "2", 1, {3700, 240}, {{0, Shape::circle({3700, 240}, 150)}}});
    const auto p = preview_conflict_path(b, {}, {0, 1, {2000, 2500, 2600, 3500, 4000}, {}});
    check_path(b, {}, p);
    REQUIRE(p.path.size() == 2);
    REQUIRE(p.markers.size() == 2);
    for (const auto& m : p.markers) {
        CHECK(m.net == 1);
        CHECK(m.layer == 0);
        CHECK(m.position.y == 0);
        const bool shorted = m.kind == Kind::Short;
        CHECK(m.object == (shorted ? "U5-1" : "U5-2"));
        CHECK(m.id == (shorted ? "pad/2" : "pad/3"));
        CHECK(m.position.x == (shorted ? 2500 : 3700));
        if (!shorted) CHECK(m.kind == Kind::Clearance);
    }
}

TEST_CASE("Conflict preview breaks equal ties by node and uses 45 degree runs", "[conflict_preview]") {
    Board b = fixture();
    barrier(b, "", Shape::circle({3000, 0}, 250));
    const auto blocked = preview_conflict_path(b, {}, straight);
    REQUIRE(blocked.markers.size() == 1);
    CHECK(blocked.markers[0].object == "keepout 0");
    for (const auto& rows : {std::vector<double>{1000, -1000, 1000}, std::vector<double>{-1000, 1000}}) {
        const auto p = preview_conflict_path(b, {}, {0, 1, {5000, 1000}, rows});
        check_path(b, {}, p);
        REQUIRE(p.path.size() == 4);
        CHECK(p.markers.empty());
        CHECK(p.path[1].position.x == 1000);
        CHECK(p.path[1].position.y == -1000);
        CHECK(p.path[2].position.x == 5000);
    }
}

TEST_CASE("Conflict preview keeps board and session bytes intact with routed blockers", "[conflict_preview]") {
    Board b = fixture(2);
    RouteResult r;
    r.nets.resize(2);
    r.nets[1].wires.push_back({0, 100, {{3000, -1000}, {3000, 1000}}});
    // Keep the layer change at J2. The only other site costs two findings.
    barrier(b, "hole A", Shape::circle({0, 0}, 100), 1, Keepout::Kind::Via);
    barrier(b, "hole B", Shape::circle({0, 0}, 150), 1, Keepout::Kind::Via);
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator pcbnew)
        (layers (0 "F.Cu" signal) (1 "In1.Cu" power) (31 "B.Cu" signal)) (net 1 "OPEN") (net 2 "BUS")))");
    auto ses = [&] {
        std::ostringstream os;
        write_ses(os, b, r, "out.ses", "input.dsn");
        return os.str();
    };
    const auto session = ses();
    const auto native = write_routed_kicad_pcb(b, r, pcb);
    REQUIRE(session.find("BUS") != std::string::npos);
    REQUIRE(native.find("(segment") != std::string::npos);
    const auto p = preview_conflict_path(b, r, straight);
    check_path(b, r, p);
    REQUIRE(p.path.size() == 3);
    CHECK(p.path.back().layer == 2);
    REQUIRE(p.markers.size() == 1);
    CHECK(p.markers[0].object == "BUS track 0/0");
    CHECK(p.markers[0].kind == Kind::Short);
    CHECK(p.markers[0].position.x == 3000);
    CHECK(p.markers[0].position.y == 0);
    CHECK_FALSE(krtest::copper_connected(b, r, 0));
    CHECK(ses() == session);
    CHECK(write_routed_kicad_pcb(b, r, pcb) == native);
}

TEST_CASE("Conflict preview marks a through via at the actual inner layer", "[conflict_preview]") {
    Board b = fixture(2, 0);
    RouteResult r;
    r.nets.resize(2);
    SECTION("via-only keepout on an intermediate plane") {
        barrier(b, "plane window", Shape::circle({0, 0}, 300), 1, Keepout::Kind::Via);
        const auto p = preview_conflict_path(b, r, straight);
        check_path(b, r, p);
        REQUIRE(p.path.size() == 2);
        CHECK(p.path[0].layer == 0);
        CHECK(p.path[1].layer == 2);
        REQUIRE(p.markers.size() == 1);
        CHECK(p.markers[0].layer == 1);
        CHECK(p.markers[0].object == "plane window");
        CHECK(p.markers[0].kind == Kind::Keepout);
        CHECK(norm(p.markers[0].position) == 0);
    }
    SECTION("routed inner track, including an unrelated old finding") {
        r.nets[1].wires.push_back({1, 100, {{-1500, 0}, {1500, 0}}});
        barrier(b, "old", Shape::circle({1250, 0}, 100), 1);
        REQUIRE(verify_routes(b, r, {}).size() == 1);
        const auto p = preview_conflict_path(b, r, straight);
        check_path(b, r, p);
        REQUIRE(p.markers.size() == 1);
        CHECK(p.markers[0].kind == Kind::Hole);
        CHECK(p.markers[0].layer == 1);
        CHECK(p.markers[0].object == "BUS track 0/0");
    }
    SECTION("another via, with hole clearance taking precedence") {
        r.nets[1].vias.push_back({0, {0, 0}});
        const auto p = preview_conflict_path(b, r, straight);
        check_path(b, r, p);
        REQUIRE(p.markers.size() == 1);
        CHECK(p.markers[0].object == "BUS via 0");
        CHECK(p.markers[0].kind == Kind::Hole);
    }
    SECTION("a clear alternative on the same grid") {
        r.nets[1].vias.push_back({0, {420, 0}});
        const auto p = preview_conflict_path(b, r, {0, 1, {-1500}, {}});
        check_path(b, r, p);
        REQUIRE(p.path.size() == 4);
        CHECK(p.markers.empty());
        CHECK(p.path[1].position.x == -1500);
    }
}

TEST_CASE("Conflict preview prices conflicts between its own vias", "[conflict_preview]") {
    Board b = fixture(2, 400);
    b.pads[1].copper[0].layer = 0;
    barrier(b, "A", Shape::circle({170, 0}, 10), 0, Keepout::Kind::Wire);
    barrier(b, "B", Shape::circle({230, 0}, 10), 0, Keepout::Kind::Wire);
    const auto p = preview_conflict_path(b, {}, straight);
    check_path(b, {}, p);
    REQUIRE(p.path.size() == 4);
    CHECK(p.path[1].layer == 2);
    REQUIRE(p.markers.size() == 1);
    CHECK(p.markers[0].kind == Kind::Hole);
    CHECK(p.markers[0].position.x == 400);
    b.keepouts.pop_back();
    const auto tied = preview_conflict_path(b, {}, straight);
    check_path(b, {}, tied);
    REQUIRE(tied.path.size() == 2);
    REQUIRE(tied.markers.size() == 1);
    CHECK(tied.markers[0].object == "A");
}

TEST_CASE("Conflict preview excludes removed copper and names the remaining obstacles", "[conflict_preview]") {
    Board b = fixture();
    b.fixed_wires.push_back({1, 0, 100, {{2500, -500}, {2500, 500}}});
    const auto p = preview_conflict_path(b, {}, straight);
    check_path(b, {}, p);
    REQUIRE(p.markers.size() == 1);
    CHECK(p.markers[0].object.starts_with("BUS fixed_copper"));
    RouteResult r;
    r.fixed_wire_removed = {true};
    CHECK(preview_conflict_path(b, r, straight).markers.empty());
    b.boundaries = {{{-1000, -1000}, {5000, -1000}, {5000, 1000}, {-1000, 1000}}};
    const auto outside = preview_conflict_path(b, r, straight);
    check_path(b, r, outside);
    REQUIRE(outside.markers.size() == 2);
    for (const auto& m : outside.markers) CHECK(m.kind == Kind::Edge);
}

TEST_CASE("Conflict preview preserves duplicate names and verifier margins", "[conflict_preview]") {
    Board b = fixture();
    barrier(b, "window", Shape::circle({500, 0}, 50));
    barrier(b, "window", Shape::circle({1500, 0}, 50));
    b.pad_clearances.push_back({"pad-uuid", 1, 200, {{0, Shape::circle({4500, 250}, 50)}}, {}});
    RouteResult r;
    r.nets.resize(2);
    r.nets[0].wires.push_back({0, 100, {{0, 0}, {100, 0}}});
    r.nets[1].wires.push_back({0, 100, {{2700, 200}, {3200, 200}}});
    r.nets[1].wires.push_back({0, 100, {{3600, 201}, {3900, 201}}});
    const auto p = preview_conflict_path(b, r, straight);
    check_path(b, r, p);
    REQUIRE(p.markers.size() == 4);
    std::set<std::string> ids;
    for (const auto& m : p.markers) {
        ids.insert(m.id);
        if (m.object != "window") CHECK(m.kind == Kind::Clearance);
    }
    CHECK(ids == std::set<std::string>{"keepout/0", "keepout/1", "pad-uuid", "BUS track 0/0"});
}

TEST_CASE("Conflict preview rejects ambiguous inputs and unavailable transitions", "[conflict_preview]") {
    Board b = fixture(2);
    RouterOptions o;
    o.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, "OPEN", {"F.Cu"}});
    CHECK(preview_conflict_path(b, {}, straight, o).path.empty());
    b.nets[0].via = -1;
    CHECK(preview_conflict_path(b, {}, straight).path.empty());
    CHECK_THROWS_AS(preview_conflict_path(b, {}, {0, 0, {}, {}}), std::invalid_argument);
    CHECK_THROWS_AS(preview_conflict_path(b, {}, {-1, 1, {}, {}}), std::invalid_argument);
    CHECK_THROWS_AS(preview_conflict_path(b, {}, {0, 1, {std::numeric_limits<double>::infinity()}, {}}),
                    std::invalid_argument);
    RouteResult r;
    r.nets.resize(2);
    r.nets[1].arcs.emplace_back();
    CHECK_THROWS_AS(preview_conflict_path(b, r, straight), std::invalid_argument);
    b.nets[0].via = 4;
    CHECK_THROWS_AS(preview_conflict_path(b, {}, straight), std::invalid_argument);
    b.nets[0].via = 0;
    b.vias[0].bot = 1;
    CHECK_THROWS_AS(preview_conflict_path(b, {}, straight), std::invalid_argument);
    b.vias[0].bot = 2;
    b.vias[0].layer_from = 0;
    b.vias[0].layer_to = 1;
    CHECK_THROWS_AS(preview_conflict_path(b, {}, straight), std::invalid_argument);
    b.pads[1].net = 1;
    CHECK_THROWS_AS(preview_conflict_path(b, {}, straight), std::invalid_argument);
}

}  // namespace
