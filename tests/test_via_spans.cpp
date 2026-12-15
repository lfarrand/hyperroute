// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 66 (PR 1 of 2): blind, buried, and micro-via spans, drill-pair rules,
// via-in-pad policy, backdrill/max-stub checks, span-aware verify_routes(), and
// span-aware copper_connected().
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"
#include "kr/via_spans.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

Board make_multilayer_board(int num_layers) {
    Board b;
    b.name = "synthetic_spans";
    b.resolution_unit = "um";
    b.resolution_value = 10;
    b.default_width = 200;
    b.default_clearance = 150;
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 12000}, {0, 12000}}};
    for (int l = 0; l < num_layers; ++l) {
        std::string name;
        if (l == 0) name = "F.Cu";
        else if (l == num_layers - 1) name = "B.Cu";
        else name = "In" + std::to_string(l) + ".Cu";
        b.layers.push_back({name, false});
    }
    return b;
}

int add_net(Board& b, const std::string& name, double width = 200, double clearance = 150,
            const std::string& cls = "Default") {
    Net n;
    n.name = name;
    n.width = width;
    n.clearance = clearance;
    n.class_name = cls;
    b.nets.push_back(std::move(n));
    return static_cast<int>(b.nets.size()) - 1;
}

int add_smd_pad(Board& b, int net, const std::string& ref, const std::string& pin, int layer,
                Vec2 pos, double half = 300) {
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos;
    p.copper.push_back({layer, Shape::rect(pos.x - half, pos.y - half, pos.x + half, pos.y + half)});
    const int idx = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    return idx;
}

int add_th_pad(Board& b, int net, const std::string& ref, const std::string& pin, Vec2 pos,
               double radius = 400) {
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos;
    p.copper.push_back({-1, Shape::circle(pos, radius)});
    const int idx = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
    return idx;
}

int add_via_padstack(Board& b, const std::string& name, double dia, double drill, ViaKind kind,
                     int from, int to, bool plugged = false, int bd_from = -1, int bd_to = -1) {
    ViaPadstack vp;
    vp.name = name;
    vp.diameter = dia;
    vp.drill = drill;
    vp.top = from >= 0 ? from : 0;
    vp.bot = to >= 0 ? to : std::max(0, static_cast<int>(b.layers.size()) - 1);
    vp.kind = kind;
    vp.layer_from = from;
    vp.layer_to = to;
    vp.plugged_or_capped = plugged;
    vp.backdrill_from = bd_from;
    vp.backdrill_to = bd_to;
    b.vias.push_back(std::move(vp));
    return static_cast<int>(b.vias.size()) - 1;
}

RouterOptions clean_opts() {
    RouterOptions o;
    o.edge_clearance_um = 250;
    o.hole_clearance_um = 200;
    o.hole_to_hole_um = 250;
    o.clearance_margin_um = 0;
    o.routed_margin_um = 0;
    return o;
}

bool has_violation(const std::vector<Violation>& vs, const std::string& needle) {
    return std::any_of(vs.begin(), vs.end(),
                       [&](const Violation& v) { return v.what.find(needle) != std::string::npos; });
}

bool has_issue_code(const std::vector<ViaSpanIssue>& issues, const std::string& code) {
    return std::any_of(issues.begin(), issues.end(), [&](const ViaSpanIssue& i) { return i.code == code; });
}

}  // namespace

TEST_CASE("via-span helpers, kinds, overlap and layer touch semantics", "[via_spans]") {
    CHECK(std::string(via_kind_name(ViaKind::Through)) == "through");
    CHECK(std::string(via_kind_name(ViaKind::Blind)) == "blind");
    CHECK(std::string(via_kind_name(ViaKind::Buried)) == "buried");
    CHECK(std::string(via_kind_name(ViaKind::Micro)) == "micro");

    ViaKind kind = ViaKind::Through;
    CHECK(parse_via_kind("through", kind));
    CHECK(kind == ViaKind::Through);
    CHECK(parse_via_kind(" BLIND ", kind));
    CHECK(kind == ViaKind::Blind);
    CHECK(parse_via_kind("Buried", kind));
    CHECK(kind == ViaKind::Buried);
    CHECK(parse_via_kind("micro", kind));
    CHECK(kind == ViaKind::Micro);
    CHECK(parse_via_kind("microvia", kind));
    CHECK(kind == ViaKind::Micro);
    CHECK(parse_via_kind("uVia", kind));
    CHECK(kind == ViaKind::Micro);
    CHECK_FALSE(parse_via_kind("laser", kind));
    CHECK_FALSE(parse_via_kind("", kind));

    CHECK(normalize_span(-1, -1) == LayerSpan{-1, -1});
    CHECK(normalize_span(3, 1) == LayerSpan{1, 3});
    CHECK(normalize_span(0, -1) == LayerSpan{0, -1});

    CHECK(spans_overlap(LayerSpan{0, 1}, LayerSpan{1, 2}));
    CHECK(spans_overlap(LayerSpan{0, 3}, LayerSpan{2, 2}));
    CHECK_FALSE(spans_overlap(LayerSpan{0, 1}, LayerSpan{2, 3}));
    CHECK(spans_overlap(LayerSpan{-1, -1}, LayerSpan{2, 3}));
    CHECK(spans_overlap(LayerSpan{0, 1}, LayerSpan{-1, -1}));
    CHECK(spans_overlap(LayerSpan{-1, -1}, LayerSpan{-1, -1}));
    CHECK_FALSE(spans_overlap(LayerSpan{-1, 2}, LayerSpan{0, 1}));
    CHECK_FALSE(spans_overlap(LayerSpan{0, 1}, LayerSpan{2, -1}));

    CHECK(spans_adjacent(LayerSpan{0, 1}, LayerSpan{1, 2}));
    CHECK(spans_adjacent(LayerSpan{2, 1}, LayerSpan{1, 0}));
    CHECK_FALSE(spans_adjacent(LayerSpan{0, 1}, LayerSpan{2, 3}));
    CHECK_FALSE(spans_adjacent(LayerSpan{0, 1}, LayerSpan{0, 1}));
    CHECK_FALSE(spans_adjacent(LayerSpan{1, 1}, LayerSpan{1, 2}));
    CHECK_FALSE(spans_adjacent(LayerSpan{-1, 1}, LayerSpan{1, 2}));

    CHECK(via_touches_layer(LayerSpan{-1, -1}, 2));
    CHECK(via_touches_layer(LayerSpan{0, 1}, -1));
    CHECK(via_touches_layer(LayerSpan{0, 1}, 0));
    CHECK(via_touches_layer(LayerSpan{0, 1}, 1));
    CHECK_FALSE(via_touches_layer(LayerSpan{0, 1}, 2));
    CHECK_FALSE(via_touches_layer(LayerSpan{0, -1}, 0));

    Board b = make_multilayer_board(4);
    const int th = add_via_padstack(b, "TH", 600, 300, ViaKind::Through, -1, -1);
    CHECK(is_through_only_board(b));
    CHECK(resolve_via_span(b, b.vias[static_cast<std::size_t>(th)]) == LayerSpan{0, 3});
    CHECK(via_touches_layer(b, b.vias[static_cast<std::size_t>(th)], 3));

    // Explicit full-stackup through via still counts as through-only when rules are inactive.
    b.vias[static_cast<std::size_t>(th)].layer_from = 0;
    b.vias[static_cast<std::size_t>(th)].layer_to = 3;
    CHECK(is_through_only_board(b));

    // Non-through padstack with top/bot fallback when layer_from/layer_to are left -1.
    ViaPadstack fallback_blind;
    fallback_blind.kind = ViaKind::Blind;
    fallback_blind.top = 0;
    fallback_blind.bot = 1;
    CHECK(resolve_via_span(fallback_blind, 4) == LayerSpan{0, 1});
    ViaPadstack unresolved_blind;
    unresolved_blind.kind = ViaKind::Blind;
    CHECK(resolve_via_span(unresolved_blind, 4) == LayerSpan{-1, -1});

    const int bl = add_via_padstack(b, "BL01", 350, 150, ViaKind::Blind, 0, 1);
    CHECK_FALSE(is_through_only_board(b));
    CHECK(via_touches_layer(b, b.vias[static_cast<std::size_t>(bl)], 0));
    CHECK(via_touches_layer(b, b.vias[static_cast<std::size_t>(bl)], 1));
    CHECK_FALSE(via_touches_layer(b, b.vias[static_cast<std::size_t>(bl)], 2));
    CHECK_FALSE(via_touches_layer(b, b.vias[static_cast<std::size_t>(bl)], 3));

    // FixedVia inherits padstack or uses per-instance override.
    FixedVia fv_inherit{0, bl, {5000, 5000}};
    CHECK(resolve_via_span(b, fv_inherit) == LayerSpan{0, 1});
    CHECK(resolve_via_kind(b, fv_inherit) == ViaKind::Blind);
    CHECK(via_touches_layer(b, fv_inherit, 1));
    CHECK_FALSE(via_touches_layer(b, fv_inherit, 3));

    FixedVia fv_override{0, th, {6000, 5000}, ViaKind::Buried, 1, 2};
    CHECK(resolve_via_span(b, fv_override) == LayerSpan{1, 2});
    CHECK(resolve_via_kind(b, fv_override) == ViaKind::Buried);
    FixedVia fv_half{0, th, {6000, 5000}, ViaKind::Blind, 0, -1};
    CHECK(resolve_via_span(b, fv_half) == LayerSpan{0, -1});
    FixedVia fv_unknown{0, -1, {6000, 5000}};
    CHECK(resolve_via_span(b, fv_unknown) == LayerSpan{0, 3});
    CHECK(resolve_via_kind(b, fv_unknown) == ViaKind::Through);
}

TEST_CASE("parse_via_span_spec parses valid specs and rejects malformed or illegal spans", "[via_spans]") {
    Board b = make_multilayer_board(4);

    SECTION("valid 3-field and 5-field specifications") {
        auto r1 = parse_via_span_spec(b, "F.Cu:In1.Cu:micro");
        REQUIRE(r1.ok);
        CHECK(r1.rule.kind == ViaKind::Micro);
        CHECK(r1.rule.layer_from == 0);
        CHECK(r1.rule.layer_to == 1);

        auto r2 = parse_via_span_spec(b, "In1.Cu:In2.Cu:buried");
        REQUIRE(r2.ok);
        CHECK(r2.rule.kind == ViaKind::Buried);
        CHECK(r2.rule.layer_from == 1);
        CHECK(r2.rule.layer_to == 2);

        auto r3 = parse_via_span_spec(b, "F.Cu:B.Cu:through");
        REQUIRE(r3.ok);
        CHECK(r3.rule.kind == ViaKind::Through);
        CHECK(r3.rule.layer_from == 0);
        CHECK(r3.rule.layer_to == 3);

        // Reversed layer order normalizes ascending.
        auto r4 = parse_via_span_spec(b, " B.Cu : In2.Cu : blind : 350 : 150 ");
        REQUIRE(r4.ok);
        CHECK(r4.rule.kind == ViaKind::Blind);
        CHECK(r4.rule.layer_from == 2);
        CHECK(r4.rule.layer_to == 3);
        CHECK(r4.rule.min_diameter_um == 350.0);
        CHECK(r4.rule.min_drill_um == 150.0);
    }

    SECTION("invalid specifications are rejected deterministically") {
        CHECK_FALSE(parse_via_span_spec(b, "").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:B.Cu").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:B.Cu:through:300").ok);
        CHECK_FALSE(parse_via_span_spec(b, "NoSuch.Cu:In1.Cu:blind").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:NoSuch.Cu:blind").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:bogus").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:F.Cu:blind").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:through").ok);    // not full stackup
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:B.Cu:blind").ok);       // full stackup cannot be blind
        CHECK_FALSE(parse_via_span_spec(b, "In1.Cu:In2.Cu:blind").ok);   // inner-only cannot be blind
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:buried").ok);    // touches outer layer
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In2.Cu:micro").ok);     // >1 dielectric step
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:micro:abc:100").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:micro:200:-5").ok);
        CHECK_FALSE(parse_via_span_spec(b, "F.Cu:In1.Cu:micro:150:200").ok);  // drill > diameter

        Board one_layer = make_multilayer_board(1);
        CHECK_FALSE(parse_via_span_spec(one_layer, "F.Cu:F.Cu:through").ok);
    }
}

TEST_CASE("4L, 6L and 10L boards route cleanly beneath blind/buried vias with exact copper_connected()",
          "[via_spans][verify]") {
    SECTION("4L: trace on L3 routes directly beneath L0-L1 blind via with zero violations and no short") {
        Board b = make_multilayer_board(4);
        const int nA = add_net(b, "A");
        const int nB = add_net(b, "B");
        add_smd_pad(b, nA, "U1", "1", 0, {4000, 5000});
        add_smd_pad(b, nA, "U2", "1", 1, {16000, 5000});
        add_smd_pad(b, nB, "U3", "1", 3, {10000, 2000});
        add_smd_pad(b, nB, "U4", "1", 3, {10000, 9000});
        const int bl01 = add_via_padstack(b, "Blind01", 400, 150, ViaKind::Blind, 0, 1);

        RouteResult r;
        r.nets.resize(2);
        // Net A: F.Cu -> blind via (L0-L1) at (10000, 5000) -> In1.Cu
        r.nets[0].wires.push_back({0, 200, {{4000, 5000}, {10000, 5000}}});
        r.nets[0].vias.push_back({bl01, {10000, 5000}});
        r.nets[0].wires.push_back({1, 200, {{10000, 5000}, {16000, 5000}}});
        // Net B: straight trace on B.Cu (L3) directly beneath the L0-L1 blind via at (10000, 5000)
        r.nets[1].wires.push_back({3, 200, {{10000, 2000}, {10000, 9000}}});

        const auto vs = verify_routes(b, r, clean_opts());
        CHECK(vs.empty());
        CHECK(krtest::copper_connected(b, r, nA));
        CHECK(krtest::copper_connected(b, r, nB));

        // Moving Net B's trace onto In1.Cu (L1, inside the blind via's span) MUST violate.
        RouteResult clash = r;
        clash.nets[1].wires[0].layer = 1;
        CHECK_FALSE(verify_routes(b, clash, clean_opts()).empty());

        // Negative copper_connected() proof: a single net attempting to bridge F.Cu -> B.Cu using
        // only an L0-L1 blind via at (10000, 5000) MUST NOT be reported connected!
        Board b_short = make_multilayer_board(4);
        const int nS = add_net(b_short, "S");
        add_smd_pad(b_short, nS, "U1", "1", 0, {4000, 5000});
        add_smd_pad(b_short, nS, "U2", "1", 3, {16000, 5000});
        const int s_bl01 = add_via_padstack(b_short, "Blind01", 400, 150, ViaKind::Blind, 0, 1);
        RouteResult rs;
        rs.nets.resize(1);
        rs.nets[0].wires.push_back({0, 200, {{4000, 5000}, {10000, 5000}}});
        rs.nets[0].vias.push_back({s_bl01, {10000, 5000}});
        rs.nets[0].wires.push_back({3, 200, {{10000, 5000}, {16000, 5000}}});
        CHECK_FALSE(krtest::copper_connected(b_short, rs, nS));
    }

    SECTION("6L: disjoint blind/buried/blind vias share XY and inner/outer traces pass cleanly") {
        Board b = make_multilayer_board(6);
        const int nA = add_net(b, "A");  // L0 -> L1 via blind 0..1
        const int nB = add_net(b, "B");  // L2 -> L3 via buried 2..3
        const int nC = add_net(b, "C");  // L4 -> L5 via blind 4..5
        add_smd_pad(b, nA, "U1", "1", 0, {4000, 5000});
        add_smd_pad(b, nA, "U2", "1", 1, {16000, 5000});
        add_smd_pad(b, nB, "U3", "1", 2, {10000, 2000});
        add_smd_pad(b, nB, "U4", "1", 3, {10000, 9000});
        add_smd_pad(b, nC, "U5", "1", 4, {4000, 8000});
        add_smd_pad(b, nC, "U6", "1", 5, {16000, 8000});

        const int bl01 = add_via_padstack(b, "BL01", 350, 150, ViaKind::Blind, 0, 1);
        const int bu23 = add_via_padstack(b, "BU23", 350, 150, ViaKind::Buried, 2, 3);
        const int bl45 = add_via_padstack(b, "BL45", 350, 150, ViaKind::Blind, 4, 5);

        RouteResult r;
        r.nets.resize(3);
        // All three nets place their disjoint-span vias at the exact same XY (10000, 5000)!
        r.nets[0].wires.push_back({0, 200, {{4000, 5000}, {10000, 5000}}});
        r.nets[0].vias.push_back({bl01, {10000, 5000}});
        r.nets[0].wires.push_back({1, 200, {{10000, 5000}, {16000, 5000}}});

        r.nets[1].wires.push_back({2, 200, {{10000, 2000}, {10000, 5000}}});
        r.nets[1].vias.push_back({bu23, {10000, 5000}});
        r.nets[1].wires.push_back({3, 200, {{10000, 5000}, {10000, 9000}}});

        r.nets[2].wires.push_back({4, 200, {{4000, 8000}, {10000, 5000}}});
        r.nets[2].vias.push_back({bl45, {10000, 5000}});
        r.nets[2].wires.push_back({5, 200, {{10000, 5000}, {16000, 8000}}});

        CHECK(verify_routes(b, r, clean_opts()).empty());
        CHECK(krtest::copper_connected(b, r, nA));
        CHECK(krtest::copper_connected(b, r, nB));
        CHECK(krtest::copper_connected(b, r, nC));
    }

    SECTION("10L: blind L0-L1 + buried L2-L4 + trace on L9 pass cleanly with exact connectivity") {
        Board b = make_multilayer_board(10);
        const int nA = add_net(b, "A");
        const int nB = add_net(b, "B");
        add_smd_pad(b, nA, "U1", "1", 0, {3000, 6000});
        add_smd_pad(b, nA, "U2", "1", 4, {17000, 6000});
        add_smd_pad(b, nB, "U3", "1", 9, {10000, 2000});
        add_smd_pad(b, nB, "U4", "1", 9, {10000, 10000});

        const int bl01 = add_via_padstack(b, "BL01", 300, 120, ViaKind::Blind, 0, 1);
        const int bu14 = add_via_padstack(b, "BU14", 350, 150, ViaKind::Buried, 1, 4);

        RouteResult r;
        r.nets.resize(2);
        // Net A steps L0 -> L1 at (9000, 6000), runs on L1 to (10000, 6000), drops L1 -> L4 via buried via.
        r.nets[0].wires.push_back({0, 200, {{3000, 6000}, {9000, 6000}}});
        r.nets[0].vias.push_back({bl01, {9000, 6000}});
        r.nets[0].wires.push_back({1, 200, {{9000, 6000}, {10000, 6000}}});
        r.nets[0].vias.push_back({bu14, {10000, 6000}});
        r.nets[0].wires.push_back({4, 200, {{10000, 6000}, {17000, 6000}}});
        // Net B routes on B.Cu (L9) right under both vias.
        r.nets[1].wires.push_back({9, 200, {{10000, 2000}, {10000, 10000}}});

        CHECK(verify_routes(b, r, clean_opts()).empty());
        CHECK(krtest::copper_connected(b, r, nA));
        CHECK(krtest::copper_connected(b, r, nB));
    }
}

TEST_CASE("overlapping-span vs disjoint-span drill clearance boundary (699/700/701 um, Step R5)",
          "[via_spans][verify]") {
    // Same exact geometry as Step R5: 600 um copper / 300 um drill, hole_to_hole_um = 400 -> 700 um boundary.
    const Vec2 origin{10000, 6000};
    RouterOptions o = clean_opts();
    o.hole_to_hole_um = 400;
    o.clearance_margin_um = 0;

    auto make_board_with_vias = [&](bool with_fixed, ViaKind k0, int f0, int t0, ViaKind k1, int f1, int t1) {
        Board b = make_multilayer_board(4);
        add_net(b, "A");
        const int v0 = add_via_padstack(b, "V0", 600, 300, k0, f0, t0);
        const int v1 = add_via_padstack(b, "V1", 600, 300, k1, f1, t1);
        if (with_fixed) b.fixed_vias.push_back({0, v0, origin});
        return std::tuple<Board, int, int>{std::move(b), v0, v1};
    };

    auto check_dist = [&](const Board& b, int v0, int v1, bool with_fixed, Vec2 delta, bool expect_reject) {
        RouteResult r;
        r.nets.resize(1);
        if (!with_fixed) r.nets[0].vias.push_back({v0, origin});
        r.nets[0].vias.push_back({v1, origin + delta});
        const auto vs = verify_routes(b, r, o);
        if (expect_reject) {
            CHECK(vs.size() == 1);
            CHECK(has_violation(vs, "via holes too close"));
        } else {
            CHECK(vs.empty());
        }
    };

    const double s2 = std::sqrt(2.0);
    const std::vector<std::pair<Vec2, bool>> boundary_cases = {
        {{699, 0}, true},  {{700, 0}, false},  {{701, 0}, false},
        {{0, 699}, true},  {{0, 700}, false},  {{0, 701}, false},
        {{699 / s2, 699 / s2}, true},
        {{700 / s2, 700 / s2}, false},
        {{701 / s2, 701 / s2}, false},
    };

    SECTION("through (L0-L3) vs blind (L0-L1): overlapping span enforces 699/700/701 um") {
        for (bool with_fixed : {false, true}) {
            auto [b, v0, v1] = make_board_with_vias(with_fixed, ViaKind::Through, 0, 3, ViaKind::Blind, 0, 1);
            for (const auto& [delta, reject] : boundary_cases) check_dist(b, v0, v1, with_fixed, delta, reject);
        }
    }

    SECTION("blind (L0-L1) vs buried (L1-L2): single shared layer L1 enforces 699/700/701 um") {
        for (bool with_fixed : {false, true}) {
            auto [b, v0, v1] = make_board_with_vias(with_fixed, ViaKind::Blind, 0, 1, ViaKind::Buried, 1, 2);
            for (const auto& [delta, reject] : boundary_cases) check_dist(b, v0, v1, with_fixed, delta, reject);
        }
    }

    SECTION("disjoint blind (L0-L1) vs blind (L2-L3): permitted at identical XY (0 um) and 699 um") {
        for (bool with_fixed : {false, true}) {
            auto [b, v0, v1] = make_board_with_vias(with_fixed, ViaKind::Blind, 0, 1, ViaKind::Blind, 2, 3);
            for (Vec2 delta : std::vector<Vec2>{{0, 0}, {100, 0}, {699, 0}, {700, 0}, {701, 0}})
                check_dist(b, v0, v1, with_fixed, delta, false);
        }
    }

    SECTION("pad-to-hole clearance enforced for blind via against through-board pad hole") {
        Board b = make_multilayer_board(4);
        add_net(b, "A");
        add_net(b, "B");
        const int bl = add_via_padstack(b, "BL", 400, 300, ViaKind::Blind, 0, 1);
        PadClearance pc;
        pc.uuid = "p1";
        pc.net = 1;
        pc.floor = 100;
        pc.holes.push_back(Shape::circle(origin, 150));  // radius 150 -> hole-to-hole boundary 150 + 150 + 400 = 700
        b.pad_clearances.push_back(pc);

        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias.push_back({bl, origin + Vec2{699, 0}});
        CHECK(has_violation(verify_routes(b, r, o), "via hole too close to pad hole"));
        r.nets[0].vias[0].pos = origin + Vec2{700, 0};
        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("stacked vs staggered micro-via enforcement and stack depth limits", "[via_spans][verify]") {
    Board b = make_multilayer_board(6);
    const int nA = add_net(b, "A");
    const int nB = add_net(b, "B");
    add_smd_pad(b, nA, "U1", "1", 0, {4000, 6000});
    add_smd_pad(b, nA, "U2", "1", 2, {16000, 6000});
    const int u01 = add_via_padstack(b, "U01", 220, 100, ViaKind::Micro, 0, 1);
    const int u12 = add_via_padstack(b, "U12", 220, 100, ViaKind::Micro, 1, 2);
    const int u23 = add_via_padstack(b, "U23", 220, 100, ViaKind::Micro, 2, 3);
    b.via_span_rules.allow_stacked_microvias = true;
    b.via_span_rules.max_stacked_microvias = 2;
    b.via_span_rules.min_stagger_um = 250.0;
    b.via_span_rules.stack_alignment_tol_um = 1.0;

    const Vec2 xy{10000, 6000};
    RouterOptions o = clean_opts();

    SECTION("L0-L1 + L1-L2 stacked micro-vias accepted when aligned and within max_stacked_microvias") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].wires.push_back({0, 150, {{4000, 6000}, xy}});
        r.nets[0].vias.push_back({u01, xy});
        r.nets[0].vias.push_back({u12, xy});
        r.nets[0].wires.push_back({2, 150, {xy, {16000, 6000}}});

        CHECK(verify_routes(b, r, o).empty());
        CHECK(validate_via_span_rules(b, r).empty());
        CHECK(krtest::copper_connected(b, r, nA));

        // Slightly within alignment tolerance (0.5 um <= 1.0 um) is still accepted as stacked.
        r.nets[0].vias[1].pos = xy + Vec2{0.5, 0.0};
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("off-center micro-via below min_stagger_um is rejected; >= min_stagger_um accepted") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias.push_back({u01, xy});
        r.nets[0].vias.push_back({u12, xy + Vec2{50, 0}});  // off-center and < 250 um
        CHECK(has_violation(verify_routes(b, r, o), "staggered micro-vias too close"));

        r.nets[0].vias[1].pos = xy + Vec2{249, 0};
        CHECK(has_violation(verify_routes(b, r, o), "staggered micro-vias too close"));

        r.nets[0].vias[1].pos = xy + Vec2{250, 0};
        CHECK(verify_routes(b, r, o).empty());

        r.nets[0].vias[1].pos = xy + Vec2{251, 0};
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("3-deep stacked micro-via chain rejected at max_stacked=2, accepted at max_stacked=3") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias.push_back({u01, xy});
        r.nets[0].vias.push_back({u12, xy});
        r.nets[0].vias.push_back({u23, xy});
        CHECK(has_violation(verify_routes(b, r, o), "exceeds max_stacked_microvias"));
        CHECK(has_issue_code(validate_via_span_rules(b, r), "microvia_stack_depth"));

        b.via_span_rules.max_stacked_microvias = 3;
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("stacking forbidden rejects concentric L0-L1 + L1-L2 and enforces stagger against fixed micro-via") {
        b.via_span_rules.allow_stacked_microvias = false;
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias.push_back({u01, xy});
        r.nets[0].vias.push_back({u12, xy});
        CHECK(has_violation(verify_routes(b, r, o), "stacked micro-vias forbidden"));

        // Fixed micro-via L0-L1 + routed micro-via L1-L2:
        Board bf = b;
        bf.fixed_vias.push_back({nA, u01, xy});
        RouteResult rf;
        rf.nets.resize(2);
        rf.nets[0].vias.push_back({u12, xy});
        CHECK(has_violation(verify_routes(bf, rf, o), "stacked micro-vias forbidden"));
        rf.nets[0].vias[0].pos = xy + Vec2{200, 0};
        CHECK(has_violation(verify_routes(bf, rf, o), "staggered micro-vias too close"));
        rf.nets[0].vias[0].pos = xy + Vec2{250, 0};
        CHECK(verify_routes(bf, rf, o).empty());

        // Fixed micro-via with stacking enabled:
        bf.via_span_rules.allow_stacked_microvias = true;
        rf.nets[0].vias[0].pos = xy;
        CHECK(verify_routes(bf, rf, o).empty());
    }

    SECTION("different-net adjacent micro-vias still collide on shared landing layer L1") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[nA].vias.push_back({u01, xy});
        r.nets[nB].vias.push_back({u12, xy});
        CHECK_FALSE(verify_routes(b, r, o).empty());
    }

    SECTION("same-net same-span micro-vias obey ordinary hole-to-hole spacing") {
        RouteResult r;
        r.nets.resize(2);
        r.nets[nA].vias.push_back({u01, xy});
        r.nets[nA].vias.push_back({u01, xy + Vec2{100, 0}});
        CHECK(has_violation(verify_routes(b, r, o), "via holes too close"));
    }
}

TEST_CASE("via-in-pad policy enforces global, per-footprint, per-pad, per-net-class and cap mode",
          "[via_spans][verify]") {
    Board b = make_multilayer_board(4);
    const int nHdi = add_net(b, "SIG_HDI", 150, 150, "HDI");
    const int nPwr = add_net(b, "PWR", 250, 200, "POWER");
    add_smd_pad(b, nHdi, "U1", "A1", 0, {5000, 5000}, 250);
    add_smd_pad(b, nHdi, "U1", "A2", 0, {8000, 5000}, 250);
    add_smd_pad(b, nHdi, "U2", "B1", 0, {11000, 5000}, 250);
    add_smd_pad(b, nPwr, "U3", "C1", 0, {14000, 5000}, 250);
    add_th_pad(b, nHdi, "J1", "1", {17000, 5000}, 350);

    const int u_capped = add_via_padstack(b, "U_CAP", 200, 100, ViaKind::Micro, 0, 1, /*plugged=*/true);
    const int u_bare = add_via_padstack(b, "U_BARE", 200, 100, ViaKind::Micro, 0, 1, /*plugged=*/false);
    const int bl_bot = add_via_padstack(b, "BL_BOT", 250, 120, ViaKind::Blind, 2, 3, /*plugged=*/false);
    RouterOptions o = clean_opts();

    auto test_via_at = [&](const Board& brd, int net, int ps, Vec2 pos) {
        RouteResult r;
        r.nets.resize(brd.nets.size());
        r.nets[static_cast<std::size_t>(net)].vias.push_back({ps, pos});
        return verify_routes(brd, r, o);
    };

    SECTION("default forbidden when policy enforced; opposite-side blind via under SMD pad allowed") {
        b.via_span_rules.via_in_pad.enforce = true;
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {5000, 5000}), "via-in-pad forbidden"));
        // Opposite-side blind via (L2-L3) beneath F.Cu SMD pad (L0) shares no layer -> legal!
        CHECK(test_via_at(b, nHdi, bl_bot, {5000, 5000}).empty());
    }

    SECTION("per-pad permission and plugged/capped vs bare pad constraint") {
        b.via_span_rules.via_in_pad.allowed_pads = {"U1-A1"};
        b.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::RequirePluggedOrCapped;

        CHECK(test_via_at(b, nHdi, u_capped, {5000, 5000}).empty());
        CHECK(has_violation(test_via_at(b, nHdi, u_bare, {5000, 5000}), "bare via-in-pad forbidden"));
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {8000, 5000}), "via-in-pad forbidden"));

        // Allowing bare vias accepts u_bare on U1-A1.
        b.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::Any;
        CHECK(test_via_at(b, nHdi, u_bare, {5000, 5000}).empty());
    }

    SECTION("per-footprint permission with per-pad forbid override") {
        b.via_span_rules.via_in_pad.allowed_footprints = {"U1"};
        b.via_span_rules.via_in_pad.forbidden_pads = {"U1-A2"};

        CHECK(test_via_at(b, nHdi, u_capped, {5000, 5000}).empty());
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {8000, 5000}), "via-in-pad forbidden"));
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {11000, 5000}), "via-in-pad forbidden"));
    }

    SECTION("per-net-class permission with per-footprint forbid override") {
        b.via_span_rules.via_in_pad.allowed_net_classes = {"HDI"};
        b.via_span_rules.via_in_pad.forbidden_footprints = {"U2"};

        CHECK(test_via_at(b, nHdi, u_capped, {5000, 5000}).empty());
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {11000, 5000}), "via-in-pad forbidden"));
        CHECK(has_violation(test_via_at(b, nPwr, u_capped, {14000, 5000}), "via-in-pad forbidden"));
    }

    SECTION("global permission with per-net-class forbid and through-hole pad guard") {
        b.via_span_rules.via_in_pad.allow_global = true;
        b.via_span_rules.via_in_pad.forbidden_net_classes = {"POWER"};

        CHECK(test_via_at(b, nHdi, u_capped, {5000, 5000}).empty());
        CHECK(has_violation(test_via_at(b, nPwr, u_capped, {14000, 5000}), "via-in-pad forbidden"));
        // Through-hole pad still forbidden by default even under global allow.
        CHECK(has_violation(test_via_at(b, nHdi, u_capped, {17000, 5000}), "through-hole pad"));

        b.via_span_rules.via_in_pad.allow_through_hole_pad = true;
        CHECK(test_via_at(b, nHdi, u_capped, {17000, 5000}).empty());
    }
}

TEST_CASE("backdrill, max stub-span, and drill-pair validation rules", "[via_spans][verify]") {
    SECTION("10L backdrill and max_stub_layers / max_stub_um enforcement") {
        Board b = make_multilayer_board(10);
        const int nSig = add_net(b, "HS_CLK", 150, 150, "HS");
        add_smd_pad(b, nSig, "U1", "1", 0, {4000, 6000});
        add_smd_pad(b, nSig, "U2", "1", 1, {16000, 6000});
        const int th = add_via_padstack(b, "TH", 500, 250, ViaKind::Through, 0, 9);
        const int th_bd = add_via_padstack(b, "TH_BD", 500, 250, ViaKind::Through, 0, 9, false, 3, 9);

        b.via_span_rules.max_stub_layers = 2;
        b.via_span_rules.backdrill_allowed = true;
        b.via_span_rules.dielectric_thickness_um = 150.0;
        b.via_span_rules.max_stub_um = 200.0;

        RouteResult r;
        r.nets.resize(1);
        r.nets[0].wires.push_back({0, 150, {{4000, 6000}, {10000, 6000}}});
        r.nets[0].vias.push_back({th, {10000, 6000}});  // stub = 9 - 1 = 8 layers > 2
        r.nets[0].wires.push_back({1, 150, {{10000, 6000}, {16000, 6000}}});

        auto vs = verify_routes(b, r, clean_opts());
        CHECK(has_violation(vs, "exceeds max_stub_layers"));
        CHECK(has_violation(vs, "exceeds max_stub_um"));

        // Backdrilled from layer 3..9 leaves effective barrel 0..2 -> stub = 1 layer (150 um <= 200 um).
        r.nets[0].vias[0].padstack = th_bd;
        CHECK(effective_via_span(b, b.vias[static_cast<std::size_t>(th_bd)]) == LayerSpan{0, 2});
        CHECK(verify_routes(b, r, clean_opts()).empty());
        CHECK(krtest::copper_connected(b, r, nSig));

        // Top-side backdrill effective span helper check too.
        ViaPadstack top_bd = b.vias[static_cast<std::size_t>(th)];
        top_bd.backdrill_from = 0;
        top_bd.backdrill_to = 5;
        CHECK(effective_via_span(top_bd, 10) == LayerSpan{6, 9});

        // Backdrill cutting active signal layer L1 must be rejected.
        b.vias[static_cast<std::size_t>(th_bd)].backdrill_from = 1;
        b.vias[static_cast<std::size_t>(th_bd)].backdrill_to = 9;
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "backdrill removes a layer"));

        // Backdrill when forbidden must be rejected.
        b.via_span_rules.backdrill_allowed = false;
        b.vias[static_cast<std::size_t>(th_bd)].backdrill_from = 3;
        CHECK(has_issue_code(validate_via_span_rules(b), "backdrill_forbidden"));
    }

    SECTION("invalid drill-pair rules, forbidden layer jumps, and size floors") {
        Board b = make_multilayer_board(4);
        const int nA = add_net(b, "A", 150, 150, "HDI");
        const int ok_bl = add_via_padstack(b, "BL01", 350, 150, ViaKind::Blind, 0, 1);
        const int small_bl = add_via_padstack(b, "BL01_SMALL", 250, 100, ViaKind::Blind, 0, 1);
        const int unallowed_bu = add_via_padstack(b, "BU12", 350, 150, ViaKind::Buried, 1, 2);

        DrillPairRule rule_bl;
        rule_bl.kind = ViaKind::Blind;
        rule_bl.layer_from = 0;
        rule_bl.layer_to = 1;
        rule_bl.min_diameter_um = 300;
        rule_bl.min_drill_um = 120;
        rule_bl.net_class = "HDI";
        b.via_span_rules.drill_pairs = {rule_bl};
        b.via_span_rules.enforce_drill_pairs = true;

        RouteResult r;
        r.nets.resize(1);
        r.nets[nA].vias.push_back({ok_bl, {10000, 6000}});
        CHECK(verify_routes(b, r, clean_opts()).empty());

        r.nets[nA].vias[0].padstack = small_bl;
        auto vs_small = verify_routes(b, r, clean_opts());
        CHECK(has_violation(vs_small, "diameter"));
        CHECK(has_violation(vs_small, "drill"));

        r.nets[nA].vias[0].padstack = unallowed_bu;
        CHECK(has_violation(verify_routes(b, r, clean_opts()), "not in allowed drill-pair rules"));

        // Invalid DrillPairRule configurations and bad backdrill spans.
        Board bad = make_multilayer_board(4);
        DrillPairRule r_bad_micro;
        r_bad_micro.kind = ViaKind::Micro;
        r_bad_micro.layer_from = 0;
        r_bad_micro.layer_to = 2;
        r_bad_micro.max_microvia_span = 1;
        r_bad_micro.max_stacked_microvias = -1;
        r_bad_micro.min_stagger_um = -10.0;
        r_bad_micro.max_stub_layers = -2;
        r_bad_micro.max_stub_um = -5.0;
        r_bad_micro.min_diameter_um = 100;
        r_bad_micro.min_drill_um = 150;

        DrillPairRule r_zero_micro;
        r_zero_micro.kind = ViaKind::Micro;
        r_zero_micro.max_microvia_span = 0;

        DrillPairRule r_bad_len;
        r_bad_len.kind = ViaKind::Through;
        r_bad_len.min_diameter_um = -5.0;

        bad.via_span_rules.drill_pairs = {r_bad_micro, r_zero_micro, r_bad_len};
        bad.via_span_rules.backdrill_allowed = true;
        add_via_padstack(bad, "BD_HALF", 500, 250, ViaKind::Through, 0, 3, false, 2, -1);
        add_via_padstack(bad, "BD_MID", 500, 250, ViaKind::Through, 0, 3, false, 1, 2);
        add_via_padstack(bad, "BD_ALL", 500, 250, ViaKind::Through, 0, 3, false, 0, 3);
        add_via_padstack(bad, "BD_OOB", 500, 250, ViaKind::Blind, 0, 1, false, 2, 3);

        const auto issues = validate_via_span_rules(bad);
        CHECK(has_issue_code(issues, "forbidden_layer_jump"));
        CHECK(has_issue_code(issues, "invalid_rule"));
        CHECK(has_issue_code(issues, "invalid_backdrill"));
    }
}

TEST_CASE("span-aware verifier respects keepouts, cutouts, mask claims, and through-via fast path",
          "[via_spans][verify]") {
    Board b = make_multilayer_board(4);
    const int nA = add_net(b, "A");
    const int nB = add_net(b, "B");
    const int bl01 = add_via_padstack(b, "BL01", 400, 150, ViaKind::Blind, 0, 1);
    const int bu12 = add_via_padstack(b, "BU12", 400, 150, ViaKind::Buried, 1, 2);

    // Keepouts on L3 (B.Cu) must not block an L0-L1 blind via, while L1 keepout must block it.
    b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(9000, 5000, 11000, 7000), -1.0, -1, "bot_ko"});
    b.keepouts.push_back({Keepout::Kind::Via, 3, Shape::rect(9000, 5000, 11000, 7000), -1.0, -1, "bot_vko"});
    b.keepouts.push_back({Keepout::Kind::Wire, 0, Shape::rect(9000, 5000, 11000, 7000), -1.0, -1, "top_wko"});
    b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(4000, 4000, 5000, 5000), 50.0, -1, "top_mask", 50.0, true});
    b.cutouts.push_back(Shape::rect(17000, 9000, 18500, 10500));

    RouteResult r;
    r.nets.resize(2);
    // Blind L0-L1 via at (10000, 6000): passes L3 All/Via keepouts and L0 WireKeepout cleanly!
    r.nets[nA].vias.push_back({bl01, {10000, 6000}});
    // Buried L1-L2 via at (4500, 4500) under F.Mask claimable aperture (L0): does NOT claim it!
    r.nets[nB].vias.push_back({bu12, {4500, 4500}});
    r.nets[nA].vias.push_back({bl01, {4500, 4500}});  // only Net A touches L0 mask aperture!
    // Note: keep BL01 and BU12 separated on L1 by placing Net B's buried via at (4500, 4500) and Net A's at (4900, 4500)?
    // Better: test mask claim with buried via on Net B at (4500, 4500) and wire on Net A on L0 at (4500, 4500):
    r.nets[nA].vias.pop_back();
    r.nets[nA].wires.push_back({0, 200, {{4200, 4500}, {4800, 4500}}});
    CHECK(verify_routes(b, r, clean_opts()).empty());

    // Now if Net B uses a blind L0-L1 via touching the L0 mask aperture too, both nets contest it!
    r.nets[nB].vias[0] = {bl01, {4500, 4500}};
    CHECK(has_violation(verify_routes(b, r, clean_opts()), "solder-mask aperture"));

    // Wire in WireKeepout on L0 violates.
    RouteResult r_wko;
    r_wko.nets.resize(2);
    r_wko.nets[nA].wires.push_back({0, 200, {{9500, 6000}, {10500, 6000}}});
    CHECK_FALSE(verify_routes(b, r_wko, clean_opts()).empty());

    // Via outside board outline violates; invalid padstack index violates.
    RouteResult r_oob;
    r_oob.nets.resize(2);
    r_oob.nets[nA].vias.push_back({bl01, {25000, 6000}});
    r_oob.nets[nA].vias.push_back({99, {10000, 6000}});
    auto vs_oob = verify_routes(b, r_oob, clean_opts());
    CHECK(has_violation(vs_oob, "outside board outline"));
    CHECK(has_violation(vs_oob, "invalid via padstack"));

    // Through-via-only fast path check: board with only default through via stays fast-path clean.
    Board fast = make_multilayer_board(4);
    add_net(fast, "N1");
    const int th = add_via_padstack(fast, "TH", 600, 300, ViaKind::Through, -1, -1);
    CHECK(is_through_only_board(fast));
    RouteResult rf;
    rf.nets.resize(1);
    rf.nets[0].vias.push_back({th, {10000, 6000}});
    CHECK(verify_routes(fast, rf, clean_opts()).empty());
}

TEST_CASE("span-aware edge cases: DrillPairRule micro limits, static obstacles, fixed copper, and overlaps",
          "[via_spans][verify]") {
    Board b = make_multilayer_board(4);
    const int nA = add_net(b, "A");
    const int nB = add_net(b, "B");
    const int bl01 = add_via_padstack(b, "BL01", 400, 150, ViaKind::Blind, 0, 1);
    const int u01 = add_via_padstack(b, "U01", 200, 100, ViaKind::Micro, 0, 1);
    const int u12 = add_via_padstack(b, "U12", 200, 100, ViaKind::Micro, 1, 2);
    const int u23 = add_via_padstack(b, "U23", 200, 100, ViaKind::Micro, 2, 3);
    RouterOptions o = clean_opts();

    SECTION("DrillPairRule micro-via stack/stagger overrides and board-only FixedVia validation") {
        DrillPairRule d01, d12, d23;
        d01.kind = d12.kind = d23.kind = ViaKind::Micro;
        d01.layer_from = 0; d01.layer_to = 1;
        d12.layer_from = 1; d12.layer_to = 2;
        d23.layer_from = 2; d23.layer_to = 3;
        d01.max_stacked_microvias = d12.max_stacked_microvias = d23.max_stacked_microvias = 2;
        d01.min_stagger_um = d12.min_stagger_um = 260.0;
        b.via_span_rules.drill_pairs = {d01, d12, d23};
        b.via_span_rules.max_stacked_microvias = 3;  // rule tightens to 2

        // Board-only FixedVia validation catches 3-deep stack tightened by DrillPairRule.
        b.fixed_vias.push_back({nA, u01, {10000, 6000}});
        b.fixed_vias.push_back({nA, u12, {10000, 6000}});
        b.fixed_vias.push_back({nA, u23, {10000, 6000}});
        CHECK(has_issue_code(validate_via_span_rules(b), "microvia_stack_depth"));

        // Routed pair staggered below DrillPairRule's 260 um floor is rejected, >= 260 accepted.
        b.fixed_vias.clear();
        RouteResult r;
        r.nets.resize(2);
        r.nets[nA].vias.push_back({u01, {10000, 6000}});
        r.nets[nA].vias.push_back({u12, {10255, 6000}});
        CHECK(has_violation(verify_routes(b, r, o), "staggered micro-vias too close"));
        r.nets[nA].vias[1].pos = {10260, 6000};
        CHECK(verify_routes(b, r, o).empty());
    }

    SECTION("static keepouts, mask keepouts, edge, fixed wires, pad_clearances, and hole-to-copper") {
        // Explicit multi-layer pad built from two distinct LayerShapes (L0 and L3).
        Pad two_layer_pad;
        two_layer_pad.ref = "P1";
        two_layer_pad.pin = "1";
        two_layer_pad.net = nA;
        two_layer_pad.pos = {5000, 6000};
        two_layer_pad.copper.push_back({0, Shape::circle({5000, 6000}, 300)});
        two_layer_pad.copper.push_back({3, Shape::circle({5000, 6000}, 300)});
        b.pads.push_back(two_layer_pad);
        b.nets[nA].pads.push_back(0);

        b.fixed_wires.push_back({nB, 3, 200, {{10000, 3000}, {10000, 9000}}});
        b.fixed_wires.push_back({nA, 1, 200, {{10000, 6000}}});  // single-point fixed wire
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(2000, 2000, 3000, 3000), -1.0, -1, "all_ko"});
        b.keepouts.push_back({Keepout::Kind::Via, 1, Shape::rect(14000, 2000, 15000, 3000), -1.0, -1, "via_ko"});
        b.keepouts.push_back({Keepout::Kind::Mask, 0, Shape::rect(16000, 2000, 17000, 3000), 60.0, nB, "mask_ko", 80.0, false});
        b.keepouts.push_back({Keepout::Kind::All, 0, Shape::rect(12000, 8000, 13000, 9000), -1.0, nB, "net_ko"});

        PadClearance pc;
        pc.uuid = "pc1";
        pc.net = nB;
        pc.floor = 100;
        pc.copper.push_back({0, Shape::rect(7000, 8000, 8000, 9000)});
        b.pad_clearances.push_back(pc);

        // Blind L0-L1 via at (10000, 6000) clears L3 FixedWire; single-point routed wire on L0 also legal.
        RouteResult r;
        r.nets.resize(2);
        r.nets[nA].vias.push_back({bl01, {10000, 6000}});
        r.nets[nA].wires.push_back({0, 200, {{10000, 6000}}});
        CHECK(verify_routes(b, r, o).empty());

        // Trigger Edge, All-keepout, ViaKeepout, MaskKeepout, through-hole pad, and hole-to-copper violations.
        RouteResult bad;
        bad.nets.resize(2);
        bad.nets[nA].vias.push_back({bl01, {100, 6000}});     // too close to board edge
        bad.nets[nA].vias.push_back({bl01, {2500, 2500}});    // inside L0 All keepout
        bad.nets[nA].vias.push_back({bl01, {14500, 2500}});   // inside L1 ViaKeepout
        bad.nets[nA].vias.push_back({bl01, {16500, 2500}});   // inside L0 MaskKeepout owned by nB
        bad.nets[nA].vias.push_back({bl01, {5000, 6000}});    // drilled into same-net multilayer pad
        // Hole-to-copper violation: copper clears (annular r=200 + clearance=150 = 350 < 380),
        // but hole_clearance_um = 400 -> drill/2 + 400 = 475 > 380!
        RouterOptions o_hole = o;
        o_hole.hole_clearance_um = 400;
        bad.nets[nA].vias.push_back({bl01, {7500, 9380}});    // 380 um from pc1 top edge (y=9000)
        auto vs = verify_routes(b, bad, o_hole);
        CHECK(has_violation(vs, "clearance"));
        CHECK(has_violation(vs, "through-hole pad"));
        CHECK(has_violation(vs, "via hole too close to copper"));

        // Same-net overlapping vias (drill == 0 bypasses hole-to-hole and hits copper overlap):
        Board ov = make_multilayer_board(4);
        add_net(ov, "A");
        const int nd = add_via_padstack(ov, "ND", 400, 0, ViaKind::Blind, 0, 1);
        ov.fixed_vias.push_back({0, nd, {8000, 6000}});
        RouteResult rov;
        rov.nets.resize(1);
        rov.nets[0].vias.push_back({nd, {8100, 6000}});  // overlaps fixed via
        rov.nets[0].vias.push_back({nd, {12000, 6000}});
        rov.nets[0].vias.push_back({nd, {12100, 6000}});  // overlaps routed via
        auto vov = verify_routes(ov, rov, o);
        CHECK(vov.size() == 2);
        CHECK(has_violation(vov, "overlapping vias"));

        // Routed via with forbidden backdrill and out-of-range span reported via verify_routes.
        Board bd = make_multilayer_board(4);
        add_net(bd, "A");
        const int bad_bd = add_via_padstack(bd, "BAD_BD", 500, 250, ViaKind::Through, 0, 3, false, 2, 3);
        const int bad_sp = add_via_padstack(bd, "BAD_SP", 400, 150, ViaKind::Blind, 0, 9);
        RouteResult rbd;
        rbd.nets.resize(1);
        rbd.nets[0].vias.push_back({bad_bd, {6000, 6000}});
        rbd.nets[0].vias.push_back({bad_sp, {12000, 6000}});
        auto vbd = verify_routes(bd, rbd, o);
        CHECK(has_violation(vbd, "backdrilling is not allowed"));
        CHECK(has_violation(vbd, "out of range"));

        // Backdrill + stub check with pad & single-point fixed wire connected to a through via.
        Board st = make_multilayer_board(6);
        add_net(st, "A");
        add_th_pad(st, 0, "J1", "1", {6000, 6000}, 300);
        add_smd_pad(st, 0, "U1", "1", 0, {10000, 6000}, 300);
        st.fixed_wires.push_back({0, 1, 200, {{10000, 6000}}});
        const int th6 = add_via_padstack(st, "TH6", 500, 250, ViaKind::Through, 0, 5);
        st.via_span_rules.max_stub_layers = 1;
        RouteResult rst;
        rst.nets.resize(1);
        rst.nets[0].vias.push_back({th6, {10000, 6000}});  // connects L0 pad & L1 fixed wire -> stub 4 > 1
        CHECK(has_violation(verify_routes(st, rst, o), "exceeds max_stub_layers"));
    }
}
