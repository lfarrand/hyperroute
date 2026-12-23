// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <tuple>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/routing_plan.hpp"
#include "region_oracle.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

namespace kr::grid_router {

// Supply the paths directly. No negotiation, search or live router runs in these tests.
struct ShoveTest {
    enum Case { Free, Pair, PairWall, Existing, Locked, Outside, Floor, Rounded, Pinned, Wall, Budget };

    static std::string check(Case mode, int threads = 1) {
        krtest::BoardSpec s;
        s.width = 100;
        s.clearance = 110;
        s.with_via = false;
        s.extra_library = " (image P (pin Tiny 1 0 0)) (padstack Tiny (shape (circle F.Cu 100)))\n";
        s.comps = {{"P", "A", 4700, 3200}, {"P", "B", 5300, 3200},
                   {"P", "C", 2000, 5000}, {"P", "D", 8000, 5000},
                   {"P", "E", 2000, 6400}, {"P", "F", 8000, 6400}};
        s.nets = {{"open", {"A-1", "B-1"}}, {"blocker", {"C-1", "D-1"}}, {"near", {"E-1", "F-1"}}};
        const bool pair = mode == Pair || mode == PairWall;
        if (pair) {
            s.comps.push_back({"P", "G", 2000, 5300});
            s.comps.push_back({"P", "H", 8000, 5300});
            s.nets.push_back({"other", {"G-1", "H-1"}});
        }
        if (mode == Pinned) {
            s.comps.push_back({"P", "J", 5600, 5000});
            s.nets[1].pins.push_back("J-1");
        }
        Board board = read_dsn(krtest::make_dsn(s));
        const int target = board.net_index("open"), block = board.net_index("blocker"), near = board.net_index("near");
        REQUIRE(target >= 0);
        REQUIRE(block >= 0);
        REQUIRE(near >= 0);
        RouterOptions raw;
        CHECK_FALSE(raw.shove);
        raw.shove = true;
        raw.grid_um = 100;
        raw.threads = threads;
        raw.escape_planner = false;
        raw.self_check = true;
        const bool fixed = mode == Existing || mode == Locked || mode == Outside;
        if (fixed) board.fixed_wires.push_back({block, 0, 100, {{2000, 5000}, {8000, 5000}}});
        if (mode == Locked) raw.protected_nets = {"blocker"};
        if (mode == Outside) raw.only_nets = {"open", "near"};
        if (mode == Floor) board.nets[block].min_width = 101;
        if (mode == Rounded) board.nets[block].width = board.nets[block].min_width = 100.04;
        if (mode == Wall) board.fixed_wires.push_back({near, 0, 100, {{2000, 5500}, {8000, 5500}}});
        if (mode == PairWall) board.fixed_wires.push_back({near, 0, 100, {{2000, 5800}, {8000, 5800}}});
        const auto opt = detail::with_margin(raw);
        GridRouter r(board, opt, raw);
        RouteResult result;
        REQUIRE(r.prepare(result));
        REQUIRE(result.grid_um == 100);
        auto point = [&](Conn& c, int x, int y) {
            c.nodes.push_back(static_cast<int>(r.idx(0, r.to_cx(x), r.to_cy(y))));
            c.narrow.push_back(0);
        };
        auto line = [&](int n, int y) {
            REQUIRE(n >= 0);
            NetState& st = r.states_[n];
            st.conns.emplace_back();
            for (int x = 2000; x <= 8000; x += 100) point(st.conns.back(), x, y);
            st.routed = static_cast<int>(board.nets[n].pads.size()) - 1;
            r.stamp_net(n, +1);
        };
        if (!fixed) line(block, 5000);
        line(near, 6400);
        if (pair) line(board.net_index("other"), 5300);
        r.export_result(result);
        REQUIRE(krtest::copper_connected(board, result, near));
        REQUIRE(krtest::copper_connected(board, result, block, true));
        REQUIRE_FALSE(krtest::copper_connected(board, result, target));
        if (mode == Floor || mode == Rounded) {
            CHECK(r.state_width_floor_ok(block, r.states_[block]) == (mode == Rounded));
            REQUIRE(result.nets[block].wires.size() == 1);
            const double scale = board.units_per_um();
            CHECK(std::round(result.nets[block].wires.front().width * scale) / scale < board.nets[block].min_width);
        }
        const auto before = r.states_;
        const auto session = krtest::session_text(board, result);
        NetState witness;
        witness.routed = witness.connections = 1;
        auto& path = witness.conns.emplace_back();
        for (int y = 3200; y <= 5100; y += 100) point(path, 4700, y);
        for (int x = 4800; x <= 5300; x += 100) point(path, x, 5100);
        for (int y = 5000; y >= 3200; y -= 100) point(path, 5300, y);
        // A full offset over the middle eight cells still crosses the two vertical legs.
        // Extend both bends by four cells. This also tests a pad left behind on the slope.
        if (mode == Free || mode == Pinned) {
            const int box[] = {r.to_cx(4700), r.to_cy(5000), r.to_cx(5300), r.to_cy(5100)};
            auto choices = r.shove_choices(block, box);
            REQUIRE(choices.size() == 8);
            RouteResult trial = result;
            r.export_copper(target, witness, trial.nets[target]);
            trial.nets[block].wires.clear();
            r.export_copper(block, choices[2], trial.nets[block]);
            CHECK_FALSE(verify_routes(board, trial, raw).empty());
            trial.nets[block].wires.clear();
            r.export_copper(block, choices[6], trial.nets[block]);
            CHECK(verify_routes(board, trial, raw).empty());
            CHECK(krtest::copper_connected(board, trial, block) == (mode == Free));
        }
        const bool success = mode == Free || mode == Pair;
        if (mode == Budget) {
            r.extra_budget_ = r.extra_used_ = 1;
            r.shove_pass(result);
            CHECK(result.shove == ShoveStats{});
            CHECK(r.total_expansions() == 0);
        } else {
            CHECK(r.shove_eligible(block) == (mode != Locked && mode != Outside));
            CHECK(r.try_shove(result, target, witness) == success);
            CHECK(result.shove.attempts == result.shove.verified_recoveries + result.shove.rollbacks);
            CHECK(result.shove.verified_recoveries == (success ? 1 : 0));
            if (fixed) CHECK(result.shove.attempts == 0);
            else CHECK(result.shove.rollbacks > 0);
        }
        r.check_maps();
        CHECK(r.self_.runs > 0);
        CHECK(r.self_.failures() == 0);
        CHECK(r.states_[near] == before[near]);
        CHECK(krtest::copper_connected(board, result, near));
        CHECK(krtest::copper_connected(board, result, block, true));
        CHECK(krtest::copper_connected(board, result, target) == success);
        CHECK(verify_routes(board, result, raw).empty());
        if (success) {
            CHECK(r.states_[block] != before[block]);
            if (pair) CHECK(r.states_[board.net_index("other")] != before[board.net_index("other")]);
        } else {
            CHECK(r.states_ == before);
            CHECK(krtest::session_text(board, result) == session);
        }
        if (pair) CHECK(krtest::copper_connected(board, result, board.net_index("other")));
        return krtest::session_text(board, result);
    }

    // Item 127 (71795dc7), ulx3s edge 105. Translate the saved In1.Cu JTAG_TCK
    // segment by (-128879.7, 105700) um. Snap the first blocked OLED_CS exit
    // to the 100 um grid. The return leg, pads and neighbouring net are synthetic.
    static void partial_target(bool crowded) {
        krtest::BoardSpec s;
        s.layers = 4;
        s.width = s.clearance = 200;
        s.with_via = false;
        s.extra_library = " (image P (pin Tiny 1 0 0)) (padstack Tiny (shape (circle In1.Cu 200)))\n";
        // A 400 um shift leaves a 300 um centre distance in the crowded case.
        // The two 200 um tracks need at least 400 um between their centres.
        const int x = crowded ? 5700 : 6000;
        s.comps = {{"P", "A", 2600, 4900}, {"P", "B", 3800, 4900}, {"P", "C", 3800, 4500},
                   {"P", "D", 5000, 2000}, {"P", "E", 5000, 5700},
                   {"P", "F", double(x), 2000}, {"P", "G", double(x), 5700}};
        s.nets = {{"OLED_CS", {"A-1", "B-1", "C-1"}}, {"JTAG_TCK", {"D-1", "E-1"}}, {"near", {"F-1", "G-1"}}};
        const Board board = read_dsn(krtest::make_dsn(s));
        const int target = board.net_index("OLED_CS");
        const int block = board.net_index("JTAG_TCK"), near = board.net_index("near");
        REQUIRE(target >= 0);
        REQUIRE(block >= 0);
        REQUIRE(near >= 0);
        RouterOptions raw;
        raw.shove = raw.self_check = true;
        raw.grid_um = 100;
        raw.threads = 1;
        raw.escape_planner = false;
        const auto opt = detail::with_margin(raw);
        GridRouter r(board, opt, raw);
        RouteResult result;
        REQUIRE(r.prepare(result));
        REQUIRE(result.grid_um == 100);
        auto point = [&](Conn& c, int px, int py) {
            c.nodes.push_back(static_cast<int>(r.idx(1, r.to_cx(px), r.to_cy(py))));
            c.narrow.push_back(0);
        };
        for (int n : {target, block, near}) {
            auto& st = r.states_[n];
            auto& c = st.conns.emplace_back();
            if (n == target) {
                for (int px = 2600; px <= 3800; px += 100) point(c, px, 4900);
            } else {
                for (int py = 2000; py <= 5700; py += 100) point(c, n == block ? 5000 : x, py);
            }
            st.junctions = {c.nodes.front(), c.nodes.back()};
            st.connections = n == target ? 2 : 1;
            st.routed = 1;
            r.stamp_net(n, +1);
        }
        r.export_result(result);
        REQUIRE(result.nets[block].wires.size() == 1);
        const auto& wire = result.nets[block].wires.front();
        REQUIRE(wire.layer == 1);
        REQUIRE(wire.width == 200);
        REQUIRE(wire.pts.size() == 2);
        REQUIRE(wire.pts.front().x == 5000);
        REQUIRE(wire.pts.front().y == 2000);
        REQUIRE(wire.pts.back().x == 5000);
        REQUIRE(wire.pts.back().y == 5700);
        // Check A-B separately. The whole net is open both before and after a rollback.
        Board original = board;
        REQUIRE(original.nets[target].pads.size() == 3);
        REQUIRE(original.pads[original.nets[target].pads.back()].ref == "C");
        original.nets[target].pads.pop_back();
        auto check_groups = [&] {
            CHECK(verify_routes(board, result, raw).empty());
            CHECK(krtest::copper_connected(original, result, target));
            CHECK(krtest::copper_connected(board, result, near));
            CHECK(krtest::copper_connected(board, result, block));
        };
        check_groups();
        REQUIRE(result.nets[target].connections_routed == 1);
        REQUIRE_FALSE(krtest::copper_connected(board, result, target));
        const auto before = r.states_;
        const auto session = krtest::session_text(board, result);
        NetState witness = before[target];
        auto& path = witness.conns.emplace_back();
        for (int px = 3800; px <= 4800; px += 100) point(path, px, 4900);
        for (int py = 4800; py >= 4500; py -= 100) point(path, 4800, py);
        for (int px = 4700; px >= 3800; px -= 100) point(path, px, 4500);
        witness.junctions.push_back(path.nodes.back());
        ++witness.routed;

        CHECK(r.try_shove(result, target, witness) == !crowded);
        REQUIRE(result.shove.attempts > 0);
        CHECK(result.shove.verified_recoveries == (crowded ? 0 : 1));
        CHECK(result.shove.rollbacks == result.shove.attempts - result.shove.verified_recoveries);
        CHECK(r.total_expansions() == 0);
        r.check_maps();
        CHECK(r.self_.runs > 0);
        CHECK(r.self_.failures() == 0);
        check_groups();
        CHECK(krtest::copper_connected(board, result, target) == !crowded);
        CHECK(r.states_[near] == before[near]);
        CHECK(r.states_[block].junctions == before[block].junctions);
        CHECK(result.nets[target].connections_routed == (crowded ? 1 : 2));
        if (crowded) {
            CHECK(r.states_ == before);
            CHECK(krtest::session_text(board, result) == session);
        } else {
            CHECK(r.states_[target] == witness);
            CHECK(r.states_[block] != before[block]);
        }
    }

    static void edge_bounds() {
        krtest::BoardSpec s;
        s.w = 10000;
        s.h = 4000;
        s.width = 100;
        s.clearance = 110;
        s.with_via = false;
        s.extra_library = " (image P (pin Tiny 1 0 0)) (padstack Tiny (shape (circle F.Cu 100)))\n";
        s.comps = {{"P", "C", 2000, 100}, {"P", "D", 8000, 100}};
        s.nets = {{"edge", {"C-1", "D-1"}}};
        const Board board = read_dsn(krtest::make_dsn(s));
        RouterOptions raw;
        raw.shove = true;
        raw.grid_um = 100;
        raw.edge_clearance_um = 0;
        raw.escape_planner = false;
        const auto opt = detail::with_margin(raw);
        GridRouter r(board, opt, raw);
        RouteResult result;
        REQUIRE(r.prepare(result));
        const int n = board.net_index("edge");
        REQUIRE(n >= 0);
        NetState& st = r.states_[n];
        st.conns.emplace_back();
        const int cy = 1;
        for (int x = 2000; x <= 7900; x += 100) {
            st.conns.back().nodes.push_back(static_cast<int>(r.idx(0, r.to_cx(x), cy)));
            st.conns.back().narrow.push_back(0);
        }
        st.conns.back().nodes.push_back(static_cast<int>(r.idx(0, r.to_cx(8000), cy + 1)));
        st.conns.back().narrow.push_back(0);
        const int box[] = {r.to_cx(4800), cy, r.to_cx(5200), cy};
        const auto choices = r.shove_choices(n, box);
        // Outward offsets below y = 0 are skipped; inward positive offsets remain.
        CHECK(choices.size() < 8);
        CHECK_FALSE(choices.empty());
    }
};

TEST_CASE("Shove preserves a partial pad group when a neighbour prevents displacement", "[shove]") {
    ShoveTest::partial_target(true);
    ShoveTest::partial_target(false);
}

TEST_CASE("Shove extends a failed midpoint move towards the endpoints", "[shove]") {
    const auto one = ShoveTest::check(ShoveTest::Free);
    CHECK(ShoveTest::check(ShoveTest::Free, 4) == one);
}

TEST_CASE("Shove commits two blockers together", "[shove]") {
    ShoveTest::check(ShoveTest::Pair);
    ShoveTest::check(ShoveTest::PairWall);
}

TEST_CASE("Shove leaves locked and unselected copper in place", "[shove]") {
    ShoveTest::check(ShoveTest::Existing);
    ShoveTest::check(ShoveTest::Locked);
    ShoveTest::check(ShoveTest::Outside);
}

TEST_CASE("Shove rejects widths below the floor before and after SES rounding", "[shove]") {
    ShoveTest::check(ShoveTest::Floor);
    ShoveTest::check(ShoveTest::Rounded);
}

TEST_CASE("Shove restores every pad group after a clearance or connectivity failure", "[shove]") {
    ShoveTest::check(ShoveTest::Wall);
    ShoveTest::check(ShoveTest::Pinned);
}

TEST_CASE("Shove cannot spend an exhausted repair budget", "[shove]") {
    ShoveTest::check(ShoveTest::Budget);
}


namespace {

std::string read_text_file(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

struct ShoveTempDir {
    std::filesystem::path path;
    ShoveTempDir() {
        path = std::filesystem::temp_directory_path() /
               ("kr_shove_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path);
    }
    ~ShoveTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& body) const {
        const auto p = path / name;
        std::ofstream(p, std::ios::binary) << body;
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

krtest::BoardSpec live_narrow_corridor_spec() {
    krtest::BoardSpec s;
    s.w = 14000;
    s.h = 10000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 197;
    s.extra_library =
        "    (image P200 (pin Pad200 1 0 0))\n"
        "    (padstack Pad200 (shape (circle F.Cu 200)) (attach off))\n";
    s.comps = {{"P200", "C1", 4600, 5000}, {"P200", "D1", 9000, 5000}, {"P200", "E1", 9600, 5000},
               {"P200", "A1", 3000, 1400}, {"P200", "B1", 11000, 1400},
               {"P200", "L1", 1600, 6500}, {"P200", "L2", 12400, 6500}};
    s.nets = {{"blocker", {"C1-1", "D1-1", "E1-1"}},
              {"open", {"A1-1", "B1-1"}},
              {"locked", {"L1-1", "L2-1"}}};
    s.extra_structure =
        "    (keepout \"\" (rect B.Cu 200 200 13800 9800))\n"
        "    (keepout \"\" (rect F.Cu 6980 200 7020 4480))\n"
        "    (keepout \"\" (rect F.Cu 200 2000 6200 4480))\n"
        "    (keepout \"\" (rect F.Cu 7800 2000 13800 4480))\n"
        "    (keepout \"\" (rect F.Cu 200 7000 13800 9800))\n"
        "    (keepout \"\" (rect F.Cu 200 5200 1100 7000))\n"
        "    (keepout \"\" (rect F.Cu 12900 5200 13800 7000))\n";
    s.wiring = "    (wire (path F.Cu 200  1600 6500  12400 6500) (net locked) (type protect))\n";
    return s;
}

std::string extract_shove_json(const std::string& report) {
    const auto pos = report.find("\"shove\": {");
    if (pos == std::string::npos) return {};
    const auto end = report.find('}', pos);
    return end == std::string::npos ? std::string{} : report.substr(pos, end - pos + 1);
}

std::string extract_net_block(const std::string& ses, const std::string& net) {
    const std::string prefix = "(net " + net;
    std::size_t pos = 0;
    while ((pos = ses.find(prefix, pos)) != std::string::npos) {
        const std::size_t after = pos + prefix.size();
        if (after < ses.size() && (ses[after] == '\n' || ses[after] == '\r')) {
            const auto end = ses.find("      )", after);
            return end == std::string::npos ? std::string{} : ses.substr(pos, end - pos + 7);
        }
        pos = after;
    }
    return {};
}

}  // namespace

TEST_CASE("Shove skips out-of-bounds lateral offsets near the board edge", "[shove]") {
    ShoveTest::edge_bounds();
}

TEST_CASE("cli: bounded shove closes a blocked corridor without moving locked copper", "[cli][item129]") {
    const std::string dsn_text = krtest::make_dsn(live_narrow_corridor_spec());
    const Board board = read_dsn(dsn_text);
    ShoveTempDir d;
    const std::string dsn = d.write("corridor.dsn", dsn_text);

    auto run_case = [&](const std::string& tag, int threads, bool shove, bool profile_budget) {
        const auto dir = d.path / tag;
        std::filesystem::create_directories(dir);
        const std::string ses_path = (dir / "corridor.ses").string();
        const std::string rep_path = (dir / "corridor.json").string();
        std::vector<std::string> args = {
            "--input", dsn, "--output", ses_path, "--report", rep_path,
            "--grid-um", "100", "--edge-clearance-um", "200",
            "--max-iterations", "1", "--repair-rounds", "0",
            "--protect-nets", "locked", "--threads", std::to_string(threads),
        };
        if (shove) args.push_back("--shove");
        if (profile_budget) args.push_back("--profile-budget");
        std::ostringstream out, err;
        const int code = run_cli(args, out, err);
        return std::tuple{code, read_text_file(ses_path), read_text_file(rep_path), err.str()};
    };

    const auto [code_def1, ses_def1, rep_def1, err_def1] = run_case("def_t1", 1, false, false);
    const auto [code_def4, ses_def4, rep_def4, err_def4] = run_case("def_t4", 4, false, false);
    INFO(err_def1);
    REQUIRE(code_def1 == kExitPartial);
    REQUIRE(code_def4 == kExitPartial);
    CHECK(extract_shove_json(rep_def1).empty());
    CHECK(extract_shove_json(rep_def4).empty());
    CHECK(ses_def1 == ses_def4);

    const auto [code_sh1, ses_sh1, rep_sh1, err_sh1] = run_case("shove_t1", 1, true, true);
    const auto [code_sh4, ses_sh4, rep_sh4, err_sh4] = run_case("shove_t4", 4, true, false);
    INFO(err_sh1);
    INFO(err_sh4);
    REQUIRE(code_sh1 == kExitOk);
    REQUIRE(code_sh4 == kExitOk);
    CHECK(ses_sh1 == ses_sh4);
    const std::string shove_json_1 = extract_shove_json(rep_sh1);
    const std::string shove_json_4 = extract_shove_json(rep_sh4);
    REQUIRE_FALSE(shove_json_1.empty());
    CHECK(shove_json_1 == shove_json_4);
    CHECK(shove_json_1.find("\"verified_recoveries\": 1") != std::string::npos);
    for (const auto* report : {&rep_sh1, &rep_sh4}) {
        const auto at = report->find("{\"phase\": \"shove\"");
        REQUIRE(at != std::string::npos);
        const auto phase = report->substr(at, report->find('\n', at) - at);
        CHECK(phase.find("\"connection_attempts\": {\"1\": 1}") != std::string::npos);
    }
    const std::string locked_def = extract_net_block(ses_def1, "locked");
    const std::string blocker_def = extract_net_block(ses_def1, "blocker");
    const std::string blocker_sh = extract_net_block(ses_sh1, "blocker");
    REQUIRE_FALSE(locked_def.empty());
    REQUIRE_FALSE(blocker_def.empty());
    REQUIRE_FALSE(blocker_sh.empty());
    CHECK(extract_net_block(ses_sh1, "locked") == locked_def);
    CHECK(blocker_sh != blocker_def);
    CHECK(extract_net_block(ses_def1, "open").empty());
    CHECK_FALSE(extract_net_block(ses_sh1, "open").empty());

    // Verify full connectivity, exact clearance and 1t == 4t stats through route_board.
    RouterOptions opt;
    opt.grid_um = 100;
    opt.edge_clearance_um = 200;
    opt.max_iterations = 1;
    opt.repair_rounds = 0;
    opt.protected_nets = {"locked"};
    opt.self_check = true;
    opt.threads = 1;
    const RouteResult base_res = route_board(board, opt);
    REQUIRE(base_res.connections_routed == 2);
    REQUIRE(base_res.connections == 3);
    CHECK(base_res.shove == ShoveStats{});

    opt.shove = true;
    const RouteResult sh1 = route_board(board, opt);
    opt.threads = 4;
    const RouteResult sh4 = route_board(board, opt);
    REQUIRE(sh1.connections_routed == 3);
    REQUIRE(sh4.connections_routed == 3);
    CHECK(sh1.shove.verified_recoveries == 1);
    CHECK(sh1.shove.rollbacks > 0);
    CHECK(sh1.shove.attempts == sh1.shove.verified_recoveries + sh1.shove.rollbacks);
    CHECK(sh1.shove.expansions > 0);
    CHECK(sh1.shove == sh4.shove);
    CHECK(krtest::session_text(board, sh1) == krtest::session_text(board, sh4));
    CHECK(verify_routes(board, sh1, opt).empty());
    CHECK(verify_routes(board, sh4, opt).empty());
    for (int n = 0; n < static_cast<int>(board.nets.size()); ++n) {
        CHECK(krtest::copper_connected(board, sh1, n, true));
        CHECK(krtest::copper_connected(board, sh4, n, true));
    }
}

TEST_CASE("Shove aggregates telemetry across routing plan stages", "[shove][routing_plan]") {
    auto spec = live_narrow_corridor_spec();
    spec.comps.push_back({"P200", "X1", 1500, 600});
    spec.comps.push_back({"P200", "X2", 3500, 600});
    spec.nets.push_back({"aux", {"X1-1", "X2-1"}});
    const Board board = read_dsn(krtest::make_dsn(spec));
    RoutingPlanRunnerOptions opts;
    auto& o = opts.base_options;
    o.grid_um = 100;
    o.edge_clearance_um = 200;
    o.repair_rounds = 0;
    o.protected_nets = {"locked"};
    o.self_check = true;
    o.shove = true;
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
    CHECK(report.result.connections == 5);
    CHECK(report.result.connections_routed == 5);
    CHECK(report.result.shove.verified_recoveries == 1);
    CHECK(report.result.shove.rollbacks > 0);
    CHECK(report.result.shove.attempts == report.result.shove.verified_recoveries + report.result.shove.rollbacks);
    CHECK(report.result.shove.expansions > 0);
    CHECK(verify_routes(board, report.result, o).empty());
    for (int n = 0; n < static_cast<int>(board.nets.size()); ++n)
        CHECK(krtest::copper_connected(board, report.result, n, true));
}

}  // namespace kr::grid_router
