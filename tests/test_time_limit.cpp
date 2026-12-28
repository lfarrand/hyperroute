// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 360: include each phase in --time-limit-s.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

Board grid_board() {
    BoardSpec s;
    s.h = 12000;
    int k = 0;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            std::string a = "A" + std::to_string(k), b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 1500.0 + col * 4500, 2500.0 + row * 3000});
            s.comps.push_back({"TP1", b, 3500.0 + col * 4500, 3500.0 + row * 3000});
            s.nets.push_back({"N" + std::to_string(k), {a + "-1", b + "-1"}});
            ++k;
        }
    s.comps.push_back({"TP1", "L0", 3750.0, 1200.0});
    s.comps.push_back({"TP1", "L1", 18500.0, 10800.0});
    s.nets.push_back({"LONG", {"L0-1", "L1-1"}});
    return read_dsn(make_dsn(s));
}

// 4-layer dense crossing board with power rails and a fine-pitch QFP so power planes,
// escape planning, static build, global route, negotiate, endgame, second chance, repair,
// cleanup, via reduction, smoothing, route tidy, and widen kept can all be exercised.
Board multi_phase_board() {
    BoardSpec s;
    s.layers = 4;
    s.w = 24000;
    s.h = 18000;
    // Fine-pitch hollow 4-sided 16-pin QFP (4 pins per side, 500 um pitch, 300 um SMD pads)
    // so the escape planner creates real escapes.
    s.extra_library =
        "    (image QFP16\n"
        "      (pin SMD_F 1 -1500 -750)\n"
        "      (pin SMD_F 2 -1500 -250)\n"
        "      (pin SMD_F 3 -1500  250)\n"
        "      (pin SMD_F 4 -1500  750)\n"
        "      (pin SMD_F 5  1500 -750)\n"
        "      (pin SMD_F 6  1500 -250)\n"
        "      (pin SMD_F 7  1500  250)\n"
        "      (pin SMD_F 8  1500  750)\n"
        "      (pin SMD_F 9  -750 -1500)\n"
        "      (pin SMD_F 10 -250 -1500)\n"
        "      (pin SMD_F 11  250 -1500)\n"
        "      (pin SMD_F 12  750 -1500)\n"
        "      (pin SMD_F 13 -750  1500)\n"
        "      (pin SMD_F 14 -250  1500)\n"
        "      (pin SMD_F 15  250  1500)\n"
        "      (pin SMD_F 16  750  1500))\n"
        "    (padstack SMD_F (shape (rect F.Cu -150 -150 150 150)) (attach off))\n";
    s.comps.push_back({"QFP16", "U1", 8000.0, 9000.0});
    for (int i = 0; i < 8; ++i) {
        std::string r = "R" + std::to_string(i);
        s.comps.push_back({"TP1", r, 18000.0 + (i % 2) * 3000.0, 3000.0 + i * 1600.0});
        s.nets.push_back({"S" + std::to_string(i), {"U1-" + std::to_string(i + 1), r + "-1"}});
    }
    // Two power rails with 3 pins each for auto_planes.
    for (int i = 0; i < 3; ++i) {
        s.comps.push_back({"TP1", "G" + std::to_string(i), 3000.0 + i * 8000.0, 2000.0});
        s.comps.push_back({"TP1", "V" + std::to_string(i), 3000.0 + i * 8000.0, 16000.0});
    }
    s.nets.push_back({"GND", {"G0-1", "G1-1", "G2-1", "U1-9"}});
    s.nets.push_back({"+3V3", {"V0-1", "V1-1", "V2-1", "U1-10"}});
    // Crossing signal pairs on the right half to trigger negotiation and via reduction.
    for (int i = 0; i < 4; ++i) {
        std::string a = "XA" + std::to_string(i), b = "XB" + std::to_string(i);
        s.comps.push_back({"TP1", a, 12000.0 + i * 1200.0, 3500.0});
        s.comps.push_back({"TP1", b, 15600.0 - i * 1200.0, 14500.0});
        s.nets.push_back({"X" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    return read_dsn(make_dsn(s));
}

// 2-layer crossing board where nets contend on pass 1 and must be settled in endgame.
Board crossing_board() {
    BoardSpec s;
    s.w = 18000;
    s.h = 14000;
    for (int i = 0; i < 6; ++i) {
        std::string a = "L" + std::to_string(i), b = "R" + std::to_string(i);
        s.comps.push_back({"TP1", a, 2500.0 + i * 1200.0, 2500.0});
        s.comps.push_back({"TP1", b, 8500.0 - i * 1200.0, 11500.0});
        s.nets.push_back({"C" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    return read_dsn(make_dsn(s));
}

std::string session_of(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "tl", "tl.dsn");
    return os.str();
}

void verify_legal_result(const Board& b, const RouteResult& r, const RouterOptions& o) {
    CHECK(verify_routes(b, r, o).empty());
    long long exp_sum = 0, search_sum = 0;
    double sec_sum = 0.0;
    for (const auto& ph : r.phases) {
        CHECK(ph.seconds >= 0.0);
        exp_sum += ph.expansions;
        search_sum += ph.searches;
        sec_sum += ph.seconds;
    }
    CHECK(exp_sum == r.expansions);
    CHECK(search_sum == r.searches);
    CHECK(sec_sum <= r.seconds + 1e-3);
    const bool has_existing = !b.fixed_wires.empty() || !b.fixed_vias.empty();
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        const auto& nr = r.nets[static_cast<std::size_t>(ni)];
        if (nr.connections > 0 && nr.complete() && !nr.fanout) {
            CHECK(krtest::copper_connected(b, r, ni, has_existing));
        }
    }
}

struct PhaseCallSpan {
    std::string name;
    long long open_call = 0;
    long long close_call = 0;
};

// Runs one deterministic baseline pass with a large time_limit_s (1000s) and a monotonic
// 1-microsecond-per-call clock so every phase's exact profile_clock call span is known.
std::vector<PhaseCallSpan> trace_phase_calls(const Board& b, RouterOptions o) {
    const auto base = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1000);
    std::atomic<long long> calls{0};
    o.threads = 1;
    o.time_limit_s = 1000.0;
    o.time_limit_start = base;
    o.profile_clock = [&]() {
        const long long c = calls.fetch_add(1, std::memory_order_relaxed);
        return base + std::chrono::microseconds(c);
    };
    const RouteResult r = route_board(b, o);
    REQUIRE_FALSE(r.stopped_early);
    REQUIRE(r.time_limit_phase.empty());

    // Reconstruct approximate call spans from phase durations (1 us per clock call).
    // GridRouter::run() reads profile_now() once at t0, then each phase() reads close_now
    // and phase_t0_. Accumulate each phase's call delta to locate interior calls cleanly.
    std::vector<PhaseCallSpan> spans;
    long long cursor = 2;  // t0 (call 0) + first phase open (call 1)
    for (const auto& ph : r.phases) {
        const long long delta = static_cast<long long>(std::llround(ph.seconds * 1e6));
        spans.push_back({ph.name, cursor, cursor + delta});
        cursor += delta + 1;  // +1 for phase_t0_ of the next phase
    }
    return spans;
}

}  // namespace

TEST_CASE("time_limit: unset limit stays byte-identical across threads and reports no limit phase",
          "[time_limit][item360]") {
    Board b = grid_board();
    RouterOptions o1;
    o1.edge_clearance_um = 300;
    o1.threads = 1;
    o1.time_limit_s = 0.0;

    RouterOptions o4 = o1;
    o4.threads = 4;

    const RouteResult r1 = route_board(b, o1);
    const RouteResult r4 = route_board(b, o4);
    CHECK_FALSE(r1.stopped_early);
    CHECK_FALSE(r4.stopped_early);
    CHECK(r1.time_limit_phase.empty());
    CHECK(r4.time_limit_phase.empty());
    CHECK(session_of(b, r1) == session_of(b, r4));
    CHECK(r1.expansions == r4.expansions);
    CHECK(r1.searches == r4.searches);
    verify_legal_result(b, r1, o1);
}

TEST_CASE("time_limit: pre-expired job clock stops in setup with valid counts and existing copper",
          "[time_limit][item360]") {
    BoardSpec s;
    s.comps = {{"TP1", "A1", 2000, 3000}, {"TP1", "A2", 6000, 3000},
               {"TP1", "B1", 2000, 7000}, {"TP1", "B2", 6000, 7000}};
    s.nets = {{"N1", {"A1-1", "A2-1"}}, {"N2", {"B1-1", "B2-1"}}};
    s.wiring = "    (wire (path F.Cu 200 2000 3000 6000 3000) (net N1) (type protect))\n";
    Board b = read_dsn(make_dsn(s));

    const auto now = std::chrono::steady_clock::time_point{} + std::chrono::seconds(500);
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.threads = 1;
    o.time_limit_s = 1.0;
    o.time_limit_start = now - std::chrono::seconds(5);
    o.profile_clock = [&]() { return now; };
    o.explain_unrouted = true;

    const RouteResult r = route_board(b, o);
    CHECK(r.stopped_early);
    CHECK(r.time_limit_phase == "setup");
    CHECK(r.expansions == 0);
    CHECK(r.connections == 2);
    CHECK(r.connections_existing == 1);
    CHECK(r.connections_routed == 1);
    CHECK(r.nets_complete == 1);
    REQUIRE(!r.phases.empty());
    CHECK(r.phases.front().name == "setup");
    CHECK(r.phases.back().name == "verify");
    REQUIRE(r.nets[1].explain.size() == 1);
    CHECK(r.nets[1].explain[0].kind == "not checked (time limit)");
    verify_legal_result(b, r, o);
}

TEST_CASE("time_limit: deterministic limit expiry in every phase writes a legal result",
          "[time_limit][item360]") {
    Board b = multi_phase_board();
    RouterOptions base_opt;
    base_opt.edge_clearance_um = 300;
    base_opt.threads = 1;
    base_opt.auto_planes = true;
    base_opt.escape_planner = true;
    base_opt.global_route = true;
    base_opt.global_min_cells = 1;
    base_opt.route_tidy = true;
    base_opt.widen_kept = {{"S0", 300.0}};

    const auto spans = trace_phase_calls(b, base_opt);
    REQUIRE(spans.size() >= 8);

    // Every phase that polls the deadline must be testable by expiring the injected clock
    // inside its recorded call window.
    std::set<std::string> hit_phases;
    const auto t0 = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1000);
    for (const auto& sp : spans) {
        if (sp.name == "export" || sp.name == "finish escapes" || sp.name == "verify") continue;
        // Probe both the opening of the phase and a call inside the phase (if any).
        std::vector<long long> probes;
        if (sp.close_call > sp.open_call) {
            probes.push_back(sp.open_call);
            probes.push_back((sp.open_call + sp.close_call) / 2);
        } else {
            probes.push_back(sp.open_call);
        }
        for (long long trigger : probes) {
            std::atomic<long long> calls{0};
            RouterOptions o = base_opt;
            o.time_limit_s = 1.0;
            o.time_limit_start = t0;
            o.profile_clock = [&]() {
                const long long c = calls.fetch_add(1, std::memory_order_relaxed);
                if (c >= trigger) return t0 + std::chrono::seconds(10);
                return t0 + std::chrono::microseconds(c);
            };
            const RouteResult r = route_board(b, o);
            INFO("target phase=" << sp.name << " trigger=" << trigger << " hit=" << r.time_limit_phase);
            CHECK(r.stopped_early);
            CHECK_FALSE(r.time_limit_phase.empty());
            verify_legal_result(b, r, o);
            if (!r.time_limit_phase.empty()) hit_phases.insert(r.time_limit_phase);
        }
    }

    // Confirm we actually triggered and cleanly stopped in pre-negotiation, negotiation,
    // and post-negotiation phases.
    CHECK(hit_phases.count("power planes") == 1);
    CHECK(hit_phases.count("setup") == 1);
    CHECK(hit_phases.count("escape planning") == 1);
    CHECK(hit_phases.count("static build") == 1);
    CHECK(hit_phases.count("negotiate 1") == 1);
    CHECK(hit_phases.count("smoothing") == 1);
}

TEST_CASE("time_limit: negotiation 70% cutoff and endgame deadline expiry keep zero DRC violations",
          "[time_limit][item360]") {
    Board b = crossing_board();
    RouterOptions base_opt;
    base_opt.edge_clearance_um = 300;
    base_opt.threads = 1;
    base_opt.wide_batch = false;

    const auto spans = trace_phase_calls(b, base_opt);
    const auto neg_it = std::find_if(spans.begin(), spans.end(),
                                     [](const PhaseCallSpan& s) { return s.name == "negotiate 1"; });
    REQUIRE(neg_it != spans.end());

    // 1. Trigger only the 70% negotiation share (0.8s out of 1.0s) so endgame still runs
    //    within the remaining 30% and settles conflicts cleanly.
    {
        const auto t0 = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1000);
        std::atomic<long long> calls{0};
        const long long trigger = neg_it->open_call + 1;
        RouterOptions o = base_opt;
        o.time_limit_s = 1.0;
        o.time_limit_start = t0;
        o.profile_clock = [&]() {
            const long long c = calls.fetch_add(1, std::memory_order_relaxed);
            if (c >= trigger) return t0 + std::chrono::milliseconds(800) + std::chrono::microseconds(c - trigger);
            return t0 + std::chrono::microseconds(c);
        };
        const RouteResult r = route_board(b, o);
        CHECK(r.stopped_early);
        CHECK(r.time_limit_phase == "negotiate 1");
        verify_legal_result(b, r, o);
    }

    // 2. Trigger the 70% cutoff in negotiate 1, then hit the 100% final deadline in endgame:
    //    endgame must still trim/remove any remaining conflicts so output has zero DRC errors.
    {
        const auto t0 = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1000);
        std::atomic<long long> calls{0};
        std::atomic<bool> in_endgame{false};
        const long long trigger = neg_it->open_call + 1;
        RouterOptions o = base_opt;
        o.time_limit_s = 1.0;
        o.time_limit_start = t0;
        o.progress = [&](const Progress& p) {
            if (p.phase == "endgame") in_endgame.store(true, std::memory_order_relaxed);
        };
        o.profile_clock = [&]() {
            const long long c = calls.fetch_add(1, std::memory_order_relaxed);
            if (in_endgame.load(std::memory_order_relaxed)) return t0 + std::chrono::seconds(5);
            if (c >= trigger) return t0 + std::chrono::milliseconds(800) + std::chrono::microseconds(c - trigger);
            return t0 + std::chrono::microseconds(c);
        };
        const RouteResult r = route_board(b, o);
        CHECK(r.stopped_early);
        CHECK((r.time_limit_phase == "endgame" || r.time_limit_phase == "negotiate 1"));
        verify_legal_result(b, r, o);
    }
}

TEST_CASE("time_limit: real wall-clock budget stops within margin and stays DRC-clean",
          "[time_limit][item360]") {
    Board b = grid_board();
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.threads = 1;
    o.time_limit_s = 0.0001;  // 100 microseconds: expires during early phases

    const auto wall0 = std::chrono::steady_clock::now();
    const RouteResult r = route_board(b, o);
    const double elapsed_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count();

    CHECK(r.stopped_early);
    CHECK_FALSE(r.time_limit_phase.empty());
    CHECK(elapsed_s < 1.0);
    verify_legal_result(b, r, o);
}

TEST_CASE("time_limit: RoutingPlanRunner shares remaining job time across stages",
          "[time_limit][item360]") {
    Board b = grid_board();
    RoutingPlan plan;
    plan.name = "two_stage_timed";
    {
        PlanStage s1;
        s1.id = "route_first";
        s1.kind = PlanStageKind::Route;
        RouteStageParams rp;
        rp.net_patterns = {"N0", "N1", "N2"};
        rp.threads = 1;
        s1.params = rp;
        plan.stages.push_back(std::move(s1));
    }
    {
        PlanStage s2;
        s2.id = "route_rest";
        s2.kind = PlanStageKind::Route;
        RouteStageParams rp;
        rp.net_patterns = {"N3", "N4", "N5", "LONG"};
        rp.threads = 1;
        s2.params = rp;
        plan.stages.push_back(std::move(s2));
    }
    {
        PlanStage s3;
        s3.id = "verify_final";
        s3.kind = PlanStageKind::Verify;
        s3.params = VerifyStageParams{};
        plan.stages.push_back(std::move(s3));
    }

    const auto t0 = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1000);
    std::atomic<long long> calls{0};
    RoutingPlanRunnerOptions ropt;
    ropt.base_options.edge_clearance_um = 300;
    ropt.base_options.threads = 1;
    ropt.base_options.time_limit_s = 1.0;
    ropt.base_options.time_limit_start = t0;
    // Let stage 1 finish within 0.6s, then expire the job budget before stage 2 starts.
    bool stage1_done = false;
    ropt.base_options.progress = [&](const Progress& p) {
        if (p.phase == "done") stage1_done = true;
    };
    ropt.base_options.profile_clock = [&]() {
        const long long c = calls.fetch_add(1, std::memory_order_relaxed);
        if (stage1_done) return t0 + std::chrono::seconds(5);
        return t0 + std::chrono::microseconds(c);
    };

    const PlanExecutionReport rep = RoutingPlanRunner(ropt).run(b, plan);
    CHECK(rep.stopped_early);
    CHECK(rep.time_limit_phase == "route_rest");
    REQUIRE(rep.stages.size() == 3);
    CHECK(rep.stages[0].executed);
    CHECK_FALSE(rep.stages[0].skipped);
    CHECK(rep.stages[1].skipped);
    CHECK(rep.stages[1].stopped_early);
    CHECK(rep.stages[1].time_limit_phase == "route_rest");
    CHECK(rep.stages[2].executed);  // verify stage always runs
    CHECK(rep.verdict == PlanVerdict::Incomplete);
    CHECK(verify_routes(b, rep.result, ropt.base_options).empty());
    const std::string json = format_plan_report_json(rep, true);
    CHECK(json.find("\"time_limit_phase\": \"route_rest\"") != std::string::npos);
}

TEST_CASE("time_limit: CLI report records phase times, time_limit_phase, legal SES, and exit codes",
          "[time_limit][item360]") {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "kr_item360_cli_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "unlim");
    fs::create_directories(tmp / "zero");
    const fs::path dsn = tmp / "board.dsn";
    const fs::path ses_unlimited = tmp / "unlim" / "out.ses";
    const fs::path ses_zero = tmp / "zero" / "out.ses";
    const fs::path ses_limited = tmp / "limited.ses";
    const fs::path rep_zero = tmp / "zero.json";
    const fs::path rep_limited = tmp / "limited.json";

    BoardSpec s;
    s.h = 12000;
    int k = 0;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            std::string a = "A" + std::to_string(k), b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 1500.0 + col * 4500, 2500.0 + row * 3000});
            s.comps.push_back({"TP1", b, 3500.0 + col * 4500, 3500.0 + row * 3000});
            s.nets.push_back({"N" + std::to_string(k), {a + "-1", b + "-1"}});
            ++k;
        }
    s.comps.push_back({"TP1", "L0", 3750.0, 1200.0});
    s.comps.push_back({"TP1", "L1", 18500.0, 10800.0});
    s.nets.push_back({"LONG", {"L0-1", "L1-1"}});
    {
        std::ofstream f(dsn);
        f << make_dsn(s);
    }

    auto read_all = [](const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    };

    std::ostringstream out, err;
    const int rc_unlim = run_cli({"--input", dsn.string(), "--output", ses_unlimited.string(),
                                  "--edge-clearance-um", "300", "--threads", "1"},
                                 out, err);
    CHECK(rc_unlim == kExitOk);

    out.str("");
    err.str("");
    const int rc_zero = run_cli({"--input", dsn.string(), "--output", ses_zero.string(),
                                 "--report", rep_zero.string(), "--edge-clearance-um", "300",
                                 "--threads", "1", "--time-limit-s", "0"},
                                out, err);
    CHECK(rc_zero == kExitOk);
    CHECK(read_all(ses_zero) == read_all(ses_unlimited));
    const std::string zero_json = read_all(rep_zero);
    CHECK(zero_json.find("\"stopped_early\": false") != std::string::npos);
    CHECK(zero_json.find("\"time_limit_phase\": null") != std::string::npos);
    CHECK(zero_json.find("\"phases\": [") != std::string::npos);

    out.str("");
    err.str("");
    const int rc_lim = run_cli({"--input", dsn.string(), "--output", ses_limited.string(),
                                "--report", rep_limited.string(), "--edge-clearance-um", "300",
                                "--threads", "1", "--time-limit-s", "1e-6"},
                               out, err);
    CHECK(rc_lim == kExitPartial);
    CHECK(fs::exists(ses_limited));
    const std::string lim_json = read_all(rep_limited);
    CHECK(lim_json.find("\"stopped_early\": true") != std::string::npos);
    CHECK(lim_json.find("\"time_limit_phase\": null") == std::string::npos);
    CHECK(lim_json.find("\"time_limit_phase\": \"") != std::string::npos);
    CHECK(lim_json.find("\"verifier_violations\": []") != std::string::npos);

    fs::remove_all(tmp, ec);
}
