// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include "kr/escape_recovery_engine.hpp"
#include "kr/negotiable_escape_corridors.hpp"
#include "kr/ses_writer.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;
using namespace kr::escape;
using krtest::copper_connected;

struct Fixture {
    Board b;
    RouteResult r;
    RouterOptions opt;
    RecoveryLimits limits{true, 500000, 0};
    Fixture() {
        b.layers = {{"F.Cu"}, {"In1.Cu"}, {"In2.Cu"}, {"B.Cu"}};
        b.boundaries = {{{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}}};
        b.default_width = 200;
        b.default_clearance = 100;
        b.resolution_value = 1000;
        opt.hole_clearance_um = 100;
        opt.hole_to_hole_um = 100;
    }
    int net(std::string name, bool closed = false, double width = 200, double clearance = 100) {
        int n = int(b.nets.size());
        b.nets.push_back({std::move(name), {}, width, clearance, -1, {}});
        r.nets.emplace_back();
        r.set_net_counts(n, 1, closed, 0);
        return n;
    }
    int pad(int n, Vec2 at, int layer = 0, double radius = 200, std::string ref = "U1") {
        int p = int(b.pads.size());
        b.pads.push_back({ref, std::to_string(p + 1), n, at, {{layer, Shape::circle(at, radius)}}});
        if (n >= 0) b.nets[n].pads.push_back(p);
        return p;
    }
    RecoveryStats run(int layer = 0) { return recover(b, r, opt, std::array{Gap{0, 1, layer}}, limits); }
    std::string session() const {
        std::ostringstream s;
        write_ses(s, b, r, "fixture.ses", "fixture.dsn");
        return s.str();
    }
    void check() const {
        REQUIRE(verify_routes(b, r, opt).empty());
        for (int n = 0; n < int(b.nets.size()); ++n) REQUIRE(copper_connected(b, r, n, true));
    }

    // Optional offline export of the actual routed geometry. Each thread
    // count writes separate files for external byte comparison and KiCad DRC.
    void save(std::string name) const {
        const char* dir = std::getenv("HR94_OUTPUT");
        if (!dir) return;
        const auto stem = (std::filesystem::path(dir) / (name + std::to_string(opt.threads))).string();
        std::ofstream project(stem + ".kicad_pro");
        project << R"({"board":{"design_settings":{"rules":{"allow_microvias":true,
        "min_clearance":0.075,"min_track_width":0.075,"min_via_annular_width":0.05,
        "min_microvia_diameter":0.2,"min_microvia_drill":0.1,"min_hole_clearance":0.1,
        "min_hole_to_hole":0.1}}},"net_settings":{"classes":[{"name":"Default","clearance":)"
                << (name == "bga" ? "0.075" : "0.1") << "}]}}";
        std::ofstream o(stem + ".kicad_pcb");
        auto xy = [&](Vec2 p) { o << p.x / 1000 << " " << p.y / 1000; };
        o << std::fixed << std::setprecision(6) << R"((kicad_pcb (version 20240108) (generator "hyperroute")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (1 "In1.Cu" signal) (2 "In2.Cu" signal) (31 "B.Cu" signal)
          (44 "Edge.Cuts" user))
  (setup (pad_to_mask_clearance 0))
  (gr_rect (start 0 0) (end 10 10) (stroke (width 0.05) (type default)) (fill none) (layer "Edge.Cuts"))
)";
        for (int n = 0; n < int(b.nets.size()); ++n)
            o << "  (net " << n + 1 << " " << std::quoted(b.nets[n].name) << ")\n";
        o << R"((footprint "" (layer "F.Cu") (at 0 0) (attr smd board_only)
          (fp_text reference "U1" (at 1 1) (layer "F.SilkS") hide (effects (font (size 1 1) (thickness 0.1))))
)";
        for (const auto& p : b.pads) {
            const auto& cs = p.copper.front();
            const bool rounded = p.copper.size() > 1;
            const double d = rounded ? 1.0 : cs.shape.r / 500;
            o << "(pad " << std::quoted(p.pin) << " smd " << (rounded ? "roundrect" : "circle") << " (at ";
            xy(p.pos);
            o << ") (size " << d << " " << d << ") (layers " << std::quoted(b.layers[cs.layer].name) << ")";
            if (rounded) o << " (roundrect_rratio 0.25)";
            if (p.net >= 0) o << " (net " << p.net + 1 << " " << std::quoted(b.nets[p.net].name) << ")";
            o << ")\n";
        }
        o << ")\n";
        for (int n = 0; n < int(r.nets.size()); ++n) {
            for (const auto& w : r.nets[n].wires)
                for (std::size_t k = 1; k < w.pts.size(); ++k) {
                    o << "(segment (start ";
                    xy(w.pts[k - 1]);
                    o << ") (end ";
                    xy(w.pts[k]);
                    o << ") (width " << w.width / 1000 << ") (layer " << std::quoted(b.layers[w.layer].name)
                      << ") (net " << n + 1 << "))\n";
                }
            for (const auto& v : r.nets[n].vias) {
                const auto& ps = b.vias[v.padstack];
                auto sp = effective_via_span(b, ps);
                o << "(via " << (ps.kind == ViaKind::Micro ? "micro " : "") << "(at ";
                xy(v.pos);
                o << ") (size " << ps.diameter / 1000 << ") (drill " << ps.drill / 1000 << ") (layers "
                  << std::quoted(b.layers[sp.from].name) << " " << std::quoted(b.layers[sp.to].name) << ") (net "
                  << n + 1 << "))\n";
            }
        }
        o << ")\n";
        REQUIRE(o.flush().good());
        REQUIRE(project.flush().good());
    }
};

TEST_CASE("Item 94: exact rounded corner and whole stub") {
    RoundRect p{{5000000, 5000000}, 500000, 500000, 250000};
    CHECK(p.signed_distance_nm(p.centre) == -500000);
    CHECK(p.signed_distance_nm({5550000, 5000000}) == 50000);
    exact::Point a{3400000, 5400000}, z{5400000, 3400000};
    CHECK(p.stub_clear(a, z, 100000, 110000));
    auto box = p;
    box.radius = 0;
    CHECK_FALSE(box.stub_clear(a, z, 100000, 110000));
    CHECK_FALSE(p.stub_clear(p.centre, z, 1, 0));
    CHECK_FALSE(p.stub_clear({4000000, 5000000}, {6000000, 5000000}, 1, 0));
    CHECK(p.stub_clear({4000000, 4290000}, {6000000, 4290000}, 100000, 110000));
    CHECK_FALSE(p.stub_clear({4000000, 4290001}, {6000000, 4290001}, 100000, 110000));
    CHECK_THROWS(p.stub_clear(a, z, 0, 1));
    box.radius = 500001;
    CHECK_THROWS(box.signed_distance_nm(a));
    for (int threads : {1, 4}) {
        Fixture f;
        f.opt.threads = threads;
        f.opt.post_smooth_recovery = true;
        f.net("ESC");
        f.pad(0, {3400, 5400});
        f.pad(0, {5400, 3400});
        auto& copper = f.b.pads[f.pad(-1, {5000, 5000})].copper;
        copper = {{0, Shape::rect(4500, 4750, 5500, 5250)}, {0, Shape::rect(4750, 4500, 5250, 5500)}};
        for (double x : {4750, 5250})
            for (double y : {4750, 5250}) copper.push_back({0, Shape::circle({x, y}, 250)});
        REQUIRE(f.run().closed == 1);
        f.check();
        f.save("round");
    }
}

TEST_CASE("Item 94: real pull-tight releases a corridor") {
    for (int threads : {1, 4}) {
        Fixture f;
        f.opt.threads = threads;
        f.net("ESC");
        f.net("BLOCK", true);
        f.pad(0, {2000, 5000});
        f.pad(0, {8000, 5000});
        f.pad(1, {3000, 3000});
        f.pad(1, {7000, 3000});
        f.r.nets[1].wires.push_back({0, 200, {{3000, 3000}, {3000, 5500}, {7000, 5500}, {7000, 3000}}});
        CHECK(f.run() == RecoveryStats{});
        f.opt.post_smooth_recovery = true;
        f.limits.after_pull_tight = false;
        CHECK(f.run() == RecoveryStats{});
        f.limits.after_pull_tight = true;
        CHECK(f.run().closed == 0);
        REQUIRE(detail::pull_tight(f.b, f.r, detail::with_margin(f.opt)) > 0);
        CHECK_FALSE(copper_connected(f.b, f.r, 0));
        f.save("before");
        f.limits.expansions = 1;
        CHECK(f.run().expansions == 1);
        f.limits.expansions = 100;
        REQUIRE(f.run().closed == 1);
        CHECK(f.r.connections_routed == 2);
        auto bytes = f.session();
        CHECK(f.run() == RecoveryStats{});
        CHECK(f.session() == bytes);
        f.check();
        f.save("smooth");
    }
}

Fixture ground() {
    Fixture f;
    f.net("GND");
    f.net("DATA", true, 100);
    f.pad(0, {2000, 5000}, 3);
    f.pad(0, {8000, 5000}, 3);
    f.pad(1, {5000, 8000}, 3);
    f.pad(1, {5000, 2000});
    f.b.vias.push_back({"Via", 600, 300});
    f.r.nets[1].vias.push_back({0, {5000, 5300}});
    f.r.nets[1].wires = {{3, 100, {{5000, 8000}, {5000, 5300}}}, {0, 100, {{5000, 5300}, {5000, 2000}}}};
    f.opt.gnd_conegotiate = true;
    return f;
}

TEST_CASE("Item 94: one via cut on B.Cu, restore both leads on failure") {
    for (int threads : {1, 4}) {
        auto f = ground();
        f.opt.threads = threads;
        REQUIRE(verify_routes(f.b, f.r, f.opt).empty());
        const auto before = f.session();
        CHECK(f.run(0) == RecoveryStats{});
        f.opt.protected_nets = {"DATA"};
        CHECK(f.run(3).trials == 0);
        f.opt.protected_nets.clear();
        f.limits.shifts = 0;
        CHECK(f.run(3).expansions == 0);
        f.limits.shifts = 1;
        f.limits.shift_trials = 3;
        CHECK(f.run(3).trials == 3);
        REQUIRE(f.session() == before);
        f.limits.shift_trials = 4;
        const auto stats = f.run(3);
        REQUIRE(stats.closed == 1);
        REQUIRE(stats.shifts == 1);
        CHECK(f.r.nets[1].vias.front().pos.y == 5800);
        f.check();
        f.save("ground");
    }
}

TEST_CASE("Item 94: a lead on the centre of a cut moves with its via") {
    auto f = ground();
    f.r.nets[1].vias.front().pos.y = 5000;
    f.r.nets[1].wires[0].pts.back().y = 5000;
    f.r.nets[1].wires[1].pts.front().y = 5000;
    auto blocked = f;
    blocked.r.nets[1].wires.push_back({3, 100, {{4900, 5000}, {5100, 5000}}});
    CHECK(blocked.run(3).closed == 0);
    REQUIRE(f.run(3).closed == 1);
    f.check();
}

TEST_CASE("Item 94: a clear detour beats a via shift and a second cut is refused") {
    auto f = ground();
    f.opt.post_smooth_recovery = true;
    f.limits.halo = 2;
    auto stats = f.run(3);
    REQUIRE(stats.closed == 1);
    CHECK(stats.trials == 0);
    f.check();
    auto blocked = ground();
    blocked.r.nets[1].vias.push_back({0, {3500, 5300}});
    const auto before = blocked.session();
    const auto refused = blocked.run(3);
    CHECK(refused.expansions > 0);
    CHECK(refused.trials == 0);
    CHECK(refused.closed == 0);
    CHECK(blocked.session() == before);
}

TEST_CASE("Item 94: fail closed on invalid geometry and failed witnesses") {
    auto f = ground();
    CHECK(recover(f.b, f.r, f.opt, std::array{Gap{-1, 0, 3}}, f.limits) == RecoveryStats{});
    f.opt.post_smooth_recovery = true;
    f.limits.step_nm = 1;
    f.limits.halo = 1000;
    CHECK(f.run(3).expansions == 0);
    f.limits = {true, 500000, 0};
    f.r.nets[1].vias.clear();
    f.r.nets[1].wires.clear();
    f.opt.post_smooth_recovery = false;
    CHECK(f.run(3).closed == 0);
    f.opt.post_smooth_recovery = true;
    f.pad(0, {2000, 8000}, 3);
    CHECK(f.run(3).closed == 0);
    CHECK(f.r.nets[0].wires.empty());
    f.b.pads.pop_back();
    f.b.nets[0].pads.pop_back();
    f.r.nets[1].arcs.push_back({3, 100, {4000, 4000}, {5000, 5000}, {6000, 4000}});
    CHECK(f.run(3).closed == 0);
    f.r.nets[1].arcs.clear();
    f.pad(-1, {5000, 5000}, 3);
    CHECK(f.run(3).closed == 0);
}
} // namespace

namespace {
struct ArrayBoard : Fixture {
    Negotiation cfg{400000, 50000};
    std::vector<RowExit> rows;
    ArrayBoard() {
        b.default_clearance = 75;
        opt.escape_lanes = true;
        net("INNER", false, 80, 75);
        net("OUTER", false, 80, 75);
        pad(0, {5000, 5000}, 0, 90);
        pad(1, {4600, 4600}, 0, 90);
        pad(0, {8000, 5200}, 0, 100, "J1");
        pad(1, {2000, 4800}, 0, 100, "J1");
        for (int x : {4600, 5000, 5400})
            for (int y : {4600, 5000, 5400})
                if (x != y || x == 5400) pad(-1, {double(x), double(y)}, 0, 90);
        b.vias = {{"M01", 200, 100, 0, 0, ViaKind::Micro, 0, 1}};
        // Both ask for the south-west drill. The inner ball has a second
        // exit through the north-east site. Its extra cost exceeds congestion alone.
        rows = {
            {0,
             1,
             false,
             {{0, {{{4800000, 4800000}, 0}, {{7000000, 5200000}, 0}, {{8000000, 5200000}}}, {10}, 0},
              {0, {{{5200000, 5200000}, 0}, {{7000000, 5200000}, 0}, {{8000000, 5200000}}}, {22}, 35}}},
            {1, 2, false, {{0, {{{4800000, 4800000}, 0}, {{3000000, 4800000}, 0}, {{2000000, 4800000}}}, {10}, 0}}}};
    }
    StagePlan plan() const { return negotiate(b, r, opt, rows, cfg); }
};

TEST_CASE("Item 94: contested 400 um BGA replans in priority order") {
    std::string first;
    for (int threads : {1, 4}) {
        ArrayBoard f;
        f.opt.threads = threads;
        if (threads == 4) std::ranges::reverse(f.rows);
        auto plan = f.plan();
        REQUIRE(plan.guides.size() == 2);
        CHECK(plan.yields == 1);
        CHECK(plan.guides[0].pad == 1);
        CHECK(plan.guides[1].alternative == 1);
        for (const auto& g : plan.guides) {
            auto& net = f.r.nets[f.b.pads[g.pad].net];
            net.wires = g.wires;
            net.vias = g.vias;
            CHECK(g.vias.size() == 2);
        }
        f.check();
        if (first.empty()) first = f.session();
        CHECK(f.session() == first);
        f.save("bga");
    }
}

TEST_CASE("Item 94: lane budgets and geometry vetoes") {
    ArrayBoard f;
    SECTION("pitch and switches") {
        f.opt.escape_lanes = false;
        CHECK(f.plan().guides.empty());
        f.opt.escape_lanes = true;
        f.cfg.pitch_nm = 500001;
        CHECK(f.plan().guides.empty());
        f.cfg.pitch_nm = 500000;
        REQUIRE(f.plan().guides.size() == 2);
        f.cfg.rounds = 1;
        CHECK(f.plan().guides.size() == 1);
        f.cfg.rounds = 4;
        f.cfg.history = 0;
        CHECK(f.plan().guides.size() == 1);
    }
    SECTION("a second resource ID cannot hide a copper conflict") {
        f.rows[0].alternatives[0].cells = {4};
        auto p = f.plan();
        REQUIRE(p.guides.size() == 2);
        CHECK(p.yields == 1);
        CHECK(p.guides[1].alternative == 1);
    }
    SECTION("minimum ring and drill spacing") {
        f.cfg.min_ring_nm = 50001;
        CHECK(f.plan().guides.empty());
        f.cfg.min_ring_nm = 50000;
        f.opt.hole_clearance_um = 300;
        CHECK(f.plan().guides.empty());
    }
    SECTION("malformed and unroutable requests") {
        f.rows.push_back(f.rows.front());
        CHECK(f.plan().guides.empty());
        f.rows.pop_back();
        f.rows.push_back({4, 0, false, {}});
        f.rows[0].alternatives[0].start_layer = -1;
        f.rows[0].alternatives[1].legs.clear();
        f.rows[1].alternatives[0].legs[0].via = 1;
        CHECK(f.plan().guides.empty());
    }
    SECTION("sparse shared stage is discarded at less than half") {
        f.rows[1].alternatives.clear();
        f.rows.push_back({2, 0, true, {}});
        REQUIRE(f.plan().guides.size() == 1);
        f.pad(1, {6600, 6600});
        f.rows.push_back({11, 0, false, {}});
        auto p = f.plan();
        CHECK(p.discarded);
        CHECK(p.guides.empty());
        f.rows.back().connector = true;
        CHECK_FALSE(f.plan().discarded);
        f.rows.back().connector = false;
        f.rows[2].connector = false;
        CHECK_FALSE(f.plan().discarded);
    }
    SECTION("a higher priority inner row can preempt the outer") {
        f.rows[0].priority = 3;
        auto p = f.plan();
        REQUIRE(p.guides.size() == 1);
        CHECK(p.guides[0].pad == 0);
        f.rows[0].priority = 2;
        CHECK(f.plan().guides.at(0).pad == 0);
    }
}

TEST_CASE("Item 94: span endpoints, stagger and stacked microvias") {
    ArrayBoard f;
    f.rows.resize(1);
    f.rows[0].alternatives.resize(1);
    auto& legs = f.rows[0].alternatives[0].legs;
    legs = {{{5200000, 5200000}, 0}, {{5800000, 5200000}, 1}, {{6800000, 5200000}}};
    f.b.vias.push_back({"M12", 200, 100, 0, 0, ViaKind::Micro, 1, 2});
    auto& rules = f.b.via_span_rules;
    rules.min_stagger_um = 500;
    REQUIRE(f.plan().guides.size() == 1);
    rules.min_stagger_um = 601;
    CHECK(f.plan().guides.empty());
    legs[1].end_nm = legs[0].end_nm;
    rules.allow_stacked_microvias = false;
    CHECK(f.plan().guides.empty());
    rules.allow_stacked_microvias = true;
    CHECK(f.plan().guides.size() == 1);
    rules.max_stacked_microvias = 1;
    CHECK(f.plan().guides.empty());
    legs = {{{5200000, 5200000}, 0}, {{6500000, 5200000}}};
    f.b.vias[0].layer_to = 2;
    CHECK(f.plan().guides.empty());
    f.b.vias[0].kind = ViaKind::Blind;
    REQUIRE(f.plan().guides.size() == 1);
    f.pad(-1, {5200, 5200}, 3, 100);
    CHECK(f.plan().guides.size() == 1);
    f.b.pads.back().copper.front().layer = 2;
    CHECK(f.plan().guides.empty());
    f.b.pads.pop_back();
    rules.enforce_drill_pairs = true;
    CHECK(f.plan().guides.empty());
}
} // namespace
