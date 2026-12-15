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
    extra.padstacks.push_back({"Via[0-1]_500:250_um", 500.0, 250.0, {"signal"}});
    extra.padstacks.push_back({"Via[0-1]_550:250_um", 550.0, 250.0, {"UNKNOWN_L"}});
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
    REQUIRE(!calls1.empty());
    CHECK(calls1 == calls4);
    CHECK(calls1.front().first == "portfolio:baseline");
    CHECK(calls1.front().second == 1);
    for (std::size_t i = 0; i < calls1.size(); ++i) {
        CHECK_THAT(calls1[i].first, ContainsSubstring("portfolio:"));
        if (i > 0) CHECK(calls1[i].second > calls1[i - 1].second);
    }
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

    // Thread 19: Slow checkpoint callback must NOT be charged to the next phase's PhaseProfile::seconds.
    {
        Board b = read_dsn(krtest::make_dsn(multi_net_board()));
        RouterOptions o;
        o.edge_clearance_um = 300;
        o.checkpoint = true;
        o.watchdog_s = 0.0;
        bool slept = false;
        o.on_checkpoint = [&](const RouteResult&, const std::string& stage, int) {
            if (!slept && stage == "negotiate 1") {
                slept = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
        };
        const RouteResult r = route_board(b, o);
        REQUIRE(slept);
        // Find the phase immediately after "negotiate 1" and confirm it wasn't billed the 40 ms sleep.
        for (std::size_t i = 0; i + 1 < r.phases.size(); ++i) {
            if (r.phases[i].name == "negotiate 1") {
                CHECK(r.phases[i + 1].seconds < 0.035);
                break;
            }
        }
    }

    // Thread 16 & 18: Mid-pass watchdog commit tracking + per-pass repair/second-chance checkpoints.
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
        CHECK(stages.back() == "verify");
        // If watchdog fired during the run, verify formatting is always well-formed.
        for (const auto& line : wd_lines) CHECK_THAT(line, ContainsSubstring("watchdog: stage="));
    }
}
