// SPDX-License-Identifier: AGPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include "exact_raster.hpp"
#include "fixtures.hpp"
#include "route_checks.hpp"
#include "test_environment.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

namespace {
using namespace kr;
using namespace kr::raster;

// Hardware runs must never pass on the strength of a CPU fallback.
void report(const char* name, const Audit& audit, std::size_t expected) {
    const auto gpu = audit.stamps + audit.zones + audit.labels + audit.distances;
    CHECK(gpu + audit.cpu_cells == expected);
    if (krtest::environment("KR_REQUIRE_METAL_RASTER")) {
        REQUIRE(gpu == expected);
        std::cout << name << " Metal cells " << gpu << '\n';
    }
    if (krtest::environment("KR_REQUIRE_CPU_RASTER")) REQUIRE(gpu == 0);
}

void compare_mask(Audit& live, Grid g, const Shape& s, Test test, double margin) {
    Audit cpu;
    cpu.request_metal = false;
    const auto reference = mask(cpu, g, s, test, margin);
    for (int y = 0; y < g.ny; ++y) {
        for (int x = 0; x < g.nx; ++x) {
            const Vec2 q{g.first.x + x*g.pitch, g.first.y + y*g.pitch};
            bool inside = false;
            if (test == Test::Ring) {
                inside = point_in_polygon(q, s.pts);
                for (const auto& h : s.holes) inside = inside && !point_in_polygon(q, h.pts);
            } else {
                const double d = dist_point_shape(q, s);
                inside = test == Test::Closed ? d <= margin : d < margin;
            }
            if ((reference[static_cast<std::size_t>(y)*g.nx + x] != 0) != inside) {
                CAPTURE(x, y, margin);
                FAIL("exact CPU predicate differs from router");
            }
        }
    }
    for (int run = 0; run < 4; ++run) REQUIRE(mask(live, g, s, test, margin) == reference);
}

TEST_CASE("integer circles keep tangent cells and all tail lengths", "[exact_raster][apple_wave]") {
    Audit cpu;
    cpu.request_metal = false;
    for (int width = 1; width <= 13; ++width) {
        const Grid grid{width, 11, {-3, -5}, 1};
        compare_mask(cpu, grid, Shape::circle({0, 0}, 4), Test::Closed, 0);
        compare_mask(cpu, grid, Shape::circle({0, 0}, 3.5), Test::Clearance, 0.5);
        compare_mask(cpu, grid, Shape::circle({0, 0}, 0), Test::Closed, 0);
    }
    Audit fallback;
    const auto point = mask(fallback, {5, 3, {0, 0}, 1}, Shape::circle({4, 1}, 0), Test::Closed);
    CHECK(point == Mask{0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0});
    const Grid wide{9, 2, {0, 0}, 100000000};
    compare_mask(cpu, wide, Shape::circle({-900000000, 0}, 1000000000), Test::Closed, 0);
}

TEST_CASE("integer raster: strict static stamp masks", "[exact_raster][grid]") {
    const Grid grid{41, 33, {-20, -16}, 1};
    Audit live;
    const Shape shapes[] = {
        Shape::circle({0, 0}, 3), Shape::circle({-20, -16}, 0),
        Shape::capsule({-17, 0}, {17, 0}, 1), Shape::capsule({20, -16}, {20, 16}, 2),
        Shape::capsule({-15, -15}, {15, 15}, 0), Shape::capsule({17, -8}, {-13, 9}, 2),
        Shape::capsule({4, 5}, {4, 5}, 3), Shape::rect(-8, -5, 8, 5),
        Shape::polygon({{-19, -12}, {19, -12}, {-18, -11.5}}),
        Shape::polygon({{-7, 5}, {-2, -8}, {0, 1}, {8, -3}, {8, 10}, {-7, 5}}),
        // A quarter-circle traced as the router's straight chords.
        Shape::polygon({{0, 0}, {10, 0}, {8, 6}, {6, 8}, {0, 10}})
    };
    for (const auto& shape : shapes)
        for (double margin : {0.5, 1.0, 2.0, 5.0})
            compare_mask(live, grid, shape, Test::Clearance, margin);
    // A rounded rectangle is the Minkowski sum of its inset rectangle and a disk.
    // Radius 3 and clearance 2. Tangent cells must remain free.
    compare_mask(live, grid, Shape::rect(-6, -3, 6, 3), Test::Clearance, 3 + 2);
    report("static", live, (std::size(shapes)*4 + 1)*41*33*4);
}

TEST_CASE("integer raster: translated coordinates and high product words", "[exact_raster][grid]") {
    Audit live;
    for (double x : {-2147483648.0, 2147483647.0, 0x1p44}) {
        compare_mask(live, {23, 17, {x, -x}, 0.5}, Shape::circle({x+4, 4-x}, 2.5), Test::Clearance, 1.5);
    }
    // Squaring this cross product wraps a 64-bit word. Include both sides of the limit.
    compare_mask(live, {23, 17, {0, 0}, 40000000},
                 Shape::capsule({-900000000, 300000000}, {920000000, 800000000}, 50000000),
                 Test::Clearance, 25000000);
    report("extremes", live, 4*23*17*4);
}

TEST_CASE("integer raster: zone edges, concavity, holes and voids", "[exact_raster][zone]") {
    Audit live;
    const Grid g{43, 29, {-2.5, -1.5}, 0.5};
    auto zone = Shape::polygon({{0, 0}, {17, 0}, {17, 12}, {10, 12}, {10, 8}, {0, 12}},
                               {{{1, 1}, {1, 4}, {5, 4}, {5, 1}}, {{11, 4}, {15, 6}, {11, 8}}});
    compare_mask(live, g, zone, Test::Ring, 0);
    std::reverse(zone.pts.begin(), zone.pts.end());
    compare_mask(live, g, zone, Test::Ring, 0);
    compare_mask(live, g, Shape::rect(0, 0, 17, 12), Test::Closed, 0);
    report("zone", live, 7*43*29*4);
}

TEST_CASE("integer raster: four-connected islands retain CPU IDs and first-largest ties", "[exact_raster][zone]") {
    Audit live;
    constexpr int nx = 67, ny = 53;
    for (int kind = 0; kind < 6; ++kind) {
        std::vector<std::uint8_t> cells(nx*ny);
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                const int i = y*nx+x;
                if (kind == 1) cells[i] = 1;
                if (kind == 2) cells[i] = (x+y)%2;
                if (kind == 3) cells[i] = (x%7 == 0 || y == ny-1) && (x < 28 || x > 33);
                if (kind == 4) cells[i] = (i*127 + (x*y)%53)%61 < 34;
            }
        if (kind == 5) {
            // Wind inward, leaving a one-cell gap between turns.
            int x = 1, y = 1, dx = 1, dy = 0;
            for (int len = ny-3; len > 0; len -= 2) {
                for (int turn = 0; turn < 2; ++turn) {
                    for (int j = 0; j < len; ++j) {
                        cells[y*nx+x] = 1;
                        x += dx;
                        y += dy;
                    }
                    const int old = dx;
                    dx = -dy;
                    dy = old;
                }
            }
            cells.back() = 1;
        }
        Audit cpu;
        cpu.request_metal = false;
        const auto ref = islands(cpu, nx, ny, cells);
        if (kind == 2) CHECK(ref.sizes.size() == nx*ny/2);
        if (kind == 5) CHECK(ref.sizes.size() == 2);
        for (int run = 0; run < 4; ++run) {
            const auto result = islands(live, nx, ny, cells);
            REQUIRE(result.ids == ref.ids);
            REQUIRE(result.sizes == ref.sizes);
            REQUIRE(result.main == ref.main);
            REQUIRE(result.count == ref.count);
        }
    }
    report("labels", live, 6*nx*ny*4);
}

TEST_CASE("integer raster: squared EDT matches brute force including infinity and wide rows", "[exact_raster]") {
    Audit live;
    std::size_t count = 0;
    for (int kind = 0; kind < 5; ++kind) {
        const int nx = kind == 4 ? 65538 : kind == 3 ? 1 : 37;
        const int ny = kind == 4 ? 1 : 23;
        const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
        std::vector<std::uint8_t> seeds(n, 0);
        if (kind == 1) {
            std::fill(seeds.begin(), seeds.end(), std::uint8_t{1});
        } else if (kind == 2) {
            for (std::size_t i = 0; i < seeds.size(); i += 47) seeds[i] = 1;
        } else if (kind >= 3 && !seeds.empty()) {
            seeds[0] = 1;
        }
        Audit cpu;
        cpu.request_metal = false;
        const auto ref = edt(cpu, nx, ny, seeds);
        if (kind == 0) CHECK(ref.back() == UINT64_MAX);
        if (kind == 4) CHECK(ref.back() == 65537ULL*65537);
        for (int run = 0; run < 4; ++run) REQUIRE(edt(live, nx, ny, seeds) == ref);
        count += seeds.size()*4;
    }
    report("edt", live, count);
}

TEST_CASE("integer raster: unsupported geometry stays on CPU and invalid grids fail closed", "[exact_raster]") {
    Audit a;
    const Grid g{3, 3, {0, 0}, 1};
    const Shape disk = Shape::circle({0, 0}, 1);
    CHECK(mask(a, g, disk, Test::Clearance, 0) == Mask(9));
    CHECK(mask(a, g, disk, Test::Clearance, 0.1)[1]);
    CHECK(mask(a, g, Shape::circle({0.1, 0}, 1), Test::Closed)[0]);
    CHECK_FALSE(mask(a, g, Shape::circle({0x1p30, 0}, 2), Test::Closed)[0]);
    CHECK(mask(a, g, disk, Test::Clearance, 0x1p30)[0]);
    CHECK(mask(a, g, Shape::polygon({{0, 0}, {1, 0}}), Test::Clearance, 1)[1]);
    CHECK_FALSE(mask(a, g, Shape::polygon({{0, 0}, {1, 0}}), Test::Ring)[0]);
    CHECK(a.cpu_cells == 54);
    CHECK_THROWS_AS(mask(a, g, disk, Test::Ring), std::invalid_argument);
    CHECK_THROWS_AS(mask(a, g, disk, Test::Clearance, -1), std::invalid_argument);
    CHECK_THROWS_AS(islands(a, 0, 1, {}), std::invalid_argument);
    CHECK_THROWS_AS(islands(a, INT32_MAX, 2, {}), std::invalid_argument);
    CHECK_THROWS_AS(islands(a, 1, 1, {}), std::invalid_argument);
    CHECK_THROWS_AS(edt(a, 2, 1, {}), std::invalid_argument);
    CHECK_THROWS_AS(cpu_islands(2, 1, {}), std::invalid_argument);
    CHECK_THROWS_AS(checked(true, false), std::logic_error);
    CHECK_THROWS_AS(canonical(std::vector<int>{1, 1}), std::logic_error);
    CHECK_THROWS_AS(canonical(std::vector<int>{-1, 0}), std::logic_error);
    const auto components = canonical(std::vector<int>{0, 0, 1, -1, 4});
    CHECK_THROWS_AS(components.check({0, 0, 1, -1, 0}, {3, 1}, 0, 4), std::logic_error);
    CHECK_THROWS_AS(components.check(components.ids, {1, 3}, 0, 4), std::logic_error);
    CHECK_THROWS_AS(components.check(components.ids, components.sizes, 1, 4), std::logic_error);
    CHECK_THROWS_AS(components.check(components.ids, components.sizes, 0, 5), std::logic_error);
    CHECK_THROWS_AS(Pages<int>().allocate(SIZE_MAX), std::bad_array_new_length);
}

TEST_CASE("integer raster: route and verify a plane with board cutouts", "[exact_raster][power_planes]") {
    krtest::BoardSpec s;
    s.comps = {{"TP1", "G1", 3000, 3000}, {"TP1", "G2", 17000, 3000},
               {"SMD1", "S1", 3000, 7000}, {"SMD1", "S2", 17000, 7000}};
    s.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {"S1-1", "S2-1"}}};
    auto b = read_dsn(krtest::make_dsn(s));
    b.cutouts.push_back(Shape::circle({10000, 4000}, 500));
    b.cutouts.push_back(Shape::rect(8000, 4000, 8500, 4500));
    Keepout wire;
    wire.kind = Keepout::Kind::Wire;
    wire.shape = Shape::capsule({12000, 1500}, {13000, 2500}, 125);
    b.keepouts.push_back(wire);
    RouterOptions opt;
    opt.grid_um = 125;
    opt.threads = 1;
    opt.plane_specs = {"GND:B.Cu"};
    auto session = [&](const RouteResult& r) {
        std::ostringstream os;
        write_ses(os, b, r, "raster", "raster.dsn");
        return os.str();
    };
    const auto original = session(route_board(b, opt));
    Audit audit;
    opt.raster_audit = &audit;
    const auto r = route_board(b, opt);
    REQUIRE(session(r) == original);
    REQUIRE(verify_routes(b, r, opt).empty());
    REQUIRE(r.connections_routed == r.connections);
    REQUIRE(krtest::copper_connected(b, r, 1));
    REQUIRE_FALSE(r.power_planes.zones.empty());
    // Also exercise the planner's non-rectangular outline on its own centred grid.
    auto plan = r.power_planes;
    auto copy = r;
    plan.zones.front().outline_dsn = {{500, 500}, {19500, 500}, {19500, 9500},
                                      {11000, 9500}, {11000, 8000}, {500, 9500}};
    const auto before = audit.zones.load();
    verify_and_stitch_power_planes(b, opt, opt, copy, plan);
    if (krtest::environment("KR_REQUIRE_METAL_RASTER")) {
        REQUIRE(audit.zones > before);
        REQUIRE(audit.stamps > 0);
        REQUIRE(audit.zones > 0);
        REQUIRE(audit.labels > 0);
        std::cout << "route stamps " << audit.stamps << " zones " << audit.zones
                  << " labels " << audit.labels << " cpu " << audit.cpu_cells << '\n';
    }
}
}  // namespace
