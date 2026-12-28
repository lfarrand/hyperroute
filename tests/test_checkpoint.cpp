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
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include "fixtures.hpp"
#include "kr/checkpoint.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "kr/via_spans.hpp"
#include "obstacles.hpp"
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

    // Applying again reconciles net-owned fixed copper cleanly without growing or duplicating.
    const InitialSessionStats st2 = apply_initial_session(b, ses);
    CHECK(st2.wires_replaced == 1);
    CHECK(st2.vias_replaced == 1);
    CHECK(st2.wires_loaded == 1);
    CHECK(st2.vias_loaded == 1);
    CHECK(b.fixed_wires.size() == 1);
    CHECK(b.fixed_vias.size() == 1);

    // Additional edge cases: distinct width/endpoint, degenerate SesWire, padstack on "signal"
    // layer (full through span), and unknown-layer padstack rejected cleanly.
    SesData extra;
    extra.padstacks.push_back({"Via[0-1]_500:250_um", 500.0, 250.0, {"signal"}, {}});
    extra.padstacks.push_back({"Via[0-1]_550:250_um", 550.0, 250.0, {"UNKNOWN_L"}, {}});
    extra.wires.push_back({"A", "F.Cu", 300.0, {{2000, 5000}, {12000, 5000}}});  // width 300
    extra.wires.push_back({"A", "F.Cu", 250.0, {{2000, 5000}, {11000, 5000}}});  // endpoint 11000
    extra.wires.push_back({"A", "F.Cu", 250.0, {{2000, 5000}}});                 // degenerate (<2 pts)
    extra.vias.push_back({"A", "Via[0-1]_500:250_um", {4000, 5000}});
    extra.vias.push_back({"A", "Via[0-1]_550:250_um", {6000, 5000}});
    const InitialSessionStats st3 = apply_initial_session(b, extra);
    CHECK(st3.wires_loaded == 2);
    CHECK(st3.wires_skipped == 1);
    CHECK(st3.vias_loaded == 1);
    CHECK(st3.vias_skipped == 1);
    CHECK(b.vias.back().name == "Via[0-1]_500:250_um");
    CHECK(b.vias.back().top == 0);
    CHECK(b.vias.back().bot == static_cast<int>(b.layers.size()) - 1);
    CHECK(b.vias.back().kind == ViaKind::Through);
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
    for (const auto& entry : fs::directory_iterator(d.path)) {
        CHECK(entry.path().filename().string().find(".kr-tmp-") == std::string::npos);
        CHECK(entry.path().filename().string().find(".tmp.") == std::string::npos);
    }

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

    // Step 3: Direct RouterOptions::initial_session rejects const Board route_board() and works
    // cleanly via route_board_with_session(Board&, const RouterOptions&) so resumed copper is kept.
    Board b_direct = read_dsn(dsn_text);
    RouterOptions o_direct = o1;
    o_direct.initial_session = partial_ses;
    CHECK_THROWS_AS(route_board(b_direct, o_direct), std::invalid_argument);

    const RouteResult res_direct = route_board_with_session(b_direct, o_direct);
    CHECK(res_direct.connections_existing == res1.connections_existing);
    CHECK(res_direct.connections_routed == res1.connections_routed);
    CHECK(verify_routes(b_direct, res_direct, o1).empty());
    for (std::size_t ni = 0; ni < b_direct.nets.size(); ++ni) {
        if (res_direct.nets[ni].complete()) {
            CHECK(krtest::copper_connected(b_direct, res_direct, static_cast<int>(ni), /*existing=*/true));
        }
    }
    std::ostringstream ses_direct;
    write_ses(ses_direct, b_direct, res_direct, "resumed.ses", "board.dsn");
    CHECK(ses_direct.str() == ses1.str());
    const SesData direct_parsed = read_ses(ses_direct.str());
    CHECK(direct_parsed.wires.size() >= partial_data.wires.size());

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
    for (const auto& entry : fs::directory_iterator(d.path)) {
        CHECK(entry.path().filename().string().find(".kr-tmp-") == std::string::npos);
        CHECK(entry.path().filename().string().find(".tmp.") == std::string::npos);
    }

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

    // Deterministic clock-injected polling (start_thread = false): zero wall-clock races or sleeps.
    {
        std::vector<std::string> lines;
        const auto t0 = ProgressWatchdog::Clock::now();
        ProgressWatchdog wd(0.01, [&](const std::string& line) { lines.push_back(line); },
                            /*start_thread=*/false, t0, "negotiate 3", 3);
        wd.record_commit("CLK", 7, 10);
        CHECK_FALSE(wd.poll_at(t0 + std::chrono::milliseconds(9)));
        CHECK(lines.empty());
        CHECK(wd.poll_at(t0 + std::chrono::milliseconds(10)));
        REQUIRE(lines.size() == 1);
        CHECK(wd.emissions() == 1);
        CHECK_THAT(lines.back(), ContainsSubstring("stage=negotiate 3"));
        CHECK_THAT(lines.back(), ContainsSubstring("pass=3"));
        CHECK_THAT(lines.back(), ContainsSubstring("last_net=CLK"));
        CHECK_THAT(lines.back(), ContainsSubstring("last_conn=7/10"));

        // Second emission after another interval.
        CHECK_FALSE(wd.poll_at(t0 + std::chrono::milliseconds(19)));
        CHECK(wd.poll_at(t0 + std::chrono::milliseconds(20)));
        CHECK(wd.emissions() == 2);

        // Stage change resets the stage timer cleanly.
        wd.enter_stage("cleanup", 2, t0 + std::chrono::milliseconds(22));
        wd.record_commit("SDA", 9, 10);
        CHECK_FALSE(wd.poll_at(t0 + std::chrono::milliseconds(31)));
        CHECK(wd.poll_at(t0 + std::chrono::milliseconds(32)));
        REQUIRE(lines.size() == 3);
        CHECK_THAT(lines.back(), ContainsSubstring("stage=cleanup"));
        CHECK_THAT(lines.back(), ContainsSubstring("pass=2"));
        CHECK_THAT(lines.back(), ContainsSubstring("last_net=SDA"));
        CHECK_THAT(lines.back(), ContainsSubstring("last_conn=9/10"));

        wd.stop();
        CHECK_FALSE(wd.poll_at(t0 + std::chrono::milliseconds(100)));
        CHECK(wd.emissions() == 3);
    }

    // Active background-thread smoke check initialized atomically at target stage/pass.
    {
        std::mutex mu;
        std::condition_variable cv;
        std::vector<std::string> lines;
        ProgressWatchdog wd(
            0.01,
            [&](const std::string& line) {
                {
                    std::lock_guard<std::mutex> lk(mu);
                    lines.push_back(line);
                }
                cv.notify_all();
            },
            /*start_thread=*/true, ProgressWatchdog::Clock::now(), "negotiate 3", 3);
        wd.record_commit("CLK", 7, 10);
        {
            std::unique_lock<std::mutex> lk(mu);
            REQUIRE(cv.wait_for(lk, std::chrono::seconds(2), [&] { return !lines.empty(); }));
        }
        wd.stop();
        CHECK(wd.emissions() >= 1);
        CHECK_THAT(lines.front(), ContainsSubstring("stage=negotiate 3"));
        CHECK_THAT(lines.front(), ContainsSubstring("pass=3"));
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
    CHECK(std::find(stages.begin(), stages.end(), "verify") != stages.end());
    CHECK(stages.back() == "final");

    // CLI with --watchdog-s 0.002 exercises CLI watchdog_log sink cleanly.
    TempDir d;
    const std::string qfp_dsn = d.file("qfp.dsn", krtest::make_dsn(qfp));
    const CliRun wd_cli = run_cli_capture(
        {"--input", qfp_dsn, "--output", d.at("qfp.ses"), "--edge-clearance-um", "300", "--escape-planner",
         "--checkpoint", "--watchdog-s", "0.002"});
    CHECK((wd_cli.code == kExitOk || wd_cli.code == kExitPartial));
    CHECK(fs::exists(d.at("qfp.ses")));
}

TEST_CASE("ses_reader: padstack drill, geometry, and blind/buried span validation (threads 7, 8, 21)",
          "[ses_reader][checkpoint]") {
    krtest::BoardSpec s;
    s.w = 24000;
    s.h = 14000;
    s.layers = 4;
    s.comps = {{"TP1", "T1", 4000, 7000}, {"TP1", "T2", 20000, 7000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}};
    Board b = read_dsn(krtest::make_dsn(s));

    // Add an authoritative board-known padstack whose name has no D:H drill pattern (Thread 7).
    ViaPadstack board_via;
    board_via.name = "BoardCustomVia";
    board_via.diameter = 600.0;
    board_via.drill = 300.0;
    board_via.top = 0;
    board_via.bot = 3;
    board_via.layer_from = 0;
    board_via.layer_to = 3;
    board_via.kind = ViaKind::Through;
    b.vias.push_back(board_via);

    const std::string ses_text =
        "(session \"ps.ses\"\n"
        "  (resolution um 10)\n"
        "  (routes\n"
        "    (library_out\n"
        "      (padstack \"NoDrillName\"\n"
        "        (shape (circle F.Cu 6000 0 0))\n"
        "        (shape (circle B.Cu 6000 0 0))\n"
        "      )\n"
        "      (padstack \"Via[0-3]_400:400_um\"\n"
        "        (shape (circle F.Cu 4000 0 0))\n"
        "        (shape (circle B.Cu 4000 0 0))\n"
        "      )\n"
        "      (padstack \"Via[0-3]_600:300_offset_um\"\n"
        "        (shape (circle F.Cu 6000 500 0))\n"
        "        (shape (circle B.Cu 6000 500 0))\n"
        "      )\n"
        "      (padstack \"Via[0-3]_600:300_nonuniform_um\"\n"
        "        (shape (circle F.Cu 6000 0 0))\n"
        "        (shape (circle B.Cu 8000 0 0))\n"
        "      )\n"
        "      (padstack \"Via[0-3]_600:300_rect_um\"\n"
        "        (shape (rect F.Cu -3000 -3000 3000 3000))\n"
        "        (shape (circle B.Cu 6000 0 0))\n"
        "      )\n"
        "      (padstack \"Via[0-0]_600:300_um\"\n"
        "        (shape (circle F.Cu 6000 0 0))\n"
        "      )\n"
        "      (padstack \"Via[0-1]_500:250_um\"\n"
        "        (shape (circle F.Cu 5000 0 0))\n"
        "        (shape (circle In1.Cu 5000 0 0))\n"
        "      )\n"
        "      (padstack \"Via[1-2]_450:200_um\"\n"
        "        (shape (circle In1.Cu 4500 0 0))\n"
        "        (shape (circle In2.Cu 4500 0 0))\n"
        "      )\n"
        "    )\n"
        "    (network_out\n"
        "      (net A\n"
        "        (via \"BoardCustomVia\" 70000 70000)\n"
        "        (via \"NoDrillName\" 85000 70000)\n"
        "        (via \"Via[0-3]_400:400_um\" 95000 70000)\n"
        "        (via \"Via[0-3]_600:300_offset_um\" 105000 70000)\n"
        "        (via \"Via[0-3]_600:300_nonuniform_um\" 115000 70000)\n"
        "        (via \"Via[0-3]_600:300_rect_um\" 125000 70000)\n"
        "        (via \"Via[0-0]_600:300_um\" 135000 70000)\n"
        "        (via \"Via[0-1]_500:250_um\" 145000 70000)\n"
        "        (via \"Via[1-2]_450:200_um\" 160000 70000)\n"
        "      )\n"
        "    )\n"
        "  )\n"
        ")\n";

    const SesData ses = read_ses(ses_text);
    const InitialSessionStats st = apply_initial_session(b, ses);
    CHECK(st.vias_loaded == 3);   // BoardCustomVia + blind + buried
    CHECK(st.vias_skipped == 6);  // no drill, drill>=dia, offset, nonuniform, rect, single-layer
    REQUIRE(b.fixed_vias.size() == 3);

    // Board-known padstack accepted even without D:H name.
    CHECK(b.vias[static_cast<std::size_t>(b.fixed_vias[0].padstack)].name == "BoardCustomVia");

    // Blind via span (F.Cu .. In1.Cu) -> ViaKind::Blind, layer_from=0, layer_to=1.
    const FixedVia& blind_fv = b.fixed_vias[1];
    const ViaPadstack& blind_ps = b.vias[static_cast<std::size_t>(blind_fv.padstack)];
    CHECK(blind_ps.name == "Via[0-1]_500:250_um");
    CHECK(blind_ps.kind == ViaKind::Blind);
    CHECK(blind_ps.layer_from == 0);
    CHECK(blind_ps.layer_to == 1);
    CHECK(blind_fv.kind == ViaKind::Blind);
    CHECK(blind_fv.layer_from == 0);
    CHECK(blind_fv.layer_to == 1);
    CHECK(resolve_via_span(b, blind_ps) == LayerSpan{0, 1});

    // Buried via span (In1.Cu .. In2.Cu) -> ViaKind::Buried, layer_from=1, layer_to=2.
    const FixedVia& buried_fv = b.fixed_vias[2];
    const ViaPadstack& buried_ps = b.vias[static_cast<std::size_t>(buried_fv.padstack)];
    CHECK(buried_ps.name == "Via[1-2]_450:200_um");
    CHECK(buried_ps.kind == ViaKind::Buried);
    CHECK(buried_ps.layer_from == 1);
    CHECK(buried_ps.layer_to == 2);
    CHECK(buried_fv.kind == ViaKind::Buried);
    CHECK(buried_fv.layer_from == 1);
    CHECK(buried_fv.layer_to == 2);
    CHECK(resolve_via_span(b, buried_ps) == LayerSpan{1, 2});

    // Check specific diagnostic warnings for each rejected category.
    std::string all_warnings;
    for (const auto& w : st.warnings) all_warnings += w + "\n";
    CHECK_THAT(all_warnings, ContainsSubstring("unrecognized or invalid drill"));
    CHECK_THAT(all_warnings, ContainsSubstring("offset padstack circle"));
    CHECK_THAT(all_warnings, ContainsSubstring("non-uniform layer diameters"));
    CHECK_THAT(all_warnings, ContainsSubstring("non-circular padstack shape"));
    CHECK_THAT(all_warnings, ContainsSubstring("single-layer span"));
}

TEST_CASE("ses_reader: moved-part invalid copper rejected and net-owned wiring reconciled (threads 9, 10)",
          "[ses_reader][checkpoint][incremental]") {
    // Thread 9: Session saved before a foreign pad moved onto net A's wire/via rejects colliding
    // copper on import, allowing clean re-routing around the moved pad with 0 violations.
    krtest::BoardSpec orig;
    orig.w = 22000;
    orig.h = 14000;
    orig.comps = {{"TP1", "T1", 3000, 7000}, {"TP1", "T2", 19000, 7000},
                  {"TP1", "T3", 11000, 3000}, {"TP1", "T4", 11000, 11000}};
    orig.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}};
    Board b_orig = read_dsn(krtest::make_dsn(orig));

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    // Construct a session where net A has a straight F.Cu wire through (11000, 7000) and a via at (11000, 7000),
    // plus an out-of-board via at (-500, 7000).
    SesData moved_ses;
    moved_ses.wires.push_back({"A", "F.Cu", 250.0, {{3000, 7000}, {19000, 7000}}});
    moved_ses.vias.push_back({"A", "Via[0-1]_600:300_um", {11000, 7000}});
    moved_ses.vias.push_back({"A", "Via[0-1]_600:300_um", {-500, 7000}});

    // Move B's pad T3 directly onto (11000, 7000).
    krtest::BoardSpec moved = orig;
    moved.comps[2] = {"TP1", "T3", 11000, 7000};
    Board b_moved = read_dsn(krtest::make_dsn(moved));

    const InitialSessionStats inv_st = apply_initial_session(b_moved, moved_ses, opt);
    CHECK(inv_st.wires_loaded == 0);
    CHECK(inv_st.wires_invalid == 1);
    CHECK(inv_st.vias_loaded == 0);
    CHECK(inv_st.vias_invalid == 2);
    CHECK(b_moved.fixed_wires.empty());
    CHECK(b_moved.fixed_vias.empty());

    const RouteResult rerouted = route_board(b_moved, opt);
    CHECK(rerouted.connections_routed == rerouted.connections);
    CHECK(verify_routes(b_moved, rerouted, opt).empty());
    for (std::size_t ni = 0; ni < b_moved.nets.size(); ++ni)
        CHECK(krtest::copper_connected(b_moved, rerouted, static_cast<int>(ni), /*existing=*/true));

    // Thread 10: Reconcile net-owned fixed copper against session snapshot while preserving netless copper.
    krtest::BoardSpec rec = orig;
    rec.wiring = "    (wire (path F.Cu 250 3000 7000 19000 7000) (net A))\n"
                 "    (wire (path B.Cu 250 11000 3000 11000 11000) (net B))\n"
                 "    (via \"Via[0-1]_600:300_um\" 6000 7000 (net A))\n";
    Board b_rec = read_dsn(krtest::make_dsn(rec));
    // Add netless copper (net = -1) which .ses cannot represent and must be preserved.
    FixedWire netless_w;
    netless_w.net = -1;
    netless_w.layer = 0;
    netless_w.width = 250.0;
    netless_w.pts = {{2000, 2000}, {4000, 2000}};
    b_rec.fixed_wires.push_back(netless_w);
    REQUIRE(b_rec.fixed_wires.size() == 3);
    REQUIRE(b_rec.fixed_vias.size() == 1);

    // Saved session deliberately omitted net A's old wire & via (e.g. after --reroute-nets / --drop-dangling)
    // and kept only net B's wire.
    SesData kept_b;
    kept_b.wires.push_back({"B", "B.Cu", 250.0, {{11000, 3000}, {11000, 11000}}});
    const InitialSessionStats rec_st = apply_initial_session(b_rec, kept_b, opt);
    CHECK(rec_st.wires_replaced == 2);
    CHECK(rec_st.vias_replaced == 1);
    CHECK(rec_st.wires_loaded == 1);
    CHECK(rec_st.vias_loaded == 0);
    // Board must hold exactly the preserved netless wire + net B's wire; net A's omitted copper is gone!
    REQUIRE(b_rec.fixed_wires.size() == 2);
    CHECK(b_rec.fixed_vias.empty());
    bool has_netless = false, has_b = false, has_a = false;
    for (const auto& fw : b_rec.fixed_wires) {
        if (fw.net < 0) has_netless = true;
        else if (b_rec.nets[static_cast<std::size_t>(fw.net)].name == "B") has_b = true;
        else if (b_rec.nets[static_cast<std::size_t>(fw.net)].name == "A") has_a = true;
    }
    CHECK(has_netless);
    CHECK(has_b);
    CHECK_FALSE(has_a);
}

TEST_CASE("ses_reader: O(N) spatial hash deduplication scales cleanly and handles cell boundaries (thread 20)",
          "[ses_reader][checkpoint]") {
    krtest::BoardSpec s;
    s.w = 100000;
    s.h = 100000;
    s.comps = {{"TP1", "T1", 2000, 2000}, {"TP1", "T2", 98000, 2000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}};
    Board b = read_dsn(krtest::make_dsn(s));

    SesData big;
    constexpr int kCount = 2000;
    big.wires.reserve(kCount * 2);
    big.vias.reserve(kCount * 2);
    for (int i = 0; i < kCount; ++i) {
        const double x = 5000.0 + (i % 80) * 1000.0;
        const double y = 5000.0 + (i / 80) * 1000.0;
        // Place endpoint right next to a 1.0 um integer cell boundary (0.95 vs 1.05 -> delta 0.10 <= 0.25).
        big.wires.push_back({"A", "F.Cu", 250.0, {{x + 0.95, y}, {x + 500.0, y}}});
        // Reversed duplicate straddling the 1.0 um cell boundary.
        big.wires.push_back({"A", "F.Cu", 250.0, {{x + 500.0, y}, {x + 1.05, y}}});
        big.vias.push_back({"A", "Via[0-1]_600:300_um", {x + 0.95, y + 400.0}});
        big.vias.push_back({"A", "Via[0-1]_600:300_um", {x + 1.05, y + 400.0}});
    }
    const InitialSessionStats st = apply_initial_session(b, big);
    CHECK(st.wires_loaded == kCount);
    CHECK(st.vias_loaded == kCount);
    CHECK(b.fixed_wires.size() == static_cast<std::size_t>(kCount));
    CHECK(b.fixed_vias.size() == static_cast<std::size_t>(kCount));
}

TEST_CASE("cli: --initial-session path aliases, unconditional warnings, and --pcb-out reconciliation (threads 1, 2, 3)",
          "[cli][checkpoint][ses_reader]") {
    TempDir d;
    krtest::BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.comps = {{"TP1", "T1", 4000, 4000}, {"TP1", "T2", 20000, 4000},
               {"TP1", "T3", 4000, 12000}, {"TP1", "T4", 20000, 12000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}};
    const std::string dsn_path = d.file("board.dsn", krtest::make_dsn(s));

    // Minimal matching KiCad 10 PCB with:
    //  - a stale segment on net A that will be omitted by the resumed session (must be removed)
    //  - a matching segment on net A that IS in the resumed session (must be kept without duplication)
    //  - a netless segment (must be preserved)
    const std::string pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(generator_version \"10.0\")\n"
        "\t(general (thickness 1.6))\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal)\n"
        "\t\t(2 \"B.Cu\" signal)\n"
        "\t\t(25 \"Edge.Cuts\" user)\n"
        "\t)\n"
        "\t(setup (pad_to_mask_clearance 0))\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"A\")\n"
        "\t(net 2 \"B\")\n"
        "\t(segment (start 4 -4) (end 10 -4) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"11111111-0000-4000-8000-000000000001\"))\n"
        "\t(segment (start 4 -7) (end 9 -7) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"11111111-0000-4000-8000-000000000002\"))\n"
        "\t(segment (start 2 -2) (end 3 -2) (width 0.25) (layer \"F.Cu\") (net 0) (uuid \"11111111-0000-4000-8000-000000000003\"))\n"
        "\t(via (at 7 -4) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1) (uuid \"22222222-0000-4000-8000-000000000001\"))\n"
        "\t(via (at 7 -7) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1) (uuid \"22222222-0000-4000-8000-000000000002\"))\n"
        ")\n";
    const std::string pcb_in = d.file("board.kicad_pcb", pcb_text);

    // Session contains:
    //  - matching segment on net A: (4000,4000)->(10000,4000) (matches PCB (4,-4)->(10,-4))
    //  - session-only segment on net A: (10000,4000)->(20000,4000) (must be exported to --pcb-out!)
    //  - matching via on net A at (7000,4000) (must be kept without duplication!)
    //  - session-only via on net A at (10000,4000) (must be exported to --pcb-out!)
    //  - omits stale PCB via at (7,-7) (must be removed!)
    //  - an unknown-net wire to verify Thread 3 unconditional warning without -v
    const std::string init_ses_text =
        "(session \"init.ses\"\n"
        "  (base_design \"board.dsn\")\n"
        "  (routes\n"
        "    (resolution um 10)\n"
        "    (network_out\n"
        "      (net A\n"
        "        (wire (path F.Cu 2500 40000 40000 100000 40000))\n"
        "        (wire (path F.Cu 2500 100000 40000 200000 40000))\n"
        "        (via \"Via[0-1]_600:300_um\" 70000 40000)\n"
        "        (via \"Via[0-1]_600:300_um\" 100000 40000)\n"
        "      )\n"
        "      (net GHOST_NET\n"
        "        (wire (path F.Cu 2500 40000 80000 80000 80000))\n"
        "      )\n"
        "    )\n"
        "  )\n"
        ")\n";
    const std::string init_ses = d.file("init.ses", init_ses_text);

    // Thread 2: --initial-session aliasing --report, --input, or --pcb-out is rejected before touching files.
    const CliRun alias_rep = run_cli_capture(
        {"--input", dsn_path, "--output", d.at("out.ses"), "--initial-session", init_ses, "--report", init_ses});
    CHECK(alias_rep.code == kExitUsage);
    CHECK_THAT(alias_rep.err, ContainsSubstring("--initial-session must not alias"));
    CHECK(read_file(init_ses) == init_ses_text);

    const CliRun alias_in = run_cli_capture(
        {"--input", dsn_path, "--output", d.at("out.ses"), "--initial-session", dsn_path});
    CHECK(alias_in.code == kExitUsage);

    const std::string pcb_alias = d.file("alias.kicad_pcb", init_ses_text);
    const CliRun alias_pcb = run_cli_capture(
        {"--input", dsn_path, "--output", d.at("out.ses"), "--initial-session", pcb_alias, "--pcb-in", pcb_in,
         "--pcb-out", pcb_alias});
    CHECK(alias_pcb.code == kExitUsage);
    CHECK(read_file(pcb_alias) == init_ses_text);

    // Thread 1 + Thread 3: Resume with --pcb-in + --pcb-out and NO -v.
    const std::string pcb_out = d.at("resumed.kicad_pcb");
    const std::string ses_out = d.at("resumed.ses");
    const CliRun r = run_cli_capture(
        {"--input", dsn_path, "--output", ses_out, "--initial-session", init_ses, "--pcb-in", pcb_in, "--pcb-out",
         pcb_out, "--edge-clearance-um", "300", "--watchdog-s", "0"});
    INFO(r.err);
    REQUIRE(r.code == kExitOk);
    // Thread 3: unknown-net warning emitted unconditionally even without -v.
    CHECK_THAT(r.err, ContainsSubstring("warning: initial session: wire on unknown net 'GHOST_NET' ignored"));

    // Thread 1: Native .kicad_pcb output keeps matching segment once, exports session-only copper,
    // removes omitted stale PCB segment, preserves netless segment, and adds newly routed net B.
    const KiCadPcb out_pcb = read_kicad_pcb_file(pcb_out);
    int a_first_half = 0, a_second_half = 0, a_stale = 0, netless_count = 0, b_segs = 0;
    for (const auto& seg : out_pcb.segments) {
        auto close_seg = [&](Vec2 p1, Vec2 p2) {
            auto near = [](Vec2 u, Vec2 v) { return std::abs(u.x - v.x) <= 1.0 && std::abs(u.y - v.y) <= 1.0; };
            return (near(seg.start_um, p1) && near(seg.end_um, p2)) ||
                   (near(seg.start_um, p2) && near(seg.end_um, p1));
        };
        if (seg.net_name.empty()) ++netless_count;
        else if (seg.net_name == "A") {
            if (close_seg({4000, -4000}, {10000, -4000})) ++a_first_half;
            if (close_seg({10000, -4000}, {20000, -4000})) ++a_second_half;
            if (close_seg({4000, -7000}, {9000, -7000})) ++a_stale;
        } else if (seg.net_name == "B") {
            ++b_segs;
        }
    }
    CHECK(a_first_half == 1);   // kept from PCB without duplication
    CHECK(a_second_half == 1);  // exported from --initial-session
    CHECK(a_stale == 0);        // omitted stale PCB copper removed
    CHECK(netless_count == 1);  // netless PCB copper preserved
    CHECK(b_segs >= 1);         // newly routed net B exported
    int a_via_matched = 0, a_via_added = 0, a_via_stale = 0;
    for (const auto& kv : out_pcb.vias) {
        if (kv.net_name != "A") continue;
        if (std::abs(kv.position_um.x - 7000.0) <= 1.0 && std::abs(kv.position_um.y + 4000.0) <= 1.0) ++a_via_matched;
        if (std::abs(kv.position_um.x - 10000.0) <= 1.0 && std::abs(kv.position_um.y + 4000.0) <= 1.0) ++a_via_added;
        if (std::abs(kv.position_um.x - 7000.0) <= 1.0 && std::abs(kv.position_um.y + 7000.0) <= 1.0) ++a_via_stale;
    }
    CHECK(a_via_matched == 1);  // kept from PCB without duplication
    CHECK(a_via_added == 1);    // session-only via exported
    CHECK(a_via_stale == 0);    // omitted stale PCB via removed
}

TEST_CASE("checkpoint: watchdog never falls back to opt.log, portfolio serializes checkpoints deterministically (threads 4, 5)",
          "[checkpoint][portfolio][watchdog]") {
    Board b = read_dsn(krtest::make_dsn(crossing_board_spec()));

    // Thread 4: watchdog_s > 0 with non-thread-safe opt.log and NO opt.watchdog_log never invokes opt.log from watchdog.
    {
        std::vector<std::string> log_lines;  // intentionally unguarded to prove no background thread touches it
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.watchdog_s = 0.001;
        o.log = [&](const std::string& line) { log_lines.push_back(line); };
        const RouteResult r = route_board(b, o);
        CHECK(verify_routes(b, r, o).empty());
        for (const auto& line : log_lines) CHECK(line.find("watchdog:") == std::string::npos);
    }

    // Thread 5: --portfolio serializes on_checkpoint deterministically in canonical attempt order (1t == 4t)
    // and never calls on_checkpoint concurrently.
    auto run_portfolio = [&](int threads) {
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.portfolio = 4;
        o.threads = threads;
        o.checkpoint = true;
        o.watchdog_s = 0.01;
        std::mutex wd_mu;
        o.watchdog_log = [&](const std::string&) { std::lock_guard<std::mutex> lk(wd_mu); };

        std::atomic<bool> in_callback{false};
        bool concurrent_violation = false;
        std::vector<std::pair<std::string, int>> calls;  // intentionally unguarded: must be serialized!
        o.on_checkpoint = [&](const RouteResult&, const std::string& stage, int pass) {
            if (in_callback.exchange(true, std::memory_order_acq_rel)) concurrent_violation = true;
            calls.emplace_back(stage, pass);
            in_callback.store(false, std::memory_order_release);
        };
        const RouteResult r = route_board(b, o);
        CHECK_FALSE(concurrent_violation);
        CHECK(verify_routes(b, r, o).empty());
        return calls;
    };

    const auto calls1 = run_portfolio(1);
    const auto calls4 = run_portfolio(4);
    REQUIRE(calls1.size() >= 2);
    CHECK(calls1 == calls4);  // 1t == 4t byte-identical callback sequence!
    // Thread 13 (Round 2): baseline attempt 0 emits intermediate "portfolio:baseline/<stage>"
    // checkpoints before its finalized "portfolio:baseline" completion checkpoint.
    bool saw_intermediate = false;
    bool saw_baseline_final = false;
    int last_final_pass = 0;
    for (const auto& [st, ps] : calls1) {
        CHECK_THAT(st, ContainsSubstring("portfolio:"));
        if (st.rfind("portfolio:baseline/", 0) == 0) {
            CHECK_FALSE(saw_baseline_final);
            saw_intermediate = true;
        } else {
            if (st == "portfolio:baseline") {
                saw_baseline_final = true;
                CHECK(ps == 1);
            }
            CHECK(ps > last_final_pass);
            last_final_pass = ps;
        }
    }
    CHECK(saw_intermediate);
    CHECK(saw_baseline_final);
}

TEST_CASE("checkpoint: in-memory retention, unconditional write error logging, and copper audit recomputation (threads 12, 13, 14, 15)",
          "[checkpoint][cli]") {
    TempDir d;
    Board b = read_dsn(krtest::make_dsn(multi_net_board()));
    RouterOptions o;
    o.edge_clearance_um = 300;
    const RouteResult full = route_board(b, o);
    REQUIRE(full.connections_routed == full.connections);

    // Build a worse candidate with an extra via and extra track length.
    RouteResult worse = full;
    RoutedVia extra_via;
    extra_via.pos = {10000.0, 9000.0};
    extra_via.padstack = 0;
    worse.nets[0].vias.push_back(extra_via);
    worse.audit = detail::audit_copper(b, worse, o);

    // Thread 12: write_to_disk = false retains best purely in memory without touching disk.
    const fs::path mem_path = d.path / "never_written.ses";
    CheckpointWriter mem_ckpt(b, mem_path, "never_written.ses", "board.dsn", nullptr, nullptr,
                              /*write_to_disk=*/false);
    REQUIRE(mem_ckpt.consider(full, score_route_result(full, 0), "negotiate 1", 1));
    CHECK_FALSE(fs::exists(mem_path));
    CHECK(mem_ckpt.writes() == 0);
    CHECK(mem_ckpt.has_best());
    CHECK_FALSE(mem_ckpt.consider(worse, score_route_result(worse, 0), "verify", 2));
    CHECK(mem_ckpt.best_stage() == "negotiate 1");

    // Thread 14 & 15: When an earlier checkpoint beats final routing, restoring it and recomputing
    // detail::audit_copper() brings audit.via_count and audit.track_mm in line with the restored copper.
    RouteResult restored = worse;
    REQUIRE(checkpoint_better(mem_ckpt.best_score(), score_route_result(restored, 0)));
    auto best = mem_ckpt.best_result();
    REQUIRE(best.has_value());
    restored.nets = std::move(best->nets);
    restored.audit = detail::audit_copper(b, restored, o);
    CHECK(restored.audit.vias == full.audit.vias);
    CHECK(restored.audit.vias < worse.audit.vias);
    CHECK(restored.audit.track_mm == Approx(full.audit.track_mm).margin(1e-3));

    // Thread 13: Disk write failures report via error_log even when info_log is null (non-verbose CLI).
    const fs::path dir_target = d.path / "taken.ses";
    fs::create_directories(dir_target / "keep");
    std::vector<std::string> errors;
    CheckpointWriter err_ckpt(b, dir_target, "taken.ses", "board.dsn", /*info_log=*/nullptr,
                              [&](const std::string& m) { errors.push_back(m); }, /*write_to_disk=*/true);
    CHECK_FALSE(err_ckpt.consider(full, score_route_result(full, 0), "verify", 1));
    REQUIRE(errors.size() == 1);
    CHECK_THAT(errors.front(), ContainsSubstring("write failed"));

    // End-to-end non-verbose CLI --checkpoint against an unwritable target emits warning unconditionally.
    const std::string dsn_path = d.file("m.dsn", krtest::make_dsn(multi_net_board()));
    const CliRun bad_cli = run_cli_capture(
        {"--input", dsn_path, "--output", dir_target.string(), "--edge-clearance-um", "300", "--checkpoint",
         "--watchdog-s", "0"});
    CHECK(bad_cli.code == kExitError);
    CHECK_THAT(bad_cli.err, ContainsSubstring("warning: checkpoint: write failed"));

    // End-to-end CLI --checkpoint --report: copper_audit vias matches saved .ses via count.
    const std::string ok_ses = d.at("ok.ses");
    const std::string ok_rep = d.at("ok.json");
    const CliRun ok_cli = run_cli_capture(
        {"--input", dsn_path, "--output", ok_ses, "--report", ok_rep, "--edge-clearance-um", "300", "--checkpoint",
         "--watchdog-s", "0"});
    REQUIRE(ok_cli.code == kExitOk);
    const SesData saved = read_ses_file(ok_ses);
    const std::string rep_json = read_file(ok_rep);
    CHECK_THAT(rep_json, ContainsSubstring("\"copper_audit\": {\"vias\": " + std::to_string(saved.vias.size())));
}

TEST_CASE("checkpoint: mid-pass watchdog commit, clean escape snapshots, repair checkpoints, and phase timing isolation (threads 16, 17, 18, 19)",
          "[checkpoint][watchdog]") {
    // Thread 17: Fine-pitch QFP escape checkpoint right after prepare must omit unused escapes.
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
    Board b_qfp = read_dsn(krtest::make_dsn(qfp));
    {
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.escape_planner = true;
        o.checkpoint = true;
        o.watchdog_s = 0.0;
        bool saw_escape = false;
        o.on_checkpoint = [&](const RouteResult& snap, const std::string& stage, int) {
            if (stage == "escape") {
                saw_escape = true;
                // Before any net routes, no escape is used by a routed path, so no dangling escape
                // copper should be emitted into the snapshot.
                for (const auto& nr : snap.nets) {
                    if (nr.connections_routed == 0) {
                        CHECK(nr.wires.empty());
                        CHECK(nr.vias.empty());
                    }
                }
            }
        };
        const RouteResult r = route_board(b_qfp, o);
        CHECK(saw_escape);
        CHECK(verify_routes(b_qfp, r, o).empty());
    }

    // Threads 11 & 14 (Round 2): Injected deterministic profile_clock proves neither phase()
    // nor mid-phase maybe_checkpoint() charges checkpoint callback duration to PhaseProfile::seconds
    // (zero wall-clock sleeps, immune to CI/sanitizer slowdown).
    {
        Board b = read_dsn(krtest::make_dsn(crossing_board_spec()));
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.checkpoint = true;
        o.wide_batch = true;
        o.watchdog_s = 0.0;
        auto fake_now = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1000);
        o.profile_clock = [&]() { return fake_now; };
        int cb_count = 0;
        o.on_checkpoint = [&](const RouteResult&, const std::string&, int) {
            ++cb_count;
            fake_now += std::chrono::seconds(100);
        };
        const RouteResult r = route_board(b, o);
        REQUIRE(cb_count >= 2);
        REQUIRE(!r.phases.empty());
        for (const auto& ph : r.phases) {
            INFO("phase " << ph.name);
            CHECK(ph.seconds == Approx(0.0).margin(1e-9));
        }
    }

    // Thread 16 & 18: Mid-pass O(1) watchdog commit tracking + per-pass repair/second-chance checkpoints.
    {
        Board b = read_dsn(krtest::make_dsn(crossing_board_spec()));
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.checkpoint = true;
        o.wide_batch = true;
        o.watchdog_s = 0.001;
        std::mutex mu;
        std::vector<std::string> wd_lines;
        std::vector<std::string> stages;
        o.watchdog_log = [&](const std::string& line) {
            std::lock_guard<std::mutex> lk(mu);
            wd_lines.push_back(line);
        };
        o.on_checkpoint = [&](const RouteResult&, const std::string& stage, int) {
            std::lock_guard<std::mutex> lk(mu);
            stages.push_back(stage);
        };
        const RouteResult r = route_board(b, o);
        CHECK(verify_routes(b, r, o).empty());
        REQUIRE(!stages.empty());
        CHECK(std::find(stages.begin(), stages.end(), "verify") != stages.end());
        CHECK(stages.back() == "final");
        for (const auto& line : wd_lines) CHECK_THAT(line, ContainsSubstring("watchdog: stage="));
    }
}

TEST_CASE("ses_reader: inter-import clearance, net width floor, and via-span/via-in-pad policies (round 2 threads 5, 6, 7)",
          "[ses_reader][checkpoint]") {
    // Thread 5: Inter-import copper, via-to-wire, and hole-to-hole clearance checks.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.comps = {{"TP1", "T1", 3000, 4000}, {"TP1", "T2", 21000, 4000},
                   {"TP1", "T3", 3000, 12000}, {"TP1", "T4", 21000, 12000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;

        SesData ses;
        // Net A wire runs across y=8000; net B wire crosses it at (12000, 8000) -> net B wire rejected.
        ses.wires.push_back({"A", "F.Cu", 250.0, {{6000, 8000}, {18000, 8000}}});
        ses.wires.push_back({"B", "F.Cu", 250.0, {{12000, 6000}, {12000, 10000}}});
        // Net B via placed right on top of net A's wire -> rejected.
        ses.vias.push_back({"B", "Via[0-1]_600:300_um", {10000, 8000}});
        // Two vias on A and B spaced only 400 um apart (< copper/hole-to-hole clearance) -> second rejected.
        ses.vias.push_back({"A", "Via[0-1]_600:300_um", {15000, 10000}});
        ses.vias.push_back({"B", "Via[0-1]_600:300_um", {15400, 10000}});

        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.wires_loaded == 1);
        CHECK(st.wires_invalid == 1);
        CHECK(st.vias_loaded == 1);
        CHECK(st.vias_invalid == 2);
        std::string warns;
        for (const auto& w : st.warnings) warns += w + "\n";
        CHECK_THAT(warns, ContainsSubstring("inter-import"));
    }

    // Thread 6: Net minimum-width floor rejects sub-floor imported wires so incremental routing replaces them.
    {
        krtest::BoardSpec s;
        s.w = 22000;
        s.h = 12000;
        s.comps = {{"TP1", "T1", 4000, 6000}, {"TP1", "T2", 18000, 6000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        (void)apply_rule_floors(b, {{RuleFloor::Target::Net, "A", 500.0, 0.0}});
        REQUIRE(b.nets[0].min_width == Approx(500.0));

        SesData ses;
        ses.wires.push_back({"A", "F.Cu", 250.0, {{4000, 6000}, {18000, 6000}}});
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.wires_loaded == 0);
        CHECK(st.wires_invalid == 1);
        REQUIRE(!st.warnings.empty());
        CHECK_THAT(st.warnings.front(), ContainsSubstring("below minimum width floor"));

        const RouteResult r = route_board(b, opt);
        REQUIRE(r.connections_routed == r.connections);
        CHECK(r.connections_existing == 0);
        REQUIRE(!r.nets[0].wires.empty());
        for (const auto& w : r.nets[0].wires) CHECK(w.width >= 500.0 - 1e-6);
    }

    // Thread 7: Board::via_span_rules drill-pair and via-in-pad policies reject non-compliant imported vias.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 14000;
        s.layers = 4;
        s.comps = {{"SMD1", "U1", 5000, 7000}, {"SMD1", "U2", 19000, 7000}};
        s.nets = {{"A", {"U1-1", "U2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        b.via_span_rules.enforce_drill_pairs = true;
        DrillPairRule allowed_th;
        allowed_th.kind = ViaKind::Through;
        allowed_th.layer_from = 0;
        allowed_th.layer_to = 3;
        allowed_th.min_diameter_um = 600.0;
        allowed_th.min_drill_um = 300.0;
        b.via_span_rules.drill_pairs.push_back(allowed_th);
        b.via_span_rules.via_in_pad.enforce = true;
        b.via_span_rules.via_in_pad.allow_global = false;

        const std::string ses_text =
            "(session \"rules.ses\"\n"
            "  (resolution um 10)\n"
            "  (routes\n"
            "    (library_out\n"
            "      (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 6000 0 0)) (shape (circle In1.Cu 6000 0 0)))\n"
            "      (padstack \"Via[0-3]_500:250_um\" (shape (circle F.Cu 5000 0 0)) (shape (circle B.Cu 5000 0 0)))\n"
            "      (padstack \"Via[0-3]_600:300_um\" (shape (circle F.Cu 6000 0 0)) (shape (circle B.Cu 6000 0 0)))\n"
            "    )\n"
            "    (network_out\n"
            "      (net A\n"
            "        (via \"Via[0-1]_600:300_um\" 100000 70000)\n"
            "        (via \"Via[0-3]_500:250_um\" 120000 70000)\n"
            "        (via \"Via[0-3]_600:300_um\" 50000 70000)\n"
            "        (via \"Via[0-3]_600:300_um\" 140000 70000)\n"
            "      )\n"
            "    )\n"
            "  )\n"
            ")\n";
        const SesData ses = read_ses(ses_text);
        const InitialSessionStats st = apply_initial_session(b, ses);
        CHECK(st.vias_loaded == 1);   // only the compliant open-space through via
        CHECK(st.vias_invalid == 3);  // forbidden blind, undersized through, and via-in-pad on U1-1
        std::string warns;
        for (const auto& w : st.warnings) warns += w + "\n";
        CHECK_THAT(warns, ContainsSubstring("not in allowed drill-pair rules"));
        CHECK_THAT(warns, ContainsSubstring("below drill-pair minimum"));
        CHECK_THAT(warns, ContainsSubstring("via-in-pad"));
    }
}

TEST_CASE("checkpoint: round 2 opt-in CLI checkpoint, finalized power-plane priority, dir sync, and session stats forwarding (threads 1, 2, 8, 12)",
          "[checkpoint][cli]") {
    TempDir d;

    // Thread 8: sync_directory() error propagation and write_file_atomic() target_replaced flag.
    {
        std::string err;
        CHECK(sync_directory(d.path, &err));
        CHECK_FALSE(sync_directory(d.path / "no_such_subdir", &err));
        CHECK(!err.empty());

        bool replaced = false;
        const fs::path ok_path = d.path / "durable.ses";
        CHECK(write_file_atomic(ok_path, "payload", &err, &replaced));
        CHECK(replaced);

        const fs::path bad_dir = d.path / "dir_target.ses";
        fs::create_directories(bad_dir / "keep");
        replaced = true;
        CHECK_FALSE(write_file_atomic(bad_dir, "payload", &err, &replaced));
        CHECK_FALSE(replaced);
    }

    // Thread 1: Non-checkpoint CLI run preserves exact router output without checkpoint notes,
    // and still supports lightweight graceful stop via request_stop().
    {
        const std::string dsn_text = krtest::make_dsn(crossing_board_spec());
        const std::string dsn_path = d.file("optin.dsn", dsn_text);
        const std::string cli_ses = d.at("optin.ses");
        const CliRun normal = run_cli_capture(
            {"--input", dsn_path, "--output", cli_ses, "--edge-clearance-um", "300", "--watchdog-s", "0"});
        REQUIRE(normal.code == kExitOk);
        CHECK(normal.err.find("checkpoint:") == std::string::npos);

        // Compare byte-for-byte with direct route_board() without on_checkpoint.
        Board b = read_dsn(dsn_text);
        RouterOptions o;
        o.edge_clearance_um = 300;
        const RouteResult direct = route_board(b, o);
        std::ostringstream direct_ses;
        write_ses(direct_ses, b, direct, "optin.ses", "optin.dsn");
        CHECK(read_file(cli_ses) == direct_ses.str());

        // Lightweight stop path WITHOUT --checkpoint still flushes a valid session on signal stop.
        const std::string stopped_ses = d.at("stopped_nockpt.ses");
        request_stop();
        const CliRun stopped = run_cli_capture(
            {"--input", dsn_path, "--output", stopped_ses, "--edge-clearance-um", "300", "--watchdog-s", "0"});
        CHECK_FALSE(stop_requested());
        CHECK((stopped.code == kExitOk || stopped.code == kExitPartial));
        CHECK(fs::exists(stopped_ses));
        CHECK_THAT(stopped.err, ContainsSubstring("interrupted by signal"));
        CHECK(parse_sexpr(read_file(stopped_ses)).head() == "session");
    }

    // Thread 2: Unfinalized pre-power-plane snapshot must not override finalized power-plane copper.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"THT2", "U1", 5000, 8000}, {"THT2", "U2", 19000, 8000},
                   {"SMD1", "R1", 9000, 4000}, {"SMD1", "R2", 15000, 4000}};
        s.nets = {{"GND", {"U1-1", "U2-1"}}, {"SIG", {"U1-2", "U2-2", "R1-1", "R2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.auto_planes = true;
        o.stitch_spacing_mm = 6.0;
        const RouteResult finalized_res = route_board(b, o);
        REQUIRE(finalized_res.power_planes.enabled);

        // Unfinalized snapshot with 0 vias vs finalized result with extra power-plane vias.
        RouteResult unfinalized = finalized_res;
        unfinalized.power_planes = PowerPlanePlanReport{};
        for (auto& nr : unfinalized.nets) nr.vias.clear();

        CheckpointWriter w(b, d.path / "pp.ses", "pp.ses", "pp.dsn", nullptr, nullptr, /*write_to_disk=*/false);
        CHECK(w.consider(unfinalized, score_route_result(unfinalized, 0, /*finalized=*/false), "cleanup", 0));
        CHECK_FALSE(w.has_best_finalized());
        CHECK(w.consider(finalized_res, score_route_result(finalized_res, 0, /*finalized=*/true), "verify", 0));
        CHECK(w.has_best_finalized());
        CHECK(w.best_finalized_stage() == "verify");
        REQUIRE(w.best_finalized_result().has_value());
        CHECK(w.best_finalized_result()->power_planes.enabled);

        // End-to-end CLI with --auto-planes --stitch-spacing-mm 6 --checkpoint preserves finalized stitching vias.
        const std::string pp_dsn = d.file("pp.dsn", krtest::make_dsn(s));
        const std::string pp_ses = d.at("pp_cli.ses");
        const std::string pp_rep = d.at("pp_cli.json");
        const CliRun pp_cli = run_cli_capture(
            {"--input", pp_dsn, "--output", pp_ses, "--report", pp_rep, "--edge-clearance-um", "300",
             "--auto-planes", "--stitch-spacing-mm", "6", "--checkpoint", "--watchdog-s", "0"});
        INFO(pp_cli.err);
        REQUIRE(pp_cli.code == kExitOk);
        const SesData saved_pp = read_ses_file(pp_ses);
        const std::string pp_json = read_file(pp_rep);
        CHECK_THAT(pp_json, ContainsSubstring("\"copper_audit\": {\"vias\": " + std::to_string(saved_pp.vias.size())));
        CHECK(pp_cli.err.find("kept better earlier checkpoint from cleanup") == std::string::npos);
    }

    // Thread 12: route_board_with_session() forwards InitialSessionStats and import warnings to callers.
    {
        Board b = read_dsn(krtest::make_dsn(multi_net_board()));
        const std::string warn_ses = d.file(
            "warn.ses",
            "(session \"warn.ses\"\n"
            "  (routes (resolution um 10)\n"
            "    (network_out\n"
            "      (net UNKNOWN_LIB_NET (wire (path F.Cu 2500 20000 20000 40000 20000)))\n"
            "    )\n"
            "  )\n"
            ")\n");
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.initial_session = warn_ses;
        std::vector<std::string> logs;
        o.log = [&](const std::string& line) { logs.push_back(line); };
        InitialSessionStats stats;
        const RouteResult r = route_board_with_session(b, o, &stats);
        CHECK(stats.wires_skipped == 1);
        REQUIRE(stats.warnings.size() == 1);
        CHECK(std::any_of(logs.begin(), logs.end(), [](const std::string& s) {
            return s.find("warning: initial session:") != std::string::npos;
        }));
        CHECK(std::any_of(b.warnings.begin(), b.warnings.end(), [](const std::string& s) {
            return s.find("initial session:") != std::string::npos;
        }));
        CHECK(std::any_of(r.notes.begin(), r.notes.end(), [](const std::string& s) {
            return s.find("initial session:") != std::string::npos;
        }));
    }
}

TEST_CASE("cli: --initial-session + --pcb-out reconciles copper arcs, via drill/type mismatches, and O(N) large PCB (round 2 threads 3, 4, 9)",
          "[cli][checkpoint][ses_reader]") {
    TempDir d;
    krtest::BoardSpec s;
    s.w = 80000;
    s.h = 60000;
    s.layers = 4;
    s.comps = {{"TP1", "T1", 4000, 4000}, {"TP1", "T2", 76000, 4000},
               {"TP1", "T3", 4000, 56000}, {"TP1", "T4", 76000, 56000}};
    s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {"T3-1", "T4-1"}}};
    const std::string dsn_path = d.file("arc_via.dsn", krtest::make_dsn(s));

    // Build a KiCad 10 PCB containing:
    // - Thread 3: a net-owned copper (arc ...) (must be removed), a netless copper (arc ...) (must stay),
    //   and a silkscreen (gr_arc ...) (must stay)
    // - Thread 4: two PCB vias at session XY with mismatched drill (0.4 vs 0.3) and mismatched via type (blind vs through)
    // - Thread 9: 600 existing net-owned segments + 200 vias to exercise O(N) hash-bucket reconciliation
    std::ostringstream pcb;
    pcb << "(kicad_pcb\n"
        << "\t(version 20260206)\n"
        << "\t(generator \"pcbnew\")\n"
        << "\t(generator_version \"10.0\")\n"
        << "\t(general (thickness 1.6))\n"
        << "\t(layers\n"
        << "\t\t(0 \"F.Cu\" signal)\n"
        << "\t\t(4 \"In1.Cu\" signal)\n"
        << "\t\t(6 \"In2.Cu\" signal)\n"
        << "\t\t(2 \"B.Cu\" signal)\n"
        << "\t\t(25 \"Edge.Cuts\" user)\n"
        << "\t\t(37 \"F.SilkS\" user)\n"
        << "\t)\n"
        << "\t(setup (pad_to_mask_clearance 0))\n"
        << "\t(net 0 \"\")\n"
        << "\t(net 1 \"A\")\n"
        << "\t(net 2 \"B\")\n"
        << "\t(arc (start 10 -10) (mid 12 -11) (end 14 -10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"33333333-0000-4000-8000-000000000001\"))\n"
        << "\t(arc (start 10 -15) (mid 12 -16) (end 14 -15) (width 0.25) (layer \"F.Cu\") (net 0) (uuid \"33333333-0000-4000-8000-000000000002\"))\n"
        << "\t(gr_arc (start 1 1) (mid 2 2) (end 3 1) (stroke (width 0.12)) (layer \"F.SilkS\") (uuid \"33333333-0000-4000-8000-000000000003\"))\n"
        << "\t(via (at 20 -4) (size 0.6) (drill 0.4) (layers \"F.Cu\" \"B.Cu\") (net 1) (uuid \"44444444-0000-4000-8000-000000000001\"))\n"
        << "\t(via blind (at 24 -4) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1) (uuid \"44444444-0000-4000-8000-000000000002\"))\n";

    std::ostringstream ses;
    ses << "(session \"big_init.ses\"\n"
        << "  (base_design \"arc_via.dsn\")\n"
        << "  (routes\n"
        << "    (resolution um 10)\n"
        << "    (network_out\n"
        << "      (net A\n"
        << "        (wire (path F.Cu 2500 40000 40000 760000 40000))\n"
        << "        (via \"Via[0-3]_600:300_um\" 200000 40000)\n"
        << "        (via \"Via[0-3]_600:300_um\" 240000 40000)\n";

    constexpr int kBulkSegs = 600;
    constexpr int kBulkVias = 200;
    for (int i = 0; i < kBulkSegs; ++i) {
        const double x0 = 10.0 + (i % 60) * 1.0;
        const double y0 = 20.0 + (i / 60) * 1.0;
        pcb << "\t(segment (start " << x0 << " " << -y0 << ") (end " << (x0 + 0.5) << " " << -y0
            << ") (width 0.25) (layer \"F.Cu\") (net 1))\n";
        if (i < kBulkSegs / 2) {
            // Keep first half with reversed endpoints and 0.2 um jitter across cell boundaries.
            const long long sx0 = static_cast<long long>(std::llround((x0 * 1000.0 + 0.2) * 10.0));
            const long long sx1 = static_cast<long long>(std::llround(((x0 + 0.5) * 1000.0) * 10.0));
            const long long sy = static_cast<long long>(std::llround((y0 * 1000.0) * 10.0));
            ses << "        (wire (path F.Cu 2500 " << sx1 << " " << sy << " " << sx0 << " " << sy << "))\n";
        }
    }
    for (int i = 0; i < kBulkVias; ++i) {
        const double vx = 10.0 + (i % 25) * 2.0;
        const double vy = 35.0 + (i / 25) * 2.0;
        pcb << "\t(via (at " << vx << " " << -vy << ") (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n";
        if (i < kBulkVias / 2) {
            const long long sx = static_cast<long long>(std::llround((vx * 1000.0 + 0.2) * 10.0));
            const long long sy = static_cast<long long>(std::llround((vy * 1000.0) * 10.0));
            ses << "        (via \"Via[0-3]_600:300_um\" " << sx << " " << sy << ")\n";
        }
    }
    pcb << ")\n";
    ses << "      )\n    )\n  )\n)\n";

    const std::string pcb_in = d.file("arc_via.kicad_pcb", pcb.str());
    const std::string init_ses = d.file("big_init.ses", ses.str());
    const std::string pcb_out = d.at("arc_via_out.kicad_pcb");
    const std::string ses_out = d.at("arc_via_out.ses");

    const CliRun r = run_cli_capture(
        {"--input", dsn_path, "--output", ses_out, "--initial-session", init_ses, "--pcb-in", pcb_in, "--pcb-out",
         pcb_out, "--edge-clearance-um", "300", "--watchdog-s", "0"});
    INFO(r.err);
    REQUIRE(r.code == kExitOk);

    const std::string out_raw = read_file(pcb_out);
    // Thread 3: net-owned copper arc removed, netless copper arc & gr_arc preserved.
    CHECK(out_raw.find("33333333-0000-4000-8000-000000000001") == std::string::npos);
    CHECK(out_raw.find("33333333-0000-4000-8000-000000000002") != std::string::npos);
    CHECK(out_raw.find("33333333-0000-4000-8000-000000000003") != std::string::npos);

    // Thread 4: old drill-mismatched and type-mismatched PCB vias replaced with exact 0.3 mm through vias.
    CHECK(out_raw.find("44444444-0000-4000-8000-000000000001") == std::string::npos);
    CHECK(out_raw.find("44444444-0000-4000-8000-000000000002") == std::string::npos);
    const KiCadPcb out_pcb = read_kicad_pcb_file(pcb_out);
    int replaced_drill_via = 0, replaced_type_via = 0, total_a_vias = 0, total_a_segs = 0;
    for (const auto& kv : out_pcb.vias) {
        if (kv.net_name != "A") continue;
        ++total_a_vias;
        if (std::abs(kv.position_um.x - 20000.0) <= 1.0 && std::abs(kv.position_um.y + 4000.0) <= 1.0) {
            CHECK(kv.drill_um == Approx(300.0).margin(1.0));
            CHECK(kv.via_type == "through");
            ++replaced_drill_via;
        }
        if (std::abs(kv.position_um.x - 24000.0) <= 1.0 && std::abs(kv.position_um.y + 4000.0) <= 1.0) {
            CHECK(kv.drill_um == Approx(300.0).margin(1.0));
            CHECK(kv.via_type == "through");
            ++replaced_type_via;
        }
    }
    for (const auto& ks : out_pcb.segments)
        if (ks.net_name == "A") ++total_a_segs;
    CHECK(replaced_drill_via == 1);
    CHECK(replaced_type_via == 1);
    // Thread 9: exactly kBulkSegs/2 kept + 1 main A segment, and kBulkVias/2 kept + 2 replaced vias.
    CHECK(total_a_segs == kBulkSegs / 2 + 1);
    CHECK(total_a_vias == kBulkVias / 2 + 2);
}

#ifdef _WIN32
namespace kr::detail {
bool invoke_console_ctrl_for_test(unsigned long ctrl_type);
void set_shutdown_wait_ms_for_test(unsigned long ms);
}  // namespace kr::detail
#endif

namespace {

fs::path current_test_exe_path() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) return {};
    buf.resize(len);
    return fs::path(buf);
#elif defined(__APPLE__)
    uint32_t sz = 0;
    _NSGetExecutablePath(nullptr, &sz);
    std::string buf(sz, '\0');
    if (_NSGetExecutablePath(buf.data(), &sz) != 0) return {};
    return fs::canonical(fs::path(buf.c_str()));
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
#endif
}

int spawn_hidden_test_and_wait(const std::string& filter_tag) {
    const fs::path exe = current_test_exe_path();
    if (exe.empty()) return -1;
#ifdef _WIN32
    std::wstring cmd = L"\"" + exe.wstring() + L"\" " + std::wstring(filter_tag.begin(), filter_tag.end());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return -1;
    const DWORD wait_rc = WaitForSingleObject(pi.hProcess, 15000);
    DWORD exit_code = 0;
    if (wait_rc != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 99);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return -2;
    }
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exit_code);
#else
    const pid_t pid = ::fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        std::string exe_s = exe.string();
        std::string tag_s = filter_tag;
        char* argv[] = {exe_s.data(), tag_s.data(), nullptr};
        ::execv(exe_s.c_str(), argv);
        std::_Exit(127);
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -2;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -3;
#endif
}

std::atomic<int> g_prev_sig_sentinel{0};
extern "C" void test_prev_sig_sentinel(int sig) {
#ifdef _WIN32
    std::signal(sig, test_prev_sig_sentinel);
#endif
    g_prev_sig_sentinel.fetch_add(1, std::memory_order_relaxed);
    (void)sig;
}

}  // namespace

TEST_CASE("ses_reader: current-derived floors, unsupported wire error, neckdown/sub-nominal retention, and backdrilled via span (round 3 threads 1, 7, 9, 10)",
          "[ses_reader][checkpoint][cli]") {
    TempDir d;

    // Round 3 Thread 1: --net-current computes IPC-2152 minimum width floor BEFORE apply_initial_session()
    // validates imported wires (both API and CLI), rejecting undersized resumed copper so it routes fresh.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.comps = {{"TP1", "T1", 4000, 8000}, {"TP1", "T2", 20000, 8000}};
        s.nets = {{"PWR", {"T1-1", "T2-1"}}};
        const std::string dsn_text = krtest::make_dsn(s);
        Board b = read_dsn(dsn_text);

        SesData init;
        init.wires.push_back({"PWR", "F.Cu", 250.0, {{4000, 8000}, {20000, 8000}}});
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        NetCurrentSpec ncs;
        ncs.net = "PWR";
        ncs.current_a = 5.0;
        ncs.temp_rise_c = 10.0;
        ncs.ambient_temp_c = 25.0;
        opt.net_currents.push_back(ncs);
        const InitialSessionStats st = apply_initial_session(b, init, opt);
        CHECK(st.wires_loaded == 0);
        CHECK(st.wires_invalid == 1);
        REQUIRE(!st.warnings.empty());
        CHECK_THAT(st.warnings.front(), ContainsSubstring("below minimum width floor"));

        const std::string dsn_path = d.file("curr.dsn", dsn_text);
        const std::string init_ses = d.file(
            "curr_init.ses",
            "(session \"curr_init.ses\"\n"
            "  (base_design \"curr.dsn\")\n"
            "  (routes (resolution um 10)\n"
            "    (network_out\n"
            "      (net PWR (wire (path F.Cu 2500 40000 80000 200000 80000)))\n"
            "    )\n"
            "  )\n"
            ")\n");
        const std::string out_ses = d.at("curr_out.ses");
        const CliRun cli = run_cli_capture(
            {"--input", dsn_path, "--output", out_ses, "--initial-session", init_ses, "--net-current", "PWR:5A",
             "--edge-clearance-um", "300", "--watchdog-s", "0"});
        INFO(cli.err);
        REQUIRE(cli.code == kExitOk);
        CHECK_THAT(cli.err, ContainsSubstring("below minimum width floor"));
        const SesData routed = read_ses_file(out_ses);
        REQUIRE(!routed.wires.empty());
        for (const auto& w : routed.wires) {
            if (w.net == "PWR") CHECK(w.width_um > 1500.0);
        }
    }

    // Round 3 Thread 7: Wire without supported (path ...) or (polyline_path ...) throws ParseError
    // instead of silently dropping the wire and wiping original board copper.
    {
        CHECK_THROWS_AS(
            read_ses("(session x (routes (resolution um 10) (network_out (net A (wire (bogus_path F.Cu 2500 0 0 100 0))))))"),
            ParseError);
        CHECK_THROWS_AS(
            read_ses("(session x (routes (resolution um 10) (network_out (net A (wire (type protect))))))"),
            ParseError);
        const std::string dsn_path = d.file("badwire.dsn", krtest::make_dsn(multi_net_board()));
        const std::string bad_ses = d.file(
            "badwire.ses",
            "(session \"badwire.ses\" (routes (resolution um 10) (network_out (net A0 (wire (pat F.Cu 2500 0 0 100 0))))))");
        const CliRun cli = run_cli_capture(
            {"--input", dsn_path, "--output", d.at("badwire_out.ses"), "--initial-session", bad_ses, "--watchdog-s", "0"});
        CHECK(cli.code == kExitError);
        CHECK_THAT(cli.err, ContainsSubstring("no supported"));
    }

    // Round 3 Thread 9: Nominal board/net width does NOT reject valid router neckdowns or sub-nominal user tracks;
    // only explicit Net::min_width (or current-derived floors) rejects narrow wires.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.comps = {{"TP1", "T1", 4000, 4000}, {"TP1", "T2", 20000, 4000},
                   {"TP1", "T3", 4000, 12000}, {"TP1", "T4", 20000, 12000}};
        s.nets = {{"WIDE_NECK", {"T1-1", "T2-1"}}, {"SUB_NOM", {"T3-1", "T4-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        // Net WIDE_NECK has wide nominal width 500 um (no explicit min_width floor); default board width is 250 um.
        b.nets[0].width = 500.0;
        b.nets[0].min_width = 0.0;
        b.nets[1].min_width = 0.0;

        SesData ses;
        // Router neckdown segment at 250 um + nominal 500 um segment on WIDE_NECK.
        ses.wires.push_back({"WIDE_NECK", "F.Cu", 250.0, {{4000, 4000}, {8000, 4000}}});
        ses.wires.push_back({"WIDE_NECK", "F.Cu", 500.0, {{8000, 4000}, {20000, 4000}}});
        // Sub-nominal user track at 150 um (< 250 um board default) on SUB_NOM.
        ses.wires.push_back({"SUB_NOM", "F.Cu", 150.0, {{4000, 12000}, {20000, 12000}}});

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.wires_loaded == 3);
        CHECK(st.wires_invalid == 0);
        CHECK(st.warnings.empty());

        const RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == r.connections);
        CHECK(r.connections_existing == 2);
        CHECK(verify_routes(b, r, opt).empty());
    }

    // Round 3 Thread 10: Backdrilled padstacks keep FixedVia layer_from/layer_to inherited (-1) so
    // fixed_via_span() applies effective_via_span() instead of turning the raw full span into an override.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 14000;
        s.layers = 4;
        s.comps = {{"SMD1", "U1", 4000, 4000}, {"SMD1", "U2", 20000, 4000}};
        s.nets = {{"SIG", {"U1-1", "U2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        // Move U2's pad to B.Cu (layer 3) so reaching U2 requires electrical continuity to layer 3.
        b.pads[1].copper[0].layer = 3;
        b.via_span_rules.backdrill_allowed = true;

        ViaPadstack bd = b.vias[0];
        bd.name = "Via[0-3]_600:300_um_bd";
        bd.layer_from = 0;
        bd.layer_to = 3;
        bd.backdrill_from = 2;
        bd.backdrill_to = 3;  // removes layers 2..3 -> effective conducting span is [0, 1]
        bd.backdrill_diameter = 350;
        b.vias.push_back(bd);

        // (a) A B.Cu wire touching the backdrilled via must NOT join F.Cu to B.Cu, and
        // staged validate_via_span_rules() sees the inherited padstack backdrill (not a copied
        // override) and rejects the offending via during apply_initial_session() with a warning.
        {
            Board b_cut = b;
            SesData ses_cut;
            ses_cut.wires.push_back({"SIG", "F.Cu", 250.0, {{4000, 4000}, {4000, 11000}}});
            ses_cut.vias.push_back({"SIG", "Via[0-3]_600:300_um_bd", {4000, 11000}});
            ses_cut.wires.push_back({"SIG", "B.Cu", 250.0, {{4000, 11000}, {20000, 11000}, {20000, 4000}}});
            RouterOptions opt;
            opt.edge_clearance_um = 300;
            const InitialSessionStats st = apply_initial_session(b_cut, ses_cut, opt);
            CHECK(st.vias_loaded == 0);
            CHECK(st.vias_invalid == 1);
            CHECK(b_cut.fixed_vias.empty());
            REQUIRE(!st.warnings.empty());
            CHECK_THAT(st.warnings.front(), ContainsSubstring("backdrill removes a layer carrying an active connection"));
            const RouteResult r_cut = route_board(b_cut, opt);
            CHECK(r_cut.connections_existing == 0);
        }

        // (b) Clean resume: F.Cu -> backdrilled [0,1] via -> In1.Cu completes SIG as existing copper
        // (100% valid backdrill), while unrouted SIG2 routes cleanly on the resumed board.
        {
            krtest::BoardSpec s2;
            s2.w = 24000;
            s2.h = 14000;
            s2.layers = 4;
            s2.comps = {{"SMD1", "U1", 4000, 4000},
                        {"SMD1", "U2", 14000, 4000},
                        {"SMD1", "U3", 4000, 10000},
                        {"SMD1", "U4", 20000, 10000}};
            s2.nets = {{"SIG", {"U1-1", "U2-1"}}, {"SIG2", {"U3-1", "U4-1"}}};
            Board b_ok = read_dsn(krtest::make_dsn(s2));
            b_ok.pads[1].copper[0].layer = 1;  // U2 on In1.Cu (within [0, 1] conducting span)
            b_ok.via_span_rules.backdrill_allowed = true;
            b_ok.vias.push_back(bd);

            SesData ses;
            ses.wires.push_back({"SIG", "F.Cu", 250.0, {{4000, 4000}, {9000, 4000}}});
            ses.vias.push_back({"SIG", "Via[0-3]_600:300_um_bd", {9000, 4000}});
            ses.wires.push_back({"SIG", "In1.Cu", 250.0, {{9000, 4000}, {14000, 4000}}});
            RouterOptions opt;
            opt.edge_clearance_um = 300;
            const InitialSessionStats st = apply_initial_session(b_ok, ses, opt);
            REQUIRE(st.vias_loaded == 1);
            CHECK(b_ok.fixed_vias[0].layer_from == -1);
            CHECK(b_ok.fixed_vias[0].layer_to == -1);
            CHECK(validate_via_span_rules(b_ok).empty());

            const RouteResult r = route_board(b_ok, opt);
            CHECK(r.connections_existing == 1);
            CHECK(r.connections_routed == 2);
            CHECK(verify_routes(b_ok, r, opt).empty());
            CHECK(krtest::copper_connected(b_ok, r, 0, /*existing=*/true));
            CHECK(krtest::copper_connected(b_ok, r, 1, /*existing=*/true));
        }
    }
}

TEST_CASE("ses_reader: bounded large-diagonal spatial index, zero-clearance shorts, same-net via spacing, and --obstacle-zones validation (round 3 threads 4, 5, 6, 8)",
          "[ses_reader][checkpoint][cli]") {
    TempDir d;

    // Round 3 Thread 4: Long 2m diagonal wires use bounded spatial grid + exact oversized-item fallback
    // (no O(L^2) cell explosion) while still catching crossing shorts and accepting non-crossing diagonals.
    {
        krtest::BoardSpec s;
        // Keep the 2 m diagonals inside the signed nanometre range.
        s.w = 2140000;
        s.h = 2140000;
        s.comps = {{"TP1", "T1", 10000, 10000}, {"TP1", "T2", 2100000, 2100000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {}}};
        Board b = read_dsn(krtest::make_dsn(s));

        SesData ses;
        // 2-metre diagonal on A.
        ses.wires.push_back({"A", "F.Cu", 250.0, {{50000, 50000}, {2050000, 2050000}}});
        // Crossing 2-metre diagonal on B (must be rejected by oversized-item exact check).
        ses.wires.push_back({"B", "F.Cu", 250.0, {{50000, 2050000}, {2050000, 50000}}});
        // Parallel non-crossing 2-metre diagonal on B shifted by 5000 um (must be accepted).
        ses.wires.push_back({"B", "F.Cu", 250.0, {{55000, 50000}, {2055000, 2050000}}});

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.wires_loaded == 2);
        CHECK(st.wires_invalid == 1);
        REQUIRE(!st.warnings.empty());
        CHECK_THAT(st.warnings.front(), ContainsSubstring("inter-import"));
    }

    // Round 3 Thread 5: Zero copper clearance still rejects crossing foreign-net wires and
    // overlapping foreign-net via annular rings (matching verify.cpp::too_close()).
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 21000, 3000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {}}};
        Board b = read_dsn(krtest::make_dsn(s));
        b.default_clearance = 0.0;
        for (auto& net : b.nets) net.clearance = 0.0;
        ViaPadstack small_drill = b.vias[0];
        small_drill.name = "Via[0-1]_600:100_um";
        small_drill.diameter = 600.0;
        small_drill.drill = 100.0;
        b.vias.push_back(small_drill);

        SesData ses;
        // Crossing foreign-net wires at (12000, 8000).
        ses.wires.push_back({"A", "F.Cu", 250.0, {{8000, 8000}, {16000, 8000}}});
        ses.wires.push_back({"B", "F.Cu", 250.0, {{12000, 6000}, {12000, 10000}}});
        // Non-overlapping foreign-net wire with 50 um gap under zero clearance (allowed).
        ses.wires.push_back({"B", "F.Cu", 250.0, {{8000, 8300}, {16000, 8300}}});
        // Foreign-net vias 500 um apart: annular rings (r=300+300=600) overlap while drills (r=50+50=100) do not.
        ses.vias.push_back({"A", "Via[0-1]_600:100_um", {10000, 12000}});
        ses.vias.push_back({"B", "Via[0-1]_600:100_um", {10500, 12000}});

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.min_clearance_um = 0.0;
        opt.hole_clearance_um = 0.0;
        opt.hole_to_hole_um = 0.0;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.wires_loaded == 2);
        CHECK(st.wires_invalid == 1);
        CHECK(st.vias_loaded == 1);
        CHECK(st.vias_invalid == 1);
    }

    // Round 3 Thread 6: Same-net via-pair hole-to-hole spacing and overlapping-via checks run BEFORE
    // same-net copper exemption, while permitted stacked adjacent micro-vias are accepted.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 21000, 3000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));

        ViaPadstack small_drill = b.vias[0];
        small_drill.name = "Via[0-3]_600:100_um";
        small_drill.diameter = 600.0;
        small_drill.drill = 100.0;
        b.vias.push_back(small_drill);

        ViaPadstack uvia01;
        uvia01.name = "uVia[0-1]_250:100_um";
        uvia01.diameter = 250.0;
        uvia01.drill = 100.0;
        uvia01.kind = ViaKind::Micro;
        uvia01.layer_from = 0;
        uvia01.layer_to = 1;
        b.vias.push_back(uvia01);

        ViaPadstack uvia12 = uvia01;
        uvia12.name = "uVia[1-2]_250:100_um";
        uvia12.layer_from = 1;
        uvia12.layer_to = 2;
        b.vias.push_back(uvia12);

        // (a) Same-net through vias 400 um apart violate default 550 um hole-to-hole spacing.
        {
            Board b1 = b;
            SesData ses;
            ses.vias.push_back({"A", "Via[0-3]_600:300_um", {10000, 10000}});
            ses.vias.push_back({"A", "Via[0-3]_600:300_um", {10400, 10000}});
            RouterOptions opt;
            opt.edge_clearance_um = 300;
            const InitialSessionStats st = apply_initial_session(b1, ses, opt);
            CHECK(st.vias_loaded == 1);
            CHECK(st.vias_invalid == 1);
            REQUIRE(!st.warnings.empty());
            CHECK_THAT(st.warnings.front(), ContainsSubstring("hole-to-hole"));
        }

        // (b) Even with hole_to_hole_um == 0, overlapping same-net through vias are rejected.
        {
            Board b2 = b;
            SesData ses;
            ses.vias.push_back({"A", "Via[0-3]_600:100_um", {10000, 10000}});
            ses.vias.push_back({"A", "Via[0-3]_600:100_um", {10400, 10000}});
            RouterOptions opt;
            opt.edge_clearance_um = 300;
            opt.hole_to_hole_um = 0.0;
            const InitialSessionStats st = apply_initial_session(b2, ses, opt);
            CHECK(st.vias_loaded == 1);
            CHECK(st.vias_invalid == 1);
            REQUIRE(!st.warnings.empty());
            CHECK_THAT(st.warnings.front(), ContainsSubstring("overlapping vias"));
        }

        // (c) Permitted stacked same-net adjacent micro-vias are accepted; disallowed ones are rejected.
        {
            Board b_ok = b;
            b_ok.via_span_rules.allow_stacked_microvias = true;
            SesData ses;
            ses.vias.push_back({"A", "uVia[0-1]_250:100_um", {12000, 10000}});
            ses.vias.push_back({"A", "uVia[1-2]_250:100_um", {12000, 10000}});
            RouterOptions opt;
            opt.edge_clearance_um = 300;
            const InitialSessionStats st_ok = apply_initial_session(b_ok, ses, opt);
            CHECK(st_ok.vias_loaded == 2);
            CHECK(st_ok.vias_invalid == 0);

            Board b_no = b;
            b_no.via_span_rules.allow_stacked_microvias = false;
            const InitialSessionStats st_no = apply_initial_session(b_no, ses, opt);
            CHECK(st_no.vias_loaded == 1);
            CHECK(st_no.vias_invalid == 1);
            REQUIRE(!st_no.warnings.empty());
            CHECK_THAT(st_no.warnings.front(), ContainsSubstring("stacked micro-vias"));
        }
    }

    // Round 3 Thread 8: --obstacle-zones rejects imported foreign-net wires crossing protected pours
    // (both Board::planes in API and native KiCad zones loaded from --pcb-in BEFORE apply_initial_session()).
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.comps = {{"TP1", "T1", 4000, 8000}, {"TP1", "T2", 20000, 8000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}, {"GND", {}}};
        const std::string dsn_text = krtest::make_dsn(s);

        // API check with Board::planes.
        Board b_api = read_dsn(dsn_text);
        Plane gnd_pour;
        gnd_pour.net = b_api.net_index("GND");
        gnd_pour.layer = 0;  // F.Cu
        gnd_pour.outline = {{9000, 6000}, {15000, 6000}, {15000, 10000}, {9000, 10000}};
        b_api.planes.push_back(gnd_pour);

        SesData ses;
        ses.wires.push_back({"A", "F.Cu", 250.0, {{4000, 8000}, {20000, 8000}}});
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.obstacle_zones = true;
        const InitialSessionStats st_obs = apply_initial_session(b_api, ses, opt);
        CHECK(st_obs.wires_loaded == 0);
        CHECK(st_obs.wires_invalid == 1);
        // Ensure temporary obstacle-zone keepouts are cleaned up from board.keepouts after validation.
        CHECK(b_api.keepouts.empty());

        // CLI check with --pcb-in native KiCad zone + --obstacle-zones + --initial-session.
        const std::string dsn_path = d.file("obs_zone.dsn", dsn_text);
        const std::string pcb_in = d.file(
            "obs_zone.kicad_pcb",
            "(kicad_pcb\n"
            "\t(version 20260206)\n"
            "\t(generator \"pcbnew\")\n"
            "\t(generator_version \"10.0\")\n"
            "\t(general (thickness 1.6))\n"
            "\t(layers\n"
            "\t\t(0 \"F.Cu\" signal)\n"
            "\t\t(2 \"B.Cu\" signal)\n"
            "\t\t(25 \"Edge.Cuts\" user)\n"
            "\t)\n"
            "\t(net 0 \"\")\n"
            "\t(net 1 \"A\")\n"
            "\t(net 2 \"GND\")\n"
            "\t(zone (net 2) (net_name \"GND\") (layer \"F.Cu\")\n"
            "\t\t(polygon (pts (xy 9 -6) (xy 15 -6) (xy 15 -10) (xy 9 -10)))\n"
            "\t)\n"
            ")\n");
        const std::string init_ses = d.file(
            "obs_init.ses",
            "(session \"obs_init.ses\"\n"
            "  (base_design \"obs_zone.dsn\")\n"
            "  (routes (resolution um 10)\n"
            "    (network_out\n"
            "      (net A (wire (path F.Cu 2500 40000 80000 200000 80000)))\n"
            "    )\n"
            "  )\n"
            ")\n");
        const std::string out_ses = d.at("obs_out.ses");
        const CliRun cli = run_cli_capture(
            {"--input", dsn_path, "--output", out_ses, "--pcb-in", pcb_in, "--initial-session", init_ses,
             "--obstacle-zones", "--edge-clearance-um", "300", "--watchdog-s", "0"});
        INFO(cli.err);
        REQUIRE(cli.code == kExitOk);
        CHECK_THAT(cli.err, ContainsSubstring("rejected against current board"));
        // Routed output must avoid the F.Cu zone (either detouring around it or using B.Cu).
        const SesData routed = read_ses_file(out_ses);
        bool straight_through_zone = false;
        for (const auto& w : routed.wires) {
            if (w.layer == "F.Cu" && w.pts.size() == 2 && std::abs(w.pts[0].y - 8000.0) < 10.0 &&
                std::abs(w.pts[1].y - 8000.0) < 10.0) {
                straight_through_zone = true;
            }
        }
        CHECK_FALSE(straight_through_zone);

        // The same wire is legal in the cutout of a larger zone.
        const std::string ring_in = d.file(
            "obs_ring.kicad_pcb",
            "(kicad_pcb (version 20260206) (generator \"pcbnew\") (generator_version \"10.0\")\n"
            "(general (thickness 1.6)) (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
            "(net 0 \"\") (net 1 \"A\") (net 2 \"GND\") (zone (net 2) (net_name \"GND\") (layer \"F.Cu\")\n"
            "(polygon (pts (xy 1 -1) (xy 23 -1) (xy 23 -15) (xy 1 -15)))\n"
            "(polygon (pts (xy 2 -5) (xy 22 -5) (xy 22 -11) (xy 2 -11)))))\n");
        const CliRun ring = run_cli_capture(
            {"--input", dsn_path, "--output", out_ses, "--pcb-in", ring_in, "--initial-session", init_ses,
             "--obstacle-zones", "--edge-clearance-um", "300", "--watchdog-s", "0"});
        INFO(ring.err);
        REQUIRE(ring.code == kExitOk);
        CHECK(ring.err.find("rejected against current board") == std::string::npos);
    }
}

TEST_CASE("router: auto_outer_rollback invalidation, negotiation cancel best_states preservation, and portfolio cancel latching (round 3 threads 2, 3, 11)",
          "[checkpoint][router][portfolio][power_planes]") {
    TempDir d;

    // Round 3 Thread 2: CheckpointWriter::invalidate() clears both best_ and best_finalized_, and a
    // 2-layer --auto-planes rollback invalidates earlier checkpoints on both normal fallback and early stop.
    {
        Board b = read_dsn(krtest::make_dsn(multi_net_board()));
        RouterOptions o;
        o.edge_clearance_um = 300;
        const RouteResult r = route_board(b, o);
        CheckpointWriter w(b, d.path / "inv.ses", "inv.ses", "m.dsn", nullptr, nullptr, /*write_to_disk=*/false);
        CHECK(w.consider(r, score_route_result(r, 0, /*finalized=*/true), "final", 1));
        CHECK(w.has_best());
        CHECK(w.has_best_finalized());
        w.invalidate();
        CHECK_FALSE(w.has_best());
        CHECK_FALSE(w.has_best_finalized());
        CHECK_FALSE(w.best_result().has_value());
        CHECK_FALSE(w.best_finalized_result().has_value());
        CHECK(w.consider(r, score_route_result(r, 0, /*finalized=*/true), "final", 2));
        CHECK(w.has_best());
        CHECK(w.has_best_finalized());

        // Build a 2-layer board with GND + B.Cu keepouts covering >75% of B.Cu so automatic outer
        // B.Cu GND pour triggers auto_outer_rollback (matching test_power_planes.cpp).
        krtest::BoardSpec s;
        s.w = 30000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {{"TP1", "G1", 5000, 9000}, {"TP1", "G2", 25000, 9000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board bp = read_dsn(krtest::make_dsn(s));
        for (const std::vector<Vec2>& poly : std::vector<std::vector<Vec2>>{
                 {{7500, 0}, {22500, 0}, {22500, 18000}, {7500, 18000}},
                 {{0, 0}, {30000, 0}, {30000, 6500}, {0, 6500}},
                 {{0, 11500}, {30000, 11500}, {30000, 18000}, {0, 18000}},
             }) {
            Keepout kb;
            kb.kind = Keepout::Kind::All;
            kb.layer = 1;
            kb.shape = Shape::polygon(poly);
            bp.keepouts.push_back(kb);
        }

        RouterOptions po;
        po.edge_clearance_um = 300;
        po.auto_planes = true;
        po.checkpoint = true;
        po.threads = 1;
        std::vector<std::string> stages;
        po.on_checkpoint = [&](const RouteResult&, const std::string& stage, int) { stages.push_back(stage); };
        const RouteResult pr = route_board(bp, po);
        REQUIRE(pr.power_planes.auto_outer_rollback);
        CHECK(pr.power_planes.zones.empty());
        CHECK(pr.connections_routed == pr.connections);
        CHECK(verify_routes(bp, pr, po).empty());
        CHECK(std::find(stages.begin(), stages.end(), "invalidate") != stages.end());
        CHECK(std::find(stages.begin(), stages.end(), "final") != stages.end());
        // "invalidate" must precede the surviving "final" emission.
        const auto inv_it = std::find(stages.begin(), stages.end(), "invalidate");
        const auto fin_it = std::find(stages.rbegin(), stages.rend(), "final");
        CHECK(inv_it < fin_it.base());

        // Early stop on the same rollback board must also invalidate earlier rejected checkpoints.
        RouterOptions po_stop = po;
        po_stop.cancel = []() { return true; };
        po_stop.cancel_poll_ms = 0;
        CheckpointWriter cw(bp, d.path / "rb_stop.ses", "rb_stop.ses", "bp.dsn", nullptr, nullptr, false);
        bool saw_inv_on_stop = false;
        po_stop.on_checkpoint = [&](const RouteResult& snap, const std::string& stage, int pass) {
            if (stage == "invalidate") {
                saw_inv_on_stop = true;
                cw.invalidate();
                return;
            }
            const int v = static_cast<int>(verify_routes(bp, snap, po_stop).size());
            cw.consider(snap, score_route_result(snap, v, stage == "final"), stage, pass);
        };
        const RouteResult pr_stop = route_board(bp, po_stop);
        CHECK(pr_stop.stopped_early);
        REQUIRE(pr_stop.power_planes.auto_outer_rollback);
        CHECK(saw_inv_on_stop);
        CHECK_FALSE(cw.has_best());
        for (const auto& pz : pr_stop.power_planes.zones) CHECK_FALSE(pz.auto_outer_pour);
    }

    // Round 3 Thread 3: Cancellation mid-pass in negotiation (with --checkpoint OFF) must preserve the
    // completed earlier pass in best_states instead of letting an interrupted pass that cleared nets win.
    {
        // Single-layer crossing board forces pass 1 into conflict so pass 2 definitely runs.
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 18000;
        s.layers = 1;
        s.comps = {{"SMD1", "U1", 4000, 4000},  {"SMD1", "U2", 20000, 14000},
                   {"SMD1", "U3", 4000, 14000}, {"SMD1", "U4", 20000, 4000},
                   {"SMD1", "U5", 4000, 9000},  {"SMD1", "U6", 20000, 9000}};
        s.nets = {{"N0", {"U1-1", "U2-1"}}, {"N1", {"U3-1", "U4-1"}}, {"N2", {"U5-1", "U6-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));

        // First confirm this board takes >= 2 negotiation passes normally.
        RouterOptions base;
        base.edge_clearance_um = 300;
        base.threads = 1;
        base.max_iterations = 20;
        const RouteResult full = route_board(b, base);
        REQUIRE(full.connections == 3);
        REQUIRE(full.iterations >= 2);

        // Cancel mid-way through pass 2 (after pass 1 completes cleanly and pass 2 begins ripping up
        // conflicting nets) with checkpoint OFF so negotiation's internal best_states recovery runs.
        RouterOptions o = base;
        o.checkpoint = false;
        o.verbose = true;
        o.cancel_poll_ms = 0;
        std::atomic<bool> pass1_done{false};
        std::atomic<int> post_pass1_polls{0};
        o.log = [&](const std::string& line) {
            if (line.find("iteration 1:") != std::string::npos) pass1_done.store(true, std::memory_order_relaxed);
        };
        o.cancel = [&]() {
            if (!pass1_done.load(std::memory_order_relaxed)) return false;
            return post_pass1_polls.fetch_add(1, std::memory_order_relaxed) >= 2;
        };
        const RouteResult r = route_board(b, o);
        CHECK(r.stopped_early);
        CHECK(r.connections_routed >= 1);
        CHECK(verify_routes(b, r, o).empty());
    }

    // Round 3 Thread 11: Cooperative cancellation latches in route_board_portfolio() and skips queued
    // attempts while still completing attempt 0 as a baseline result.
    {
        Board b = read_dsn(krtest::make_dsn(multi_net_board()));
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.portfolio = 8;
        o.threads = 1;
        std::atomic<int> cancel_calls{0};
        o.cancel = [&]() {
            cancel_calls.fetch_add(1, std::memory_order_relaxed);
            return true;
        };
        const RouteResult r = route_board(b, o);
        CHECK(r.stopped_early);
        CHECK(r.portfolio.size == 8);
        REQUIRE(r.portfolio.attempts.size() == 1);
        CHECK(r.portfolio.attempts[0].index == 0);
        CHECK(cancel_calls.load() >= 1);
        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("checkpoint: real OS signal delivery, handler restoration, and second-signal immediate exit (round 3 thread 12)",
          "[checkpoint]") {
    reset_stop_state();

    // (a) Real in-process std::raise(SIGINT) and std::raise(SIGTERM) through installed OS handlers,
    // plus verifying ScopedSignalStop restores the prior signal handler cleanly on destruction.
    {
        g_prev_sig_sentinel.store(0, std::memory_order_relaxed);
        auto prev_int = std::signal(SIGINT, test_prev_sig_sentinel);
        auto prev_term = std::signal(SIGTERM, test_prev_sig_sentinel);

        {
            ScopedSignalStop guard;
            CHECK_FALSE(stop_requested());
            CHECK(std::raise(SIGINT) == 0);
            CHECK(stop_requested());
            CHECK(stop_signal_count() == 1);
            CHECK(g_prev_sig_sentinel.load(std::memory_order_relaxed) == 0);
        }

        // Guard exit must reset stop state and restore prior handlers.
        CHECK_FALSE(stop_requested());
        CHECK(stop_signal_count() == 0);
        CHECK(std::raise(SIGINT) == 0);
        CHECK(std::raise(SIGTERM) == 0);
        CHECK(g_prev_sig_sentinel.load(std::memory_order_relaxed) == 2);
        CHECK_FALSE(stop_requested());

        std::signal(SIGINT, prev_int);
        std::signal(SIGTERM, prev_term);
    }

    // (b) Synchronized subprocess test: second real SIGINT invokes std::_Exit(128 + SIGINT).
    const int double_rc = spawn_hidden_test_and_wait("[.signal_child_double_sigint]");
    CHECK(double_rc == 128 + SIGINT);

#ifdef _WIN32
    // (c) Windows console ctrl handler: ignored event returns false, 1st CTRL_C_EVENT latches stop,
    // 2nd CTRL_BREAK_EVENT triggers immediate std::_Exit(130) inside isolated child process.
    const int ctrl_rc = spawn_hidden_test_and_wait("[.signal_child_win_ctrl]");
    CHECK(ctrl_rc == 130);
#else
    // (c) POSIX external signal delivery: parent synchronizes over pipe, sends SIGTERM (cooperative stop),
    // confirms child observes count == 1, then sends SIGINT and confirms immediate _Exit(130).
    int p2c_ready[2] = {-1, -1};
    REQUIRE(::pipe(p2c_ready) == 0);
    const fs::path exe = current_test_exe_path();
    REQUIRE(!exe.empty());
    const pid_t pid = ::fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        ::close(p2c_ready[0]);
        const std::string fd_str = std::to_string(p2c_ready[1]);
        ::setenv("KR_SIG_PIPE_FD", fd_str.c_str(), 1);
        std::string exe_s = exe.string();
        std::string tag_s = "[.signal_child_posix_ext]";
        char* argv[] = {exe_s.data(), tag_s.data(), nullptr};
        ::execv(exe_s.c_str(), argv);
        std::_Exit(127);
    }
    ::close(p2c_ready[1]);
    char byte = 0;
    REQUIRE(::read(p2c_ready[0], &byte, 1) == 1);
    CHECK(byte == 'R');
    REQUIRE(::kill(pid, SIGTERM) == 0);
    REQUIRE(::read(p2c_ready[0], &byte, 1) == 1);
    CHECK(byte == '1');
    REQUIRE(::kill(pid, SIGINT) == 0);
    ::close(p2c_ready[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 128 + SIGINT);
#endif
}

TEST_CASE("signal child: second SIGINT exits immediately", "[.signal_child_double_sigint]") {
    reset_stop_state();
    ScopedSignalStop guard;
    (void)std::raise(SIGINT);
    if (stop_signal_count() != 1) std::_Exit(201);
    (void)std::raise(SIGINT);
    std::_Exit(202);  // unreachable if 2nd signal exits immediately
}

#ifdef _WIN32
TEST_CASE("signal child: Windows console ctrl handler first stop and second immediate exit", "[.signal_child_win_ctrl]") {
    reset_stop_state();
    ScopedSignalStop guard;
    if (kr::detail::invoke_console_ctrl_for_test(CTRL_LOGOFF_EVENT)) std::_Exit(203);
    if (stop_signal_count() != 0) std::_Exit(204);
    if (!kr::detail::invoke_console_ctrl_for_test(CTRL_C_EVENT)) std::_Exit(205);
    if (!stop_requested() || stop_signal_count() != 1) std::_Exit(206);
    (void)kr::detail::invoke_console_ctrl_for_test(CTRL_BREAK_EVENT);
    std::_Exit(207);  // unreachable if 2nd console ctrl event exits immediately
}
#else
TEST_CASE("signal child: POSIX external SIGTERM then SIGINT", "[.signal_child_posix_ext]") {
    reset_stop_state();
    ScopedSignalStop guard;
    const char* fd_env = std::getenv("KR_SIG_PIPE_FD");
    if (!fd_env) std::_Exit(208);
    const int fd = std::atoi(fd_env);
    const char ready = 'R';
    if (::write(fd, &ready, 1) != 1) std::_Exit(209);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!stop_requested() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!stop_requested() || stop_signal_count() != 1) std::_Exit(210);
    const char got1 = '1';
    if (::write(fd, &got1, 1) != 1) std::_Exit(211);
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::_Exit(212);  // unreachable if 2nd external signal exits immediately
}
#endif

TEST_CASE("ses_reader & checkpoint: SesData validation, claimable mask tracking, strict width floor, and clean negotiation checkpoint subset (round 3 threads 15, 16, 18, 20, 21)",
          "[ses_reader][checkpoint][cli]") {
    TempDir d;

    // Thread 15: apply_initial_session() validates all caller-supplied SesData numbers before mutating Board.
    {
        krtest::BoardSpec s;
        s.w = 20000;
        s.h = 12000;
        s.comps = {{"TP1", "T1", 4000, 6000}, {"TP1", "T2", 16000, 6000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        s.wiring = "    (wire (path F.Cu 250 4000 6000 16000 6000) (net A))\n";
        Board b = read_dsn(krtest::make_dsn(s));
        REQUIRE(b.fixed_wires.size() == 1);

        SesData bad_nan_wire;
        bad_nan_wire.wires.push_back({"A", "F.Cu", 250.0, {{std::numeric_limits<double>::quiet_NaN(), 6000}, {16000, 6000}}});
        CHECK_THROWS_AS(apply_initial_session(b, bad_nan_wire), std::invalid_argument);
        CHECK(b.fixed_wires.size() == 1);  // board untouched

        SesData bad_width;
        bad_width.wires.push_back({"A", "F.Cu", -10.0, {{4000, 6000}, {16000, 6000}}});
        CHECK_THROWS_AS(apply_initial_session(b, bad_width), std::invalid_argument);
        CHECK(b.fixed_wires.size() == 1);

        SesData bad_via;
        bad_via.vias.push_back({"A", "Via[0-1]_600:300_um", {1e20, 6000}});
        CHECK_THROWS_AS(apply_initial_session(b, bad_via), std::invalid_argument);
        CHECK(b.fixed_wires.size() == 1);

        SesData bad_ps_dia;
        SesPadstack sp;
        sp.name = "BadDia";
        sp.diameter_um = std::numeric_limits<double>::infinity();
        bad_ps_dia.padstacks.push_back(sp);
        CHECK_THROWS_AS(apply_initial_session(b, bad_ps_dia), std::invalid_argument);
        CHECK(b.fixed_wires.size() == 1);

        SesData bad_ps_drill;
        SesPadstack sp2;
        sp2.name = "BadDrill";
        sp2.diameter_um = 600.0;
        sp2.drill_um = -1.0;
        bad_ps_drill.padstacks.push_back(sp2);
        CHECK_THROWS_AS(apply_initial_session(b, bad_ps_drill), std::invalid_argument);
        CHECK(b.fixed_wires.size() == 1);
    }

    // Thread 16: Claimable unowned solder-mask apertures track ownership during import with face- and
    // via-span-aware contact rules so two foreign nets can never both claim the same aperture.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 21000, 3000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {}}};
        Board b = read_dsn(krtest::make_dsn(s));

        ViaPadstack buried;
        buried.name = "Buried[2-3]_600:300_um";
        buried.diameter = 600.0;
        buried.drill = 300.0;
        buried.kind = ViaKind::Buried;
        buried.layer_from = 2;
        buried.layer_to = 3;
        b.vias.push_back(buried);

        Keepout mask;
        mask.kind = Keepout::Kind::Mask;
        mask.layer = 0;  // F.Cu only
        mask.claimable = true;
        mask.clearance = 0.0;
        mask.via_clearance = 100.0;
        mask.name = "M1";
        mask.shape = Shape::rect(8000, 7000, 16000, 11000);
        b.keepouts.push_back(mask);

        SesData ses;
        // Net A wire on F.Cu claims M1 at y=8000.
        ses.wires.push_back({"A", "F.Cu", 250.0, {{6000, 8000}, {18000, 8000}}});
        // Net B wire on F.Cu at y=10000 is 2000 um from A's copper (well-separated!) but also inside M1 -> REJECT.
        ses.wires.push_back({"B", "F.Cu", 250.0, {{6000, 10000}, {18000, 10000}}});
        // Net B wire on B.Cu (opposite face) at y=10000 does NOT touch F.Cu mask M1 -> ACCEPT.
        ses.wires.push_back({"B", "B.Cu", 250.0, {{6000, 10000}, {18000, 10000}}});
        // Net B buried via [2,3] at (12000, 10000) does NOT touch F.Cu mask M1 -> ACCEPT.
        ses.vias.push_back({"B", "Buried[2-3]_600:300_um", {12000, 10000}});
        // Net B through-via [0,3] at (14000, 10000) touches F.Cu mask M1 -> REJECT.
        ses.vias.push_back({"B", "Via[0-3]_600:300_um", {14000, 10000}});

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.wires_loaded == 2);
        CHECK(st.wires_invalid == 1);
        CHECK(st.vias_loaded == 1);
        CHECK(st.vias_invalid == 1);
        int mask_warns = 0;
        for (const auto& w : st.warnings)
            if (w.find("solder-mask aperture M1 already claimed by net 'A'") != std::string::npos) ++mask_warns;
        CHECK(mask_warns == 2);
    }

    // Thread 18: Hard minimum-width floor uses 1e-9 um epsilon (NOT 0.25 um dedup tolerance),
    // so a 499.8 um wire is rejected against a 500 um --net-width-um floor.
    {
        krtest::BoardSpec s;
        s.w = 22000;
        s.h = 12000;
        s.comps = {{"TP1", "T1", 4000, 6000}, {"TP1", "T2", 18000, 6000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        (void)apply_rule_floors(b, {{RuleFloor::Target::Net, "A", 500.0, 0.0}});

        SesData ses_sub;
        ses_sub.wires.push_back({"A", "F.Cu", 499.8, {{4000, 6000}, {18000, 6000}}});
        const InitialSessionStats st_sub = apply_initial_session(b, ses_sub);
        CHECK(st_sub.wires_loaded == 0);
        CHECK(st_sub.wires_invalid == 1);

        SesData ses_exact;
        ses_exact.wires.push_back({"A", "F.Cu", 500.0, {{4000, 6000}, {18000, 6000}}});
        const InitialSessionStats st_exact = apply_initial_session(b, ses_exact);
        CHECK(st_exact.wires_loaded == 1);
        CHECK(st_exact.wires_invalid == 0);
    }

    // Thread 20: strip_conflicting_nets_for_checkpoint() derives a clean 0-violation subset from a
    // conflicting negotiation snapshot so intermediate routing progress beats an empty prepare checkpoint.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 18000;
        s.layers = 1;
        s.comps = {{"SMD1", "U1", 4000, 4000},  {"SMD1", "U2", 20000, 4000},
                   {"SMD1", "U3", 4000, 10000}, {"SMD1", "U4", 20000, 14000},
                   {"SMD1", "U5", 4000, 14000}, {"SMD1", "U6", 20000, 10000}};
        s.nets = {{"CLEAN", {"U1-1", "U2-1"}}, {"X1", {"U3-1", "U4-1"}}, {"X2", {"U5-1", "U6-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        RouterOptions opt;
        opt.edge_clearance_um = 300;

        RouteResult empty_prep;
        empty_prep.connections = 3;
        empty_prep.nets.resize(3);
        for (auto& nr : empty_prep.nets) nr.connections = 1;

        RouteResult neg_snap = empty_prep;
        neg_snap.nets[0].wires.push_back({0, 250.0, {{4000, 4000}, {20000, 4000}}});
        neg_snap.nets[0].connections_routed = 1;
        neg_snap.nets[1].wires.push_back({0, 250.0, {{4000, 10000}, {20000, 14000}}});
        neg_snap.nets[1].connections_routed = 1;
        neg_snap.nets[2].wires.push_back({0, 250.0, {{4000, 14000}, {20000, 10000}}});
        neg_snap.nets[2].connections_routed = 1;
        neg_snap.connections_routed = 3;
        REQUIRE(!verify_routes(b, neg_snap, opt).empty());

        const int rem_viols = strip_conflicting_nets_for_checkpoint(b, neg_snap, opt);
        CHECK(rem_viols == 0);
        CHECK(neg_snap.connections_routed == 2);  // CLEAN + one of {X1, X2} survived conflict-free
        CHECK(verify_routes(b, neg_snap, opt).empty());

        CheckpointWriter cw(b, d.path / "neg_clean.ses", "neg_clean.ses", "s.dsn", nullptr, nullptr, true);
        CHECK(cw.consider(empty_prep, score_route_result(empty_prep, 0, false), "prepare", 0));
        CHECK(cw.consider(neg_snap, score_route_result(neg_snap, rem_viols, false), "negotiate 1", 1));
        CHECK(cw.writes() == 2);
        CHECK(cw.best_score().routed == 2);
        CHECK(cw.best_score().violations == 0);
    }

    // Thread 21: Default non-checkpointed CLI write path produces valid identical .ses without --checkpoint.
    {
        const std::string dsn_path = d.file("defio.dsn", krtest::make_dsn(multi_net_board()));
        const std::string out_def = d.at("defio_default.ses");
        const std::string out_ckpt = d.at("defio_ckpt.ses");
        const CliRun r1 = run_cli_capture({"--input", dsn_path, "--output", out_def, "--edge-clearance-um", "300",
                                           "--watchdog-s", "0"});
        const CliRun r2 = run_cli_capture({"--input", dsn_path, "--output", out_ckpt, "--edge-clearance-um", "300",
                                           "--checkpoint", "--watchdog-s", "0"});
        REQUIRE(r1.code == kExitOk);
        REQUIRE(r2.code == kExitOk);
        const SesData s1 = read_ses_file(out_def);
        const SesData s2 = read_ses_file(out_ckpt);
        CHECK(s1.wires.size() == s2.wires.size());
        CHECK(s1.vias.size() == s2.vias.size());
    }
}

TEST_CASE("ses_reader: DSN partial-span normalization, microvia stagger query, SES quantization, staged span validation, drill-pair enforcement, and via-in-multilayer-pad (round 4 threads 3, 4, 5, 6, 11, 12)",
          "[ses_reader][checkpoint][cli]") {
    TempDir d;

    // Round 4 Thread 3: DSN padstack with partial top/bot span (kind==Through, layer_from/to==-1)
    // is normalized before reuse in apply_initial_session() AND in CLI --pcb-out.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"TP1", "T1", 4000, 4000}, {"TP1", "T2", 20000, 4000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        s.extra_library =
            "    (padstack \"Blind01_400:200_um\" (shape (circle F.Cu 400)) (shape (circle In1.Cu 400)) (attach off))\n"
            "    (padstack \"Buried12_400:200_um\" (shape (circle In1.Cu 400)) (shape (circle In2.Cu 400)) (attach off))\n";
        s.wiring =
            "    (via \"Blind01_400:200_um\" 10000 10000 (net A))\n"
            "    (via \"Buried12_400:200_um\" 14000 10000 (net A))\n";
        const std::string dsn_text = krtest::make_dsn(s);
        Board b = read_dsn(dsn_text);
        // Verify DSN reader leaves kind==Through and layer_from/to==-1 while storing partial top/bot.
        int blind_idx = -1, buried_idx = -1;
        for (std::size_t i = 0; i < b.vias.size(); ++i) {
            if (b.vias[i].name == "Blind01_400:200_um") blind_idx = static_cast<int>(i);
            if (b.vias[i].name == "Buried12_400:200_um") buried_idx = static_cast<int>(i);
        }
        REQUIRE(blind_idx >= 0);
        REQUIRE(buried_idx >= 0);

        SesData ses;
        ses.vias.push_back({"A", "Blind01_400:200_um", {10000, 10000}});
        ses.vias.push_back({"A", "Buried12_400:200_um", {14000, 10000}});
        const InitialSessionStats st = apply_initial_session(b, ses);
        REQUIRE(st.vias_loaded == 2);
        CHECK(b.vias[static_cast<std::size_t>(blind_idx)].kind == ViaKind::Blind);
        CHECK(b.vias[static_cast<std::size_t>(blind_idx)].layer_from == 0);
        CHECK(b.vias[static_cast<std::size_t>(blind_idx)].layer_to == 1);
        CHECK(b.vias[static_cast<std::size_t>(buried_idx)].kind == ViaKind::Buried);
        CHECK(b.vias[static_cast<std::size_t>(buried_idx)].layer_from == 1);
        CHECK(b.vias[static_cast<std::size_t>(buried_idx)].layer_to == 2);
        CHECK(resolve_via_span(b, b.fixed_vias[0]) == LayerSpan{0, 1});
        CHECK(resolve_via_span(b, b.fixed_vias[1]) == LayerSpan{1, 2});

        // CLI --initial-session + --pcb-out emits blind/buried vias with exact start/end layers.
        const std::string dsn_path = d.file("pspan.dsn", dsn_text);
        const std::string pcb_in = d.file(
            "pspan.kicad_pcb",
            "(kicad_pcb\n"
            "\t(version 20260206)\n"
            "\t(generator \"pcbnew\")\n"
            "\t(generator_version \"10.0\")\n"
            "\t(general (thickness 1.6))\n"
            "\t(layers\n"
            "\t\t(0 \"F.Cu\" signal)\n"
            "\t\t(4 \"In1.Cu\" signal)\n"
            "\t\t(6 \"In2.Cu\" signal)\n"
            "\t\t(2 \"B.Cu\" signal)\n"
            "\t\t(25 \"Edge.Cuts\" user)\n"
            "\t)\n"
            "\t(net 0 \"\")\n"
            "\t(net 1 \"A\")\n"
            ")\n");
        const std::string init_ses = d.file(
            "pspan_init.ses",
            "(session \"pspan_init.ses\"\n"
            "  (base_design \"pspan.dsn\")\n"
            "  (routes (resolution um 10)\n"
            "    (network_out\n"
            "      (net A\n"
            "        (wire (path F.Cu 2500 40000 40000 200000 40000))\n"
            "        (via \"Blind01_400:200_um\" 100000 100000)\n"
            "        (via \"Buried12_400:200_um\" 140000 100000)\n"
            "      )\n"
            "    )\n"
            "  )\n"
            ")\n");
        const std::string pcb_out = d.at("pspan_out.kicad_pcb");
        const CliRun cli = run_cli_capture(
            {"--input", dsn_path, "--output", d.at("pspan_out.ses"), "--initial-session", init_ses,
             "--pcb-in", pcb_in, "--pcb-out", pcb_out, "--edge-clearance-um", "300", "--watchdog-s", "0"});
        INFO(cli.err);
        REQUIRE(cli.code == kExitOk);
        const KiCadPcb out_pcb = read_kicad_pcb_file(pcb_out);
        bool saw_blind = false, saw_buried = false;
        for (const auto& kv : out_pcb.vias) {
            if (std::abs(kv.position_um.x - 10000.0) <= 1.0 && std::abs(kv.position_um.y + 10000.0) <= 1.0) {
                CHECK(kv.via_type == "blind");
                CHECK(kv.start_layer == "F.Cu");
                CHECK(kv.end_layer == "In1.Cu");
                saw_blind = true;
            }
            if (std::abs(kv.position_um.x - 14000.0) <= 1.0 && std::abs(kv.position_um.y + 10000.0) <= 1.0) {
                CHECK(kv.via_type == "blind");  // KiCad encodes both blind and buried as `(via blind ...)`
                CHECK(kv.start_layer == "In1.Cu");
                CHECK(kv.end_layer == "In2.Cu");
                saw_buried = true;
            }
        }
        CHECK(saw_blind);
        CHECK(saw_buried);
    }

    // Round 4 Thread 4: Microvia neighbor query padding includes configured min_stagger_um and
    // stack_alignment_tol_um so large stagger rules never miss an adjacent microvia.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 21000, 3000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        b.via_span_rules.min_stagger_um = 2000.0;

        ViaPadstack u01;
        u01.name = "uVia[0-1]_250:100_um";
        u01.diameter = 250.0;
        u01.drill = 100.0;
        u01.kind = ViaKind::Micro;
        u01.layer_from = 0;
        u01.layer_to = 1;
        b.vias.push_back(u01);

        ViaPadstack u12 = u01;
        u12.name = "uVia[1-2]_250:100_um";
        u12.layer_from = 1;
        u12.layer_to = 2;
        b.vias.push_back(u12);

        SesData ses;
        // 1500 um apart: well beyond ordinary clearance (~450 um), but violates min_stagger_um = 2000 um!
        ses.vias.push_back({"A", "uVia[0-1]_250:100_um", {10000, 10000}});
        ses.vias.push_back({"A", "uVia[1-2]_250:100_um", {11500, 10000}});
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.vias_loaded == 1);
        CHECK(st.vias_invalid == 1);
        REQUIRE(!st.warnings.empty());
        CHECK_THAT(st.warnings.front(), ContainsSubstring("staggered micro-vias too close"));
    }

    // Round 4 Thread 5: Quantize imported copper to the board's SES output resolution (um 10 -> 0.1 um)
    // BEFORE validating clearances so finer-resolution sessions cannot round below DRC on write_ses().
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.clearance = 200;
        s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 21000, 3000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}, {"B", {}}};
        Board b = read_dsn(krtest::make_dsn(s));  // resolution um 10 -> 0.1 um quantum

        // Pre-quantization gap = (6450.14 - 125.0255) - (6000.051 + 125.0255) = 200.038 um >= 200.0 um.
        // Post-quantization (0.1 um): A at y=6000.1, w=250.1 (top 6125.15); B at y=6450.1, w=250.1 (bot 6325.05)
        // -> gap = 199.90 um < 200.0 um -> MUST BE REJECTED!
        SesData ses;
        ses.wires.push_back({"A", "F.Cu", 250.051, {{6000, 6000.051}, {18000, 6000.051}}});
        ses.wires.push_back({"B", "F.Cu", 250.051, {{6000, 6450.14}, {18000, 6450.14}}});
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.wires_loaded == 1);
        CHECK(st.wires_invalid == 1);
        REQUIRE(!st.warnings.empty());
        CHECK_THAT(st.warnings.front(), ContainsSubstring("inter-import copper clearance violation"));
    }

    // Round 4 Thread 6: Staged validate_via_span_rules() catches 3-deep stacked microvias when
    // max_stacked_microvias == 2 and rejects the 3rd via before committing it as fixed copper.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 21000, 3000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        b.via_span_rules.allow_stacked_microvias = true;
        b.via_span_rules.max_stacked_microvias = 2;

        for (int l = 0; l < 3; ++l) {
            ViaPadstack uv;
            uv.name = "uVia[" + std::to_string(l) + "-" + std::to_string(l + 1) + "]_250:100_um";
            uv.diameter = 250.0;
            uv.drill = 100.0;
            uv.kind = ViaKind::Micro;
            uv.layer_from = l;
            uv.layer_to = l + 1;
            b.vias.push_back(uv);
        }

        SesData ses;
        ses.vias.push_back({"A", "uVia[0-1]_250:100_um", {12000, 10000}});
        ses.vias.push_back({"A", "uVia[1-2]_250:100_um", {12000, 10000}});
        ses.vias.push_back({"A", "uVia[2-3]_250:100_um", {12000, 10000}});  // 3-deep stack exceeds limit 2
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.vias_loaded == 2);
        CHECK(st.vias_invalid == 1);
        CHECK(b.fixed_vias.size() == 2);
        CHECK(validate_via_span_rules(b).empty());
        REQUIRE(!st.warnings.empty());
        CHECK_THAT(st.warnings.front(), ContainsSubstring("rejected against board rules"));
    }

    // Round 4 Thread 11: Non-empty ViaSpanRules::drill_pairs only acts as a whitelist when
    // enforce_drill_pairs == true (matching validate_via_span_rules()).
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"TP1", "T1", 3000, 3000}, {"TP1", "T2", 21000, 3000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        Board b_open = read_dsn(krtest::make_dsn(s));
        DrillPairRule dp;
        dp.kind = ViaKind::Micro;
        dp.layer_from = 0;
        dp.layer_to = 1;
        b_open.via_span_rules.drill_pairs.push_back(dp);
        b_open.via_span_rules.enforce_drill_pairs = false;

        Board b_strict = b_open;
        b_strict.via_span_rules.enforce_drill_pairs = true;

        SesData ses;
        ses.vias.push_back({"A", "Via[0-3]_600:300_um", {12000, 10000}});

        const InitialSessionStats st_open = apply_initial_session(b_open, ses);
        CHECK(st_open.vias_loaded == 1);
        CHECK(st_open.vias_invalid == 0);

        const InitialSessionStats st_strict = apply_initial_session(b_strict, ses);
        CHECK(st_strict.vias_loaded == 0);
        CHECK(st_strict.vias_invalid == 1);
    }

    // Round 4 Thread 12: Static import validation honors explicit via-in-pad policy for multilayer pads
    // while still enforcing hole-to-hole spacing against the pad's drill hole.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.comps = {{"TP1", "T1", 8000, 8000}, {"TP1", "T2", 18000, 8000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        // TP1 is a 1600 um diameter multilayer pad (radius 800 um) at (8000, 8000); give it a 300 um drill hole.
        PadClearance pc;
        pc.net = 0;
        pc.holes.push_back(Shape::circle({8000, 8000}, 150.0));
        b.pad_clearances.push_back(pc);
        b.via_span_rules.via_in_pad.enforce = true;
        b.via_span_rules.via_in_pad.allow_global = true;
        b.via_span_rules.via_in_pad.allow_through_hole_pad = true;
        b.via_span_rules.via_in_pad.cap_mode = ViaInPadCapMode::Any;

        // Place a 400:200 via touching the multilayer pad's copper at (8750, 8000) (750 um from pad center:
        // copper touches pad since 750 < 800 + 200, while hole edge distance = 750 - 150 - 100 = 500 um).
        ViaPadstack vsmall = b.vias[0];
        vsmall.name = "Via[0-1]_400:200_um";
        vsmall.diameter = 400.0;
        vsmall.drill = 200.0;
        b.vias.push_back(vsmall);

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        opt.hole_to_hole_um = 400.0;  // 500 um hole gap >= 400 um -> legal!

        Board b_ok = b;
        SesData ses_ok;
        ses_ok.vias.push_back({"A", "Via[0-1]_400:200_um", {8750, 8000}});
        const InitialSessionStats st_ok = apply_initial_session(b_ok, ses_ok, opt);
        CHECK(st_ok.vias_loaded == 1);
        CHECK(st_ok.vias_invalid == 0);

        // Same via moved to (8400, 8000) -> hole gap = 400 - 150 - 100 = 150 um < 400 um -> STILL REJECTED!
        Board b_hole = b;
        SesData ses_hole;
        ses_hole.vias.push_back({"A", "Via[0-1]_400:200_um", {8400, 8000}});
        const InitialSessionStats st_hole = apply_initial_session(b_hole, ses_hole, opt);
        CHECK(st_hole.vias_loaded == 0);
        CHECK(st_hole.vias_invalid == 1);
        REQUIRE(!st_hole.warnings.empty());
        CHECK_THAT(st_hole.warnings.front(), ContainsSubstring("via hole too close to pad hole"));
    }

    // Round 4 Thread 14: Span-aware StaticChecker emits per-layer obstacles for partial-span fixed
    // vias so a valid B.Cu session wire directly over a retained netless [0, 1] blind via is accepted,
    // while an F.Cu wire touching that blind via is still rejected.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"TP1", "T1", 4000, 8000}, {"TP1", "T2", 20000, 8000}};
        s.nets = {{"A", {"T1-1", "T2-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));

        ViaPadstack blind;
        blind.name = "Blind[0-1]_400:200_um";
        blind.diameter = 400.0;
        blind.drill = 200.0;
        blind.kind = ViaKind::Blind;
        blind.top = 0;
        blind.bot = 1;
        blind.layer_from = 0;
        blind.layer_to = 1;
        const int blind_ps = static_cast<int>(b.vias.size());
        b.vias.push_back(blind);

        // Retained netless (net = -1) blind via spanning ONLY [0, 1] at (12000, 8000).
        FixedVia fv;
        fv.net = -1;
        fv.padstack = blind_ps;
        fv.pos = {12000, 8000};
        fv.kind = ViaKind::Blind;
        fv.layer_from = 0;
        fv.layer_to = 1;
        b.fixed_vias.push_back(fv);

        SesData ses;
        // Valid B.Cu (layer 3) wire passing right over the [0, 1] blind via -> MUST BE ACCEPTED!
        ses.wires.push_back({"A", "B.Cu", 250.0, {{4000, 8000}, {20000, 8000}}});
        // Conflicting F.Cu (layer 0) wire passing right over the [0, 1] blind via -> MUST BE REJECTED!
        ses.wires.push_back({"A", "F.Cu", 250.0, {{4000, 8000}, {20000, 8000}}});

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const InitialSessionStats st = apply_initial_session(b, ses, opt);
        CHECK(st.wires_loaded == 1);
        CHECK(st.wires_invalid == 1);
        REQUIRE(b.fixed_wires.size() == 1);
        CHECK(b.fixed_wires[0].layer == 3);  // B.Cu wire accepted
        CHECK(b.fixed_vias.size() == 1);     // netless blind via retained
    }

    // Round 4 Thread 13: Ordinary cooperative cancellation (opt.cancel without --checkpoint,
    // --time-limit, --wide-batch, or --live) tracks best_states across completed passes and
    // restores an earlier better completed pass when a later pass stops with worse conflicts/routing.
    {
        krtest::BoardSpec s;
        s.w = 24000;
        s.h = 18000;
        s.layers = 1;
        s.comps = {{"SMD1", "U1", 4000, 4000},  {"SMD1", "U2", 20000, 14000},
                   {"SMD1", "U3", 4000, 14000}, {"SMD1", "U4", 20000, 4000},
                   {"SMD1", "U5", 4000, 9000},  {"SMD1", "U6", 20000, 9000}};
        s.nets = {{"N0", {"U1-1", "U2-1"}}, {"N1", {"U3-1", "U4-1"}}, {"N2", {"U5-1", "U6-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));

        RouterOptions o;
        o.edge_clearance_um = 300;
        o.threads = 1;
        o.max_iterations = 20;
        o.checkpoint = false;
        o.verbose = true;
        o.cancel_poll_ms = 0;
        std::atomic<bool> saw_iter2{false};
        o.log = [&](const std::string& line) {
            if (line.find("iteration 2:") != std::string::npos) saw_iter2.store(true, std::memory_order_relaxed);
        };
        o.cancel = [&]() { return saw_iter2.load(std::memory_order_relaxed); };
        const RouteResult r = route_board(b, o);
        CHECK(r.stopped_early);
        CHECK(r.connections_routed >= 1);
        CHECK(verify_routes(b, r, o).empty());
    }
}

TEST_CASE("checkpoint & portfolio: plane-safe restore, portfolio invalidate forwarding, batched conflict peeling, disk invalidation, and Windows shutdown wait (round 4 threads 1, 2, 7, 8, 9, 10)",
          "[checkpoint][portfolio][power_planes][cli]") {
    TempDir d;

    // Round 4 Thread 1: With --auto-planes active, a stopped power-plane result retains its planned
    // zones and is never replaced by an earlier unfinalized checkpoint lacking planned zones.
    {
        krtest::BoardSpec s;
        s.w = 26000;
        s.h = 18000;
        s.layers = 4;
        s.comps = {{"TP1", "G1", 4000, 4000}, {"TP1", "G2", 22000, 4000},
                   {"TP1", "S1", 4000, 14000}, {"TP1", "S2", 22000, 14000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {"S1-1", "S2-1"}}};
        const std::string dsn_path = d.file("pp_stop.dsn", krtest::make_dsn(s));
        const std::string rep_path = d.at("pp_stop.json");
        const std::string ses_path = d.at("pp_stop.ses");

        reset_stop_state();
        request_stop();
        const CliRun cli = run_cli_capture(
            {"--input", dsn_path, "--output", ses_path, "--report", rep_path, "--edge-clearance-um", "300",
             "--auto-planes", "--checkpoint", "--watchdog-s", "0"});
        reset_stop_state();
        INFO(cli.err);
        CHECK((cli.code == kExitOk || cli.code == kExitPartial));
        const std::string rep_json = read_file(rep_path);
        CHECK_THAT(rep_json, ContainsSubstring("\"power_planes\":"));
        CHECK_THAT(rep_json, ContainsSubstring("\"zones\": ["));
        CHECK(cli.err.find("kept better earlier checkpoint from") == std::string::npos);
    }

    // Round 4 Thread 2: --portfolio --auto-planes --checkpoint forwards unprefixed "invalidate"
    // so rejected 2-layer auto-plane attempts clear CheckpointWriter.
    {
        krtest::BoardSpec s;
        s.w = 30000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {{"TP1", "G1", 5000, 9000}, {"TP1", "G2", 25000, 9000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board bp = read_dsn(krtest::make_dsn(s));
        for (const std::vector<Vec2>& poly : std::vector<std::vector<Vec2>>{
                 {{7500, 0}, {22500, 0}, {22500, 18000}, {7500, 18000}},
                 {{0, 0}, {30000, 0}, {30000, 6500}, {0, 6500}},
                 {{0, 11500}, {30000, 11500}, {30000, 18000}, {0, 18000}},
             }) {
            Keepout kb;
            kb.kind = Keepout::Kind::All;
            kb.layer = 1;
            kb.shape = Shape::polygon(poly);
            bp.keepouts.push_back(kb);
        }

        RouterOptions po;
        po.edge_clearance_um = 300;
        po.auto_planes = true;
        po.checkpoint = true;
        po.portfolio = 2;
        po.threads = 1;
        std::vector<std::string> stages;
        po.on_checkpoint = [&](const RouteResult&, const std::string& stage, int) { stages.push_back(stage); };
        const RouteResult pr = route_board(bp, po);
        REQUIRE(pr.power_planes.auto_outer_rollback);
        CHECK(std::find(stages.begin(), stages.end(), "invalidate") != stages.end());
        CHECK(std::find(stages.begin(), stages.end(), "portfolio:baseline/invalidate") == stages.end());
    }

    // Round 4 Thread 8: Batched deterministic peeling in strip_conflicting_nets_for_checkpoint()
    // resolves 12 independent crossing pairs (24 conflicting nets + 2 clean nets) + 3-way mask claim cleanly.
    {
        krtest::BoardSpec s;
        s.w = 60000;
        s.h = 40000;
        s.layers = 1;
        constexpr int kPairs = 12;
        int comp_id = 1;
        auto add_net = [&](const std::string& name, double x0, double y0, double x1, double y1) {
            const std::string r1 = "U" + std::to_string(comp_id++);
            const std::string r2 = "U" + std::to_string(comp_id++);
            s.comps.push_back({"SMD1", r1, x0, y0});
            s.comps.push_back({"SMD1", r2, x1, y1});
            s.nets.push_back({name, {r1 + "-1", r2 + "-1"}});
        };
        for (int p = 0; p < kPairs; ++p) {
            const double bx = 4000.0 + (p % 6) * 9000.0;
            const double by = 4000.0 + (p / 6) * 12000.0;
            add_net("P" + std::to_string(p) + "A", bx, by, bx + 5000.0, by + 5000.0);
            add_net("P" + std::to_string(p) + "B", bx, by + 5000.0, bx + 5000.0, by);
        }
        add_net("CLEAN1", 4000, 30000, 20000, 30000);
        add_net("CLEAN2", 4000, 34000, 20000, 34000);

        Board b = read_dsn(krtest::make_dsn(s));
        RouteResult snap;
        snap.nets.resize(b.nets.size());
        snap.connections = static_cast<int>(b.nets.size());
        for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
            const Vec2 p0 = b.pads[static_cast<std::size_t>(b.nets[ni].pads[0])].pos;
            const Vec2 p1 = b.pads[static_cast<std::size_t>(b.nets[ni].pads[1])].pos;
            snap.nets[ni].connections = 1;
            snap.nets[ni].connections_routed = 1;
            snap.nets[ni].wires.push_back({0, 250.0, {p0, p1}});
        }
        snap.connections_routed = snap.connections;

        RouterOptions opt;
        opt.edge_clearance_um = 300;
        REQUIRE(verify_routes(b, snap, opt).size() >= kPairs);
        const int rem = strip_conflicting_nets_for_checkpoint(b, snap, opt);
        CHECK(rem == 0);
        CHECK(snap.connections_routed == kPairs + 2);  // 1 surviving net per crossing pair + 2 clean nets
        CHECK(verify_routes(b, snap, opt).empty());
    }

    // Round 4 Thread 9 & Thread 10:
    // - Thread 9: CheckpointWriter::invalidate() removes the on-disk checkpoint it wrote, while
    //   leaving a pre-existing unrelated file untouched if this writer never wrote to disk.
    // - Thread 10: Without power-plane/current-sizing finalization, a higher-scoring verified
    //   intermediate checkpoint beats a worse finalized result (no regression on normal completion).
    {
        Board b = read_dsn(krtest::make_dsn(multi_net_board()));
        RouterOptions opt;
        opt.edge_clearance_um = 300;
        const RouteResult good = route_board(b, opt);
        RouteResult worse = good;
        worse.nets[0].wires.clear();
        worse.nets[0].vias.clear();
        worse.nets[0].connections_routed = 0;
        --worse.connections_routed;

        // Thread 9(a): writer owns written file -> invalidate() removes it from disk.
        const fs::path owned = d.path / "owned_ckpt.ses";
        CheckpointWriter w_own(b, owned, "owned_ckpt.ses", "m.dsn", nullptr, nullptr, /*write_to_disk=*/true);
        REQUIRE(w_own.consider(good, score_route_result(good, 0, false), "negotiate 1", 1));
        REQUIRE(fs::exists(owned));
        w_own.invalidate();
        CHECK_FALSE(w_own.has_best());
        CHECK_FALSE(fs::exists(owned));

        // Thread 9(b): pre-existing file never written by this writer -> invalidate() leaves it intact.
        const fs::path pre = d.path / "preexisting.ses";
        {
            std::ofstream(pre, std::ios::binary) << "KEEP_ME";
        }
        CheckpointWriter w_pre(b, pre, "preexisting.ses", "m.dsn", nullptr, nullptr, /*write_to_disk=*/true);
        w_pre.invalidate();
        CHECK(fs::exists(pre));
        CHECK(read_file(pre.string()) == "KEEP_ME");

        // Thread 10: verified intermediate candidate strictly beats worse final score.
        const fs::path best_p = d.path / "best_non_plane.ses";
        CheckpointWriter w_best(b, best_p, "best_non_plane.ses", "m.dsn", nullptr, nullptr, /*write_to_disk=*/false);
        CHECK(w_best.consider(good, score_route_result(good, 0, /*finalized=*/false), "cleanup", 0));
        const CheckpointScore worse_final = score_route_result(worse, 0, /*finalized=*/true);
        CHECK(checkpoint_better(w_best.best_score(), worse_final));
    }

#ifdef _WIN32
    // Round 4 Thread 7: Windows CTRL_CLOSE_EVENT waits for notify_stop_flushed() before returning,
    // and CTRL_SHUTDOWN_EVENT returns cleanly when the bounded wait window expires.
    {
        reset_stop_state();
        kr::detail::set_shutdown_wait_ms_for_test(2000);
        {
            ScopedSignalStop guard;
            std::atomic<bool> handler_done{false};
            std::atomic<bool> handler_rc{false};
            std::thread ctrl_thread([&]() {
                handler_rc.store(kr::detail::invoke_console_ctrl_for_test(CTRL_CLOSE_EVENT), std::memory_order_relaxed);
                handler_done.store(true, std::memory_order_release);
            });
            const auto t_wait = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!stop_requested() && std::chrono::steady_clock::now() < t_wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            REQUIRE(stop_requested());
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            CHECK_FALSE(handler_done.load(std::memory_order_acquire));
            const auto t_wake = std::chrono::steady_clock::now();
            notify_stop_flushed();
            ctrl_thread.join();
            const auto wake_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_wake).count();
            CHECK(handler_rc.load(std::memory_order_relaxed));
            CHECK(handler_done.load(std::memory_order_acquire));
            CHECK(wake_ms < 1000);
        }

        // Bounded timeout path on CTRL_SHUTDOWN_EVENT without explicit flush notification.
        reset_stop_state();
        kr::detail::set_shutdown_wait_ms_for_test(30);
        {
            ScopedSignalStop guard;
            const auto t0 = std::chrono::steady_clock::now();
            CHECK(kr::detail::invoke_console_ctrl_for_test(CTRL_SHUTDOWN_EVENT));
            const auto elapsed_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            CHECK(stop_requested());
            CHECK(elapsed_ms >= 15);
            CHECK(elapsed_ms < 1000);
        }
        kr::detail::set_shutdown_wait_ms_for_test(4000);
        reset_stop_state();
    }
#endif
}
