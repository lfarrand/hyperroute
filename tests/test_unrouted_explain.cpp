// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/conflict_sat.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/unrouted_explain.hpp"
#include "route_checks.hpp"
#include "fixtures.hpp"

using Catch::Matchers::ContainsSubstring;
using namespace kr;

namespace {

Board make_zone_board(int num_nets, double w_um = 20000.0, double h_um = 14000.0) {
    Board b;
    b.name = "unrouted_explain_synthetic";
    b.resolution_unit = "um";
    b.resolution_value = 10.0;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {w_um, 0.0}, {w_um, h_um}, {0.0, h_um}}};
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.vias.push_back(ViaPadstack{"Via[0-1]_600:300_um", 600.0, 300.0, 0, 1});
    b.nets.resize(static_cast<std::size_t>(num_nets));
    for (int i = 0; i < num_nets; ++i) {
        b.nets[static_cast<std::size_t>(i)].name = "N" + std::to_string(i + 1);
        b.nets[static_cast<std::size_t>(i)].width = 200.0;
        b.nets[static_cast<std::size_t>(i)].clearance = 200.0;
        b.nets[static_cast<std::size_t>(i)].via = 0;
    }
    return b;
}

void add_pad(Board& b, int net_id, const std::string& ref, const std::string& pin, int layer, Vec2 pos) {
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net_id;
    p.pos = pos;
    p.copper.push_back({layer, Shape::circle(pos, 250.0)});
    const int idx = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    b.nets[static_cast<std::size_t>(net_id)].pads.push_back(idx);
}

CandidateRoute make_track_cand(int cid, int layer, std::vector<Vec2> pts, double w = 200.0) {
    CandidateRoute c;
    c.candidate_id = cid;
    c.wires.push_back(RoutedWire{layer, w, std::move(pts)});
    c.connections_routed = 1;
    return c;
}

RouterOptions base_opts() {
    RouterOptions o;
    o.grid_um = 200.0;
    o.edge_clearance_um = 300.0;
    o.hole_clearance_um = 200.0;
    o.hole_to_hole_um = 200.0;
    o.clearance_margin_um = 10.0;
    o.routed_margin_um = 1.0;
    o.threads = 1;
    o.max_iterations = 6;
    o.repair_rounds = 2;
    return o;
}

std::string session_of(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "test", "test.dsn");
    return os.str();
}

struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        static int seq = 0;
        dir = std::filesystem::temp_directory_path() /
              ("kr_unrouted_explain_test_" + std::to_string(++seq));
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string at(const std::string& name) const { return (dir / name).string(); }
    std::string file(const std::string& name, const std::string& body) const {
        const std::filesystem::path p = dir / name;
        std::ofstream f(p, std::ios::binary);
        f << body;
        return p.string();
    }
};

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// 1-layer board with a narrow 2-track channel for N1, N2, N3 and a separate open channel for N4.
// Only 2 of {N1, N2, N3} can pass through the narrow channel; N4 routes freely outside it.
Board make_three_net_bottleneck_board() {
    krtest::BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 150;
    // Left pads (x=3000) and right pads (x=21000) for N1, N2, N3 around y=4000..7000;
    // N4 sits in an independent top lane at y=13000.
    s.comps = {
        {"SMD1", "L1", 3000, 4200},  {"SMD1", "R1", 21000, 4200},
        {"SMD1", "L2", 3000, 5600},  {"SMD1", "R2", 21000, 5600},
        {"SMD1", "L3", 3000, 7000},  {"SMD1", "R3", 21000, 7000},
        {"SMD1", "L4", 3000, 13000}, {"SMD1", "R4", 21000, 13000},
    };
    s.nets = {
        {"N1", {"L1-1", "R1-1"}},
        {"N2", {"L2-1", "R2-1"}},
        {"N3", {"L3-1", "R3-1"}},
        {"N4", {"L4-1", "R4-1"}},
    };
    // Keepout walls leave a 1100 um vertical slot (y=5050..6150) at x=9000..15000:
    // two 200 um tracks with 150 um clearance fit on grid rows y=5400 and y=5800
    // (350 um from each keepout > 250 um; 400 um pitch > 350 um); three tracks need
    // 2*350 + 2*250 = 1200 um > 1100 um and cannot fit.
    // A second wall seals y=6150..11200 so N1..N3 cannot detour through N4's top lane, while
    // y=11200..15500 stays completely open for N4.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  9000 0 15000 0 15000 5050 9000 5050))\n"
        "    (keepout \"\" (polygon F.Cu 0  9000 6150 15000 6150 15000 11200 9000 11200))\n"
        "    (keepout \"\" (polygon F.Cu 0  0 10500 9000 10500 9000 11200 0 11200))\n"
        "    (keepout \"\" (polygon F.Cu 0  15000 10500 24000 10500 24000 11200 15000 11200))\n";
    return read_dsn(krtest::make_dsn(s));
}

}  // namespace

TEST_CASE("unrouted_explain: 3-net minimal UNSAT core excludes unrelated 4th net and reports exact geometry",
          "[unrouted_explain]") {
    Board b = make_zone_board(4);
    add_pad(b, 0, "P1", "1", 0, {2000.0, 4000.0});
    add_pad(b, 0, "P1", "2", 0, {10000.0, 4000.0});
    add_pad(b, 1, "P2", "1", 0, {2000.0, 5000.0});
    add_pad(b, 1, "P2", "2", 0, {10000.0, 5000.0});
    add_pad(b, 2, "P3", "1", 0, {2000.0, 6000.0});
    add_pad(b, 2, "P3", "2", 0, {10000.0, 6000.0});
    add_pad(b, 3, "P4", "1", 0, {2000.0, 10500.0});
    add_pad(b, 3, "P4", "2", 0, {10000.0, 10500.0});

    // N1, N2, N3 contend for 2 horizontal tracks (y=4000 and y=5000) in the window;
    // N4 uses an unrelated track at y=10500 and MUST be excluded from the minimal UNSAT core.
    ConflictZone zone;
    zone.nets.push_back(ConflictZoneNet{
        0,
        {make_track_cand(0, 0, {{2000.0, 4000.0}, {10000.0, 4000.0}}),
         make_track_cand(1, 0, {{2000.0, 4000.0}, {3000.0, 5000.0}, {9000.0, 5000.0}, {10000.0, 4000.0}})},
        1});
    zone.nets.push_back(ConflictZoneNet{
        1,
        {make_track_cand(0, 0, {{2000.0, 5000.0}, {3000.0, 4000.0}, {9000.0, 4000.0}, {10000.0, 5000.0}}),
         make_track_cand(1, 0, {{2000.0, 5000.0}, {10000.0, 5000.0}})},
        1});
    zone.nets.push_back(ConflictZoneNet{
        2,
        {make_track_cand(0, 0, {{2000.0, 6000.0}, {3000.0, 4000.0}, {9000.0, 4000.0}, {10000.0, 6000.0}}),
         make_track_cand(1, 0, {{2000.0, 6000.0}, {3000.0, 5000.0}, {9000.0, 5000.0}, {10000.0, 6000.0}})},
        1});
    zone.nets.push_back(ConflictZoneNet{
        3, {make_track_cand(0, 0, {{2000.0, 10500.0}, {10000.0, 10500.0}})}, 1});

    const RouterOptions opt = base_opts();
    const WindowBoxUm explicit_win{1500.0, 3500.0, 10500.0, 6500.0, true};
    const ScopedUnroutedCore core = build_scoped_unsat_core_explanation(b, opt, zone, explicit_win);

    REQUIRE(core.present);
    REQUIRE(core.has_core);
    REQUIRE_FALSE(core.bare_board_proven);
    CHECK(core.status == "window_unsat_core");
    CHECK(core.reason.empty());
    CHECK(core.core_net_ids == std::vector<int>{0, 1, 2});
    CHECK(core.core_nets == std::vector<std::string>{"N1", "N2", "N3"});
    CHECK(core.window == explicit_win);
    REQUIRE(core.candidates_per_net.size() == 3);
    CHECK(core.candidates_per_net[0] == NetCandidateCount{0, "N1", 2});
    CHECK(core.candidates_per_net[1] == NetCandidateCount{1, "N2", 2});
    CHECK(core.candidates_per_net[2] == NetCandidateCount{2, "N3", 2});
    CHECK(core.total_candidates_tried == 6);
    CHECK_THAT(core.statement, ContainsSubstring("no solution among 6 candidates in this window"));
    CHECK(verify_scoped_core_wording(core, "3net").empty());

    // Exact contended tracks reported on F.Cu, strictly excluding N4.
    REQUIRE_FALSE(core.contended.empty());
    bool saw_lane_4000 = false;
    bool saw_lane_5000 = false;
    for (const auto& c : core.contended) {
        CHECK(c.kind == "track");
        CHECK(c.layer == 0);
        CHECK(c.layer_name == "F.Cu");
        for (const auto& nm : c.nets) {
            CHECK(nm != "N4");
        }
        if (std::abs(c.y_um - 4000.0) < 1.0 && std::abs(c.y2_um - 4000.0) < 1.0 && c.nets.size() == 3) {
            saw_lane_4000 = true;
        }
        if (std::abs(c.y_um - 5000.0) < 1.0 && std::abs(c.y2_um - 5000.0) < 1.0 && c.nets.size() == 3) {
            saw_lane_5000 = true;
        }
    }
    CHECK(saw_lane_4000);
    CHECK(saw_lane_5000);

    // JSON & text serialization checks.
    const std::string json = scoped_core_to_json(core);
    CHECK_THAT(json, ContainsSubstring("\"schema_version\": \"unrouted_explain.v1\""));
    CHECK_THAT(json, ContainsSubstring("\"core_nets\": [\"N1\", \"N2\", \"N3\"]"));
    CHECK_THAT(json, ContainsSubstring("\"x0_um\": 1500"));
    CHECK_THAT(json, ContainsSubstring("\"total_candidates_tried\": 6"));
    CHECK_THAT(json, ContainsSubstring("no solution among 6 candidates in this window"));
    CHECK(json.find("\"N4\"") == std::string::npos);
    const std::string text = scoped_core_to_text(core);
    CHECK(verify_explanation_text_wording(text, true, false, "3net.text").empty());
    CHECK_THAT(text, ContainsSubstring("core nets: [N1, N2, N3]"));
    CHECK_THAT(text, ContainsSubstring("window um: [1500, 3500, 10500, 6500]"));

    // Auto-computed window excludes N4's y=10500 coordinates.
    const ScopedUnroutedCore auto_win = build_scoped_unsat_core_explanation(b, opt, zone);
    REQUIRE(auto_win.window.valid);
    CHECK(auto_win.window.y1_um == Catch::Approx(6000.0));
}

TEST_CASE("unrouted_explain: via, via-to-track, claimable mask, SAT, and budget-exceeded explanations",
          "[unrouted_explain]") {
    Board b = make_zone_board(3);
    add_pad(b, 0, "V1", "1", 0, {2000.0, 5000.0});
    add_pad(b, 0, "V1", "2", 1, {8000.0, 5000.0});
    add_pad(b, 1, "V2", "1", 0, {2000.0, 7000.0});
    add_pad(b, 1, "V2", "2", 1, {8000.0, 7000.0});
    add_pad(b, 2, "V3", "1", 0, {5000.0, 2000.0});
    add_pad(b, 2, "V3", "2", 0, {5000.0, 9000.0});

    // Claimable mask aperture shared by N1 and N2 at (12000, 5000).
    Keepout mask_ko;
    mask_ko.layer = 0;
    mask_ko.kind = Keepout::Kind::Mask;
    mask_ko.claimable = true;
    mask_ko.clearance = 100.0;
    mask_ko.via_clearance = 100.0;
    mask_ko.shape = Shape::circle({12000.0, 5000.0}, 200.0);
    b.keepouts.push_back(mask_ko);

    const RouterOptions opt = base_opts();

    // Via-to-via conflict at (5000, 5000) and via-to-track conflict with N3's vertical wire at x=5000.
    CandidateRoute n1_via;
    n1_via.candidate_id = 0;
    n1_via.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 5000.0}, {5000.0, 5000.0}}});
    n1_via.wires.push_back(RoutedWire{1, 200.0, {{5000.0, 5000.0}, {8000.0, 5000.0}}});
    n1_via.vias.push_back(RoutedVia{0, {5000.0, 5000.0}});
    n1_via.connections_routed = 1;

    CandidateRoute n2_via;
    n2_via.candidate_id = 0;
    n2_via.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 7000.0}, {5000.0, 5000.0}}});
    n2_via.wires.push_back(RoutedWire{1, 200.0, {{5000.0, 5000.0}, {8000.0, 7000.0}}});
    n2_via.vias.push_back(RoutedVia{0, {5000.0, 5000.0}});
    n2_via.connections_routed = 1;

    CandidateRoute n3_vert = make_track_cand(0, 0, {{5000.0, 2000.0}, {5000.0, 9000.0}});

    const auto vv_sites = find_candidate_conflict_sites(b, opt, 0, n1_via, 1, n2_via);
    REQUIRE_FALSE(vv_sites.empty());
    bool saw_via_site = false;
    for (const auto& s : vv_sites) {
        if (s.kind == "via" && std::abs(s.x_um - 5000.0) < 1.0 && std::abs(s.y_um - 5000.0) < 1.0) {
            saw_via_site = true;
        }
    }
    CHECK(saw_via_site);

    const auto vt_sites = find_candidate_conflict_sites(b, opt, 0, n1_via, 2, n3_vert);
    REQUIRE_FALSE(vt_sites.empty());
    CHECK(std::any_of(vt_sites.begin(), vt_sites.end(), [](const CandidateConflictSite& s) {
        return s.kind == "via" && s.layer == 0;
    }));

    // Claimable mask aperture conflict site ("cell").
    CandidateRoute n1_mask = make_track_cand(0, 0, {{11500.0, 5000.0}, {12500.0, 5000.0}});
    CandidateRoute n2_mask = make_track_cand(0, 0, {{11500.0, 5500.0}, {12500.0, 5500.0}});
    // Place n2_mask at y=5500 (>400 um from n1_mask at y=5000 so copper clears, both touch mask at y=5000 r=200 + 110 + 100 = 410 -> use y=5450? wait: 5450-5000 = 450, copper gap=250 > 201; dist to mask=450-100-200=150? let's put n2_mask on opposite side of mask: y=4700 vs y=5300 -> copper gap = 600 - 200 = 400 > 201, each within 300-100-200=0 of mask!).
    n1_mask = make_track_cand(0, 0, {{11500.0, 5260.0}, {12500.0, 5260.0}});
    n2_mask = make_track_cand(0, 0, {{11500.0, 4740.0}, {12500.0, 4740.0}});
    const auto mask_sites = find_candidate_conflict_sites(b, opt, 0, n1_mask, 1, n2_mask);
    REQUIRE_FALSE(mask_sites.empty());
    CHECK(std::any_of(mask_sites.begin(), mask_sites.end(),
                      [](const CandidateConflictSite& s) { return s.kind == "cell" && s.layer == 0; }));

    // SAT zone -> explicit "sat_solution_not_committed" reason (never "no path" or "unroutable").
    ConflictZone sat_zone;
    sat_zone.nets.push_back(ConflictZoneNet{0, {make_track_cand(0, 0, {{2000.0, 2000.0}, {8000.0, 2000.0}})}, 1});
    sat_zone.nets.push_back(ConflictZoneNet{1, {make_track_cand(0, 0, {{2000.0, 8000.0}, {8000.0, 8000.0}})}, 1});
    const ScopedUnroutedCore sat_exp = build_scoped_unsat_core_explanation(b, opt, sat_zone);
    CHECK(sat_exp.present);
    CHECK_FALSE(sat_exp.has_core);
    CHECK_FALSE(sat_exp.bare_board_proven);
    CHECK(sat_exp.reason == "sat_solution_not_committed");
    CHECK(verify_scoped_core_wording(sat_exp, "sat").empty());

    // BudgetExceeded zone -> explicit "solver_budget_exceeded" reason.
    ConflictZone unsat_zone;
    unsat_zone.nets.push_back(ConflictZoneNet{0, {n1_via}, 1});
    unsat_zone.nets.push_back(ConflictZoneNet{1, {n2_via}, 1});
    ConflictSatOptions tight;
    tight.max_conflict_edges = 0;  // forces edge budget exceeded
    const ScopedUnroutedCore bud_exp = build_scoped_unsat_core_explanation(b, opt, unsat_zone, {}, &tight);
    CHECK(bud_exp.present);
    CHECK_FALSE(bud_exp.has_core);
    CHECK_FALSE(bud_exp.bare_board_proven);
    CHECK(bud_exp.reason == "solver_budget_exceeded");
    CHECK(verify_scoped_core_wording(bud_exp, "budget").empty());

    // Exercise every stated reason code through make_scoped_no_core_explanation and wording verifier.
    const std::vector<std::string> reasons = {
        "no_terminal_pad_access",     "plane_fanout_only",
        "time_limit_reached",         "verifier_dropped",
        "conflict_repair_not_enabled","window_candidate_cap_exceeded",
        "window_cell_limit_exceeded", "window_member_cap_exceeded",
        "solver_budget_exceeded",     "immovable_blocker",
        "no_contending_blockers",     "sat_solution_not_committed",
        "not_eligible_for_window_model", "below_conflict_repair_zone_min",
        "custom_fallback_reason",     "",
    };
    for (const auto& r : reasons) {
        const ScopedUnroutedCore nc = make_scoped_no_core_explanation(r);
        CHECK(nc.present);
        CHECK_FALSE(nc.has_core);
        CHECK_FALSE(nc.bare_board_proven);
        CHECK_FALSE(nc.reason.empty());
        CHECK(verify_scoped_core_wording(nc, r).empty());
        CHECK_FALSE(scoped_core_to_json(nc).empty());
        CHECK_FALSE(scoped_core_to_text(nc).empty());
    }

    // Bare-board proof explanation.
    const ScopedUnroutedCore bare = make_bare_board_no_path_explanation(WindowBoxUm{0, 0, 20000, 14000, true});
    CHECK(bare.present);
    CHECK_FALSE(bare.has_core);
    CHECK(bare.bare_board_proven);
    CHECK(bare.status == "bare_board_no_path");
    CHECK_THAT(bare.statement, ContainsSubstring("no path"));
    CHECK(verify_scoped_core_wording(bare, "bare").empty());
}

TEST_CASE("unrouted_explain: live routed 3-net bottleneck reports exact 3-net core, 1t == 4t, zero route change",
          "[unrouted_explain][router]") {
    const Board b = make_three_net_bottleneck_board();

    RouterOptions plain_opt = base_opts();
    plain_opt.threads = 1;
    const RouteResult plain = route_board(b, plain_opt);
    REQUIRE(verify_routes(b, plain, plain_opt).empty());
    REQUIRE(plain.connections == 4);
    REQUIRE(plain.connections_routed == 3);  // N4 + 2 of {N1, N2, N3}
    REQUIRE(plain.nets[3].complete());       // N4 routes cleanly outside the bottleneck

    RouterOptions exp_1t_opt = plain_opt;
    exp_1t_opt.explain_unrouted = true;
    const RouteResult exp_1t = route_board(b, exp_1t_opt);
    REQUIRE(verify_routes(b, exp_1t, exp_1t_opt).empty());

    RouterOptions exp_4t_opt = exp_1t_opt;
    exp_4t_opt.threads = 4;
    const RouteResult exp_4t = route_board(b, exp_4t_opt);
    REQUIRE(verify_routes(b, exp_4t, exp_4t_opt).empty());

    // Zero route changes and strict 1t == 4t determinism.
    const std::string ses_plain = session_of(b, plain);
    const std::string ses_1t = session_of(b, exp_1t);
    const std::string ses_4t = session_of(b, exp_4t);
    CHECK(ses_1t == ses_plain);
    CHECK(ses_4t == ses_1t);
    CHECK(exp_1t.connections_routed == plain.connections_routed);
    CHECK(exp_4t.expansions == exp_1t.expansions);

    // Every routed net keeps full copper connectivity.
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        if (exp_1t.nets[static_cast<std::size_t>(ni)].complete()) {
            CHECK(krtest::copper_connected(b, exp_1t, ni));
        }
    }

    // Locate the single open net among {N1, N2, N3}.
    int open_ni = -1;
    for (int ni = 0; ni < 3; ++ni) {
        if (!exp_1t.nets[static_cast<std::size_t>(ni)].complete()) {
            open_ni = ni;
        }
    }
    REQUIRE(open_ni >= 0);
    REQUIRE(exp_1t.nets[static_cast<std::size_t>(open_ni)].explain.size() == 1);
    REQUIRE(exp_4t.nets[static_cast<std::size_t>(open_ni)].explain.size() == 1);

    const UnroutedExplain& e1 = exp_1t.nets[static_cast<std::size_t>(open_ni)].explain[0];
    const UnroutedExplain& e4 = exp_4t.nets[static_cast<std::size_t>(open_ni)].explain[0];
    CHECK(scoped_core_to_json(e1.scoped_core) == scoped_core_to_json(e4.scoped_core));
    CHECK(e1.scoped_core == e4.scoped_core);

    REQUIRE(e1.scoped_core.present);
    REQUIRE(e1.scoped_core.has_core);
    REQUIRE_FALSE(e1.scoped_core.bare_board_proven);
    CHECK(e1.scoped_core.core_nets == std::vector<std::string>{"N1", "N2", "N3"});
    CHECK(e1.scoped_core.window.valid);
    CHECK(e1.scoped_core.total_candidates_tried >= 3);
    CHECK_FALSE(e1.scoped_core.contended.empty());
    for (const auto& c : e1.scoped_core.contended) {
        for (const auto& nm : c.nets) CHECK(nm != "N4");
    }
    CHECK_THAT(e1.scoped_core.statement, ContainsSubstring("no solution among "));
    CHECK_THAT(e1.scoped_core.statement, ContainsSubstring(" candidates in this window"));
    CHECK(verify_route_result_wording(b, exp_1t, true).empty());
}

TEST_CASE("unrouted_explain: a path that ends on a track of its net gives a local cause", "[unrouted_explain][router]") {
    // Two tracks fit in the slot (x = 9000 to 15000, y = 5050 to 6150), and three nets need it. R3 and R4 of N3
    // have a long track between them, so the path of the open pad L3 ends on that track and not on a pad.
    krtest::BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 150;
    s.comps = {
        {"SMD1", "L1", 3000, 4200},  {"SMD1", "L5", 3000, 1000},  {"SMD1", "R1", 17000, 4200}, {"SMD1", "R5", 17000, 1000},
        {"SMD1", "L2", 3000, 7000},  {"SMD1", "L6", 3000, 15000}, {"SMD1", "R2", 17000, 7000}, {"SMD1", "R6", 17000, 15000},
        {"SMD1", "L3", 3000, 5600},  {"SMD1", "R3", 20000, 1600}, {"SMD1", "R4", 20000, 9600},
    };
    s.nets = {{"N1", {"L1-1", "R1-1", "L5-1", "R5-1"}}, {"N2", {"L2-1", "R2-1", "L6-1", "R6-1"}}, {"N3", {"R3-1", "R4-1", "L3-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  9000 0 15000 0 15000 5050 9000 5050))\n"
        "    (keepout \"\" (polygon F.Cu 0  9000 6150 15000 6150 15000 16000 9000 16000))\n";
    const Board b = read_dsn(krtest::make_dsn(s));

    RouterOptions opt = base_opts();
    const RouteResult plain = route_board(b, opt);
    REQUIRE(verify_routes(b, plain, opt).empty());
    REQUIRE(plain.connections == 8);
    REQUIRE(plain.connections_routed == 7);
    REQUIRE_FALSE(plain.nets[2].complete());
    REQUIRE(plain.nets[2].wires.size() == 1);

    opt.explain_unrouted = true;
    std::string first;
    for (const int threads : {1, 4, 16}) {
        CAPTURE(threads);
        opt.threads = threads;
        const RouteResult r = route_board(b, opt);
        CHECK(session_of(b, r) == session_of(b, plain));
        REQUIRE(r.nets[2].explain.size() == 1);
        const UnroutedExplain& e = r.nets[2].explain[0];
        CHECK(e.pad == "L3-1");
        REQUIRE(e.scoped_core.has_core);
        CHECK(e.scoped_core.core_nets == std::vector<std::string>{"N1", "N2", "N3"});
        CHECK(verify_route_result_wording(b, r, true).empty());
        if (first.empty()) first = scoped_core_to_json(e.scoped_core);
        CHECK(scoped_core_to_json(e.scoped_core) == first);
    }
}

TEST_CASE("unrouted_explain: CI wording gate scans --report and --explain-unrouted and rejects unproved claims",
          "[unrouted_explain][wording][cli]") {
    TempDir td;

    // 1. Negative tests: wording verifier MUST catch every forbidden phrase without bare-board proof.
    {
        auto v_unroutable = verify_explanation_text_wording("net N3 is unroutable in this window", false, false, "neg1");
        CHECK_FALSE(v_unroutable.empty());

        auto v_infeasible = verify_explanation_text_wording("conflict model is infeasible", false, false, "neg2");
        CHECK_FALSE(v_infeasible.empty());

        auto v_nopath = verify_explanation_text_wording("no path found for N3", false, false, "neg3");
        CHECK_FALSE(v_nopath.empty());

        auto v_missing_k = verify_explanation_text_wording("window failed for N1, N2, N3", true, false, "neg4");
        CHECK_FALSE(v_missing_k.empty());

        ScopedUnroutedCore bad_both;
        bad_both.present = true;
        bad_both.has_core = true;
        bad_both.bare_board_proven = true;
        bad_both.statement = "no path";
        CHECK(verify_scoped_core_wording(bad_both, "neg5").size() >= 2);

        ScopedUnroutedCore bad_missing_reason;
        bad_missing_reason.present = true;
        bad_missing_reason.has_core = false;
        bad_missing_reason.bare_board_proven = false;
        bad_missing_reason.statement = "something happened";
        CHECK_FALSE(verify_scoped_core_wording(bad_missing_reason, "neg6").empty());

        ScopedUnroutedCore not_present;
        CHECK_FALSE(verify_scoped_core_wording(not_present, "neg7").empty());

        // Bare-board proof permits "no path".
        auto v_bare_ok = verify_explanation_text_wording("no path on the bare board", false, true, "pos_bare");
        CHECK(v_bare_ok.empty());
    }

    // 2. CLI end-to-end on bounded-window 3-net bottleneck board (--explain-unrouted + --report).
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 1;
        s.with_via = false;
        s.width = 200;
        s.clearance = 150;
        s.comps = {
            {"SMD1", "L1", 3000, 4200},  {"SMD1", "R1", 21000, 4200},
            {"SMD1", "L2", 3000, 5600},  {"SMD1", "R2", 21000, 5600},
            {"SMD1", "L3", 3000, 7000},  {"SMD1", "R3", 21000, 7000},
            {"SMD1", "L4", 3000, 13000}, {"SMD1", "R4", 21000, 13000},
        };
        s.nets = {
            {"N1", {"L1-1", "R1-1"}},
            {"N2", {"L2-1", "R2-1"}},
            {"N3", {"L3-1", "R3-1"}},
            {"N4", {"L4-1", "R4-1"}},
        };
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  9000 0 15000 0 15000 5050 9000 5050))\n"
            "    (keepout \"\" (polygon F.Cu 0  9000 6150 15000 6150 15000 11200 9000 11200))\n"
            "    (keepout \"\" (polygon F.Cu 0  0 10500 9000 10500 9000 11200 0 11200))\n"
            "    (keepout \"\" (polygon F.Cu 0  15000 10500 24000 10500 24000 11200 15000 11200))\n";
        const std::string dsn = td.file("bottleneck.dsn", krtest::make_dsn(s));
        std::filesystem::create_directories(td.dir / "plain");
        std::filesystem::create_directories(td.dir / "exp1t");
        std::filesystem::create_directories(td.dir / "exp4t");
        const std::string ses_plain = td.at("plain/out.ses");
        const std::string ses_exp = td.at("exp1t/out.ses");
        const std::string ses_4t = td.at("exp4t/out.ses");
        const std::string rep_1t = td.at("rep1t.json");
        const std::string rep_4t = td.at("rep4t.json");

        std::ostringstream o0, e0, o1, e1, o4, e4;
        REQUIRE(run_cli({"--input", dsn, "--output", ses_plain, "--grid-um", "200", "--edge-clearance-um", "300",
                         "--max-iterations", "6", "--threads", "1"},
                        o0, e0) == kExitPartial);
        REQUIRE(run_cli({"--input", dsn, "--output", ses_exp, "--report", rep_1t, "--explain-unrouted", "--grid-um",
                         "200", "--edge-clearance-um", "300", "--max-iterations", "6", "--threads", "1"},
                        o1, e1) == kExitPartial);
        REQUIRE(run_cli({"--input", dsn, "--output", ses_4t, "--report", rep_4t, "--explain-unrouted", "--grid-um",
                         "200", "--edge-clearance-um", "300", "--max-iterations", "6", "--threads", "4"},
                        o4, e4) == kExitPartial);

        // Byte-identical .ses across plain, 1t explain, and 4t explain.
        CHECK(slurp(ses_exp) == slurp(ses_plain));
        CHECK(slurp(ses_4t) == slurp(ses_exp));

        const std::string err_text = e1.str();
        const std::string json_1t = slurp(rep_1t);
        const std::string json_4t = slurp(rep_4t);

        // Extract unrouted_details slice from JSON for exact 1t == 4t equality and wording check.
        const auto pos1 = json_1t.find("\"unrouted_details\":");
        const auto end1 = json_1t.find("\"connections_not_attempted\":", pos1);
        const auto pos4 = json_4t.find("\"unrouted_details\":");
        const auto end4 = json_4t.find("\"connections_not_attempted\":", pos4);
        REQUIRE(pos1 != std::string::npos);
        REQUIRE(end1 != std::string::npos);
        REQUIRE(pos4 != std::string::npos);
        REQUIRE(end4 != std::string::npos);
        const std::string details_1t = json_1t.substr(pos1, end1 - pos1);
        const std::string details_4t = json_4t.substr(pos4, end4 - pos4);
        CHECK(details_1t == details_4t);

        CHECK(verify_explanation_text_wording(err_text, true, false, "cli.stderr").empty());
        CHECK(verify_explanation_text_wording(details_1t, true, false, "cli.report").empty());
        CHECK_THAT(details_1t, ContainsSubstring("\"scoped_core\":"));
        CHECK_THAT(details_1t, ContainsSubstring("\"core_nets\": [\"N1\", \"N2\", \"N3\"]"));

        // Also test --conflict-repair --report (without --explain-unrouted) emits scoped_core with clean wording.
        const std::string ses_cr = td.at("cr.ses");
        const std::string rep_cr = td.at("rep_cr.json");
        std::ostringstream ocr, ecr;
        REQUIRE(run_cli({"--input", dsn, "--output", ses_cr, "--report", rep_cr, "--conflict-repair", "--grid-um", "200",
                         "--edge-clearance-um", "300", "--threads", "1"},
                        ocr, ecr) == kExitPartial);
        const std::string json_cr = slurp(rep_cr);
        const auto pcr = json_cr.find("\"unrouted_details\":");
        const auto ecr_pos = json_cr.find("\"connections_not_attempted\":", pcr);
        REQUIRE(pcr != std::string::npos);
        REQUIRE(ecr_pos != std::string::npos);
        const std::string details_cr = json_cr.substr(pcr, ecr_pos - pcr);
        CHECK_THAT(details_cr, ContainsSubstring("\"scoped_core\":"));
        CHECK(verify_explanation_text_wording(details_cr, false, false, "cli.conflict_repair").empty());
    }

    // 3. Bare-board walled pad vs missing-terminal pad: "no path" ONLY on the walled pad!
    {
        krtest::BoardSpec s;
        s.layers = 1;
        s.with_via = false;
        s.comps = {{"TP1", "P1", 10000, 5000}, {"TP1", "P2", 3000, 5000}, {"TP1", "P3", 17000, 3000},
                   {"TP1", "Q1", 3000, 8500}, {"TP1", "Q2", 17000, 8500}};
        s.nets = {{"P", {"P2-1", "P1-1", "P3-1"}}, {"Q", {"Q1-1", "Q2-1"}}};
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  7500 2500 12500 2500 12500 3000 7500 3000))\n"
            "    (keepout \"\" (polygon F.Cu 0  7500 7000 12500 7000 12500 7500 7500 7500))\n"
            "    (keepout \"\" (polygon F.Cu 0  7500 2500 8000 2500 8000 7500 7500 7500))\n"
            "    (keepout \"\" (polygon F.Cu 0  12000 2500 12500 2500 12500 7500 12000 7500))\n"
            "    (keepout \"\" (circle F.Cu 2400 17000 3000))\n";
        const Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt = base_opts();
        opt.explain_unrouted = true;
        const RouteResult r = route_board(b, opt);
        REQUIRE(verify_routes(b, r, opt).empty());
        REQUIRE(r.nets[0].explain.size() == 2);
        CHECK(verify_route_result_wording(b, r, true).empty());

        bool saw_bare_wall = false;
        bool saw_no_term = false;
        for (const auto& ex : r.nets[0].explain) {
            if (ex.pad == "P1-1") {
                saw_bare_wall = true;
                CHECK(ex.scoped_core.present);
                CHECK_FALSE(ex.scoped_core.has_core);
                CHECK(ex.scoped_core.bare_board_proven);
                CHECK(ex.scoped_core.status == "bare_board_no_path");
                CHECK_THAT(ex.scoped_core.statement, ContainsSubstring("no path"));
            } else if (ex.pad == "P3-1") {
                saw_no_term = true;
                CHECK(ex.scoped_core.present);
                CHECK_FALSE(ex.scoped_core.has_core);
                CHECK_FALSE(ex.scoped_core.bare_board_proven);
                CHECK(ex.scoped_core.reason == "no_terminal_pad_access");
                CHECK(verify_explanation_text_wording(ex.scoped_core.statement, false, false, "P3").empty());
            }
        }
        CHECK(saw_bare_wall);
        CHECK(saw_no_term);

        // Also check CLI --conflict-repair (without --explain-unrouted) on the same bare-board case.
        RouterOptions cr_opt = base_opts();
        cr_opt.conflict_repair = true;
        const RouteResult cr = route_board(b, cr_opt);
        CHECK(verify_route_result_wording(b, cr, true).empty());
    }
}

TEST_CASE("unrouted_explain: real fixture rejected-seed.dsn and 5-net conflict-repair UNSAT core",
          "[unrouted_explain][router]") {
    // 1. Corpus fixture tests/fixtures/rejected-seed.dsn: zero route change, clean wording, 1t == 4t.
    {
        const Board b = read_dsn(slurp(KR_REJECTED_SEED_DSN));
        RouterOptions plain_opt;
        plain_opt.threads = 1;
        const RouteResult plain = route_board(b, plain_opt);
        REQUIRE(verify_routes(b, plain, plain_opt).empty());

        RouterOptions exp1_opt = plain_opt;
        exp1_opt.explain_unrouted = true;
        const RouteResult exp1 = route_board(b, exp1_opt);
        REQUIRE(verify_routes(b, exp1, exp1_opt).empty());
        CHECK(session_of(b, exp1) == session_of(b, plain));
        CHECK(verify_route_result_wording(b, exp1, true).empty());

        RouterOptions exp4_opt = exp1_opt;
        exp4_opt.threads = 4;
        const RouteResult exp4 = route_board(b, exp4_opt);
        CHECK(session_of(b, exp4) == session_of(b, exp1));
        CHECK(exp4.expansions == exp1.expansions);
        for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
            CHECK(exp4.nets[ni].explain.size() == exp1.nets[ni].explain.size());
            for (std::size_t k = 0; k < exp1.nets[ni].explain.size(); ++k) {
                CHECK(exp4.nets[ni].explain[k].scoped_core == exp1.nets[ni].explain[k].scoped_core);
            }
        }
    }

    // 2. Five-net coupled bottleneck (4 tracks for 5 nets) exercises conflict_repair_pass UNSAT core
    // recording and reuse by both --conflict-repair alone and --conflict-repair --explain-unrouted!
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 18000;
        s.layers = 1;
        s.with_via = false;
        s.width = 200;
        s.clearance = 150;
        for (int i = 0; i < 5; ++i) {
            const double y = 3200.0 + i * 1400.0;
            s.comps.push_back({"SMD1", "L" + std::to_string(i + 1), 3000, y});
            s.comps.push_back({"SMD1", "R" + std::to_string(i + 1), 21000, y});
            s.nets.push_back({"N" + std::to_string(i + 1),
                              {"L" + std::to_string(i + 1) + "-1", "R" + std::to_string(i + 1) + "-1"}});
        }
        // Slot height 2000 um (y=5000..7000): fits 4 tracks on y=5400, 5800, 6200, 6600
        // (400 um from keepout > 260 um; 400 um pitch > 360 um), never 5 (needs 2120+ um).
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  9000 0 15000 0 15000 5000 9000 5000))\n"
            "    (keepout \"\" (polygon F.Cu 0  9000 7000 15000 7000 15000 18000 9000 18000))\n";
        const Board b = read_dsn(krtest::make_dsn(s));

        RouterOptions cr_opt = base_opts();
        cr_opt.max_iterations = 20;
        cr_opt.conflict_repair = true;
        const RouteResult cr_only = route_board(b, cr_opt);
        REQUIRE(verify_routes(b, cr_only, cr_opt).empty());
        REQUIRE(cr_only.connections == 5);
        REQUIRE(cr_only.connections_routed == 4);
        CHECK(verify_route_result_wording(b, cr_only, true).empty());

        bool saw_cr_core = false;
        for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
            if (!cr_only.nets[ni].complete()) {
                REQUIRE_FALSE(cr_only.nets[ni].explain.empty());
                const auto& sc = cr_only.nets[ni].explain[0].scoped_core;
                CHECK(sc.present);
                if (sc.has_core) {
                    saw_cr_core = true;
                    CHECK_THAT(sc.statement, ContainsSubstring("no solution among "));
                    CHECK_THAT(sc.statement, ContainsSubstring(" candidates in this window"));
                }
            }
        }
        CHECK(saw_cr_core);

        // Combining --conflict-repair + --explain-unrouted preserves routes identically and reuses core.
        RouterOptions both_opt = cr_opt;
        both_opt.explain_unrouted = true;
        const RouteResult both = route_board(b, both_opt);
        CHECK(session_of(b, both) == session_of(b, cr_only));
        CHECK(verify_route_result_wording(b, both, true).empty());
    }
}

TEST_CASE("unrouted_explain: serialization, normalization, and verifier edge cases", "[unrouted_explain]") {
    // 1. ContendedResource equality, canonical endpoint swap (x2 < x1), and JSON control-char escapes.
    ContendedResource a{"track", 0, "F.Cu", 5000.0, 2000.0, 1000.0, 2000.0, {"N\"\\\b\f\n\r\t\x01", "N2"}};
    ContendedResource b_res = a;
    CHECK(a == b_res);
    const ScopedUnroutedCore nc = make_scoped_no_core_explanation("custom_reason", {}, {}, {a});
    REQUIRE(nc.contended.size() == 1);
    CHECK(nc.contended[0].x_um == Catch::Approx(1000.0));
    CHECK(nc.contended[0].x2_um == Catch::Approx(5000.0));
    const std::string j = scoped_core_to_json(nc);
    CHECK_THAT(j, ContainsSubstring("\\\"\\\\\\u0008\\u000c\\n\\r\\t\\u0001"));

    // 2. format_scoped_core_statement with total_candidates_tried == 0 sums candidates_per_net.
    ScopedUnroutedCore sum_core;
    sum_core.present = true;
    sum_core.has_core = true;
    sum_core.status = "window_unsat_core";
    sum_core.core_nets = {"N1", "N2"};
    sum_core.candidates_per_net = {{0, "N1", 2}, {1, "N2", 3}};
    sum_core.total_candidates_tried = 0;
    sum_core.statement = format_scoped_core_statement(sum_core);
    CHECK_THAT(sum_core.statement, ContainsSubstring("no solution among 5 candidates in this window"));

    // 3. has_bounded_window_phrase rejects non-digit token after "no solution among ".
    CHECK_FALSE(
        verify_explanation_text_wording("no solution among many candidates in this window", true, false, "nodigits")
            .empty());

    // 4. compute_zone_window_um includes vias when window is invalid/omitted.
    Board b = make_zone_board(2);
    ConflictZone vz;
    CandidateRoute vc0 = make_track_cand(0, 0, {{1000.0, 1000.0}, {3000.0, 1000.0}});
    vc0.vias.push_back(RoutedVia{0, {3000.0, 1000.0}});
    CandidateRoute vc1 = make_track_cand(0, 0, {{1000.0, 1000.0}, {3000.0, 1000.0}});
    vc1.vias.push_back(RoutedVia{0, {3000.0, 1000.0}});
    vz.nets.push_back(ConflictZoneNet{0, {vc0}, 1});
    vz.nets.push_back(ConflictZoneNet{1, {vc1}, 1});
    const ScopedUnroutedCore vcore = build_scoped_unsat_core_explanation(b, RouterOptions{}, vz);
    CHECK(vcore.has_core);
    CHECK(vcore.window.valid);
    CHECK(vcore.window.x1_um >= 3000.0);

    // 5. verify_route_result_wording catches open nets with empty explain or missing scoped_core.
    RouteResult missing_res;
    missing_res.nets.resize(2);
    missing_res.nets[0].connections = 1;
    missing_res.nets[0].connections_routed = 0;
    missing_res.nets[1].connections = 1;
    missing_res.nets[1].connections_routed = 0;
    UnroutedExplain bare_ex;
    bare_ex.pad = "P2-1";
    bare_ex.kind = "blocked by other nets";
    bare_ex.stage = "no room";
    missing_res.nets[1].explain.push_back(bare_ex);
    const auto v_req = verify_route_result_wording(b, missing_res, true);
    CHECK(v_req.size() == 2);
    const auto v_opt = verify_route_result_wording(b, missing_res, false);
    CHECK(v_opt.empty());
}

TEST_CASE("unrouted_explain: stale negotiation unreachable stage wording is sanitized and issue-checked",
          "[unrouted_explain]") {
    krtest::BoardSpec s;
    s.w = 20000;
    s.h = 10000;
    s.layers = 1;
    s.with_via = false;
    s.comps = {{"TP1", "P1", 3000, 5000}, {"TP1", "P2", 10000, 5000}, {"TP1", "P3", 17000, 5000}};
    s.nets = {{"GND", {"P1-1", "P2-1", "P3-1"}}};
    const Board b = read_dsn(krtest::make_dsn(s));

    // A pad proven bare-board unreachable keeps its "no path" stage wording.
    UnroutedExplain bare_ex;
    bare_ex.pad = "P2-1";
    bare_ex.stage = "boxed in: no path even ignoring other nets' routing";
    bare_ex.scoped_core = make_bare_board_no_path_explanation(WindowBoxUm{0, 0, 20000, 10000, true});
    CHECK_FALSE(sanitize_unproven_stage_wording(bare_ex, false, false, false));
    CHECK(bare_ex.stage == "boxed in: no path even ignoring other nets' routing");

    // A pad where full-board explain found a path (like GND U3-AB7 on haasoscope_pro_max_test or
    // GND U4-J2 on orangecrab_ext_pll) must drop the stale "no path" phrase in both stage and issues.
    UnroutedExplain blocked_ex;
    blocked_ex.pad = "P3-1";
    blocked_ex.stage = "boxed in: no path even ignoring other nets' routing";
    blocked_ex.scoped_core = make_scoped_no_core_explanation("no_contending_blockers", WindowBoxUm{0, 0, 20000, 10000, true});

    RouteResult stale_res;
    stale_res.nets.resize(1);
    stale_res.nets[0].connections = 2;
    stale_res.nets[0].connections_routed = 0;
    stale_res.nets[0].issues = {"boxed in: no path even ignoring other nets' routing: P2-1 P3-1"};
    stale_res.nets[0].explain = {bare_ex, blocked_ex};
    const auto stale_v = verify_route_result_wording(b, stale_res, true);
    CHECK(stale_v.size() >= 2);

    // Sanitize P3-1 stage and rebuild issues from explain: wording check now passes cleanly.
    CHECK(sanitize_unproven_stage_wording(blocked_ex, /*path_found=*/true, false, false));
    CHECK(verify_explanation_text_wording(blocked_ex.stage, false, false, "blocked_ex").empty());

    // Cover remaining sanitize branches (time_limited, target_tree_empty, fallback, already-clean).
    UnroutedExplain tl_ex = blocked_ex;
    tl_ex.stage = "boxed in: no path even ignoring other nets' routing";
    CHECK(sanitize_unproven_stage_wording(tl_ex, false, false, true));
    CHECK(tl_ex.stage == "not checked (time limit)");

    UnroutedExplain tree_ex = blocked_ex;
    tree_ex.stage = "boxed in: no path even ignoring other nets' routing";
    CHECK(sanitize_unproven_stage_wording(tree_ex, false, true, false));
    CHECK(tree_ex.stage == "no legal target terminal for net");

    UnroutedExplain fb_ex = blocked_ex;
    fb_ex.stage = "boxed in: no path even ignoring other nets' routing";
    CHECK(sanitize_unproven_stage_wording(fb_ex, false, false, false));
    CHECK(fb_ex.stage == "no room left by other nets' routing");
    CHECK_FALSE(sanitize_unproven_stage_wording(fb_ex, true, false, false));

    stale_res.nets[0].explain = {bare_ex, blocked_ex};
    sync_unrouted_issues_from_explain(stale_res.nets[0]);
    REQUIRE(stale_res.nets[0].issues.size() == 2);
    CHECK(stale_res.nets[0].issues[0] == "boxed in: no path even ignoring other nets' routing: P2-1");
    CHECK(stale_res.nets[0].issues[1] ==
          "marked unreachable during negotiation; blocked by other nets in full-board check: P3-1");
    CHECK(verify_route_result_wording(b, stale_res, true).empty());

    // Grouping duplicate stages and empty explain guard.
    UnroutedExplain dup_ex = blocked_ex;
    dup_ex.pad = "P1-1";
    stale_res.nets[0].explain.push_back(dup_ex);
    sync_unrouted_issues_from_explain(stale_res.nets[0]);
    REQUIRE(stale_res.nets[0].issues.size() == 2);
    CHECK(stale_res.nets[0].issues[1] ==
          "marked unreachable during negotiation; blocked by other nets in full-board check: P3-1 P1-1");
    CHECK(verify_route_result_wording(b, stale_res, true).empty());

    // Colonless issue with "no path" passes only when every explained pad is bare-board proven.
    RouteResult colonless;
    colonless.nets.resize(1);
    colonless.nets[0].connections = 1;
    colonless.nets[0].connections_routed = 0;
    colonless.nets[0].issues = {"no path on bare board"};
    colonless.nets[0].explain = {bare_ex};
    CHECK(verify_route_result_wording(b, colonless, true).empty());
    colonless.nets[0].explain.push_back(blocked_ex);
    CHECK_FALSE(verify_route_result_wording(b, colonless, true).empty());

    NetRoute empty_nr;
    empty_nr.issues = {"kept"};
    sync_unrouted_issues_from_explain(empty_nr);
    CHECK(empty_nr.issues == std::vector<std::string>{"kept"});
}

namespace {

Board make_ring_pad_board(const std::string& blocker_ref) {
    Board b;
    b.name = "bare_board_pad_" + blocker_ref;
    b.resolution_unit = "um";
    b.resolution_value = 10.0;
    b.layers = {{"F.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {20000.0, 0.0}, {20000.0, 12000.0}, {0.0, 12000.0}}};
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.nets.resize(2);
    b.nets[0].name = "N1";
    b.nets[0].width = 200.0;
    b.nets[0].clearance = 200.0;
    b.nets[1].name = "BLK";
    b.nets[1].width = 200.0;
    b.nets[1].clearance = 200.0;

    // U1-1 at (10000, 6000) is surrounded by 8 pads at radius ~800 um (adjacent spacing ~612 um,
    // copper gap ~112 um < 620 um track+2*clearance); U1-2 sits outside at (16000, 6000).
    add_pad(b, 0, "U1", "1", 0, {10000.0, 6000.0});
    add_pad(b, 0, "U1", "2", 0, {16000.0, 6000.0});
    const std::vector<Vec2> ring = {
        {10800.0, 6000.0}, {10600.0, 6600.0}, {10000.0, 6800.0}, {9400.0, 6600.0},
        {9200.0, 6000.0},  {9400.0, 5400.0},  {10000.0, 5200.0}, {10600.0, 5400.0},
    };
    for (std::size_t i = 0; i < ring.size(); ++i) {
        add_pad(b, 1, blocker_ref, std::to_string(i + 3), 0, ring[i]);
    }
    return b;
}

Board remove_named_pads(const Board& src, const std::vector<BareBoardObstacle>& obs) {
    std::set<std::string> drop_ids;
    for (const auto& o : obs) drop_ids.insert(o.id);
    Board dst = src;
    dst.pads.clear();
    for (auto& n : dst.nets) n.pads.clear();
    for (const auto& pad : src.pads) {
        const std::string pid = pad.ref + "-" + pad.pin;
        if (drop_ids.count(pid) > 0) continue;
        const int idx = static_cast<int>(dst.pads.size());
        dst.pads.push_back(pad);
        if (pad.net >= 0 && static_cast<std::size_t>(pad.net) < dst.nets.size()) {
            dst.nets[static_cast<std::size_t>(pad.net)].pads.push_back(idx);
        }
    }
    return dst;
}

}  // namespace

TEST_CASE("unrouted_explain: bare-board obstacle classes cover all 7 classes and removing named objects opens a path",
          "[unrouted_explain][router]") {
    auto verify_bare_proof = [&](const Board& b, const RouterOptions& base_o,
                                 const std::string& expected_class) -> std::vector<BareBoardObstacle> {
        RouterOptions plain_o = base_o;
        plain_o.threads = 1;
        plain_o.explain_unrouted = false;
        const RouteResult plain = route_board(b, plain_o);
        REQUIRE(verify_routes(b, plain, plain_o).empty());
        REQUIRE_FALSE(plain.nets[0].complete());

        RouterOptions exp1_o = plain_o;
        exp1_o.explain_unrouted = true;
        const RouteResult exp1 = route_board(b, exp1_o);
        REQUIRE(verify_routes(b, exp1, exp1_o).empty());
        CHECK(session_of(b, exp1) == session_of(b, plain));
        CHECK(verify_route_result_wording(b, exp1, true).empty());

        RouterOptions exp4_o = exp1_o;
        exp4_o.threads = 4;
        const RouteResult exp4 = route_board(b, exp4_o);
        CHECK(session_of(b, exp4) == session_of(b, exp1));
        CHECK(exp4.expansions == exp1.expansions);

        REQUIRE(exp1.nets[0].explain.size() == 1);
        REQUIRE(exp4.nets[0].explain.size() == 1);
        const auto& sc1 = exp1.nets[0].explain[0].scoped_core;
        const auto& sc4 = exp4.nets[0].explain[0].scoped_core;
        CHECK(sc1 == sc4);
        REQUIRE(sc1.present);
        REQUIRE(sc1.bare_board_proven);
        CHECK(sc1.status == "bare_board_no_path");
        REQUIRE_FALSE(sc1.bare_board_obstacles.empty());
        const bool has_expected = std::any_of(
            sc1.bare_board_obstacles.begin(), sc1.bare_board_obstacles.end(),
            [&](const BareBoardObstacle& o) { return o.obstacle_class == expected_class; });
        CHECK(has_expected);
        const std::string j = scoped_core_to_json(sc1);
        CHECK_THAT(j, ContainsSubstring("\"bare_board_obstacles\":"));
        CHECK_THAT(j, ContainsSubstring("\"class\": \"" + expected_class + "\""));
        const std::string t = scoped_core_to_text(sc1);
        CHECK_THAT(t, ContainsSubstring("obstacles:"));
        CHECK_THAT(t, ContainsSubstring("(" + expected_class + ")"));
        return sc1.bare_board_obstacles;
    };

    // 1. same_part_pad: ring of pads belonging to U1 walls off U1-1 from U1-2.
    SECTION("same_part_pad") {
        const Board b = make_ring_pad_board("U1");
        const RouterOptions opt = base_opts();
        const auto obs = verify_bare_proof(b, opt, "same_part_pad");
        REQUIRE(obs.size() == 1);
        CHECK(obs[0].obstacle_class == "same_part_pad");
        CHECK(obs[0].ref == "U1");

        const Board unblocked = remove_named_pads(b, obs);
        const RouteResult fixed = route_board(unblocked, opt);
        REQUIRE(verify_routes(unblocked, fixed, opt).empty());
        CHECK(fixed.nets[0].complete());
        CHECK(krtest::copper_connected(unblocked, fixed, 0));
    }

    // 2. other_part_pad: ring of pads belonging to U2 walls off U1-1 from U1-2.
    SECTION("other_part_pad") {
        const Board b = make_ring_pad_board("U2");
        const RouterOptions opt = base_opts();
        const auto obs = verify_bare_proof(b, opt, "other_part_pad");
        REQUIRE(obs.size() == 1);
        CHECK(obs[0].obstacle_class == "other_part_pad");
        CHECK(obs[0].ref == "U2");

        const Board unblocked = remove_named_pads(b, obs);
        const RouteResult fixed = route_board(unblocked, opt);
        REQUIRE(verify_routes(unblocked, fixed, opt).empty());
        CHECK(fixed.nets[0].complete());
        CHECK(krtest::copper_connected(unblocked, fixed, 0));
    }

    // 3. keepout: single keepout wall separates P1-1 and P2-1.
    SECTION("keepout") {
        Board b = make_zone_board(1, 20000.0, 12000.0);
        b.layers = {{"F.Cu", false}};
        b.vias.clear();
        b.nets[0].via = -1;
        add_pad(b, 0, "P1", "1", 0, {4000.0, 6000.0});
        add_pad(b, 0, "P2", "1", 0, {16000.0, 6000.0});
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = 0;
        ko.name = "wall_keepout";
        ko.shape = Shape::polygon({{9500.0, 0.0}, {10500.0, 0.0}, {10500.0, 12000.0}, {9500.0, 12000.0}});
        b.keepouts.push_back(ko);

        const RouterOptions opt = base_opts();
        const auto obs = verify_bare_proof(b, opt, "keepout");
        REQUIRE(obs.size() == 1);
        CHECK(obs[0].id == "wall_keepout");

        Board unblocked = b;
        unblocked.keepouts.clear();
        const RouteResult fixed = route_board(unblocked, opt);
        REQUIRE(verify_routes(unblocked, fixed, opt).empty());
        CHECK(fixed.nets[0].complete());
        CHECK(krtest::copper_connected(unblocked, fixed, 0));
    }

    // 4. hole: board cutout slot spans across the corridor on all layers.
    SECTION("hole") {
        Board b = make_zone_board(1, 20000.0, 12000.0);
        add_pad(b, 0, "P1", "1", 0, {4000.0, 6000.0});
        add_pad(b, 0, "P2", "1", 0, {16000.0, 6000.0});
        b.cutouts.push_back(
            Shape::polygon({{9500.0, 200.0}, {10500.0, 200.0}, {10500.0, 11800.0}, {9500.0, 11800.0}}));

        const RouterOptions opt = base_opts();
        const auto obs = verify_bare_proof(b, opt, "hole");
        REQUIRE(obs.size() == 1);
        CHECK(obs[0].id == "cutout#0");
        CHECK(obs[0].detail == "cutout");

        Board unblocked = b;
        unblocked.cutouts.clear();
        const RouteResult fixed = route_board(unblocked, opt);
        REQUIRE(verify_routes(unblocked, fixed, opt).empty());
        CHECK(fixed.nets[0].complete());
        CHECK(krtest::copper_connected(unblocked, fixed, 0));
    }

    // 5. board_edge: narrow board outline neck pinched shut by edge clearance.
    SECTION("board_edge") {
        Board b = make_zone_board(1, 20000.0, 10000.0);
        b.layers = {{"F.Cu", false}};
        b.vias.clear();
        b.nets[0].via = -1;
        // Dumbbell outline with a 1000 um tall neck (y=4500..5500) at x=8000..12000.
        b.boundaries = {{{0.0, 0.0},
                         {8000.0, 0.0},
                         {8000.0, 4500.0},
                         {12000.0, 4500.0},
                         {12000.0, 0.0},
                         {20000.0, 0.0},
                         {20000.0, 10000.0},
                         {12000.0, 10000.0},
                         {12000.0, 5500.0},
                         {8000.0, 5500.0},
                         {8000.0, 10000.0},
                         {0.0, 10000.0}}};
        add_pad(b, 0, "P1", "1", 0, {3000.0, 5000.0});
        add_pad(b, 0, "P2", "1", 0, {17000.0, 5000.0});

        RouterOptions opt = base_opts();
        opt.edge_clearance_um = 500.0;  // 2*(500+10)+200 = 1220 um > 1000 um neck
        const auto obs = verify_bare_proof(b, opt, "board_edge");
        REQUIRE(obs.size() == 1);
        CHECK(obs[0].id == "board_edge");

        RouterOptions relaxed = opt;
        relaxed.edge_clearance_um = 200.0;  // 2*(200+10)+200 = 620 um < 1000 um neck
        const RouteResult fixed = route_board(b, relaxed);
        REQUIRE(verify_routes(b, fixed, relaxed).empty());
        CHECK(fixed.nets[0].complete());
        CHECK(krtest::copper_connected(b, fixed, 0));
    }

    // 6. via_rule: both no_via_padstack and forbid_via_in_pad.
    SECTION("via_rule: no_via_padstack") {
        Board b = make_zone_board(1, 20000.0, 10000.0);
        b.vias.clear();
        b.nets[0].via = -1;
        add_pad(b, 0, "P1", "1", 0, {4000.0, 5000.0});
        add_pad(b, 0, "P2", "1", 1, {16000.0, 5000.0});

        const RouterOptions opt = base_opts();
        const auto obs = verify_bare_proof(b, opt, "via_rule");
        REQUIRE(obs.size() == 1);
        CHECK(obs[0].id == "no_via_padstack");

        Board unblocked = b;
        unblocked.vias.push_back(ViaPadstack{"Via[0-1]_600:300_um", 600.0, 300.0, 0, 1});
        unblocked.nets[0].via = 0;
        const RouteResult fixed = route_board(unblocked, opt);
        REQUIRE(verify_routes(unblocked, fixed, opt).empty());
        CHECK(fixed.nets[0].complete());
        CHECK(krtest::copper_connected(unblocked, fixed, 0));
    }

    SECTION("via_rule: via_in_pad_rule") {
        Board b = make_zone_board(1, 20000.0, 10000.0);
        b.forbid_via_in_pad = true;
        // Large pad on F.Cu surrounded by 2 concentric keepouts on F.Cu so the only 1-obstacle
        // escape to B.Cu is a via inside P1-1 itself, blocked solely by forbid_via_in_pad.
        Pad p1;
        p1.ref = "P1";
        p1.pin = "1";
        p1.net = 0;
        p1.pos = {5000.0, 5000.0};
        p1.copper.push_back({0, Shape::circle(p1.pos, 350.0)});
        b.pads.push_back(std::move(p1));
        b.nets[0].pads.push_back(0);
        add_pad(b, 0, "P2", "1", 1, {15000.0, 5000.0});
        // Two concentric F.Cu-only walls around P1-1 (r=900..1500 and r=2200..2800).
        auto add_ring_wall = [&](double inner, double outer, const std::string& tag) {
            const std::vector<std::array<double, 4>> bars = {
                {5000.0 - outer, 5000.0 - outer, 5000.0 + outer, 5000.0 - inner},
                {5000.0 - outer, 5000.0 + inner, 5000.0 + outer, 5000.0 + outer},
                {5000.0 - outer, 5000.0 - outer, 5000.0 - inner, 5000.0 + outer},
                {5000.0 + inner, 5000.0 - outer, 5000.0 + outer, 5000.0 + outer},
            };
            for (std::size_t i = 0; i < bars.size(); ++i) {
                Keepout ko;
                ko.kind = Keepout::Kind::All;
                ko.layer = 0;
                ko.name = tag + "_" + std::to_string(i);
                ko.shape = Shape::polygon(
                    {{bars[i][0], bars[i][1]}, {bars[i][2], bars[i][1]}, {bars[i][2], bars[i][3]}, {bars[i][0], bars[i][3]}});
                b.keepouts.push_back(std::move(ko));
            }
        };
        add_ring_wall(700.0, 1100.0, "inner");
        add_ring_wall(1100.0, 1500.0, "outer");

        const RouterOptions opt = base_opts();
        const auto obs = verify_bare_proof(b, opt, "via_rule");
        REQUIRE(obs.size() == 1);
        CHECK(obs[0].id == "via_in_pad_rule");

        Board unblocked = b;
        unblocked.forbid_via_in_pad = false;
        const RouteResult fixed = route_board(unblocked, opt);
        REQUIRE(verify_routes(unblocked, fixed, opt).empty());
        CHECK(fixed.nets[0].complete());
        CHECK(krtest::copper_connected(unblocked, fixed, 0));
    }

    // 7. layer_limit: net_layers restricts N1 to F.Cu while two F.Cu keepouts block the corridor
    // and B.Cu is completely open.
    SECTION("layer_limit") {
        Board b = make_zone_board(1, 20000.0, 10000.0);
        add_pad(b, 0, "P1", "1", 0, {3000.0, 5000.0});
        add_pad(b, 0, "P2", "1", 0, {17000.0, 5000.0});
        Keepout k1;
        k1.kind = Keepout::Kind::All;
        k1.layer = 0;
        k1.name = "fcu_wall_1";
        k1.shape = Shape::polygon({{7000.0, 0.0}, {8000.0, 0.0}, {8000.0, 10000.0}, {7000.0, 10000.0}});
        Keepout k2;
        k2.kind = Keepout::Kind::All;
        k2.layer = 0;
        k2.name = "fcu_wall_2";
        k2.shape = Shape::polygon({{12000.0, 0.0}, {13000.0, 0.0}, {13000.0, 10000.0}, {12000.0, 10000.0}});
        b.keepouts.push_back(std::move(k1));
        b.keepouts.push_back(std::move(k2));

        RouterOptions opt = base_opts();
        opt.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, "N1", {"F.Cu"}});
        const auto obs = verify_bare_proof(b, opt, "layer_limit");
        REQUIRE(obs.size() == 1);
        CHECK(obs[0].id == "net_layer_limit:B.Cu");
        CHECK(obs[0].layer_name == "B.Cu");

        RouterOptions unblocked = opt;
        unblocked.net_layer_restrictions.clear();
        const RouteResult fixed = route_board(b, unblocked);
        REQUIRE(verify_routes(b, fixed, unblocked).empty());
        CHECK(fixed.nets[0].complete());
        CHECK(krtest::copper_connected(b, fixed, 0));
    }

    // 8. Verify invalid bare-board obstacle class is caught by verify_scoped_core_wording.
    SECTION("wording_and_class_validation") {
        ScopedUnroutedCore bad = make_bare_board_no_path_explanation(
            WindowBoxUm{0, 0, 1000, 1000, true},
            {BareBoardObstacle{"bogus_class", "", "", "", -1, "", 0.0, 0.0, false, ""}});
        CHECK(verify_scoped_core_wording(bad, "bad_ob").size() == 2);
        for (const auto cls : {BareBoardObstacleClass::SamePartPad, BareBoardObstacleClass::OtherPartPad,
                               BareBoardObstacleClass::Keepout, BareBoardObstacleClass::Hole,
                               BareBoardObstacleClass::BoardEdge, BareBoardObstacleClass::ViaRule,
                               BareBoardObstacleClass::LayerLimit}) {
            CHECK(is_valid_bare_board_obstacle_class(bare_board_obstacle_class_name(cls)));
        }
    }
}
