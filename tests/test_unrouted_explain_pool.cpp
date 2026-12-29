// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/unrouted_explain_pool.hpp"
#include "route_checks.hpp"

namespace {

using namespace kr;
namespace fs = std::filesystem;

// Only one track fits through the gap. Z keeps a branch on the left.
// The order Z, M, A detects a merge by name instead of board index.
krtest::BoardSpec bottleneck() {
    krtest::BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 150;
    s.comps = {{"SMD1", "L1", 3000, 3200}, {"SMD1", "R1", 17000, 3200},
               {"SMD1", "L2", 3000, 5000}, {"SMD1", "R2", 17000, 5000},
               {"SMD1", "L3", 3000, 6800}, {"SMD1", "R3", 17000, 6800},
               {"SMD1", "T1", 5000, 3200}, {"SMD1", "T3", 5000, 6800}};
    s.nets = {{"Z", {"L1-1", "T1-1", "R1-1"}}, {"M", {"L2-1", "R2-1"}}, {"A", {"L3-1", "T3-1", "R3-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  9000 0 11000 0 11000 4700 9000 4700))\n"
        "    (keepout \"\" (polygon F.Cu 0  9000 5300 11000 5300 11000 10000 9000 10000))\n";
    return s;
}

struct Files {
    fs::path dir = fs::temp_directory_path() / ("kr_explain_pool_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    Files() { REQUIRE(fs::create_directory(dir)); }
    ~Files() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string read(const char* name) const {
        std::ifstream in(dir / name, std::ios::binary);
        REQUIRE(in.good());
        std::ostringstream bytes;
        bytes << in.rdbuf();
        return bytes.str();
    }
};

struct Report {
    std::string text, json, session;
};

Report run_report(const Files& files, int threads, int batch) {
    std::ostringstream out, err;
    const int code = run_cli({"--input", (files.dir / "board.dsn").string(), "--output", (files.dir / "out.ses").string(),
                              "--grid-um", "200", "--edge-clearance-um", "300", "--explain-unrouted",
                              "--threads", std::to_string(threads), "--max-iterations", "3", "--repair-rounds", "0",
                              "--batch-size", std::to_string(batch), "--report", (files.dir / "report.json").string()},
                             out, err);
    INFO(err.str());
    REQUIRE(code == kExitPartial);
    const auto text = err.str();
    const auto json = files.read("report.json");
    const auto start = text.find("unrouted connections, explained:");
    const auto first = json.find("\"unrouted_details\":");
    const auto last = json.find("\"connections_not_attempted\":", first);
    REQUIRE(start != std::string::npos);
    REQUIRE(first != std::string::npos);
    REQUIRE(last != std::string::npos);
    return {text.substr(start), json.substr(first, last - first), files.read("out.ses")};
}

TEST_CASE("explain pool preserves the sequential CLI bytes for two nets with one blocker", "[router][explain][explain_pool]") {
    Files files;
    std::ofstream(files.dir / "board.dsn") << krtest::make_dsn(bottleneck());
    const auto serial = run_report(files, 1, 1);
    // Explanation bytes from the sequential router at 1d68ffd95, excluding phase timers.
    const auto text_hash = input_sha256(serial.text);
    const auto json_hash = input_sha256(serial.json);
    CHECK(text_hash == "f85d3b685360788ede4a3e83e1d1ccd43b3f0335ab2c021a44a0ddac07da7daf");
    CHECK(json_hash == "9075a84986cdda951ecf9dc81dd197902a850742e849cc92a74838b066097789");
    const auto blocker = serial.text.find("blockers: A (");
    REQUIRE(blocker != std::string::npos);
    REQUIRE(serial.text.find("blockers: A (", blocker + 1) != std::string::npos);
    for (int threads : {1, 4, 16}) {
        for (int repeat = 0; repeat < 2; ++repeat) {
            CAPTURE(threads, repeat);
            const auto pooled = run_report(files, threads, 32);
            CHECK(pooled.text == serial.text);
            CHECK(pooled.json == serial.json);
            CHECK(input_sha256(pooled.text) == text_hash);
            CHECK(input_sha256(pooled.json) == json_hash);
            CHECK(pooled.session == serial.session);
        }
    }
}

RouteResult explain(const Board& board, int threads, int batch) {
    RouterOptions o;
    o.threads = threads;
    o.batch_size = batch;
    o.grid_um = 200;
    o.edge_clearance_um = 300;
    o.max_iterations = 3;
    o.repair_rounds = 0;
    o.self_check = true;
    o.explain_unrouted = true;
    o.heuristic_trigger = 0;  // initialize and reuse terminal squares even on these small boards
    o.force_paged_scratch = threads > 1;
    o.pool_shuffle = 211;
    auto r = route_board(board, o);
    REQUIRE(verify_routes(board, r, o).empty());
    CHECK(r.work.self_check.failures() == 0);
    for (std::size_t i = 0; i < r.nets.size(); ++i)
        if (r.nets[i].complete()) CHECK(krtest::copper_connected(board, r, static_cast<int>(i)));
    return r;
}

const PhaseProfile& explain_phase(const RouteResult& result) {
    const auto it = std::find_if(result.phases.begin(), result.phases.end(),
                                 [](const PhaseProfile& p) { return p.name == "explain"; });
    REQUIRE(it != result.phases.end());
    return *it;
}

TEST_CASE("explain pool uses one task per open net and skips complete boards", "[router][explain][explain_pool]") {
    auto s = bottleneck();
    SECTION("partial copper and shared blocker") {
        const auto board = read_dsn(krtest::make_dsn(s));
        const auto serial = explain(board, 1, 1);
        CHECK(explain_phase(serial).pool_tasks == 0);
        const auto r = explain(board, 4, 32);
        const auto& phase = explain_phase(r);
        CHECK(phase.pool_tasks == 2);
        CHECK(phase.parallel_expansions > 0);
        CHECK(phase.expansions == explain_phase(serial).expansions);
        REQUIRE(r.nets[0].connections_routed == 1);
        for (int n : {0, 1}) {
            REQUIRE(r.nets[n].explain.size() == 1);
            const auto& e = r.nets[n].explain.front();
            REQUIRE(e.blockers.size() == 1);
            CHECK(e.blockers.front().net == "A");
            CHECK(e.reverse_cells > 0);
            CHECK(e.scoped_core == serial.nets.at(n).explain.at(0).scoped_core);
        }
    }
    SECTION("no open pads") {
        s.extra_structure.clear();
        const auto r = explain(read_dsn(krtest::make_dsn(s)), 4, 32);
        REQUIRE(r.connections == r.connections_routed);
        CHECK(explain_phase(r).pool_tasks == 0);
        for (const auto& net : r.nets) CHECK(net.explain.empty());
    }
}

krtest::BoardSpec isolated_pads() {
    // Two walls leave two pads open per net. The final batch has only one net.
    krtest::BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.w = 12000;
    s.h = 28000;
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  3600 0 4400 0 4400 28000 3600 28000))\n"
        "    (keepout \"\" (polygon F.Cu 0  7600 0 8400 0 8400 28000 7600 28000))\n";
    for (int i = 0; i < 17; ++i) {
        const auto id = std::to_string(16 - i);
        const double y = 1200 + i * 1600;
        s.comps.push_back({"SMD1", "L" + id, 1600, y});
        s.comps.push_back({"SMD1", "M" + id, 6000, y});
        s.comps.push_back({"SMD1", "R" + id, 10400, y});
        s.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1", "M" + id + "-1"}});
    }
    return s;
}

TEST_CASE("explain pool keeps bare-board proofs in order across batches", "[router][explain][explain_pool]") {
    const auto board = read_dsn(krtest::make_dsn(isolated_pads()));
    const auto serial = explain(board, 1, 1);
    for (int threads : {1, 4, 16}) {
        CAPTURE(threads);
        const auto r = explain(board, threads, 16);
        CHECK(explain_phase(r).pool_tasks == 17);
        CHECK(explain_phase(r).batches == 2);
        CHECK(explain_phase(r).expansions == explain_phase(serial).expansions);
        REQUIRE(r.nets.size() == 17);
        for (std::size_t i = 0; i < r.nets.size(); ++i) {
            REQUIRE(r.nets[i].explain.size() == 2);
            for (std::size_t pad = 0; pad < 2; ++pad) {
                const auto& e = r.nets[i].explain[pad];
                const auto& ref = serial.nets.at(i).explain.at(pad);
                CHECK(e.pad == ref.pad);
                CHECK(e.scoped_core.bare_board_proven);
                CHECK(e.scoped_core == ref.scoped_core);
            }
        }
    }
}

TEST_CASE("explain pool preserves pad order when workers take another net", "[router][explain][explain_pool]") {
    Files files;
    std::ofstream(files.dir / "board.dsn") << krtest::make_dsn(isolated_pads());
    const auto serial = run_report(files, 1, 1);
    REQUIRE(std::count(serial.text.begin(), serial.text.end(), '\n') == 35);
    for (int threads : {1, 4, 16}) {
        CAPTURE(threads);
        const auto pooled = run_report(files, threads, 16);
        CHECK(pooled.text == serial.text);
        CHECK(pooled.json == serial.json);
        CHECK(pooled.session == serial.session);
    }
}

TEST_CASE("explain batches keep equal dimensions together in search order", "[explain_pool]") {
    CHECK(group_explain_windows({}).empty());
    const std::vector<ExplainWindow> windows{{8, 4, 2}, {4, 8, 2}, {8, 4, 1}, {8, 4, 2}, {4, 8, 2}, {8, 5, 2}};
    const std::vector<ExplainBatch> expected{{{4, 8, 2}, {1, 4}}, {{8, 4, 1}, {2}},
                                             {{8, 4, 2}, {0, 3}}, {{8, 5, 2}, {5}}};
    CHECK(group_explain_windows(windows) == expected);
    CHECK(group_explain_windows(windows) == expected);
}

}  // namespace
