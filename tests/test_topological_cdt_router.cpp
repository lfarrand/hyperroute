// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/topological_cdt_router.hpp"

#include "kr/exact_geometry.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

namespace {
using namespace kr;

Board field(int count, int rows, double offset, double bottom = 0) {
    Board b;
    b.resolution_value = 1000;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, bottom}, {20000, bottom}, {20000, 10000}, {0, 10000}}};
    b.vias.push_back({"through", 600, 300});
    b.default_width = b.default_clearance = 200;
    for (int i = 0; i < count; ++i) {
        Net n;
        n.name = "D" + std::to_string(i);
        n.width = n.clearance = 200;
        n.via = 0;
        for (double x : {2000, 18000}) {
            Vec2 p{x, 5000 + (i - (count - 1) * 0.5) * 800};
            n.pads.push_back(static_cast<int>(b.pads.size()));
            b.pads.push_back({x == 2000 ? "J1" : "J2", std::to_string(i + 1), i, p, {{0, Shape::circle(p, 200)}}});
        }
        b.nets.push_back(n);
    }
    for (int c = 0; c < 3; ++c) {
        for (int j = 0; j < rows; ++j) {
            Vec2 p{9000.0 + c * 1000, 5000 + offset + (j - (rows - 1) * 0.5) * 1000};
            if (j == 0 && p.y < 850) p.y = 850;
            b.pads.push_back({"U1", std::to_string(c * rows + j + 1), -1, p, {{0, Shape::circle(p, 300)}}});
        }
    }
    return b;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "cdt", "cdt.dsn");
    return os.str();
}

std::string native(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    os << "(kicad_pcb (version " << kMaxSupportedKiCadPcbVersion << R"()
(generator "pcbnew")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
(gr_rect (start 0 )" << b.boundaries[0][0].y / 1000 << R"() (end 20 10) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)";
    int id = 0;
    for (const auto& net : b.nets) os << "(net " << ++id << " \"" << net.name << "\")\n";
    for (auto ref : {"J1", "J2", "U1"}) {
        os << "(footprint \"Array\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"" << ref
           << "\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n";
        for (const auto& p : b.pads) {
            if (p.ref != ref) continue;
            double d = p.copper.front().shape.r / 500;
            os << "(pad \"" << p.pin << "\" smd circle (at " << p.pos.x / 1000 << " " << p.pos.y / 1000
               << ") (size " << d << " " << d << ") (layers \"F.Cu\")";
            if (p.net >= 0) os << " (net " << p.net + 1 << " \"" << b.nets[p.net].name << "\")";
            os << ")\n";
        }
        os << ")\n";
    }
    os << ")";
    auto pcb = read_kicad_pcb(os.str());
    KiCadEditSet edits;
    for (std::size_t i = 0; i < r.nets.size(); ++i) {
        auto fill = [&](KiCadSegment& s, int layer, double width, Vec2 a, Vec2 z) {
            s.layer = b.layers[layer].name;
            s.net_name = b.nets[i].name;
            s.net_id = pcb.find_net(s.net_name)->id;
            s.width_um = width;
            s.start_um = a;
            s.end_um = z;
        };
        for (const auto& w : r.nets[i].wires)
            for (std::size_t j = 1; j < w.pts.size(); ++j)
                fill(edits.add_segments.emplace_back(), w.layer, w.width, w.pts[j - 1], w.pts[j]);
        for (const auto& a : r.nets[i].arcs) {
            auto& arc = edits.add_arcs.emplace_back();
            fill(arc, a.layer, a.width, a.start, a.end);
            arc.mid_um = a.mid;
        }
    }
    return pcb.write_with_edits(edits);
}

void check_bends(const NetRoute& n) {
    REQUIRE_FALSE(n.arcs.empty());
    REQUIRE(n.arcs.size() == 4 * (n.wires.size() - 1));
    auto direction = [](Vec2 v) { return v * (1 / norm(v)); };
    for (std::size_t j = 0; j + 1 < n.wires.size(); ++j) {
        auto& line = n.wires[j].pts;
        Vec2 prev = direction(line.back() - line.front());
        Vec2 end = line.back();
        double curvature[4]{};
        for (std::size_t k = 0; k < 4; ++k) {
            const auto& arc = n.arcs[4 * j + k];
            CHECK(norm(arc.start - end) == 0);
            Vec2 u = arc.mid - arc.start, v = arc.end - arc.mid;
            Vec2 chord = direction(u + v);
            auto reflect = [&](Vec2 axis) { return axis * (2 * dot(axis, chord)) - chord; };
            CHECK(norm(prev - reflect(direction(u))) < 0.0002);
            prev = reflect(direction(v));
            end = arc.end;
            curvature[k] = 2 * cross(u, v) / (norm(u) * norm(v) * norm(u + v));
        }
        auto& next = n.wires[j + 1].pts;
        CHECK(norm(end - next.front()) == 0);
        CHECK(norm(prev - direction(next.back() - next.front())) < 0.0002);
        CHECK(std::abs(curvature[1] / curvature[0] - 3) < 0.1);
        CHECK(std::abs(curvature[2] / curvature[3] - 3) < 0.1);
    }
}
}  // namespace

TEST_CASE("CDT predicates keep a cocircular diagonal and handle extreme coordinates", "[cdt969]") {
    using namespace kr::exact;
    constexpr auto lo = std::numeric_limits<std::int64_t>::min();
    constexpr auto hi = std::numeric_limits<std::int64_t>::max();
    CHECK(incircle({lo, lo}, {hi, lo}, {hi, hi}, {lo, hi}) == 0);
    CHECK(incircle({lo, lo}, {hi, lo}, {hi, hi}, {lo + 1, hi}) == 1);
    CHECK(incircle({0, 0}, {2, 0}, {2, 2}, {0, 3}) == -1);
}

TEST_CASE("CDT rejects a cut one nm short before fitting copper", "[cdt969]") {
    const Board b = field(1, 9, -219.999);
    RouterOptions opt;
    auto r = route_board(b, opt);
    auto before = session(b, r);
    CHECK(route_topological_cdt(b, r, opt, {0}).triangles == 0);
    opt.topological_cdt = true;
    auto stats = route_topological_cdt(b, r, opt, {0});
    CHECK(stats.triangles > 0);
    CHECK(stats.constraints > 4);
    CHECK(stats.rounds > 1);
    CHECK(stats.full_cuts > 0);
    CHECK(stats.realizations == 0);
    CHECK(session(b, r) == before);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0));
}

TEST_CASE("CDT closes the pin field without vias and relaxes shared bus cuts", "[cdt969]") {
    for (bool bus : {false, true}) {
        CAPTURE(bus);
        Board b = bus ? field(2, 8, -210, 200) : field(1, 9, -240);
        RouterOptions opt;
        opt.threads = 1;
        const auto baseline = route_board(b, opt);
        REQUIRE_FALSE(opt.topological_cdt);
        std::size_t vias = 0;
        for (const auto& n : baseline.nets) vias += n.vias.size();
        REQUIRE(vias == 2);
        opt.topological_cdt = true;
        auto r = baseline;
        auto stats = route_topological_cdt(b, r, opt, {0, 1});
        REQUIRE(stats.accepted == b.nets.size());
        if (bus) CHECK(stats.shared_cuts >= 2);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(r.connections_routed == r.connections);
        for (std::size_t i = 0; i < r.nets.size(); ++i) {
            REQUIRE(krtest::copper_connected(b, r, static_cast<int>(i)));
            CHECK(r.nets[i].vias.empty());
            check_bends(r.nets[i]);
        }
        auto pcb = native(b, r);
        REQUIRE(read_kicad_pcb(pcb).arcs.size() == stats.arcs);
        if (const char* dir = std::getenv("KR_CDT_FIXTURES")) {
            const auto root = std::filesystem::path(dir);
            std::ofstream(root / (bus ? "bus.kicad_pcb" : "field.kicad_pcb"), std::ios::binary) << pcb;
            std::ofstream(root / (bus ? "bus-bare.kicad_pcb" : "field-bare.kicad_pcb"), std::ios::binary) << native(b, {});
        }
        for (int threads : {1, 4}) {
            opt.threads = threads;
            for (int repeat = 0; repeat < 3; ++repeat) {
                auto routed = route_board(b, opt);
                CHECK(session(b, routed) == session(b, r));
                CHECK(native(b, routed) == pcb);
            }
        }
        opt.topological_cdt = false;
        CHECK(session(b, route_board(b, opt)) == session(b, baseline));
    }
}

TEST_CASE("CDT rejects a two-lane bundle before the single-lane retry", "[cdt969]") {
    Board b = field(2, 9, -240);
    RouterOptions opt;
    auto r = route_board(b, opt);
    REQUIRE(r.nets[0].vias.size() + r.nets[1].vias.size() == 4);
    opt.topological_cdt = true;
    auto stats = route_topological_cdt(b, r, opt, {0, 1});
    CHECK(stats.rejected_groups == 1);
    CHECK(stats.rounds == 5);
    CHECK(stats.realizations == 1);
    CHECK(stats.accepted == 1);
    CHECK(r.nets[0].vias.size() + r.nets[1].vias.size() == 2);
    CHECK(verify_routes(b, r, opt).empty());
    for (int i : {0, 1}) CHECK(krtest::copper_connected(b, r, i));
}

TEST_CASE("CDT respects protected nets, polygon walls and fixed vias", "[cdt969]") {
    Board b = field(1, 3, 0);
    RouterOptions opt;
    auto r = route_board(b, opt);
    const auto before = session(b, r);
    opt.topological_cdt = true;
    SECTION("a protected net keeps the complete input route") {
        opt.protected_nets.push_back("D0");
        CHECK(route_topological_cdt(b, r, opt, {-1, 0, 0, 3}).triangles == 0);
    }
    SECTION("a closed polygon wall prevents routing") {
        Keepout k;
        k.shape = Shape::rect(4300, 0, 5000, 10000);
        b.keepouts.push_back(k);
        b.fixed_vias.push_back({-1, 0, {7500, 3000}});
        r = route_board(b, RouterOptions{});
        auto control = session(b, r);
        const auto stats = route_topological_cdt(b, r, opt, {0});
        CHECK(stats.constraints > 4);
        CHECK(stats.accepted == 0);
        CHECK(session(b, r) == control);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0) == r.nets[0].complete());
        return;
    }
    SECTION("an invalid coordinate is outside the mesh range") {
        b.boundaries[0][2].x = 1000001;
        CHECK(route_topological_cdt(b, r, opt, {0}).triangles == 0);
    }
    CHECK(session(b, r) == before);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0));
}

TEST_CASE("CDT can restore a missing planar connection", "[cdt969]") {
    const Board b = field(1, 9, -240);
    RouteResult r;
    r.nets.resize(1);
    r.set_net_counts(0, 1, 0, 0);
    RouterOptions opt;
    opt.topological_cdt = true;
    CHECK(route_topological_cdt(b, r, opt, {0}).accepted == 1);
    CHECK(r.nets_complete == 1);
    CHECK(r.connections_routed == 1);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0));
}

TEST_CASE("CDT can pull two lanes through the same cuts without a fan extension", "[cdt969]") {
    Board b = field(2, 7, -1100);
    RouterOptions opt;
    auto r = route_board(b, opt);
    opt.topological_cdt = true;
    const auto stats = route_topological_cdt(b, r, opt, {1, 0});
    REQUIRE(stats.accepted == 2);
    CHECK(stats.shared_cuts > 0);
    CHECK(verify_routes(b, r, opt).empty());
    for (int n : {0, 1}) {
        CHECK(krtest::copper_connected(b, r, n));
        check_bends(r.nets[n]);
    }
}

TEST_CASE("CDT keeps a group if the new copper cannot pass both verifiers", "[cdt969]") {
    Board b = field(1, 9, -240);
    RouterOptions opt;
    auto r = route_board(b, opt);
    opt.topological_cdt = true;
    opt.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, "D0", {"B.Cu"}});
    auto before = session(b, r);
    auto stats = route_topological_cdt(b, r, opt, {0});
    CHECK(stats.realizations == 1);
    CHECK(stats.accepted == 0);
    CHECK(session(b, r) == before);
    CHECK(verify_routes(b, r, RouterOptions{}).empty());
    CHECK(krtest::copper_connected(b, r, 0));
}

TEST_CASE("CDT protects named differential pairs and permits polygon terminal exits", "[cdt969]") {
    auto b = field(2, 7, -1100);
    RouterOptions opt;
    auto r = route_board(b, opt);
    opt.topological_cdt = true;
    for (auto stem : {"DP_", "USB"}) {
        bool suffix = std::string(stem).ends_with('_');
        b.nets[0].name = std::string(stem) + (suffix ? "P" : "+");
        b.nets[1].name = std::string(stem) + (suffix ? "N" : "-");
        CHECK(route_topological_cdt(b, r, opt, {0, 1}).triangles == 0);
    }
    b.nets[0].name = "A";
    b.nets[1].name = "B";
    for (auto& p : b.pads)
        if (p.net >= 0)
            p.copper[0].shape = Shape::rect(p.pos.x - 100, p.pos.y - 100, p.pos.x + 100, p.pos.y + 100);
    const auto stats = route_topological_cdt(b, r, opt, {0, 1});
    CHECK(stats.accepted == 2);
    CHECK(verify_routes(b, r, opt).empty());
    for (int n : {0, 1}) CHECK(krtest::copper_connected(b, r, n));
}

TEST_CASE("CDT routes local groups with a previous arc and distant pads", "[cdt969]") {
    auto b = field(1, 3, 0);
    for (int j = 0; j < 60; ++j) {
        Vec2 p{1000.0 + j * 300, 1000};
        b.pads.push_back({"U2", std::to_string(j + 1), -1, p, {{0, Shape::circle(p, 50)}}});
    }
    RouterOptions opt;
    auto r = route_board(b, opt);
    opt.topological_cdt = true;
    Net fixed;
    fixed.name = "ARC";
    fixed.clearance = fixed.width = 200;
    b.nets.push_back(fixed);
    r.nets.emplace_back().arcs.push_back({0, 200, {8000, 7000}, {10000, 9000}, {12000, 7000}});
    const auto stats = route_topological_cdt(b, r, opt, {0});
    CHECK(stats.triangles > 0);
    CHECK(r.nets[1].arcs.size() == 1);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0));
}
