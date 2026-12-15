// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit and integration tests for Step P6 (plan item 86):
// Specctra .ses reader, --initial-session resume, best-so-far atomic checkpoints,
// async-signal-safe graceful stop, and long-pass progress watchdog.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "fixtures.hpp"
#include "kr/checkpoint.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        static std::atomic<uint64_t> counter{0};
        path = fs::temp_directory_path() /
               ("kr_ckpt_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) + "_" +
                std::to_string(counter.fetch_add(1, std::memory_order_relaxed)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string file(const std::string& name, const std::string& content) const {
        auto p = path / name;
        std::ofstream(p, std::ios::binary) << content;
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

struct CliRun {
    int code = 0;
    std::string out;
    std::string err;
};

CliRun run_cli_capture(const std::vector<std::string>& args) {
    std::ostringstream o, e;
    const int code = run_cli(args, o, e);
    return {code, o.str(), e.str()};
}

krtest::BoardSpec multi_net_board() {
    krtest::BoardSpec s;
    s.w = 26000;
    s.h = 18000;
    for (int col = 0; col < 4; ++col) {
        s.comps.push_back({"THT2", "R" + std::to_string(col + 1), 4000.0 + col * 6000, 4000.0});
        s.comps.push_back({"THT2", "R" + std::to_string(col + 5), 4000.0 + col * 6000, 14000.0});
    }
    s.nets = {
        {"Net (A)", {"R1-1", "R8-2"}},
        {"Net-(B-1)", {"R2-1", "R7-2"}},
        {"/SIG_C", {"R3-1", "R6-2"}},
        {"SIG_D", {"R4-1", "R5-2"}},
    };
    return s;
}

krtest::BoardSpec crossing_board_spec() {
    krtest::BoardSpec s;
    s.w = 30000;
    s.h = 24000;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col)
            s.comps.push_back(
                {"THT2", "R" + std::to_string(row * 4 + col + 1), 4000.0 + col * 7000, 4000.0 + row * 8000});
    for (int k = 0; k < 4; ++k) {
        const std::string top = "R" + std::to_string(k + 1);
        const std::string bot = "R" + std::to_string(8 + 4 - k);
        const std::string mid = "R" + std::to_string(4 + ((k + 1) % 4) + 1);
        s.nets.push_back({"A" + std::to_string(k), {top + "-1", bot + "-2"}});
        s.nets.push_back({"B" + std::to_string(k), {top + "-2", mid + "-1", bot + "-1"}});
    }
    return s;
}

}  // namespace

TEST_CASE("ses_reader: round-trip write_ses -> read_ses preserves wires, vias, resolutions and quoted net names",
          "[ses_reader][checkpoint]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}};
    s.nets = {{"Net (A)", {"U1-1", "U2-1"}}, {"/RCON-", {}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  9500 -100 10500 -100 10500 10100 9500 10100))\n";
    s.wiring = "    (wire (path B.Cu 300 1000 9000 3000 9000) (net /RCON-))\n"
               "    (via \"Via[0-1]_600:300_um\" 1500 1500 (net /RCON-))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    RouterOptions o;
    o.edge_clearance_um = 300;
    RouteResult r = route_board(b, o);
    REQUIRE(r.nets[0].complete());
    REQUIRE(!r.nets[0].vias.empty());

    struct ResCase {
        std::string unit;
        double value;
        double tol_um;
    };
    const ResCase cases[] = {
        {"um", 10.0, 0.15},
        {"mm", 10000.0, 0.15},
        {"mil", 1000.0, 0.05},
    };
    for (const auto& rc : cases) {
        Board bres = b;
        bres.resolution_unit = rc.unit;
        bres.resolution_value = rc.value;
        std::ostringstream os;
        write_ses(os, bres, r, "roundtrip.ses", "roundtrip.dsn");
        const SesData parsed = read_ses(os.str());
        CHECK(parsed.session_name == "roundtrip.ses");
        CHECK(parsed.base_design == "roundtrip.dsn");
        CHECK(parsed.resolution_unit == rc.unit);
        CHECK(parsed.resolution_value == Approx(rc.value));
        REQUIRE(parsed.padstacks.size() == 1);
        CHECK(parsed.padstacks[0].name == "Via[0-1]_600:300_um");
        CHECK(parsed.padstacks[0].diameter_um == Approx(600.0).margin(rc.tol_um));
        CHECK(parsed.padstacks[0].drill_um == Approx(300.0).margin(1e-6));

        // Verify routed wires and vias for Net (A) plus carried-through /RCON-.
        std::vector<SesWire> net0_wires;
        std::vector<SesVia> net0_vias;
        int rcon_wires = 0, rcon_vias = 0;
        for (const auto& w : parsed.wires) {
            if (w.net == "Net (A)") net0_wires.push_back(w);
            if (w.net == "/RCON-") ++rcon_wires;
        }
        for (const auto& v : parsed.vias) {
            if (v.net == "Net (A)") net0_vias.push_back(v);
            if (v.net == "/RCON-") ++rcon_vias;
        }
        CHECK(rcon_wires == 1);
        CHECK(rcon_vias == 1);
        REQUIRE(net0_wires.size() == r.nets[0].wires.size());
        for (std::size_t wi = 0; wi < net0_wires.size(); ++wi) {
            const auto& exp = r.nets[0].wires[wi];
            CHECK(net0_wires[wi].layer == b.layers[static_cast<std::size_t>(exp.layer)].name);
            CHECK(net0_wires[wi].width_um == Approx(exp.width).margin(rc.tol_um));
            REQUIRE(net0_wires[wi].pts.size() == exp.pts.size());
            for (std::size_t pi = 0; pi < exp.pts.size(); ++pi) {
                CHECK(net0_wires[wi].pts[pi].x == Approx(exp.pts[pi].x).margin(rc.tol_um));
                CHECK(net0_wires[wi].pts[pi].y == Approx(exp.pts[pi].y).margin(rc.tol_um));
            }
        }
        REQUIRE(net0_vias.size() == r.nets[0].vias.size());
        for (std::size_t vi = 0; vi < net0_vias.size(); ++vi) {
            const auto& exp = r.nets[0].vias[vi];
            CHECK(net0_vias[vi].padstack == b.vias[static_cast<std::size_t>(exp.padstack)].name);
            CHECK(net0_vias[vi].pos.x == Approx(exp.pos.x).margin(rc.tol_um));
            CHECK(net0_vias[vi].pos.y == Approx(exp.pos.y).margin(rc.tol_um));
        }
    }
}

TEST_CASE("ses_reader: polyline_path, library padstack import, deduplication, and unknown warnings",
          "[ses_reader][checkpoint]") {
    krtest::BoardSpec s;
    s.comps = {{"TP1", "T1", 2000, 5000}, {"TP1", "T2", 12000, 5000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}};
    Board b = read_dsn(krtest::make_dsn(s));

    const std::string ses_text =
        "(session \"t.ses\"\n"
        "  (resolution um 10)\n"
        "  (routes\n"
        "    (library_out\n"
        "      (padstack \"Via[0-1]_700:350_um\"\n"
        "        (shape (circle F.Cu 7000 0 0))\n"
        "        (shape (circle B.Cu 7000 0 0))\n"
        "        (attach off)\n"
        "      )\n"
        "    )\n"
        "    (network_out\n"
        "      (net A\n"
        "        (wire (polyline_path F.Cu 2500 20000 50000 120000 50000) (type protect))\n"
        "        (wire (path F.Cu 2500 120000 50000 20000 50000))\n"
        "        (wire (path NO_LAYER 2500 20000 50000 120000 50000))\n"
        "        (via \"Via[0-1]_700:350_um\" 70000 50000)\n"
        "        (via \"Via[0-1]_700:350_um\" 70000 50000)\n"
        "        (via \"MissingVia\" 80000 50000)\n"
        "      )\n"
        "      (net NO_SUCH_NET\n"
        "        (wire (path F.Cu 2500 20000 50000 120000 50000))\n"
        "        (via \"Via[0-1]_700:350_um\" 70000 50000)\n"
        "      )\n"
        "    )\n"
        "  )\n"
        ")\n";

    TempDir d;
    const std::string p = d.file("t.ses", ses_text);
    const SesData ses = read_ses_file(p);
    const InitialSessionStats st = apply_initial_session(b, ses);
    CHECK(st.wires_loaded == 1);  // reversed duplicate skipped
    CHECK(st.vias_loaded == 1);   // duplicate via skipped, new padstack imported from library_out
    CHECK(st.wires_skipped == 2); // unknown layer + unknown net
    CHECK(st.vias_skipped == 2);  // missing padstack + unknown net
    CHECK(st.warnings.size() == 4);
    CHECK(b.fixed_wires.size() == 1);
    CHECK(b.fixed_vias.size() == 1);
    CHECK(b.vias.back().name == "Via[0-1]_700:350_um");
    CHECK(b.vias.back().diameter == Approx(700.0));
    CHECK(b.vias.back().drill == Approx(350.0));

    // Applying again deduplicates everything cleanly.
    const InitialSessionStats st2 = apply_initial_session(b, ses);
    CHECK(st2.wires_loaded == 0);
    CHECK(st2.vias_loaded == 0);
    CHECK(b.fixed_wires.size() == 1);
    CHECK(b.fixed_vias.size() == 1);

    // Additional edge cases: non-matching width/points in wire_exists, degenerate SesWire, and
    // padstack whose circle shape names an unknown layer (falls back to full layer span).
    SesData extra;
    extra.padstacks.push_back({"Via[0-1]_500:250_um", 500.0, 250.0, {"UNKNOWN_L"}});
    extra.wires.push_back({"A", "F.Cu", 300.0, {{2000, 5000}, {12000, 5000}}});          // different width
    extra.wires.push_back({"A", "F.Cu", 250.0, {{2000, 5000}, {11000, 5000}}});          // different endpoint
    extra.wires.push_back({"A", "F.Cu", 250.0, {{2000, 5000}}});                         // degenerate (<2 pts)
    extra.vias.push_back({"A", "Via[0-1]_500:250_um", {4000, 5000}});
    const InitialSessionStats st3 = apply_initial_session(b, extra);
    CHECK(st3.wires_loaded == 2);
    CHECK(st3.wires_skipped == 1);
    CHECK(st3.vias_loaded == 1);
    CHECK(b.vias.back().name == "Via[0-1]_500:250_um");
    CHECK(b.vias.back().top == 0);
    CHECK(b.vias.back().bot == static_cast<int>(b.layers.size()) - 1);
}

TEST_CASE("ses_reader: malformed sessions throw ParseError and missing file throws runtime_error",
          "[ses_reader][checkpoint]") {
    CHECK_THROWS_AS(read_ses("(pcb wrong)"), ParseError);
    CHECK_THROWS_AS(read_ses("(session x)"), ParseError);
    CHECK_THROWS_AS(read_ses("(session x (routes (resolution furlong 10)))"), ParseError);
    CHECK_THROWS_AS(read_ses("(session x (routes (resolution um 0)))"), ParseError);
    CHECK_THROWS_AS(read_ses("(session x (routes (resolution um -5)))"), ParseError);
    CHECK_THROWS_AS(read_ses("(session x (routes (resolution um 10) (library_out (padstack P (shape (circle F.Cu 0 0 0))))))"),
                    ParseError);
    CHECK_THROWS_AS(read_ses("(session x (routes (resolution um 10) (network_out (net A (wire (path F.Cu 0 0 0 10 10))))))"),
                    ParseError);
    CHECK_THROWS_AS(
        read_ses("(session x (routes (resolution um 10) (network_out (net A (wire (path F.Cu 2500 0 0 10))))))"),
        ParseError);
    CHECK_THROWS_AS(
        read_ses("(session x (routes (resolution um 10) (network_out (net A (wire (path F.Cu 2500 0 0))))))"),
        ParseError);
    CHECK_THROWS_AS(
        read_ses("(session x (routes (resolution um 10) (network_out (net A (wire (path F.Cu 2500 0 0 bad 10))))))"),
        ParseError);
    CHECK_THROWS_AS(
        read_ses("(session x (routes (resolution um 10) (network_out (net A (wire (path F.Cu 2500 0 0 1e20 10))))))"),
        ParseError);
    CHECK_THROWS_AS(read_ses("(session x (routes (resolution um 10) (network_out (net A (via V 1e20 0)))))"),
                    ParseError);
    CHECK_THROWS_AS(read_ses("(session x (routes (resolution um 10) (network_out (net))))"), ParseError);
    CHECK_THROWS_AS(read_ses_file("definitely_missing_session_file_p6.ses"), std::runtime_error);

    // Valid empty routes with no network_out succeeds cleanly.
    const SesData empty = read_ses("(session x (routes (resolution um 10)))");
    CHECK(empty.wires.empty());
    CHECK(empty.vias.empty());
}

TEST_CASE("checkpoint: score ordering, atomic write, monotonic guard, and error cleanup", "[checkpoint]") {
    CheckpointScore invalid;
    CheckpointScore s1{2, 5, 3, 20.0, true};
    CheckpointScore s2{0, 4, 5, 30.0, true};  // fewer violations beats more routed
    CheckpointScore s3{0, 6, 4, 25.0, true};  // more routed beats fewer vias
    CheckpointScore s4{0, 6, 2, 40.0, true};  // fewer vias beats shorter track
    CheckpointScore s5{0, 6, 2, 39.5, true};  // shorter track wins tie
    CheckpointScore s5_tie{0, 6, 2, 39.5001, true};  // same within 1 um quantum -> not strictly better
    CheckpointScore s_inf{0, 6, 2, std::numeric_limits<double>::infinity(), true};

    CHECK_FALSE(checkpoint_better(invalid, invalid));
    CHECK_FALSE(checkpoint_better(invalid, s1));
    CHECK(checkpoint_better(s1, invalid));
    CHECK(checkpoint_better(s2, s1));
    CHECK_FALSE(checkpoint_better(s1, s2));
    CHECK(checkpoint_better(s3, s2));
    CHECK(checkpoint_better(s4, s3));
    CHECK(checkpoint_better(s5, s4));
    CHECK_FALSE(checkpoint_better(s5, s5));
    CHECK_FALSE(checkpoint_better(s5_tie, s5));
    CHECK(checkpoint_better(s5, s_inf));
    CHECK_FALSE(checkpoint_better(s_inf, s5));

    TempDir d;
    const fs::path target = d.path / "best.ses";
    std::string err;
    REQUIRE(write_file_atomic(target, "first", &err));
    CHECK(read_file(target.string()) == "first");
    REQUIRE(write_file_atomic(target, "second", &err));
    CHECK(read_file(target.string()) == "second");

    // Non-existent parent directory fails cleanly during temp creation.
    CHECK_FALSE(write_file_atomic(d.path / "no_such_dir" / "out.ses", "data", &err));
    CHECK(!err.empty());

    // Replacing a directory fails cleanly and leaves no temp file behind.
    const fs::path dir_target = d.path / "taken.ses";
    fs::create_directories(dir_target / "keep");
    CHECK_FALSE(write_file_atomic(dir_target, "data", &err));
    CHECK(!err.empty());
    for (const auto& entry : fs::directory_iterator(d.path))
        CHECK(entry.path().filename().string().find(".tmp.") == std::string::npos);

    // CheckpointWriter monotonic guard.
    Board b = read_dsn(krtest::make_dsn(multi_net_board()));
    RouterOptions o;
    o.edge_clearance_um = 300;
    RouteResult r = route_board(b, o);
    REQUIRE(r.connections_routed == r.connections);
    const CheckpointScore full_score = score_route_result(r, 0);

    RouteResult worse = r;
    worse.nets[0].wires.clear();
    worse.nets[0].vias.clear();
    worse.nets[0].connections_routed = 0;
    worse.connections_routed -= 1;
    const CheckpointScore worse_score = score_route_result(worse, 0);

    std::vector<std::string> logs;
    const fs::path ckpt_path = d.path / "ckpt.ses";
    CheckpointWriter writer(b, ckpt_path, "ckpt.ses", "board.dsn", [&](const std::string& m) { logs.push_back(m); });
    CHECK_FALSE(writer.has_best());
    CHECK(writer.writes() == 0);

    // First write succeeds.
    REQUIRE(writer.consider(worse, worse_score, "negotiate 1", 1));
    CHECK(writer.has_best());
    CHECK(writer.writes() == 1);
    CHECK(writer.best_stage() == "negotiate 1");
    const std::string ses1 = read_file(ckpt_path.string());
    CHECK(parse_sexpr(ses1).head() == "session");

    // Equal score does NOT overwrite.
    CHECK_FALSE(writer.consider(worse, worse_score, "negotiate 2", 2));
    CHECK(writer.writes() == 1);
    CHECK(read_file(ckpt_path.string()) == ses1);

    // Strictly better score DOES overwrite atomically.
    REQUIRE(writer.consider(r, full_score, "endgame", 0));
    CHECK(writer.writes() == 2);
    CHECK(writer.best_stage() == "endgame");
    CHECK(writer.best_score().routed == full_score.routed);
    REQUIRE(writer.best_result().has_value());
    const std::string ses2 = read_file(ckpt_path.string());
    CHECK(ses2 != ses1);
    CHECK(parse_sexpr(ses2).head() == "session");

    // Regression does NOT overwrite.
    CHECK_FALSE(writer.consider(worse, worse_score, "regression", 0));
    CHECK(writer.writes() == 2);
    CHECK(read_file(ckpt_path.string()) == ses2);
    CHECK(logs.size() == 2);

    // Unwritable target leaves best_score unchanged.
    CheckpointWriter bad_writer(b, dir_target, "taken.ses", "board.dsn", [&](const std::string& m) { logs.push_back(m); });
    CHECK_FALSE(bad_writer.consider(r, full_score, "endgame", 0));
    CHECK_FALSE(bad_writer.has_best());
    CHECK(bad_writer.writes() == 0);

    // Unrepresentable net name (contains '"') causes write_ses to throw -> handled cleanly.
    Board bad_name_board = b;
    bad_name_board.nets[0].name = "bad\"quote";
    CheckpointWriter quote_writer(bad_name_board, d.path / "q.ses", "q.ses", "board.dsn",
                                  [&](const std::string& m) { logs.push_back(m); });
    CHECK_FALSE(quote_writer.consider(r, full_score, "endgame", 0));
    CHECK_FALSE(quote_writer.has_best());
    CHECK(quote_writer.writes() == 0);
}

TEST_CASE("checkpoint: cooperative stop terminates early cleanly with verified session", "[checkpoint][signal]") {
    reset_stop_state();
    {
        ScopedSignalStop outer;
        ScopedSignalStop inner;
        CHECK_FALSE(stop_requested());
        CHECK(stop_signal_count() == 0);
        request_stop();
        CHECK(stop_requested());
        CHECK(stop_signal_count() == 1);
    }
    // Outermost ScopedSignalStop destructor resets stop state cleanly for subsequent tests.
    CHECK_FALSE(stop_requested());
    CHECK(stop_signal_count() == 0);

    Board b = read_dsn(krtest::make_dsn(crossing_board_spec()));
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.cancel_poll_ms = 0;
    std::atomic<int> polls{0};
    {
        ScopedSignalStop guard;
        o.cancel = [&]() {
            if (polls.fetch_add(1, std::memory_order_relaxed) >= 4) request_stop();
            return stop_requested();
        };
        const RouteResult r = route_board(b, o);
        CHECK(r.stopped_early);
        CHECK(stop_requested());
        CHECK(verify_routes(b, r, o).empty());
    }
    CHECK_FALSE(stop_requested());

    // CLI graceful stop + --checkpoint flushes a valid, verified .ses.
    TempDir d;
    const std::string dsn = d.file("cross.dsn", krtest::make_dsn(crossing_board_spec()));
    const std::string out = d.at("cross.ses");
    request_stop();  // simulates signal arriving right as routing begins
    const CliRun cli_res = run_cli_capture(
        {"--input", dsn, "--output", out, "--edge-clearance-um", "300", "--checkpoint", "--watchdog-s", "0", "-v"});
    CHECK_FALSE(stop_requested());  // cleaned up by run_cli's ScopedSignalStop
    CHECK((cli_res.code == kExitOk || cli_res.code == kExitPartial));
    CHECK(fs::exists(out));
    CHECK_THAT(cli_res.err, ContainsSubstring("interrupted by signal"));
    const SesData flushed = read_ses_file(out);
    CHECK(flushed.session_name == "cross.ses");
}

TEST_CASE("checkpoint: --initial-session resumes partial .ses cleanly and deterministically (1t == 8t)",
          "[checkpoint][resume][ses_reader]") {
    TempDir d;
    const std::string dsn_text = krtest::make_dsn(crossing_board_spec());
    const std::string dsn_path = d.file("board.dsn", dsn_text);
    const std::string partial_ses = d.at("partial.ses");

    // Step 1: Route only half the nets to create a clean partial session.
    const CliRun r1 = run_cli_capture(
        {"--input", dsn_path, "--output", partial_ses, "--edge-clearance-um", "300", "--only-nets", "A0,A1,B0,B1",
         "--checkpoint", "--watchdog-s", "0"});
    INFO(r1.err);
    REQUIRE(r1.code == kExitOk);
    REQUIRE(fs::exists(partial_ses));

    // Verify partial session actually carries copper for the routed subset.
    const SesData partial_data = read_ses_file(partial_ses);
    REQUIRE(!partial_data.wires.empty());

    // Step 2: Resume via C++ API (apply_initial_session + route_board) at 1t and 8t.
    Board b1 = read_dsn(dsn_text);
    const InitialSessionStats load_stats = apply_initial_session(b1, partial_data);
    REQUIRE(load_stats.wires_loaded > 0);

    RouterOptions o1;
    o1.edge_clearance_um = 300;
    o1.threads = 1;
    RouterOptions o8 = o1;
    o8.threads = 8;

    const RouteResult res1 = route_board(b1, o1);
    const RouteResult res8 = route_board(b1, o8);
    CHECK(res1.connections_existing > 0);
    CHECK(res1.connections_routed == res1.connections);
    CHECK(res8.connections_routed == res1.connections_routed);
    CHECK(res1.expansions == res8.expansions);
    CHECK(verify_routes(b1, res1, o1).empty());
    CHECK(verify_routes(b1, res8, o8).empty());
    for (std::size_t ni = 0; ni < b1.nets.size(); ++ni) {
        if (res1.nets[ni].complete()) {
            INFO("net " << b1.nets[ni].name);
            CHECK(krtest::copper_connected(b1, res1, static_cast<int>(ni), /*existing=*/true));
        }
    }
    std::ostringstream ses1, ses8;
    write_ses(ses1, b1, res1, "resumed.ses", "board.dsn");
    write_ses(ses8, b1, res8, "resumed.ses", "board.dsn");
    CHECK(ses1.str() == ses8.str());  // 1t == 8t byte-identical!

    // Step 3: Resume directly through RouterOptions::initial_session.
    Board b_direct = read_dsn(dsn_text);
    RouterOptions o_direct = o1;
    o_direct.initial_session = partial_ses;
    const RouteResult res_direct = route_board(b_direct, o_direct);
    CHECK(res_direct.connections_existing == res1.connections_existing);
    CHECK(res_direct.connections_routed == res1.connections_routed);

    // Step 4: Resume through CLI --initial-session (including writing back cleanly to a new output).
    const std::string resumed_ses = d.at("resumed.ses");
    const CliRun r2 = run_cli_capture(
        {"--input", dsn_path, "--output", resumed_ses, "--initial-session", partial_ses, "--edge-clearance-um", "300",
         "--checkpoint", "--threads", "2", "-v"});
    INFO(r2.err);
    CHECK(r2.code == kExitOk);
    CHECK_THAT(r2.err, ContainsSubstring("initial session: loaded"));
    CHECK_THAT(r2.out, ContainsSubstring("connections were already made by existing copper"));
    CHECK(parse_sexpr(read_file(resumed_ses)).head() == "session");
    for (const auto& entry : fs::directory_iterator(d.path))
        CHECK(entry.path().filename().string().find(".tmp.") == std::string::npos);

    // CLI usage & error checks for new options.
    CHECK(run_cli_capture({"--initial-session"}).code == kExitUsage);
    CHECK(run_cli_capture({"--watchdog-s", "-1"}).code == kExitUsage);
    CHECK(run_cli_capture({"--watchdog-s", "abc"}).code == kExitUsage);
    const CliRun missing_init = run_cli_capture(
        {"--input", dsn_path, "--output", d.at("fail.ses"), "--initial-session", d.at("nope.ses")});
    CHECK(missing_init.code == kExitError);
    const std::string bad_ses = d.file("bad.ses", "(pcb not_a_session)");
    const CliRun bad_init = run_cli_capture(
        {"--input", dsn_path, "--output", d.at("fail.ses"), "--initial-session", bad_ses});
    CHECK(bad_init.code == kExitError);
    CHECK_THAT(bad_init.err, ContainsSubstring("not a Specctra session"));
}

TEST_CASE("checkpoint: progress watchdog formatting, short-interval emission, and router integration",
          "[checkpoint][watchdog]") {
    WatchdogSnapshot empty_snap;
    CHECK(format_watchdog_line(empty_snap) ==
          "watchdog: stage=unknown pass=0 elapsed=0.0s total=0.0s last_net=<none> last_conn=0/0");

    WatchdogSnapshot snap;
    snap.stage = "negotiate 4";
    snap.pass = 4;
    snap.stage_elapsed_s = 30.25;
    snap.total_elapsed_s = 91.5;
    snap.last_net = "VCC";
    snap.last_routed = 12;
    snap.total_connections = 20;
    CHECK(format_watchdog_line(snap) ==
          "watchdog: stage=negotiate 4 pass=4 elapsed=30.2s total=91.5s last_net=VCC last_conn=12/20");

    // Disabled watchdog (0 s) starts no thread and emits nothing.
    {
        int calls = 0;
        ProgressWatchdog off(0.0, [&](const std::string&) { ++calls; });
        off.enter_stage("negotiate 1", 1);
        off.record_commit("A", 1, 2);
        off.stop();
        CHECK(off.emissions() == 0);
        CHECK(calls == 0);
    }

    // Active watchdog with 10 ms interval emits promptly and names active stage, pass, and last commit.
    {
        std::mutex mu;
        std::condition_variable cv;
        std::vector<std::string> lines;
        ProgressWatchdog wd(0.01, [&](const std::string& line) {
            {
                std::lock_guard<std::mutex> lk(mu);
                lines.push_back(line);
            }
            cv.notify_all();
        });
        wd.enter_stage("negotiate 3", 3);
        wd.record_commit("CLK", 7, 10);
        {
            std::unique_lock<std::mutex> lk(mu);
            REQUIRE(cv.wait_for(lk, std::chrono::seconds(2), [&] { return !lines.empty(); }));
        }
        wd.stop();
        CHECK(wd.emissions() >= 1);
        CHECK_THAT(lines.front(), ContainsSubstring("stage=negotiate 3"));
        CHECK_THAT(lines.front(), ContainsSubstring("pass=3"));
        CHECK_THAT(lines.front(), ContainsSubstring("last_net=CLK"));
        CHECK_THAT(lines.front(), ContainsSubstring("last_conn=7/10"));
    }

    // Router integration: --checkpoint with --escape-planner on a fine-pitch QFP board exercises
    // planned escape checkpoint snapshots (both post-escape and mid-routing) plus short watchdog.
    krtest::BoardSpec qfp;
    qfp.w = 30000;
    qfp.h = 30000;
    qfp.layers = 4;
    qfp.extra_library =
        "    (padstack Rect[T]Pad_300x1200_um (shape (rect F.Cu -150 -600 150 600)))\n"
        "    (padstack Rect[T]Pad_1200x300_um (shape (rect F.Cu -600 -150 600 150)))\n"
        "    (padstack BotPad (shape (rect B.Cu -400 -400 400 400)))\n"
        "    (image BOT1 (pin BotPad 1 0 0))\n";
    std::ostringstream img;
    img << "    (image QUAD16";
    const double off[4] = {-750, -250, 250, 750};
    int pin = 1;
    for (int side = 0; side < 4; ++side)
        for (double oo : off) {
            const bool vert = side < 2;
            const double x = vert ? oo : (side == 2 ? -2500 : 2500);
            const double y = vert ? (side == 0 ? 2500 : -2500) : oo;
            img << " (pin " << (vert ? "Rect[T]Pad_300x1200_um " : "Rect[T]Pad_1200x300_um ") << pin++ << " " << x << " " << y << ")";
        }
    img << ")\n";
    qfp.extra_library += img.str();
    qfp.comps.push_back({"QUAD16", "U1", 15000, 15000});
    pin = 1;
    for (int side = 0; side < 4; ++side)
        for (double oo : off) {
            const bool vert = side < 2;
            const double x = 15000 + (vert ? oo * 3 : (side == 2 ? -2500 - 4500 : 2500 + 4500));
            const double y = 15000 + (vert ? (side == 0 ? 2500 + 4500 : -2500 - 4500) : oo * 3);
            const std::string tp = "T" + std::to_string(pin);
            qfp.comps.push_back({(pin % 2 == 0) ? "BOT1" : "SMD1", tp, x, y});
            qfp.nets.push_back({"N" + std::to_string(pin), {"U1-" + std::to_string(pin), tp + "-1"}});
            ++pin;
        }

    Board b = read_dsn(krtest::make_dsn(qfp));
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.escape_planner = true;
    o.checkpoint = true;
    o.watchdog_s = 0.005;
    std::mutex log_mu;
    std::vector<std::string> stages;
    int verified_checkpoints = 0;
    o.on_checkpoint = [&](const RouteResult& snap, const std::string& stage, int) {
        std::lock_guard<std::mutex> lk(log_mu);
        stages.push_back(stage);
        if (stage == "escape" || stage == "endgame" || stage == "verify") {
            CHECK(verify_routes(b, snap, o).empty());
            ++verified_checkpoints;
        }
    };
    o.watchdog_log = [&](const std::string&) {};
    const RouteResult r = route_board(b, o);
    CHECK(verify_routes(b, r, o).empty());
    CHECK(verified_checkpoints >= 2);
    REQUIRE(!stages.empty());
    CHECK(stages.front() == "escape");
    CHECK(stages.back() == "verify");

    // CLI with --watchdog-s 0.002 exercises CLI watchdog_log sink cleanly.
    TempDir d;
    const std::string qfp_dsn = d.file("qfp.dsn", krtest::make_dsn(qfp));
    const CliRun wd_cli = run_cli_capture(
        {"--input", qfp_dsn, "--output", d.at("qfp.ses"), "--edge-clearance-um", "300", "--escape-planner",
         "--checkpoint", "--watchdog-s", "0.002"});
    CHECK((wd_cli.code == kExitOk || wd_cli.code == kExitPartial));
    CHECK(fs::exists(d.at("qfp.ses")));
}
