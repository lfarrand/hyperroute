// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_layered_mesher.hpp"
#include "kr/package_codesign.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

namespace {
using namespace kr::layered;

void check_faces(const Mesh &mesh) {
    std::map<std::array<int, 3>, int> faces;
    for (const auto &t : mesh.elements) {
        for (int k = 0; k < 4; ++k) {
            std::array<int, 3> face{t.nodes[k], t.nodes[(k + 1) % 4], t.nodes[(k + 2) % 4]};
            std::sort(face.begin(), face.end());
            ++faces[face];
        }
    }
    for (auto face : mesh.exterior) {
        std::sort(face.begin(), face.end());
        ++faces.at(face);
    }
    CHECK(std::all_of(faces.begin(), faces.end(), [](const auto &f) { return f.second == 2; }));
}

TEST_CASE("Clipping keeps exact vertices and rejects a fractional station", "[927][layered]") {
    auto poly = rectangle(-5, -2, 5, 2);
    poly.push_back(poly.front());
    CHECK(clip(poly, {-5, -2}, {5, 2}) == rectangle(-5, -2, 5, 2));
    CHECK(clip(poly, {6, 0}, {8, 4}).empty());
    CHECK(clip(poly, {5, 0}, {8, 4}).empty());
    CHECK_THROWS_WITH(clip({{-1, 0}, {1, 1}, {1, 3}}, {0, 0}, {5, 5}), "off-lattice planar subdivision");
}

TEST_CASE("One nm zone cuts survive extrusion at large coordinates", "[927][layered]") {
    constexpr Nm x = 90000000000LL;
    auto plane = rectangle(x, 0, x + 100, 100);
    auto slot = rectangle(x + 3, 5, x + 4, 97);
    Assembly a{{{x, 0, 0}, {x + 100, 100, 3}}, 1, {{plane, 0, 3, 2, 1, 0}}, {}};
    a.solids[0].cutouts = {slot};
    a.sheets.push_back({{x + 1, 2, 1}, {x + 90, 99, 1}});
    auto mesh = assemble(a);
    check_faces(mesh);
    Nm volume6 = 0;
    for (const auto &t : mesh.elements) {
        if (t.net)
            continue;
        auto d = [&](int i, int j) { return mesh.nodes[t.nodes[i]][j] - mesh.nodes[t.nodes[0]][j]; };
        Nm det = 0;
        for (int k = 0; k < 3; ++k) {
            int u = (k + 1) % 3, v = (k + 2) % 3;
            det += d(1, k) * (d(2, u) * d(3, v) - d(2, v) * d(3, u));
        }
        REQUIRE(det > 0);
        volume6 += det;
    }
    CHECK(volume6 == 6 * 92 * 3);
    a.solids[0].cutouts.clear();
    a.solids.push_back({slot, 0, 3, 1, 0, 1, true});
    CHECK(assemble(a).antipads == 1);
    a.solids.push_back({rectangle(x + 3, 6, x + 4, 7), 1, 2, 2, 1, 2});
    CHECK_THROWS_WITH(assemble(a), "dropped antipad");
}

TEST_CASE("A rotated child reuses the local mesh with different board cuts", "[927][layered]") {
    Instance pin{{{-20, -10, 0}, {20, 10, 10}}, {0, 0, 0}, {{rectangle(-17, -8, 6, 7), 0, 10, 4, 1, 5}}};
    Instance part{{{-30, -30, 0}, {30, 30, 20}}, {50, 50, 5}, {}, 0, 0, {pin}};
    Assembly a{{{0, 0, 0}, {250, 120, 40}}, 1, {}, {part}};
    part.translation = {170, 60, 10};
    part.net_offset = 2;
    part.quarter_turns = 1;
    a.instances.push_back(part);
    a.solids.push_back({rectangle(40, 40, 45, 60), 0, 3, 2, 0, 0});
    auto m = assemble(a, 2);
    check_faces(m);
    REQUIRE(m.hits == 2);
    CHECK(m.instance_keys.at(1) == m.instance_keys.at(3));
    CHECK(m.json() == assemble(a).json());
    std::set<XYZ> corners;
    for (auto &t : m.elements)
        if (t.net == 3)
            for (auto n : t.nodes)
                corners.insert(m.nodes[n]);
    CHECK(corners.contains({163, 43, 10}));
    CHECK(corners.contains({178, 66, 20}));
    auto cold = a;
    cold.instances[1].children[0].solids[0].priority++;
    auto other = assemble(cold);
    CHECK(other.hits == 1);
    CHECK(other.msh() == m.msh());
    CHECK(other.json() == m.json());
    std::reverse(a.instances.begin(), a.instances.end());
    CHECK(assemble(a).json() == m.json());
    a.instances[0].children[0].translation[1] = 21;
    CHECK_THROWS_WITH(assemble(a), "instance outside domain");
    a.instances[0].quarter_turns = 4;
    CHECK_THROWS_WITH(assemble(a), "invalid instance transform");
}

TEST_CASE("A third material cannot hide an overlap between two envelopes", "[927][layered]") {
    Instance part{{{0, 0, 0}, {20, 20, 20}}, {0, 0, 0}, {{rectangle(0, 0, 20, 20), 0, 20, 3, 0, 2}}};
    Assembly a{{{0, 0, 0}, {40, 40, 40}}, 1, {{rectangle(0, 0, 40, 40), 0, 40, 4, 0, 9}}, {part, part}};
    a.instances[1].translation = {19, 19, 19};
    a.instances[1].solids[0].material = 5;
    for (int i = 0; i < 2; ++i) {
        CHECK_THROWS_WITH(assemble(a), "conflicting same-priority overlapping materials or nets");
        std::reverse(a.instances.begin(), a.instances.end());
    }
    a.instances[1].translation[2] = 20;
    CHECK(assemble(a).interfaces == 0);
}

TEST_CASE("Four swept item 669 wires connect balls to separate lands", "[927][layered]") {
    Assembly a{{{0, 0, 0}, {600000, 1600000, 400000}}, 1, {}, {}};
    for (int i = 0; i < 4; ++i) {
        Nm y = 150000 + i * 400000;
        kr::package::Wire wire{"pad", {{.1, 0, 0}, {.25, .04, .12}, {.4, .04, .12}, {.5, 0, 0}}, 0, 0, 0, 0};
        auto parts = package_wire(wire, {0, y, 250000}, 30000, 4, i + 1, 5);
        auto solder = ball({100000, y, 320000}, 40000, 3, 3, i + 1, 4);
        a.solids.insert(a.solids.end(), parts.begin(), parts.end());
        a.solids.insert(a.solids.end(), solder.begin(), solder.end());
        a.solids.push_back({rectangle(450000, y - 50000, 550000, y + 50000), 280000, 310000, 2, i + 1, 1});
    }
    auto m = assemble(a);
    check_faces(m);
    std::map<int, std::set<int>> nets;
    for (auto &e : m.elements)
        if (e.net)
            nets[e.net].insert(e.material);
    REQUIRE(nets.size() == 4);
    for (const auto &[id, materials] : nets)
        CHECK(materials == std::set<int>{2, 3, 4});
    a.solids.back().bottom++;
    CHECK_THROWS_WITH(assemble(a), "conductor open");
}
} // namespace
