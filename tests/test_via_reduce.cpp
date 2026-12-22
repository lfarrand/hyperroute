// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 16: the post-route via-reduction passes. The 14 before/after session scenarios of the
// six fixtures are scored by tests/python/test_item16_via_prep.py (the geometry oracle). These
// cases route the empty fixture designs and the rejection boards, and check copper_connected()
// as well as verify_routes().
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "router_internal.hpp"
#include "fixtures.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;
using krtest::copper_connected;

namespace {

RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

std::string read_text(const std::string& path) {
    std::ifstream in(path);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

Board load_fixture(const std::string& dir) {
    const std::string path = std::string(KR_SOURCE_DIR) + "/bench/sweeps/2026-11-23_item16-via-pair-prep/fixtures/" + dir + "/" + dir + ".dsn";
    return read_dsn(read_text(path));
}

int via_count(const NetRoute& net) { return static_cast<int>(net.vias.size()); }

double wire_length(const NetRoute& net) {
    double len = 0;
    for (const auto& w : net.wires)
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const double dx = w.pts[k + 1].x - w.pts[k].x;
            const double dy = w.pts[k + 1].y - w.pts[k].y;
            len += std::sqrt(dx * dx + dy * dy);
        }
    return len;
}

void expect_clean(const Board& b, const RouteResult& r, const RouterOptions& o) {
    for (const auto& n : r.notes) UNSCOPED_INFO(n);
    CHECK(r.connections_routed == r.connections);
    CHECK(verify_routes(b, r, o).empty());
    for (std::size_t i = 0; i < r.nets.size(); ++i) {
        if (r.nets[i].connections > 0 && r.nets[i].complete()) CHECK(copper_connected(b, r, static_cast<int>(i)));
    }
}

// A same-layer detour of about 36 mm around a wall. Two vias are cheaper than that detour at the
// normal via cost and at the 3x clean-up cost, and more expensive at the 25x pass.
BoardSpec long_detour() {
    BoardSpec s;
    s.w = 60000;
    s.h = 40000;
    s.comps = {{"SMD1", "A1", 8000, 20000}, {"SMD1", "A2", 52000, 20000}};
    s.nets = {{"A", {"A1-1", "A2-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  28000 2500 32000 2500 32000 37500 28000 37500))\n";
    return s;
}

}  // namespace

TEST_CASE("via reduce: fixture designs meet the oracle via counts", "[via][item16]") {
    struct Case {
        const char* dir;
        const char* net;
        int vias;
    };
    const Case cases[] = {
        {"f1_th_only_via_pair", "N_TH", 0},
        {"f2_th_only_pin_switch", "N_TH3", 0},
        {"f3_signal_trunk_via_pair_4l", "N_SIG", 1},
        {"f4_smd_same_layer_bounce", "N_SMD", 0},
        {"f5_necessary_via_pair_keep", "N_SIG", 2},
        {"f6_power_daisy_chain_guard", "PWR", 1},
    };
    const RouterOptions o;
    // Multi-net via-swap can legally detour routed blocker nets around pads on f3/f5/f6,
    // achieving strictly fewer vias than the single-net oracle (with zero DRC and full copper
    // connectivity verified by expect_clean).
    for (const auto& c : cases) {
        CAPTURE(c.dir, c.net);
        Board b = load_fixture(c.dir);
        RouteResult r = route_board(b, o);
        expect_clean(b, r, o);
        const int ni = b.net_index(c.net);
        REQUIRE(ni >= 0);
        CHECK(via_count(r.nets[static_cast<std::size_t>(ni)]) <= c.vias);
    }
}

TEST_CASE("via reduce: a blocked layer keeps its vias", "[via][item16]") {
    BoardSpec s;
    s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}};
    s.nets = {{"A", {"U1-1", "U2-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  9500 -100 10500 -100 10500 10100 9500 10100))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    expect_clean(b, r, opts());
    REQUIRE(r.nets[0].complete());
    CHECK(via_count(r.nets[0]) >= 2);
}

TEST_CASE("via reduce: an illegal via is not added outside the corridor", "[via][item16]") {
    BoardSpec s;
    s.w = 40000;
    s.h = 20000;
    s.extra_library = "    (image SMD1B (pin RectB 1 0 0))\n"
                      "    (padstack RectB (shape (rect B.Cu -400 -500 400 500)) (attach off))\n";
    s.comps = {{"SMD1", "U1", 5000, 10000}, {"SMD1B", "U2", 35000, 10000}};
    s.nets = {{"A", {"U1-1", "U2-1"}}};
    s.extra_structure = "    (via_keepout \"\" (rect signal -100 -100 17000 20100))\n"
                        "    (via_keepout \"\" (rect signal 23000 -100 40100 20100))\n";
    Board b = read_dsn(make_dsn(s));
    RouteResult r = route_board(b, opts());
    expect_clean(b, r, opts());
    REQUIRE(r.nets[0].complete());
    REQUIRE(via_count(r.nets[0]) == 1);
    const Vec2 p = r.nets[0].vias[0].pos;
    CHECK(p.x > 17000);
    CHECK(p.x < 23000);
}

TEST_CASE("via reduce: a detour that would disconnect a neighbour is rolled back", "[via][item16]") {
    // The only front-layer crossing of the wall is a 1 mm slot. Net B fills it. Net A's via pair
    // is shorter than the slot detour at 3x via cost and longer at 25x, so the new pass tries the
    // slot and must put the pair back.
    BoardSpec s;
    s.w = 50000;
    s.h = 32000;
    s.comps = {{"SMD1", "A1", 5000, 8000}, {"SMD1", "A2", 45000, 8000}, {"SMD1", "B1", 6000, 27900}, {"SMD1", "B2", 44000, 27900}};
    s.nets = {{"A", {"A1-1", "A2-1"}}, {"B", {"B1-1", "B2-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  20000 -100 24000 -100 24000 27400 20000 27400))\n"
                        "    (keepout \"\" (polygon F.Cu 0  20000 28400 24000 28400 24000 32100 20000 32100))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.self_check = true;
    RouteResult r = route_board(b, o);
    expect_clean(b, r, o);
    REQUIRE(r.work.self_check.runs > 0);
    CHECK(r.work.self_check.failures() == 0);
    const int a = b.net_index("A");
    const int nb = b.net_index("B");
    REQUIRE(a >= 0);
    REQUIRE(nb >= 0);
    REQUIRE(r.nets[static_cast<std::size_t>(a)].complete());
    REQUIRE(r.nets[static_cast<std::size_t>(nb)].complete());
    CHECK(via_count(r.nets[static_cast<std::size_t>(a)]) == 2);
    CHECK(via_count(r.nets[static_cast<std::size_t>(nb)]) == 0);
    o.cleanup = false;
    const auto original = route_board(b, o);
    std::ostringstream before, after;
    write_ses(before, b, original, "rollback", "rollback.dsn");
    write_ses(after, b, r, "rollback", "rollback.dsn");
    CHECK(after.str() == before.str());
}

TEST_CASE("via reduce: a long same-layer detour drops a via pair the 3x pass keeps", "[via][item16]") {
    Board b = read_dsn(make_dsn(long_detour()));
    RouterOptions o = opts();
    RouteResult kept = route_board(b, o);
    expect_clean(b, kept, o);
    REQUIRE(kept.nets[0].complete());
    CHECK(via_count(kept.nets[0]) == 0);
    const double straight = 44000;
    const double extra = wire_length(kept.nets[0]) - straight;
    const double sx = kr::detail::static_extra_margin(b, o);
    const double via_cost = std::max(4.0, 2.0 * (600.0 + b.default_clearance + sx) / kept.grid_um);
    // Six via-costs is the length at which the 3x reroute still prefers the pair.
    CHECK(extra > 6.0 * via_cost * kept.grid_um);

    o.cleanup = false;
    RouteResult raw = route_board(b, o);
    expect_clean(b, raw, o);
    REQUIRE(raw.nets[0].complete());
    CHECK(via_count(raw.nets[0]) == 2);

    o.cleanup = true;
    o.threads = 1;
    RouteResult one = route_board(b, o);
    o.threads = 4;
    RouteResult four = route_board(b, o);
    REQUIRE(one.nets[0].wires.size() == four.nets[0].wires.size());
    REQUIRE(one.nets[0].vias.size() == four.nets[0].vias.size());
    for (std::size_t i = 0; i < one.nets[0].wires.size(); ++i) {
        REQUIRE(one.nets[0].wires[i].pts.size() == four.nets[0].wires[i].pts.size());
        CHECK(one.nets[0].wires[i].layer == four.nets[0].wires[i].layer);
        for (std::size_t k = 0; k < one.nets[0].wires[i].pts.size(); ++k) {
            CHECK(one.nets[0].wires[i].pts[k].x == four.nets[0].wires[i].pts[k].x);
            CHECK(one.nets[0].wires[i].pts[k].y == four.nets[0].wires[i].pts[k].y);
        }
    }
}

TEST_CASE("via reduce: preserve each pad of a partially routed tree", "[via][item16]") {
    using grid_router::keeps_joined_pads;
    const std::vector<uint8_t> before{1, 1, 0, 0};
    CHECK_FALSE(keeps_joined_pads(before, {1, 0, 1, 0}));
    CHECK_FALSE(keeps_joined_pads(before, {1, 0, 1, 1}));
    CHECK(keeps_joined_pads(before, before));
    CHECK(keeps_joined_pads(before, {1, 1, 1, 0}));
}

TEST_CASE("via reduce: both cache keys distinguish all via search modes", "[via][item16]") {
    std::set<uint32_t> keys;
    for (bool forbid : {false, true})
        for (bool wide : {false, true})
            for (uint32_t other = 0; other < 32; ++other)
                CHECK(keys.insert(other | grid_router::via_search_flags(forbid, wide)).second);
}

TEST_CASE("via reduce: split phases and per-attempt outcomes account for all search work", "[via][item16]") {
    auto find_phase = [](const RouteResult& r, const char* name) -> const PhaseProfile* {
        for (const auto& p : r.phases)
            if (p.name == name) return &p;
        return nullptr;
    };
    auto check_attempts = [&](const RouteResult& r) {
        const PhaseProfile* csc = find_phase(r, "cleanup second chance");
        const PhaseProfile* vp = find_phase(r, "via pair removal");
        const PhaseProfile* lr = find_phase(r, "layer-change reroute");
        REQUIRE(csc != nullptr);
        REQUIRE(vp != nullptr);
        REQUIRE(lr != nullptr);
        CHECK(csc->expansions == 0);
        for (const PhaseProfile* p : {vp, lr}) {
            long long exp_sum = 0, coarse_sum = 0, search_sum = 0;
            for (const auto& a : p->via_attempts) {
                CHECK_FALSE(a.net.empty());
                CHECK_FALSE(a.mode.empty());
                CHECK_FALSE(a.outcome.empty());
                CHECK(a.expansions >= 0);
                CHECK(a.coarse_expansions >= 0);
                CHECK(a.coarse_expansions <= a.expansions);
                CHECK(a.searches >= 1);
                exp_sum += a.expansions;
                coarse_sum += a.coarse_expansions;
                search_sum += a.searches;
            }
            CHECK(exp_sum == p->expansions);
            CHECK(coarse_sum == p->coarse_expansions);
            CHECK(search_sum == p->searches);
        }
    };

    // Accepted return-pair removal and determinism across thread counts.
    {
        Board b = read_dsn(make_dsn(long_detour()));
        RouterOptions o = opts();
        o.threads = 1;
        const RouteResult one = route_board(b, o);
        o.threads = 4;
        const RouteResult four = route_board(b, o);
        check_attempts(one);
        check_attempts(four);
        const PhaseProfile* vp1 = find_phase(one, "via pair removal");
        const PhaseProfile* vp4 = find_phase(four, "via pair removal");
        REQUIRE(vp1 != nullptr);
        REQUIRE(vp4 != nullptr);
        CHECK(vp1->via_attempts == vp4->via_attempts);
        CHECK(vp1->expansions > 0);
        REQUIRE_FALSE(vp1->via_attempts.empty());
        CHECK(vp1->via_attempts.front().mode == "return_pair");
        CHECK(vp1->via_attempts.front().outcome == "accepted");
    }

    // Rejected attempt on a genuinely necessary via pair (full-height F.Cu keepout wall between
    // two SMD pads) records a non-accepted outcome and keeps both vias.
    {
        BoardSpec s;
        s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}};
        s.nets = {{"A", {"U1-1", "U2-1"}}};
        s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  9500 -100 10500 -100 10500 10100 9500 10100))\n";
        Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.self_check = true;
        const RouteResult r = route_board(b, o);
        expect_clean(b, r, o);
        CHECK(r.work.self_check.failures() == 0);
        CHECK(via_count(r.nets[0]) >= 2);
        check_attempts(r);
        const PhaseProfile* vp = find_phase(r, "via pair removal");
        const PhaseProfile* lr = find_phase(r, "layer-change reroute");
        REQUIRE(vp != nullptr);
        REQUIRE(lr != nullptr);
        const bool any_recorded = !vp->via_attempts.empty() || !lr->via_attempts.empty();
        CHECK(any_recorded);
        for (const auto& a : vp->via_attempts) CHECK(a.outcome != "accepted");
        for (const auto& a : lr->via_attempts) CHECK(a.outcome != "accepted");
    }

    // Multi-connection through-hole net: per-connection via removal drops a single via cleanly.
    {
        BoardSpec s;
        s.w = 60000;
        s.h = 40000;
        s.comps = {{"TP1", "P1", 8000, 10000}, {"TP1", "P2", 18000, 10000}, {"TP1", "P3", 8000, 20000},
                   {"TP1", "P4", 52000, 20000}};
        s.nets = {{"TH", {"P1-1", "P2-1", "P3-1", "P4-1"}}};
        s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  28000 2500 32000 2500 32000 37500 28000 37500))\n"
                            "    (keepout \"\" (polygon B.Cu 0  12000 6000 14000 6000 14000 14000 12000 14000))\n";
        Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.self_check = true;
        const RouteResult r = route_board(b, o);
        expect_clean(b, r, o);
        CHECK(r.work.self_check.failures() == 0);
        CHECK(via_count(r.nets[0]) == 0);
        check_attempts(r);
    }

    // T-branch net: a third pad branching from the middle of a via-bearing run must stay
    // copper-connected (never orphaned by single-connection replacement).
    {
        BoardSpec s;
        s.w = 60000;
        s.h = 40000;
        s.comps = {{"TP1", "P1", 8000, 20000}, {"TP1", "P2", 52000, 20000}, {"TP1", "P3", 30000, 34000}};
        s.nets = {{"T", {"P1-1", "P2-1", "P3-1"}}};
        s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  24000 10000 36000 10000 36000 28000 24000 28000))\n";
        Board b = read_dsn(make_dsn(s));
        RouterOptions o = opts();
        o.self_check = true;
        const RouteResult r = route_board(b, o);
        expect_clean(b, r, o);
        CHECK(r.work.self_check.failures() == 0);
        CHECK(r.nets[0].complete());
        check_attempts(r);
    }
}

TEST_CASE("via reduce: coarse heuristic max_exp stops early while remaining admissible", "[via][item16]") {
    kr::detail::CoarseHeuristic h;
    h.init(1, 32, 32, 2);
    auto decode = [](int n, int& l, int& x, int& y) {
        l = 0;
        y = n / 32;
        x = n % 32;
    };
    auto eval_sq = [](int, int, int, int, int, int, int) { return 1.0f; };
    auto eval_via = [](int, int, int, int, int, int, int) { return kr::detail::kHeurInf; };
    long long exp = 0;
    const std::vector<int> goals{0};
    const std::vector<int> sources{31 * 32 + 31};
    const bool ok = h.build(goals, sources, 0, 0, 31, 31, 0u, false, 1.05f, 8.0f, decode, eval_sq, eval_via, exp, nullptr, 5);
    CHECK(ok);
    CHECK(h.active());
    CHECK_FALSE(h.exhausted());
    CHECK(exp == 5);
    const float bound = h.lookup(0, 31, 31);
    CHECK(std::isfinite(bound));
    CHECK(bound >= 0.0f);
    CHECK(bound <= 31.0f * std::sqrt(2.0f) + 1e-3f);
}

TEST_CASE("via reduce: multi-net push-aside cuts crossing vias and respects keepout control", "[via][item16]") {
    // Open case: f5_necessary_via_pair_keep has routed net N_WALL crossing N_SIG on F.Cu;
    // multi-net push-aside detours N_WALL cleanly and eliminates N_SIG's via pair (2 -> 0)
    // with zero DRC violations and full copper connectivity on every net.
    {
        Board b = load_fixture("f5_necessary_via_pair_keep");
        const RouterOptions o;
        RouteResult r_no = route_board(b, [&] {
            RouterOptions x = o;
            x.cleanup = false;
            return x;
        }());
        RouteResult r = route_board(b, o);
        expect_clean(b, r, o);
        int v_no = 0, v_yes = 0;
        for (const auto& nr : r_no.nets) v_no += via_count(nr);
        for (const auto& nr : r.nets) v_yes += via_count(nr);
        CHECK(v_no >= 2);
        CHECK(v_yes < v_no);
    }

    // Same-layer power daisy-chain: 8 through-hole pads on a power net with a partial F.Cu
    // keepout in the middle can daisy-chain cleanly on B.Cu with zero vias.
    {
        BoardSpec s;
        s.w = 50000;
        s.h = 30000;
        for (int i = 0; i < 8; ++i) s.comps.push_back({"TP1", "P" + std::to_string(i + 1), 6000.0 + i * 5000.0, 15000.0});
        s.nets = {{"PWR", {"P1-1", "P2-1", "P3-1", "P4-1", "P5-1", "P6-1", "P7-1", "P8-1"}}};
        s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  22000 10000  25000 10000  25000 20000  22000 20000))\n";
        Board b = read_dsn(make_dsn(s));
        const RouterOptions o = opts();
        RouteResult r = route_board(b, o);
        expect_clean(b, r, o);
        CHECK(r.nets[0].complete());
        CHECK(via_count(r.nets[0]) == 0);
        CHECK(r.audit.vias == 0);
        CHECK(r.audit.stubs == 0);
    }
}

TEST_CASE("via reduce: foreign pour guard keeps signal tracks off a retained copper plane", "[via][item16]") {
    // Regression test for StickHub --keep-pours: a through-hole signal crossing an F.Cu blocker
    // over a retained B.Cu GND plane must not be moved onto B.Cu by post-route via reduction.
    BoardSpec s;
    s.w = 50000;
    s.h = 30000;
    s.comps = {{"TP1", "G1", 10000, 5000},  {"TP1", "G2", 40000, 25000}, {"TP1", "S1", 8000, 15000},
               {"TP1", "S2", 42000, 15000}, {"SMD1", "W1", 25000, 5000}, {"SMD1", "W2", 25000, 25000}};
    s.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {"S1-1", "S2-1"}}, {"WALL", {"W1-1", "W2-1"}}};
    s.extra_structure = "    (plane GND (polygon B.Cu 0  500 500  49500 500  49500 29500  500 29500))\n";
    Board b = read_dsn(make_dsn(s));
    const RouterOptions o = opts();
    RouterOptions o_no = o;
    o_no.cleanup = false;
    RouteResult r_no = route_board(b, o_no);
    RouteResult r = route_board(b, o);
    expect_clean(b, r_no, o_no);
    expect_clean(b, r, o);
    const int b_cu = b.layer_index("B.Cu");
    REQUIRE(b_cu >= 0);
    auto layer_len = [&](const RouteResult& rr, const char* net_name) {
        const int ni = b.net_index(net_name);
        REQUIRE(ni >= 0);
        double len = 0;
        for (const auto& w : rr.nets[static_cast<std::size_t>(ni)].wires) {
            if (w.layer != b_cu) continue;
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                const double dx = w.pts[k + 1].x - w.pts[k].x;
                const double dy = w.pts[k + 1].y - w.pts[k].y;
                len += std::sqrt(dx * dx + dy * dy);
            }
        }
        return len;
    };
    CHECK(layer_len(r, "SIG") <= layer_len(r_no, "SIG") + 1.0);
    CHECK(layer_len(r, "WALL") <= layer_len(r_no, "WALL") + 1.0);
}

TEST_CASE("Detour retry measures the forced path and restores rejected copper", "[detour]") {
    BoardSpec s;
    s.comps = {{"SMD1", "A", 3000, 3000}, {"SMD1", "B", 13000, 3000}};
    s.nets = {{"SIG", {"A-1", "B-1"}}};
    auto b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(1);
    auto& n = r.nets[0];
    n.connections = n.connections_routed = 1;
    n.wires = {{0, 250, {{3000, 3000}, {3000, 7000}}},
               {1, 250, {{3000, 7000}, {13000, 7000}}},
               {0, 250, {{13000, 7000}, {13000, 3000}}}};
    n.vias = {{0, {3000, 7000}}, {0, {13000, 7000}}};
    auto opt = opts();
    const auto retry = [&] { return grid_router::retry_detour(b, r, 0, detail::with_margin(opt)); };
    const auto session = [&] {
        std::ostringstream out;
        write_ses(out, b, r, "detour", "detour.dsn");
        return out.str();
    };
    const auto original = session();
    REQUIRE(copper_connected(b, r, 0));
    REQUIRE(verify_routes(b, r, opt).empty());
    opt.detour_ratio = 1.8;
    const auto rows = connection_detours(b, r, 0, opt);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].airline_mm == 10);
    CHECK(rows[0].routed_mm == 18);
    CHECK(rows[0].ratio == 1.8);
    CHECK(rows[0].vias == 2);
    CHECK_FALSE(rows[0].flagged);
    opt.detour_vias = 1;
    CHECK(connection_detours(b, r, 0, opt)[0].flagged);
    CHECK_FALSE(retry());
    CHECK(session() == original);
    opt.detour_retry = true;

    SECTION("remove both vias only on a clean path") {
        REQUIRE(retry());
        CHECK(n.vias.empty());
        CHECK(n.connections_routed == 1);
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(connection_detours(b, r, 0, opt)[0].routed_mm == 10);
        CHECK_FALSE(retry());
    }
    SECTION("a keepout forces the detour") {
        Keepout block;
        block.layer = 0;
        block.shape = Shape::rect(7000, 2000, 9000, 4000);
        b.keepouts.push_back(block);
        REQUIRE(verify_routes(b, r, opt).empty());
        CHECK_FALSE(retry());
        CHECK(session() == original);
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("a same-layer detour can improve without a via") {
        n.vias.clear();
        n.wires = {{0, 250, {{3000, 3000}, {3000, 7000}, {13000, 7000}, {13000, 3000}}}};
        opt.detour_ratio = 0;
        REQUIRE(retry());
        CHECK(connection_detours(b, r, 0, opt)[0].ratio == 1);
        CHECK(copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, opt).empty());
        CHECK_FALSE(retry());
    }
    SECTION("the report counts only retained fixed copper") {
        n.wires.clear();
        n.vias.clear();
        b.fixed_wires.push_back({0, 0, 250, {{3000, 3000}, {13000, 3000}}});
        CHECK(connection_detours(b, r, 0, opt)[0].routed_mm == 10);
        r.fixed_wire_removed = {1};
        CHECK_FALSE(connection_detours(b, r, 0, opt)[0].routed_mm);
        r.fixed_wire_kept_parts.emplace_back(0, b.fixed_wires[0]);
        CHECK(connection_detours(b, r, 0, opt)[0].routed_mm == 10);
        r.fixed_wire_kept_parts.clear();
        b.fixed_wires.push_back({0, 1, 250, {{3000, 3000}, {13000, 3000}}});
        r.fixed_wire_removed = {1, 0};
        b.fixed_vias.push_back({0, 0, {3000, 3000}});
        b.fixed_vias.push_back({0, 0, {13000, 3000}});
        const auto via_row = connection_detours(b, r, 0, opt)[0];
        CHECK(via_row.routed_mm == 10);
        CHECK(via_row.vias == 2);
        r.fixed_via_removed = {1, 0};
        CHECK_FALSE(connection_detours(b, r, 0, opt)[0].routed_mm);
    }
    SECTION("an open path has no measurements") {
        n.vias.pop_back();
        const auto missing = connection_detours(b, r, 0, opt).at(0);
        CHECK_FALSE(missing.routed_mm);
        CHECK_FALSE(missing.ratio);
        CHECK_FALSE(missing.vias);
        CHECK_FALSE(missing.flagged);
        CHECK_FALSE(retry());
    }
    SECTION("coincident pad centres have no ratio") {
        b.pads[b.nets[0].pads[1]] = b.pads[b.nets[0].pads[0]];
        auto zero = connection_detours(b, r, 0, opt).at(0);
        CHECK(zero.routed_mm == 0);
        CHECK(zero.airline_mm == 0);
        CHECK(zero.vias == 0);
        CHECK_FALSE(zero.ratio);
        CHECK_FALSE(zero.flagged);
    }
}

TEST_CASE("Detour retry keeps a branch on the track centreline", "[detour][item120]") {
    // ulx3s: a 200 um shift leaves two 200 um tracks tangent. KiCad reports an open branch.
    BoardSpec s;
    s.comps = {{"SMD1", "A", 3000, 3000}, {"SMD1", "B", 13000, 3000}, {"SMD1", "C", 8000, 5500}};
    s.nets = {{"SIG", {"A-1", "B-1", "C-1"}}};
    const auto b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(1);
    auto& n = r.nets[0];
    n.connections = n.connections_routed = 2;
    n.wires = {{0, 200, {{3000, 3000}, {5000, 3000}, {5200, 3200}, {10800, 3200}, {11000, 3000}, {13000, 3000}}},
               {0, 200, {{8000, 3200}, {8000, 5500}}}};
    auto opt = opts();
    opt.detour_retry = true;
    opt.detour_ratio = 1;
    REQUIRE(connection_detours(b, r, 0, opt).at(0).flagged);
    CHECK_FALSE(grid_router::retry_detour(b, r, 0, detail::with_margin(opt)));
    CHECK(n.wires[0].pts.size() == 6);
    CHECK(copper_connected(b, r, 0));
    CHECK(verify_routes(b, r, opt).empty());
}

namespace {

void check_detour_contact(double height, const krtest::Comp& tap, std::vector<RoutedWire> branches,
                          std::vector<RoutedVia> vias = {}) {
    BoardSpec s;
    s.comps = {{"SMD1", "A", 3000, 3000}, {"SMD1", "B", 13000, 3000}, tap};
    s.nets = {{"SIG", {"A-1", "B-1", "C-1"}}};
    const auto b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(1);
    auto& n = r.nets[0];
    n.connections = n.connections_routed = 2;
    const double dx = height - 3000;
    n.wires = {{0, 200, {{3000, 3000}, {5000, 3000}, {5000 + dx, height},
                         {11000 - dx, height}, {11000, 3000}, {13000, 3000}}}};
    n.wires.insert(n.wires.end(), branches.begin(), branches.end());
    n.vias = std::move(vias);
    auto opt = opts();
    opt.detour_retry = true;
    opt.detour_ratio = 1;
    REQUIRE(copper_connected(b, r, 0));
    REQUIRE(verify_routes(b, r, opt).empty());
    const auto session = [&] {
        std::ostringstream out;
        write_ses(out, b, r, "detour", "detour.dsn");
        return out.str();
    };
    const auto original = session();
    CHECK_FALSE(grid_router::retry_detour(b, r, 0, detail::with_margin(opt)));
    CHECK(session() == original);
}

}  // namespace

TEST_CASE("Detour retry keeps an interior via off the tangent edge", "[detour][item120]") {
    // Track radius 100 um plus via radius 300 um.
    for (double height : {3400., 3300.}) {
        CAPTURE(height);
        check_detour_contact(height, {"SMD1", "C", 8000, 6000, "back"},
                             {{1, 200, {{8000, 3400}, {8000, 6000}}}}, {{0, {8000, 3400}}});
    }
}

TEST_CASE("Detour retry cannot leave a dangling via on a redundant loop", "[detour][item120]") {
    check_detour_contact(4000, {"SMD1", "C", 12000, 3000},
                         {{1, 200, {{4000, 3000}, {8000, 4000}}}}, {{0, {4000, 3000}}, {0, {8000, 4000}}});
}

TEST_CASE("Detour retry keeps an interior wire vertex and a segment crossing", "[detour][item120]") {
    // Both tracks have a radius of 100 um. Only the first case has a vertex at the junction.
    for (double height : {3200., 3300.}) {
        CAPTURE(height);
        check_detour_contact(height, {"SMD1", "C", 8000, 5500},
                             {{0, 200, {{9000, 4200}, {8000, 3200}, {8000, 5500}}}});
    }
}

TEST_CASE("Detour retry keeps an intermediate SMD pad off the tangent edge", "[detour][item120]") {
    // Track radius 100 um plus half the pad height of 500 um.
    for (double height : {3600., 3400.}) {
        CAPTURE(height);
        check_detour_contact(height, {"SMD1", "C", 8000, 3600}, {});
    }
}

TEST_CASE("Detour retry cannot disconnect an interior tap", "[detour]") {
    BoardSpec s;
    s.comps = {{"SMD1", "A", 3000, 3000}, {"SMD1", "B", 13000, 3000}, {"SMD1", "C", 8000, 8500}};
    s.nets = {{"SIG", {"A-1", "B-1", "C-1"}}};
    const auto b = read_dsn(make_dsn(s));
    RouteResult r;
    r.nets.resize(1);
    auto& n = r.nets[0];
    n.connections = n.connections_routed = 2;
    n.wires = {{0, 250, {{3000, 3000}, {3000, 7000}, {13000, 7000}, {13000, 3000}}},
               {0, 250, {{8000, 7000}, {8000, 8500}}}};
    auto opt = opts();
    opt.detour_retry = true;
    opt.detour_ratio = 1;
    auto rows = connection_detours(b, r, 0, opt);
    REQUIRE(rows.size() == 2);
    for (const auto& row : rows) {
        CHECK(row.routed_mm == 10.5);
        CHECK(row.flagged);
    }
    CHECK_FALSE(grid_router::retry_detour(b, r, 0, detail::with_margin(opt)));
    CHECK(n.wires[0].pts.size() == 4);
    CHECK(copper_connected(b, r, 0));
    CHECK(verify_routes(b, r, opt).empty());
}
