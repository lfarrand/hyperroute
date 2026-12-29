// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

#include "fixtures.hpp"
#include "kr/gui_options.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/estimate.hpp"
#include "kr/router.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

namespace {

kr::Board sample() {
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 15000, 5000}};
    spec.nets = {{"track", {"A-1", "B-1"}}};
    return kr::read_dsn(krtest::make_dsn(spec));
}

struct Comma : std::numpunct<char> {
    char do_decimal_point() const override { return ','; }
};

}  // namespace

TEST_CASE("Estimate uses the routing grid and does not change the input", "[estimate]") {
    const auto board = sample();
    kr::RouterOptions options;
    options.threads = 16;
    for (const double pitch : {0.0, 127.0}) {
        options.grid_um = pitch;
        const auto e = kr::estimate_route_resources(board, options);
        const auto route = kr::route_board(board, options);
        REQUIRE(krtest::copper_connected(board, route, 0));
        REQUIRE(kr::verify_routes(board, route, options).empty());
        REQUIRE(e.connections == 1);
        REQUIRE(e.connections == route.connections);
        REQUIRE(e.cols == route.grid_nx);
        REQUIRE(e.rows == route.grid_ny);
        REQUIRE(e.grid_um == route.grid_um);
        REQUIRE(e.layers == 2);
        REQUIRE(e.cells == 2LL * e.cols * e.rows);
        // No coarse corridor on this grid. The flat context holds one
        // 16-byte node per layer cell and one 8-byte site per column and row.
        REQUIRE(e.storage.scratch_bytes == 16ULL * e.cells + 8ULL * e.cols * e.rows);
        REQUIRE(e.seconds.low > 0);
        REQUIRE(e.seconds.low < e.seconds.point);
        REQUIRE(e.seconds.point < e.seconds.high);
        REQUIRE(e.peak_mib.low > 0);
        REQUIRE(e.peak_mib.low < e.peak_mib.point);
        REQUIRE(e.peak_mib.point < e.peak_mib.high);
        REQUIRE(kr::estimate_json(e) == kr::estimate_json(kr::estimate_route_resources(board, options)));
    }
}

TEST_CASE("Estimate recognizes the StudyPC defaults and checks the time fit", "[estimate]") {
    auto board = sample();
    board.boundaries = {{{0, 0}, {40000, 0}, {40000, 40000}, {0, 40000}}};
    kr::RouterOptions options;
    const auto e = kr::estimate_route_resources(board, options);
    REQUIRE_FALSE(e.out_of_domain);
    REQUIRE_FALSE(e.low_confidence);
    options.threads = 16;
    REQUIRE(kr::estimate_json(kr::estimate_route_resources(board, options)) == kr::estimate_json(e));
    options.time_limit_s = 15;
    REQUIRE(kr::estimate_route_resources(board, options).out_of_domain);
    options.time_limit_s = 0;
    options.escape_planner = false;
    REQUIRE(kr::estimate_route_resources(board, options).out_of_domain);
    options.escape_planner = true;
    options.threads = 1;
    REQUIRE(kr::estimate_route_resources(board, options).out_of_domain);

    // Same input features as qfn_underpad_coupling in krt-boards/0032.
    kr::Board empty;
    empty.layers.resize(2);
    empty.boundaries = {{{0, 0}, {19600, 0}, {19600, 19600}, {0, 19600}}};
    options.grid_um = 100;
    const auto zero = kr::estimate_route_resources(empty, options);
    REQUIRE(zero.cells == 80802);
    REQUIRE(zero.connections == 0);
    const auto json = kr::estimate_json(zero);
    REQUIRE(zero.peak_mib.low > 16.0);
    REQUIRE(zero.peak_mib.point > zero.peak_mib.low);
    REQUIRE(json.find(R"("seconds":{"low":0.006469,"point":0.026791,"high":0.277016})") != std::string::npos);
}

TEST_CASE("Estimate accounts for idle workers and tiled scratch", "[estimate]") {
    auto board = sample();
    board.boundaries = {{{0, 0}, {100000, 0}, {100000, 100000}, {0, 100000}}};
    kr::RouterOptions options;
    options.grid_um = 100;
    options.threads = 16;
    const auto flat = kr::estimate_route_resources(board, options);
    REQUIRE(flat.storage.workers == 1);
    REQUIRE_THROWS_AS(flat.storage.peak_mib(0, 2, 100), std::invalid_argument);
    REQUIRE_THROWS_AS(flat.storage.peak_mib(flat.cells, 2, 100, -1), std::invalid_argument);
    REQUIRE(flat.storage.nets == 1);
    REQUIRE(flat.storage.pads == board.pads.size());
    REQUIRE_FALSE(flat.storage.paged);
    REQUIRE(flat.storage.grid_bytes >= 17ULL * flat.cells);
    REQUIRE(flat.storage.scratch_bytes >= 16ULL * flat.cells + 8ULL * flat.cols * flat.rows);
    REQUIRE(flat.storage.heuristic_bytes > 0);
    options.max_scratch_mb = 1;
    const auto paged = kr::estimate_route_resources(board, options);
    REQUIRE(paged.storage.paged);
    REQUIRE(paged.storage.grid_bytes == flat.storage.grid_bytes);
    REQUIRE(paged.peak_mib.low < paged.peak_mib.point);
    REQUIRE(paged.peak_mib.point < paged.peak_mib.high);
    options.time_limit_s = 1;
    const auto limited = kr::estimate_route_resources(board, options);
    REQUIRE(limited.peak_mib.point < paged.peak_mib.point);
    REQUIRE(limited.peak_mib.low == paged.peak_mib.low);
    REQUIRE(limited.seconds.point == paged.seconds.point);
    options.max_scratch_mb = std::numeric_limits<double>::infinity();
    REQUIRE_THROWS_AS(kr::estimate_route_resources(board, options), std::invalid_argument);
}

TEST_CASE("Estimate follows the routing pool size and structural byte counts", "[estimate]") {
    krtest::BoardSpec spec;
    for (int i = 0; i < 6; ++i) {
        const auto suffix = std::to_string(i);
        const auto y = 2000.0 + 1000.0 * i;
        spec.comps.push_back({"TP1", "A" + suffix, 3000, y});
        spec.comps.push_back({"TP1", "B" + suffix, 15000, y});
        spec.nets.push_back({"track" + suffix, {"A" + suffix + "-1", "B" + suffix + "-1"}});
    }
    const auto board = kr::read_dsn(krtest::make_dsn(spec));
    kr::RouterOptions options;
    options.grid_um = 50;
    options.threads = 1;
    const auto one = kr::estimate_route_resources(board, options);
    options.threads = 4;
    const auto four = kr::estimate_route_resources(board, options);
    const auto route = kr::route_board(board, options);
    REQUIRE(four.storage.workers == route.workers);
    REQUIRE(four.storage.workers == 4);
    REQUIRE(four.storage.nets == 6);
    REQUIRE(four.peak_mib.point > one.peak_mib.point);
    REQUIRE(four.storage.grid_bytes == one.storage.grid_bytes);
    REQUIRE(four.storage.scratch_bytes == 4 * one.storage.scratch_bytes);
    REQUIRE(four.storage.paged == (route.scratch_tiles.scratch_mode == "paged"));
    REQUIRE(kr::verify_routes(board, route, options).empty());
    for (int i = 0; i < 6; ++i) REQUIRE(krtest::copper_connected(board, route, i));
}

TEST_CASE("Estimate covers process RSS on both public suites, large boards and tiled video", "[estimate]") {
    std::ifstream input(KR_SOURCE_DIR "/bench/sweeps/2026-12-28_item292-memory-estimate-check/results.json");
    REQUIRE(input.good());
    const std::string text{std::istreambuf_iterator<char>(input), {}};
    kr::detail::JsonValue data;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(data, error));
    const auto& boards = data.obj_val.at("boards").arr_val;
    REQUIRE(boards.size() == 38);
    for (const auto& board : boards) {
        const auto& row = board.obj_val;
        INFO(row.at("board").str_val);
        const auto& plan = row.at("storage").obj_val;
        const kr::EstimateStorage storage{
            static_cast<int>(plan.at("workers").int_val), static_cast<int>(plan.at("nets").int_val),
            static_cast<std::size_t>(plan.at("pads").int_val), plan.at("paged").bool_val,
            static_cast<std::uint64_t>(plan.at("grid_bytes").int_val),
            static_cast<std::uint64_t>(plan.at("scratch_bytes").int_val),
            static_cast<std::uint64_t>(plan.at("heuristic_bytes").int_val)};
        const auto layers = static_cast<int>(row.at("layers").int_val);
        const auto cells = row.at("cols").int_val * row.at("rows").int_val * layers;
        const auto estimate = storage.peak_mib(cells, layers, row.at("grid_um").num_val,
                                               row.at("time_limit_s").num_val);
        const double peak = row.at("peak_bytes").num_val / 1048576.0;
        REQUIRE(peak > 0);
        REQUIRE(row.at("page_mode").str_val == "ordinary");
        REQUIRE(std::abs(estimate.point - row.at("estimate_mib").num_val) < 0.0001);
        CHECK(estimate.point >= peak);
        CHECK(estimate.point <= 1.25 * peak);
    }
}

TEST_CASE("Estimate stops before large grid allocation", "[estimate]") {
    auto board = sample();
    board.boundaries = {{{0, 0}, {10000000, 0}, {10000000, 10000000}, {0, 10000000}}};
    kr::RouterOptions options;
    options.grid_um = 1;
    options.max_cells = 1000000000;
    const auto start = std::chrono::steady_clock::now();
    const auto e = kr::estimate_route_resources(board, options);
    REQUIRE(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
    REQUIRE(e.cells > 900000000);
    REQUIRE(e.cells <= 1000000000);
    REQUIRE(e.out_of_domain);
    REQUIRE(e.low_confidence);
    REQUIRE(kr::estimate_text(e).find("outside fitted domain") != std::string::npos);
}

TEST_CASE("Estimate handles tiny boards and invalid options", "[estimate]") {
    kr::Board board;
    kr::RouterOptions options;
    REQUIRE_THROWS_AS(kr::estimate_route_resources(board, options), std::invalid_argument);
    board.layers.resize(2);
    REQUIRE_THROWS_AS(kr::estimate_route_resources(board, options), std::invalid_argument);
    board.boundaries = {{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    const auto e = kr::estimate_route_resources(board, options);
    REQUIRE(e.cells == 72);
    REQUIRE(e.connections == 0);
    REQUIRE(e.low_confidence);
    REQUIRE(e.out_of_domain);
    for (const double bad : {-1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        options.grid_um = bad;
        REQUIRE_THROWS_AS(kr::estimate_route_resources(board, options), std::invalid_argument);
        options.grid_um = 0;
        options.max_cells = bad;
        REQUIRE_THROWS_AS(kr::estimate_route_resources(board, options), std::invalid_argument);
        options.max_cells = 72;
    }
    options.grid_um = std::numeric_limits<double>::min();
    REQUIRE_THROWS_AS(kr::estimate_route_resources(board, options), std::invalid_argument);
    options.grid_um = 0;
    options.max_cells = 71;
    REQUIRE_THROWS_AS(kr::estimate_route_resources(board, options), std::invalid_argument);
}

TEST_CASE("Estimate output has stable decimals and names the fit records", "[estimate]") {
    kr::RouteResourceEstimate e{300, 200, 2, 120000, 10, 125.25, {1, 2, 3}, {-0.0, 1, 2}, false, false};
    const auto old = std::locale::global(std::locale(std::locale::classic(), new Comma));
    const auto json = kr::estimate_json(e);
    const auto text = kr::estimate_text(e);
    std::locale::global(old);
    REQUIRE(json == R"({"cols":300,"rows":200,"layers":2,"cells":120000,"connections":10,"grid_um":125.250000,)"
                    R"("peak_mib":{"low":1.000000,"point":2.000000,"high":3.000000},)"
                    R"("seconds":{"low":0.000000,"point":1.000000,"high":2.000000},"machine":"StudyPC",)"
                    R"("out_of_domain":false,"low_confidence":false,"records":["pc/0038","krt-boards/0032"]})");
    REQUIRE(text.find("125.250000") != std::string::npos);
    REQUIRE(text.find("-0.000000") == std::string::npos);
    REQUIRE(text.find("reference PC measurements") != std::string::npos);
    e.seconds.high = std::numeric_limits<double>::infinity();
    REQUIRE_THROWS_AS(kr::estimate_json(e), std::invalid_argument);
}

TEST_CASE("CLI --estimate prints text and JSON without routing", "[estimate]") {
    namespace fs = std::filesystem;
    static std::atomic<std::uint64_t> seq{0};
    const fs::path dir = fs::temp_directory_path() /
        ("kr-est-cli-" + std::to_string(++seq) + "-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{dir};
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 15000, 5000}};
    spec.nets = {{"track", {"A-1", "B-1"}}};
    const fs::path dsn = dir / "board.dsn";
    const fs::path rep = dir / "estimate.json";
    {
        std::ofstream f(dsn, std::ios::binary);
        f << krtest::make_dsn(spec);
        REQUIRE(f.good());
    }

    std::ostringstream out, err;
    const int rc = kr::run_cli({"--input", dsn.string(), "--estimate", "--report", rep.string()}, out, err);
    INFO(err.str());
    REQUIRE(rc == kr::kExitOk);
    CHECK(out.str().find("reference PC measurements") != std::string::npos);
    CHECK(out.str().find("1 connections") != std::string::npos);
    REQUIRE(fs::exists(rep));
    const std::string rep_bytes = kr::read_file(rep.string());
    CHECK(rep_bytes.find(R"("records":["pc/0038","krt-boards/0032"])") != std::string::npos);
    CHECK(rep_bytes.find(R"("connections":1)") != std::string::npos);

    // Native --pcb-in --estimate works without --pcb-out.
    const fs::path pcb = dir / "board.kicad_pcb";
    {
        std::ofstream f(pcb, std::ios::binary);
        f << "(kicad_pcb (version 20260206) (layers (0 F.Cu signal) (2 B.Cu signal)) (net 1 SIG)"
             " (gr_rect (start 0 0) (end 40 40) (layer Edge.Cuts))"
             " (footprint R (layer F.Cu) (at 10 20) (property \"Reference\" \"R1\")"
             "  (pad \"1\" smd rect (at 0 0) (size 1 1) (layers F.Cu) (net 1 \"SIG\")))"
             " (footprint R (layer F.Cu) (at 30 20) (property \"Reference\" \"R2\")"
             "  (pad \"1\" smd rect (at 0 0) (size 1 1) (layers F.Cu) (net 1 \"SIG\"))))";
        REQUIRE(f.good());
    }
    out.str("");
    err.str("");
    const int rc_pcb = kr::run_cli({"--pcb-in", pcb.string(), "--estimate"}, out, err);
    INFO(err.str());
    REQUIRE(rc_pcb == kr::kExitOk);
    CHECK(out.str().find("reference PC measurements") != std::string::npos);

    // Rejects --estimate without input, with --require-complete, or aliasing --report to input.
    out.str("");
    err.str("");
    CHECK(kr::run_cli({"--estimate"}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--input", dsn.string(), "--estimate", "--report", dsn.string()}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--input", dsn.string(), "--output", (dir / "out.ses").string(),
                       "--estimate", "--require-complete"}, out, err) == kr::kExitUsage);

    kr::GuiOptionState gui_state;
    gui_state.set_bool("estimate", true);
    gui_state.set_string("input", dsn.string());
    CHECK(kr::gui_validate_state(gui_state).empty());
    gui_state.set_string("input", "");
    CHECK_FALSE(kr::gui_validate_state(gui_state).empty());
}
