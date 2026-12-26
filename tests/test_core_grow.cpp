// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/conflict_sat.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gui_options.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using Catch::Matchers::ContainsSubstring;
using namespace kr;

namespace {

std::string session_text(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "test", "test.dsn");
    return os.str();
}

std::string read_file_text(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

struct CoreGrowTempDir {
    std::filesystem::path dir;
    CoreGrowTempDir() {
        static int seq = 0;
        dir = std::filesystem::temp_directory_path() /
              ("kr_core_grow_test_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) + "_" +
               std::to_string(++seq));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);
    }
    ~CoreGrowTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string write(const std::string& name, const std::string& body) const {
        const auto p = dir / name;
        std::ofstream(p, std::ios::binary) << body;
        return p.string();
    }
    std::string at(const std::string& name) const { return (dir / name).string(); }
};

// Fixture with no solution in a 2 mm window and a valid solution in a 4 mm window.
// `blocker` (3 pads, shorter span) settles first through the single-track slot at y = 5000
// under a 2.4 mm wall (x = 8800..11200). `open` sits in two separated lower bays whose only
// chimneys meet y = 5000 at x = 9500 and x = 10500, so endgame leaves `open` unrouted.
// In the 2 mm window [9000..11000], `blocker` stays trapped under the wall -> UNSAT core.
// In the 4 mm window [8000..12000], `blocker` detours over the wall at y >= 6200 and `open` closes.
krtest::BoardSpec make_2mm_to_4mm_spec() {
    krtest::BoardSpec s;
    s.w = 20000;
    s.h = 12000;
    s.layers = 1;
    s.with_via = false;
    s.width = 100;
    s.clearance = 100;
    s.extra_library =
        "    (image P100 (pin Pad100 1 0 0))\n"
        "    (padstack Pad100 (shape (circle F.Cu 100)) (attach off))\n";
    s.comps = {
        {"P100", "C1", 7000, 5000}, {"P100", "D1", 13000, 5000}, {"P100", "E1", 13600, 5000},
        {"P100", "A1", 4000, 2000}, {"P100", "B1", 16000, 2000},
    };
    s.nets = {
        {"blocker", {"C1-1", "D1-1", "E1-1"}},
        {"open", {"A1-1", "B1-1"}},
    };
    s.extra_structure =
        // 2.4 mm upper wall (x=8800..11200, y=5200..5900): blocks y=5100..6000; open bypass at y>=6100.
        "    (keepout \"\" (rect F.Cu 8800 5200 11200 5900))\n"
        // Lower walls divide A1=(4000,2000) and B1=(16000,2000) with chimneys at x=9700 and x=10300.
        "    (keepout \"\" (rect F.Cu 200 4000 9450 4800))\n"
        "    (keepout \"\" (rect F.Cu 10550 4000 19800 4800))\n"
        "    (keepout \"\" (rect F.Cu 9950 200 10050 4800))\n";
    return s;
}

// 1-layer board where 3 nets contend for a 2-track slot sealed across the full board height.
// No window size can route all 3 nets, so window doubling reaches the window limit.
Board make_sealed_bottleneck_board() {
    krtest::BoardSpec s;
    s.w = 24000;
    s.h = 12000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 150;
    s.comps = {
        {"SMD1", "L1", 3000, 4200}, {"SMD1", "R1", 21000, 4200},
        {"SMD1", "L2", 3000, 5600}, {"SMD1", "R2", 21000, 5600},
        {"SMD1", "L3", 3000, 7000}, {"SMD1", "R3", 21000, 7000},
    };
    s.nets = {
        {"N1", {"L1-1", "R1-1"}},
        {"N2", {"L2-1", "R2-1"}},
        {"N3", {"L3-1", "R3-1"}},
    };
    s.extra_structure =
        "    (keepout \"\" (rect F.Cu 9000 0 15000 5050))\n"
        "    (keepout \"\" (rect F.Cu 9000 6150 15000 12000))\n";
    return read_dsn(krtest::make_dsn(s));
}

// 1-layer board where one pad is fully enclosed by static keepouts (bare-board no path).
Board make_bare_board_enclosed_board() {
    krtest::BoardSpec s;
    s.w = 16000;
    s.h = 12000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 150;
    s.comps = {
        {"SMD1", "A1", 4000, 6000}, {"SMD1", "B1", 12000, 6000},
    };
    s.nets = {
        {"N1", {"A1-1", "B1-1"}},
    };
    s.extra_structure =
        "    (keepout \"\" (rect F.Cu 7500 0 8500 12000))\n";
    return read_dsn(krtest::make_dsn(s));
}

Board make_partial_cert_board() {
    Board b;
    b.name = "core_grow_partial_cert";
    b.resolution_unit = "um";
    b.resolution_value = 10.0;
    b.layers = {{"F.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {20000.0, 12000.0}}};
    b.boundaries = {{{0.0, 0.0}, {20000.0, 0.0}, {20000.0, 12000.0}, {0.0, 12000.0}}};
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.nets.resize(2);
    b.nets[0].name = "T";
    b.nets[0].width = 200.0;
    b.nets[0].clearance = 200.0;
    b.nets[1].name = "B";
    b.nets[1].width = 200.0;
    b.nets[1].clearance = 200.0;

    auto add_pad = [&](int net_id, const std::string& ref, Vec2 pos) {
        Pad p;
        p.ref = ref;
        p.pin = "1";
        p.net = net_id;
        p.pos = pos;
        p.copper.push_back({0, Shape::circle(pos, 250.0)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(p));
        b.nets[static_cast<std::size_t>(net_id)].pads.push_back(idx);
    };
    // Target T has 4 pads (3 connections required): P1-P2 already joined, P3 newly joined, P4 still open.
    add_pad(0, "P1", {2000.0, 3000.0});
    add_pad(0, "P2", {5000.0, 3000.0});
    add_pad(0, "P3", {8000.0, 3000.0});
    add_pad(0, "P4", {14000.0, 3000.0});
    // Blocker B has 2 pads (1 connection required).
    add_pad(1, "Q1", {2000.0, 7000.0});
    add_pad(1, "Q2", {12000.0, 7000.0});
    return b;
}

}  // namespace

TEST_CASE("core_grow: 2 mm UNSAT core doubles to 4 mm SAT, commits cleanly, 1t == 4t, default unchanged",
          "[core_grow][item228][cli]") {
    const std::string dsn_text = krtest::make_dsn(make_2mm_to_4mm_spec());
    const Board board = read_dsn(dsn_text);

    RouterOptions base_opt;
    base_opt.grid_um = 100;
    base_opt.edge_clearance_um = 200;
    base_opt.max_iterations = 1;
    base_opt.repair_rounds = 0;
    base_opt.escape_planner = false;
    base_opt.self_check = true;
    base_opt.threads = 1;

    CHECK_FALSE(base_opt.core_grow);
    const RouteResult off_1t = route_board(board, base_opt);
    base_opt.threads = 4;
    const RouteResult off_4t = route_board(board, base_opt);

    REQUIRE(off_1t.connections == 3);
    REQUIRE(off_1t.connections_routed == 2);  // blocker (2 conns) routes straight; open is blocked
    CHECK(off_1t.core_grow == CoreGrowStats{});
    CHECK(session_text(board, off_1t) == session_text(board, off_4t));
    CHECK(verify_routes(board, off_1t, base_opt).empty());

    RouterOptions grow_opt = base_opt;
    grow_opt.core_grow = true;
    grow_opt.threads = 1;
    const RouteResult on_1t = route_board(board, grow_opt);
    grow_opt.threads = 4;
    const RouteResult on_4t = route_board(board, grow_opt);

    REQUIRE(on_1t.connections == 3);
    REQUIRE(on_1t.connections_routed == 3);
    REQUIRE(on_4t.connections_routed == 3);
    CHECK(on_1t.work.self_check.failures() == 0);
    CHECK(on_4t.work.self_check.failures() == 0);
    CHECK(verify_routes(board, on_1t, grow_opt).empty());
    CHECK(verify_routes(board, on_4t, grow_opt).empty());
    for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
        CHECK(krtest::copper_connected(board, on_1t, ni));
        CHECK(krtest::copper_connected(board, on_4t, ni));
    }
    CHECK(session_text(board, on_1t) == session_text(board, on_4t));
    CHECK(on_1t.core_grow == on_4t.core_grow);

    const auto& cg = on_1t.core_grow;
    CHECK(cg.open_checked == 1);
    CHECK(cg.initial_cores == 1);
    CHECK(cg.sat == 1);
    CHECK(cg.limit == 0);
    CHECK(cg.bare_board_no_path == 0);
    CHECK(cg.commits == 1);
    CHECK(cg.rollbacks == 0);
    CHECK(cg.gained == 1);
    CHECK(cg.expansions > 0);
    REQUIRE(cg.entries.size() == 1);
    const auto& e = cg.entries[0];
    CHECK(e.net == "open");
    CHECK(e.initial_core);
    CHECK(e.outcome == "sat");
    CHECK(e.initial_window_um == Catch::Approx(2000.0));
    CHECK(e.sat_window_um == Catch::Approx(4000.0));
    CHECK(e.final_window_um == Catch::Approx(4000.0));
    CHECK(e.doublings == 1);
    CHECK(e.committed);
    CHECK(e.connections_gained == 1);
    CHECK(e.reject_reason.empty());
    CHECK(e.initial_core_nets == std::vector<std::string>{"blocker", "open"});
    CHECK(e.moved_nets == std::vector<std::string>{"blocker", "open"});

    // CLI end-to-end check: default off omits "core_grow" JSON and matches off_1t byte-for-byte;
    // --core-grow closes the open net and emits deterministic 1t == 4t JSON.
    CoreGrowTempDir td;
    const std::string dsn = td.write("grow_2_to_4.dsn", dsn_text);
    auto run_cli_case = [&](const std::string& tag, int threads, bool enable_grow) {
        const auto sub = td.dir / tag;
        std::filesystem::create_directories(sub);
        const std::string ses = (sub / "out.ses").string();
        const std::string rep = (sub / "rep.json").string();
        std::vector<std::string> args = {
            "--input", dsn, "--output", ses, "--report", rep,
            "--grid-um", "100", "--edge-clearance-um", "200",
            "--max-iterations", "1", "--repair-rounds", "0",
            "--no-escape-planner", "--threads", std::to_string(threads),
        };
        if (enable_grow) args.push_back("--core-grow");
        std::ostringstream out, err;
        const int code = run_cli(args, out, err);
        return std::tuple{code, read_file_text(ses), read_file_text(rep), err.str()};
    };

    const auto [c_off, ses_off, rep_off, err_off] = run_cli_case("off1", 1, false);
    const auto [c_on1, ses_on1, rep_on1, err_on1] = run_cli_case("on1", 1, true);
    const auto [c_on4, ses_on4, rep_on4, err_on4] = run_cli_case("on4", 4, true);
    INFO(err_off);
    INFO(err_on1);
    INFO(err_on4);
    REQUIRE(c_off == kExitPartial);
    REQUIRE(c_on1 == kExitOk);
    REQUIRE(c_on4 == kExitOk);
    CHECK(rep_off.find("\"core_grow\":") == std::string::npos);
    CHECK(ses_on1 == ses_on4);
    CHECK(ses_on1 != ses_off);
    CHECK_THAT(rep_on1, ContainsSubstring("\"core_grow\": {\"open_checked\": 1, \"initial_cores\": 1, \"sat\": 1"));
    CHECK_THAT(rep_on1, ContainsSubstring("\"initial_window_um\": 2000"));
    CHECK_THAT(rep_on1, ContainsSubstring("\"sat_window_um\": 4000"));
    CHECK_THAT(rep_on1, ContainsSubstring("\"doublings\": 1"));
    CHECK_THAT(rep_on1, ContainsSubstring("\"moved_nets\": [\"blocker\", \"open\"]"));
    CHECK_THAT(rep_on1, ContainsSubstring("\"committed\": true"));
    const auto pos1 = rep_on1.find("\"core_grow\":");
    const auto end1 = rep_on1.find("\"top_searches\":", pos1);
    const auto pos4 = rep_on4.find("\"core_grow\":");
    const auto end4 = rep_on4.find("\"top_searches\":", pos4);
    REQUIRE(pos1 != std::string::npos);
    REQUIRE(end1 != std::string::npos);
    CHECK(rep_on1.substr(pos1, end1 - pos1) == rep_on4.substr(pos4, end4 - pos4));
}

TEST_CASE("core_grow: sealed bottleneck doubles to window limit without losing connections", "[core_grow][item228]") {
    const Board board = make_sealed_bottleneck_board();
    RouterOptions opt;
    opt.grid_um = 200;
    opt.edge_clearance_um = 300;
    opt.max_iterations = 6;
    opt.repair_rounds = 2;
    opt.escape_planner = false;
    opt.threads = 1;

    const RouteResult plain = route_board(board, opt);
    REQUIRE(plain.connections == 3);
    REQUIRE(plain.connections_routed == 2);

    opt.core_grow = true;
    const RouteResult grow1 = route_board(board, opt);
    opt.threads = 4;
    const RouteResult grow4 = route_board(board, opt);

    CHECK(grow1.connections_routed == 2);
    CHECK(grow4.connections_routed == 2);
    CHECK(session_text(board, grow1) == session_text(board, plain));
    CHECK(session_text(board, grow4) == session_text(board, grow1));
    CHECK(grow1.core_grow == grow4.core_grow);
    CHECK(verify_routes(board, grow1, opt).empty());

    const auto& cg = grow1.core_grow;
    CHECK(cg.open_checked == 1);
    CHECK(cg.initial_cores == 1);
    CHECK(cg.sat == 0);
    CHECK(cg.limit == 1);
    CHECK(cg.commits == 0);
    CHECK(cg.gained == 0);
    REQUIRE(cg.entries.size() == 1);
    CHECK(cg.entries[0].initial_core);
    CHECK(cg.entries[0].outcome == "limit");
    CHECK(cg.entries[0].doublings >= 1);
    CHECK(cg.entries[0].final_window_um > cg.entries[0].initial_window_um);
    CHECK_FALSE(cg.entries[0].committed);
}

TEST_CASE("core_grow: obstacle-only enclosed pad stops with bare_board_no_path", "[core_grow][item228]") {
    const Board board = make_bare_board_enclosed_board();
    RouterOptions opt;
    opt.grid_um = 200;
    opt.edge_clearance_um = 300;
    opt.max_iterations = 4;
    opt.repair_rounds = 0;
    opt.escape_planner = false;
    opt.threads = 1;

    const RouteResult plain = route_board(board, opt);
    REQUIRE(plain.connections == 1);
    REQUIRE(plain.connections_routed == 0);

    opt.core_grow = true;
    const RouteResult grow = route_board(board, opt);
    CHECK(grow.connections_routed == 0);
    CHECK(session_text(board, grow) == session_text(board, plain));
    CHECK(grow.core_grow.open_checked == 1);
    CHECK(grow.core_grow.bare_board_no_path == 1);
    CHECK(grow.core_grow.initial_cores == 0);
    CHECK(grow.core_grow.commits == 0);
    REQUIRE(grow.core_grow.entries.size() == 1);
    CHECK(grow.core_grow.entries[0].outcome == "bare_board_no_path");
    CHECK_FALSE(grow.core_grow.entries[0].initial_core);
    CHECK_FALSE(grow.core_grow.entries[0].committed);
}

TEST_CASE("core_grow: certify_and_apply_core_grow_solution handles partial target commit and rollbacks",
          "[core_grow][item228]") {
    const Board board = make_partial_cert_board();
    RouterOptions opt;
    opt.edge_clearance_um = 300.0;
    opt.clearance_margin_um = 10.0;
    opt.routed_margin_um = 1.0;

    auto make_base_result = [&]() {
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].connections = 3;
        r.nets[0].connections_routed = 1;
        r.nets[0].wires.push_back(RoutedWire{0, 200.0, {{2000.0, 3000.0}, {5000.0, 3000.0}}});
        r.nets[1].connections = 1;
        r.nets[1].connections_routed = 1;
        r.nets[1].wires.push_back(RoutedWire{0, 200.0, {{2000.0, 7000.0}, {12000.0, 7000.0}}});
        r.connections = 4;
        r.connections_routed = 2;
        r.nets_to_route = 2;
        r.nets_complete = 1;
        return r;
    };

    auto make_sat_solution = [&](int target_cid, int blocker_cid) {
        ConflictSatResult sol;
        sol.status = ConflictSatStatus::Sat;
        sol.assignment = {{0, target_cid}, {1, blocker_cid}};
        sol.report.status = ConflictSatStatus::Sat;
        sol.report.chosen_candidates = {
            ChosenCandidate{0, target_cid, 0, 0, 1000},
            ChosenCandidate{1, blocker_cid, 0, 0, 1000},
        };
        return sol;
    };

    // 1. Valid partial target recovery: T joins P1-P2-P3 (1 -> 2 of 3), B moves to y=8000 cleanly.
    {
        RouteResult res = make_base_result();
        ConflictZone zone;
        CandidateRoute t_good;
        t_good.candidate_id = 0;
        t_good.connections_routed = 2;
        t_good.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 3000.0}, {5000.0, 3000.0}}});
        t_good.wires.push_back(RoutedWire{0, 200.0, {{5000.0, 3000.0}, {8000.0, 3000.0}}});
        CandidateRoute b_good;
        b_good.candidate_id = 1;
        b_good.connections_routed = 1;
        b_good.wires.push_back(
            RoutedWire{0, 200.0, {{2000.0, 7000.0}, {2000.0, 8000.0}, {12000.0, 8000.0}, {12000.0, 7000.0}}});
        zone.nets.push_back(ConflictZoneNet{0, {t_good}, 2});
        zone.nets.push_back(ConflictZoneNet{1, {b_good}, 1});

        const auto cert = certify_and_apply_core_grow_solution(board, opt, zone, make_sat_solution(0, 1), 0, res);
        REQUIRE(cert.committed);
        CHECK(cert.objective_delta.routed_connections_delta == 1);
        CHECK(res.nets[0].connections == 3);
        CHECK(res.nets[0].connections_routed == 2);
        CHECK(res.nets[1].connections_routed == 1);
        CHECK(res.connections_routed == 3);
        CHECK(verify_routes(board, res, opt).empty());
        CHECK(krtest::copper_connected(board, res, 1));
    }

    // 2. Rollback if target drops existing P1-P2 connection (even if connecting P2-P3-P4).
    {
        RouteResult res = make_base_result();
        const std::string before_ses = session_text(board, res);
        ConflictZone zone;
        CandidateRoute t_drop;
        t_drop.candidate_id = 0;
        t_drop.connections_routed = 2;
        t_drop.wires.push_back(RoutedWire{0, 200.0, {{5000.0, 3000.0}, {8000.0, 3000.0}, {14000.0, 3000.0}}});
        CandidateRoute b_ok;
        b_ok.candidate_id = 0;
        b_ok.connections_routed = 1;
        b_ok.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 7000.0}, {12000.0, 7000.0}}});
        zone.nets.push_back(ConflictZoneNet{0, {t_drop}, 2});
        zone.nets.push_back(ConflictZoneNet{1, {b_ok}, 1});

        const auto cert = certify_and_apply_core_grow_solution(board, opt, zone, make_sat_solution(0, 0), 0, res);
        CHECK_FALSE(cert.committed);
        CHECK_THAT(cert.reject_reason, ContainsSubstring("lost an existing pad connection"));
        CHECK(session_text(board, res) == before_ses);
    }

    // 3. Rollback if moved blocker loses physical copper connectivity.
    {
        RouteResult res = make_base_result();
        const std::string before_ses = session_text(board, res);
        ConflictZone zone;
        CandidateRoute t_good;
        t_good.candidate_id = 0;
        t_good.connections_routed = 2;
        t_good.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 3000.0}, {8000.0, 3000.0}}});
        CandidateRoute b_broken;
        b_broken.candidate_id = 1;
        b_broken.connections_routed = 1;
        b_broken.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 7000.0}, {6000.0, 7000.0}}});
        zone.nets.push_back(ConflictZoneNet{0, {t_good}, 2});
        zone.nets.push_back(ConflictZoneNet{1, {b_broken}, 1});

        const auto cert = certify_and_apply_core_grow_solution(board, opt, zone, make_sat_solution(0, 1), 0, res);
        CHECK_FALSE(cert.committed);
        CHECK_FALSE(cert.violations.empty());
        CHECK(session_text(board, res) == before_ses);
    }

    // 4. Rollback if a clearance violation exists between target and blocker.
    {
        RouteResult res = make_base_result();
        const std::string before_ses = session_text(board, res);
        ConflictZone zone;
        CandidateRoute t_clash;
        t_clash.candidate_id = 0;
        t_clash.connections_routed = 2;
        t_clash.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 3000.0}, {5000.0, 3000.0}}});
        t_clash.wires.push_back(RoutedWire{0, 200.0, {{5000.0, 3000.0}, {5000.0, 7000.0}, {8000.0, 3000.0}}});
        CandidateRoute b_ok;
        b_ok.candidate_id = 0;
        b_ok.connections_routed = 1;
        b_ok.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 7000.0}, {12000.0, 7000.0}}});
        zone.nets.push_back(ConflictZoneNet{0, {t_clash}, 2});
        zone.nets.push_back(ConflictZoneNet{1, {b_ok}, 1});

        const auto cert = certify_and_apply_core_grow_solution(board, opt, zone, make_sat_solution(0, 0), 0, res);
        CHECK_FALSE(cert.committed);
        CHECK_FALSE(cert.violations.empty());
        CHECK(session_text(board, res) == before_ses);
    }

    // 5. Rollback if non-SAT or invalid target_net_id or no physical gain.
    {
        RouteResult res = make_base_result();
        ConflictZone zone;
        CandidateRoute t_same;
        t_same.candidate_id = 0;
        t_same.connections_routed = 2;
        t_same.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 3000.0}, {5000.0, 3000.0}}});
        CandidateRoute b_ok;
        b_ok.candidate_id = 0;
        b_ok.connections_routed = 1;
        b_ok.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 7000.0}, {12000.0, 7000.0}}});
        zone.nets.push_back(ConflictZoneNet{0, {t_same}, 2});
        zone.nets.push_back(ConflictZoneNet{1, {b_ok}, 1});

        ConflictSatResult unsat;
        unsat.status = ConflictSatStatus::Unsat;
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, zone, unsat, 0, res).committed);
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, zone, make_sat_solution(0, 0), -1, res).committed);
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, zone, make_sat_solution(0, 0), 0, res).committed);

        // Duplicate net_id and target_net_id missing from zone.
        ConflictZone dup_zone;
        dup_zone.nets.push_back(ConflictZoneNet{0, {t_same}, 2});
        dup_zone.nets.push_back(ConflictZoneNet{0, {t_same}, 2});
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, dup_zone, make_sat_solution(0, 0), 0, res).committed);

        ConflictZone no_target_zone;
        no_target_zone.nets.push_back(ConflictZoneNet{1, {b_ok}, 1});
        ConflictSatResult one_sol;
        one_sol.status = ConflictSatStatus::Sat;
        one_sol.report.chosen_candidates = {ChosenCandidate{1, 0, 0, 0, 100}};
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, no_target_zone, one_sol, 0, res).committed);

        // Invalid solution choice (out-of-range net_id) and missing candidate_id lookup.
        ConflictSatResult bad_choice = make_sat_solution(0, 0);
        bad_choice.report.chosen_candidates[0].net_id = 99;
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, zone, bad_choice, 0, res).committed);

        ConflictSatResult missing_cid = make_sat_solution(0, 0);
        missing_cid.report.chosen_candidates[0].candidate_id = 77;
        missing_cid.report.chosen_candidates[0].candidate_index = 99;
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, zone, missing_cid, 0, res).committed);

        // Invalid wire layer, invalid via padstack, and incomplete blocker candidate.
        ConflictZone bad_layer_zone = zone;
        bad_layer_zone.nets[0].candidates[0].wires[0].layer = 9;
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, bad_layer_zone, make_sat_solution(0, 0), 0, res).committed);

        ConflictZone bad_via_zone = zone;
        bad_via_zone.nets[0].candidates[0].vias.push_back(RoutedVia{99, {5000.0, 3000.0}});
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, bad_via_zone, make_sat_solution(0, 0), 0, res).committed);

        ConflictZone inc_blk_zone = zone;
        inc_blk_zone.nets[1].candidates[0].connections_routed = 0;
        CHECK_FALSE(certify_and_apply_core_grow_solution(board, opt, inc_blk_zone, make_sat_solution(0, 0), 0, res).committed);

        // Valid commit with stale candidate_index fallback, fixed copper quantization, and routed via.
        Board via_board = board;
        via_board.vias.push_back(ViaPadstack{"V0", 500.0, 250.0, 0, 0});
        via_board.fixed_wires.push_back(FixedWire{1, 0, 200.0, {{2000.0, 7000.0}, {3000.0, 7000.0}}});
        RouteResult via_res = make_base_result();
        via_res.fixed_wire_kept_parts.push_back({0, FixedWire{1, 0, 200.0, {{2000.0, 7000.0}, {3000.0, 7000.0}}}});
        ConflictZone via_zone;
        CandidateRoute t_via;
        t_via.candidate_id = 5;
        t_via.connections_routed = 2;
        t_via.wires.push_back(RoutedWire{0, 200.0, {{2000.0, 3000.0}, {5000.0, 3000.0}, {8000.0, 3000.0}}});
        t_via.vias.push_back(RoutedVia{0, {5000.0, 3000.0}});
        via_zone.nets.push_back(ConflictZoneNet{0, {t_via}, 2});
        via_zone.nets.push_back(ConflictZoneNet{1, {b_ok}, 1});
        ConflictSatResult stale_idx = make_sat_solution(5, 0);
        stale_idx.report.chosen_candidates[0].candidate_index = 99;
        const auto via_cert = certify_and_apply_core_grow_solution(via_board, opt, via_zone, stale_idx, 0, via_res);
        CHECK(via_cert.committed);

        // Empty pad copper shapes trigger connectivity failure cleanly.
        Board empty_pad_board = board;
        empty_pad_board.pads[0].copper.clear();
        RouteResult ep_res = make_base_result();
        CHECK_FALSE(certify_and_apply_core_grow_solution(empty_pad_board, opt, zone, make_sat_solution(0, 0), 0, ep_res).committed);
    }
}

TEST_CASE("core_grow: step-0 SAT, multi-pad partial target, locked blocker limit, and GUI option spec",
          "[core_grow][item228]") {
    // Verify --core-grow is registered in the desktop GUI option catalog.
    bool saw_gui_core_grow = false;
    for (const auto& spec : gui_option_catalog()) {
        if (spec.flag == "--core-grow") saw_gui_core_grow = true;
    }
    CHECK(saw_gui_core_grow);

    // 1. Short wall (0.8 mm wide) is already satisfiable inside the initial 2 mm window (step-0 SAT)
    //    on a 4-pad target net with 1 existing routed connection, 1 blocked pad, and 1 enclosed pad.
    {
        auto s = make_2mm_to_4mm_spec();
        s.comps.push_back({"P100", "F1", 14200, 5000});
        s.comps.push_back({"P100", "G1", 14800, 5000});
        s.nets[0].pins = {"C1-1", "D1-1", "E1-1", "F1-1", "G1-1"};
        s.comps.push_back({"P100", "A2", 2000, 2000});
        s.comps.push_back({"P100", "A3", 18000, 10000});
        s.nets[1].pins = {"A2-1", "A1-1", "B1-1", "A3-1"};
        // Short 0.8 mm upper wall fits inside the initial 2 mm window [9000..11000].
        s.extra_structure =
            "    (keepout \"\" (rect F.Cu 9600 5200 10400 5900))\n"
            "    (keepout \"\" (rect F.Cu 200 4000 9450 4800))\n"
            "    (keepout \"\" (rect F.Cu 10550 4000 19800 4800))\n"
            "    (keepout \"\" (rect F.Cu 9950 200 10050 4800))\n"
            "    (keepout \"\" (rect F.Cu 17400 9400 18600 9600))\n"
            "    (keepout \"\" (rect F.Cu 17400 10400 18600 10600))\n"
            "    (keepout \"\" (rect F.Cu 17400 9400 17600 10600))\n"
            "    (keepout \"\" (rect F.Cu 18400 9400 18600 10600))\n";
        const Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt;
        opt.grid_um = 100;
        opt.edge_clearance_um = 200;
        opt.max_iterations = 1;
        opt.repair_rounds = 0;
        opt.escape_planner = false;
        opt.core_grow = true;
        opt.threads = 1;
        const RouteResult r = route_board(b, opt);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(r.core_grow.commits >= 1);
        CHECK(r.core_grow.gained >= 1);
        CHECK(r.core_grow.bare_board_no_path >= 1);

        // Exercise CLI JSON formatting for multi-entry core_grow reports (sat + bare_board_no_path).
        CoreGrowTempDir td;
        const std::string dsn = td.write("multi_entry.dsn", krtest::make_dsn(s));
        const std::string ses = td.at("multi.ses");
        const std::string rep = td.at("multi.json");
        std::ostringstream o_out, o_err;
        const int rc = run_cli({"--input", dsn, "--output", ses, "--report", rep,
                                "--grid-um", "100", "--edge-clearance-um", "200",
                                "--max-iterations", "1", "--repair-rounds", "0",
                                "--no-escape-planner", "--core-grow", "--threads", "1"},
                               o_out, o_err);
        CHECK(rc == kExitPartial);
        const std::string rep_text = read_file_text(rep);
        CHECK_THAT(rep_text, ContainsSubstring("\"outcome\": \"sat\""));
        CHECK_THAT(rep_text, ContainsSubstring("\"outcome\": \"bare_board_no_path\""));
    }

    // 2. Incomplete blocker (unmovable in core_grow) hits step-0 limit cleanly without modifying it.
    {
        auto s = make_2mm_to_4mm_spec();
        s.comps.push_back({"P100", "Z1", 18000, 10000});
        s.nets[0].pins.push_back("Z1-1");
        s.extra_structure +=
            "    (keepout \"\" (rect F.Cu 17400 9400 18600 9600))\n"
            "    (keepout \"\" (rect F.Cu 17400 10400 18600 10600))\n"
            "    (keepout \"\" (rect F.Cu 17400 9400 17600 10600))\n"
            "    (keepout \"\" (rect F.Cu 18400 9400 18600 10600))\n";
        const Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt;
        opt.grid_um = 100;
        opt.edge_clearance_um = 200;
        opt.max_iterations = 1;
        opt.repair_rounds = 0;
        opt.escape_planner = false;
        opt.core_grow = true;
        opt.threads = 1;
        const RouteResult r = route_board(b, opt);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(r.connections_routed == 2);
        CHECK(r.core_grow.commits == 0);
        CHECK(r.core_grow.limit == 1);
        CHECK(r.core_grow.bare_board_no_path == 1);
    }

    // 3. Multi-class board with neck-down on target exercises witness_narrow and neck zone marking.
    {
        auto s = make_2mm_to_4mm_spec();
        Board b = read_dsn(krtest::make_dsn(s));
        b.nets[1].width = 160.0;  // wider than default_width (100 um) -> enables neck-down on target
        RouterOptions opt;
        opt.grid_um = 100;
        opt.edge_clearance_um = 200;
        opt.neckdown_um = 1000;
        opt.max_iterations = 1;
        opt.repair_rounds = 0;
        opt.escape_planner = false;
        opt.core_grow = true;
        opt.threads = 1;
        const RouteResult r = route_board(b, opt);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(r.core_grow.open_checked >= 1);
    }
}

TEST_CASE("core_grow: aggregates telemetry across routing plan stages", "[core_grow][item228][routing_plan]") {
    auto spec = make_2mm_to_4mm_spec();
    spec.comps.push_back({"P100", "X1", 2000, 9000});
    spec.comps.push_back({"P100", "X2", 6000, 9000});
    spec.nets.push_back({"aux", {"X1-1", "X2-1"}});
    const Board board = read_dsn(krtest::make_dsn(spec));

    RoutingPlanRunnerOptions opts;
    auto& o = opts.base_options;
    o.grid_um = 100;
    o.edge_clearance_um = 200;
    o.repair_rounds = 0;
    o.escape_planner = false;
    o.core_grow = true;
    opts.threads_override = 1;

    RoutingPlan plan;
    PlanStage s0;
    s0.id = "aux";
    auto& p0 = std::get<RouteStageParams>(s0.params);
    p0.max_iterations = 1;
    p0.incremental = IncrementalMode::Off;
    p0.net_patterns = {"aux"};
    plan.stages.push_back(std::move(s0));

    PlanStage s1;
    s1.id = "corridor";
    auto& p1 = std::get<RouteStageParams>(s1.params);
    p1.max_iterations = 1;
    p1.incremental = IncrementalMode::Off;
    p1.net_patterns = {"blocker", "open"};
    plan.stages.push_back(std::move(s1));

    RoutingPlanRunner runner(opts);
    const auto report = runner.run(board, plan);
    REQUIRE(report.validation_errors.empty());
    REQUIRE(report.stages_rolled_back == 0);
    CHECK(report.result.connections == 4);
    CHECK(report.result.connections_routed == 4);
    CHECK(report.result.core_grow.initial_cores == 1);
    CHECK(report.result.core_grow.sat == 1);
    CHECK(report.result.core_grow.commits == 1);
    CHECK(report.result.core_grow.gained == 1);
    CHECK(verify_routes(board, report.result, o).empty());
    for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
        CHECK(krtest::copper_connected(board, report.result, ni));
    }
}
