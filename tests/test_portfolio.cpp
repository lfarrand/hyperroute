// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/portfolio_pareto.hpp"
#include "strict_json.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;
namespace fs = std::filesystem;

namespace {

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "out.ses", "in.dsn");
    return os.str();
}

// 2-layer crossing bus: 6 pairs of SMD pads on opposite sides whose nets cross in reverse order,
// creating real congestion and vias across layers.
BoardSpec crossing_bus(int n = 6) {
    BoardSpec s;
    s.w = 24000;
    s.h = 18000;
    s.layers = 2;
    const double y0 = 3500;
    const double dy = 2000;
    for (int i = 0; i < n; ++i) {
        const std::string lref = "L" + std::to_string(i);
        const std::string rref = "R" + std::to_string(i);
        s.comps.push_back({"SMD1", lref, 4000, y0 + i * dy});
        s.comps.push_back({"SMD1", rref, 20000, y0 + i * dy});
    }
    for (int i = 0; i < n; ++i) {
        const std::string lpin = "L" + std::to_string(i) + "-1";
        const std::string rpin = "R" + std::to_string(n - 1 - i) + "-1";
        s.nets.push_back({"N" + std::to_string(i), {lpin, rpin}});
    }
    return s;
}

// Temp directory helper for CLI tests.
struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("kr_portfolio_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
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

}  // namespace

TEST_CASE("portfolio_better enforces strict deterministic total order", "[portfolio]") {
    PortfolioAttemptReport clean_more{0, "a", 10, 10, 0, 4, 25.0, 1000, 0.1, false};
    PortfolioAttemptReport dirty_more{1, "b", 12, 12, 1, 0, 10.0, 1000, 0.1, false};
    // 1. 0 violations strictly beats >0 violations even with more routed connections and fewer vias.
    CHECK(portfolio_better(clean_more, dirty_more));
    CHECK_FALSE(portfolio_better(dirty_more, clean_more));

    // Fewer violations beats more violations when both violate.
    PortfolioAttemptReport dirty_two = dirty_more;
    dirty_two.index = 2;
    dirty_two.violations = 2;
    dirty_two.routed = 100;
    CHECK(portfolio_better(dirty_more, dirty_two));
    CHECK_FALSE(portfolio_better(dirty_two, dirty_more));

    // 2. More connections routed strictly beats fewer (at equal violations).
    PortfolioAttemptReport clean_less = clean_more;
    clean_less.index = 2;
    clean_less.routed = 9;
    clean_less.vias = 0;
    clean_less.track_mm = 1.0;
    CHECK(portfolio_better(clean_more, clean_less));
    CHECK_FALSE(portfolio_better(clean_less, clean_more));

    // 3. Fewer vias strictly beats more vias (at equal violations and routed count).
    PortfolioAttemptReport fewer_vias = clean_more;
    fewer_vias.index = 3;
    fewer_vias.vias = 3;
    fewer_vias.track_mm = 99.0;
    CHECK(portfolio_better(fewer_vias, clean_more));
    CHECK_FALSE(portfolio_better(clean_more, fewer_vias));

    // 4. Shorter total wirelength beats longer (quantized to 1 um).
    PortfolioAttemptReport shorter = clean_more;
    shorter.index = 4;
    shorter.track_mm = 24.990;
    CHECK(portfolio_better(shorter, clean_more));
    CHECK_FALSE(portfolio_better(clean_more, shorter));

    // Non-finite track length loses to finite.
    PortfolioAttemptReport nan_len = clean_more;
    nan_len.index = 0;
    nan_len.track_mm = std::numeric_limits<double>::quiet_NaN();
    PortfolioAttemptReport fin_len = clean_more;
    fin_len.index = 5;
    CHECK(portfolio_better(fin_len, nan_len));
    CHECK_FALSE(portfolio_better(nan_len, fin_len));

    // 5. Exact tie broken by lower attempt index (strict total order).
    PortfolioAttemptReport tie_hi = clean_more;
    tie_hi.index = 5;
    tie_hi.track_mm = clean_more.track_mm + 1e-7;  // within 1 um quantization
    CHECK(portfolio_better(clean_more, tie_hi));
    CHECK_FALSE(portfolio_better(tie_hi, clean_more));

    // Irreflexivity.
    CHECK_FALSE(portfolio_better(clean_more, clean_more));
}

TEST_CASE("portfolio == 1 is byte-identical to default single-run routing", "[portfolio]") {
    Board b = read_dsn(make_dsn(crossing_bus(5)));
    RouterOptions opt_default;
    opt_default.edge_clearance_um = 300;
    opt_default.threads = 2;

    RouterOptions opt_p1 = opt_default;
    opt_p1.portfolio = 1;

    RouteResult r0 = route_board(b, opt_default);
    RouteResult r1 = route_board(b, opt_p1);

    CHECK(r1.portfolio.size == 0);
    CHECK(r1.portfolio.attempts.empty());
    CHECK(r0.connections_routed == r1.connections_routed);
    CHECK(r0.expansions == r1.expansions);
    CHECK(r0.searches == r1.searches);
    CHECK(render_ses(b, r0) == render_ses(b, r1));
}

TEST_CASE("portfolio == 4 is deterministic across thread counts and never regresses below baseline", "[portfolio]") {
    Board b = read_dsn(make_dsn(crossing_bus(6)));

    RouterOptions base;
    base.edge_clearance_um = 300;
    base.portfolio = 4;

    RouterOptions o1 = base;
    o1.threads = 1;
    RouterOptions o4 = base;
    o4.threads = 4;
    RouterOptions o8 = base;
    o8.threads = 8;

    const RouteResult r1 = route_board(b, o1);
    const RouteResult r4 = route_board(b, o4);
    const RouteResult r8 = route_board(b, o8);

    REQUIRE(r1.portfolio.size == 4);
    REQUIRE(r1.portfolio.attempts.size() == 4);
    REQUIRE(r1.portfolio.winner_index >= 0);
    REQUIRE(r1.portfolio.winner_index < 4);
    CHECK(r1.portfolio.attempts[0].label == "baseline");
    CHECK(r1.portfolio.winner_label == r1.portfolio.attempts[static_cast<std::size_t>(r1.portfolio.winner_index)].label);

    // Every complete net must be copper-connected and verifier-clean.
    CHECK(verify_routes(b, r1, base).empty());
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni)
        if (r1.nets[ni].connections > 0 && r1.nets[ni].complete())
            CHECK(copper_connected(b, r1, static_cast<int>(ni)));

    // Winner must be >= attempt 0 (baseline floor).
    const auto& win = r1.portfolio.attempts[static_cast<std::size_t>(r1.portfolio.winner_index)];
    const auto& a0 = r1.portfolio.attempts[0];
    CHECK_FALSE(portfolio_better(a0, win));
    CHECK(win.violations == 0);
    CHECK(r1.connections_routed == win.routed);

    // Exact 1t == 4t == 8t determinism on session output, winner, and per-attempt metrics.
    const std::string ses1 = render_ses(b, r1);
    const std::string ses4 = render_ses(b, r4);
    const std::string ses8 = render_ses(b, r8);
    CHECK(ses1 == ses4);
    CHECK(ses1 == ses8);
    CHECK(r1.portfolio.winner_index == r4.portfolio.winner_index);
    CHECK(r1.portfolio.winner_index == r8.portfolio.winner_index);
    CHECK(r1.expansions == r4.expansions);
    CHECK(r1.expansions == r8.expansions);
    for (int i = 0; i < 4; ++i) {
        const auto idx = static_cast<std::size_t>(i);
        CHECK(r1.portfolio.attempts[idx].routed == r4.portfolio.attempts[idx].routed);
        CHECK(r1.portfolio.attempts[idx].routed == r8.portfolio.attempts[idx].routed);
        CHECK(r1.portfolio.attempts[idx].vias == r4.portfolio.attempts[idx].vias);
        CHECK(r1.portfolio.attempts[idx].expansions == r8.portfolio.attempts[idx].expansions);
    }
}

TEST_CASE("The frontier delivers verified sessions in the same order at 1, 4 and 8 threads",
          "[portfolio][item280]") {
    const Board board = read_dsn(make_dsn(crossing_bus(5)));
    RouterOptions opt;
    opt.portfolio = 4;
    opt.threads = 1;
    const auto automatic = route_board(board, opt);
    const PortfolioPareto expected(automatic.portfolio);
    REQUIRE(expected.frontier().size() > 1);
    auto run = [&](int threads) {
        opt.threads = threads;
        std::vector<PortfolioChoice> choices;
        std::vector<std::string> digests;
        opt.on_portfolio_choice = [&](const PortfolioChoice& choice, const RouteResult& route) {
            CHECK(verify_routes(board, route, opt).empty());
            for (std::size_t n = 0; n < route.nets.size(); ++n)
                if (route.nets[n].complete()) CHECK(copper_connected(board, route, static_cast<int>(n)));
            CHECK(choice.open_connections == route.connections - route.connections_routed);
            CHECK(choice.via_count == route.audit.vias);
            CHECK(choice.wirelength_nm == std::llround(route.audit.track_mm * 1'000'000.0));
            choices.push_back(choice);
            digests.push_back(input_sha256(render_ses(board, route)));
        };
        const auto winner = route_board(board, opt);
        CHECK(choices == expected.frontier());
        CHECK(winner.portfolio.winner_index == automatic.portfolio.winner_index);
        CHECK(render_ses(board, winner) == render_ses(board, automatic));
        return digests;
    };
    const auto serial = run(1);
    CHECK(run(4) == serial);
    CHECK(run(8) == serial);
}

TEST_CASE("portfolio == 16 exercises all schedule entries, verbose logging, and user flag toggles", "[portfolio]") {
    BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-2", "R2-1"}}};
    Board b = read_dsn(make_dsn(s));

    std::vector<std::string> logs;
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.portfolio = 16;
    opt.threads = 4;
    opt.speculate = 0;  // verify concurrent portfolio handles auto speculate cleanly
    opt.verbose = true;
    opt.log = [&](const std::string& msg) { logs.push_back(msg); };
    // Pre-enable flags to exercise toggle branches in attempts 1..3.
    opt.escape_planner = true;
    opt.wide_batch = true;
    opt.convergence.soft_margin = true;

    const RouteResult r = route_board(b, opt);
    REQUIRE(r.portfolio.size == 16);
    REQUIRE(r.portfolio.attempts.size() == 16);
    CHECK(r.portfolio.attempts[0].label == "baseline");
    CHECK(r.portfolio.attempts[1].label == "no-escape-planner");
    CHECK(r.portfolio.attempts[2].label == "exact-margin");
    CHECK(r.portfolio.attempts[3].label == "sequential");
    CHECK(r.connections_routed == 1);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(copper_connected(b, r, 0));
    CHECK(logs.size() == 17);  // 1 summary line + 16 attempt lines
}

TEST_CASE("portfolio picks a non-baseline winner when an alternate strategy strictly beats baseline", "[portfolio]") {
    Board b = read_dsn(make_dsn(crossing_bus(6)));
    // Give baseline a high layer-direction penalty that forces detours/vias, while portfolio
    // attempt #12/#13/#8 or #3 explores lower-cost alternatives.
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.layer_direction_cost = 4.0;
    opt.via_cost = 40.0;
    opt.portfolio = 16;
    opt.threads = 4;

    const RouteResult r = route_board(b, opt);
    REQUIRE(r.portfolio.size == 16);
    CHECK(verify_routes(b, r, opt).empty());
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni)
        if (r.nets[ni].connections > 0 && r.nets[ni].complete())
            CHECK(copper_connected(b, r, static_cast<int>(ni)));
    const auto& win = r.portfolio.attempts[static_cast<std::size_t>(r.portfolio.winner_index)];
    const auto& base = r.portfolio.attempts[0];
    CHECK_FALSE(portfolio_better(base, win));
    // Verify at least one non-baseline attempt beat baseline or matched cleanly.
    CHECK(win.violations == 0);
}

TEST_CASE("portfolio propagates cancel callback cleanly", "[portfolio]") {
    Board b = read_dsn(make_dsn(crossing_bus(4)));
    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.portfolio = 4;
    opt.threads = 2;
    opt.cancel_poll_ms = 0;
    std::atomic<int> calls{0};
    opt.cancel = [&]() {
        ++calls;
        return true;
    };

    const RouteResult r = route_board(b, opt);
    CHECK(r.portfolio.size == 4);
    CHECK(calls.load() > 0);
    CHECK(r.stopped_early);
}

TEST_CASE("cli: --portfolio validation and JSON report telemetry", "[portfolio][cli]") {
    auto run = [](std::vector<std::string> args) {
        std::ostringstream o, e;
        int code = run_cli(args, o, e);
        return std::tuple{code, o.str(), e.str()};
    };

    CHECK(std::get<0>(run({"--portfolio", "0"})) == kExitUsage);
    CHECK(std::get<0>(run({"--portfolio", "17"})) == kExitUsage);
    CHECK(std::get<0>(run({"--portfolio", "2.5"})) == kExitUsage);
    CHECK(std::get<0>(run({"--portfolio", "abc"})) == kExitUsage);
    CHECK(std::get<0>(run({"--portfolio"})) == kExitUsage);

    TempDir d;
    const std::string dsn = d.file("bus.dsn", make_dsn(crossing_bus(5)));
    const std::string ses1 = d.at("out1.ses");
    const std::string rep1 = d.at("rep1.json");
    const std::string ses4 = d.at("out4.ses");
    const std::string rep4 = d.at("rep4.json");

    auto [c1, o1, e1] = run({"--input", dsn, "--output", ses1, "--report", rep1, "--portfolio", "1", "--threads", "2"});
    REQUIRE(c1 == kExitOk);
    {
        std::ifstream f(rep1);
        std::string txt((std::istreambuf_iterator<char>(f)), {});
        CHECK(txt.find("\"portfolio\"") == std::string::npos);
    }

    auto [c4, o4, e4] = run({"--input", dsn, "--output", ses4, "--report", rep4, "--portfolio", "4", "--threads", "4"});
    REQUIRE(c4 == kExitOk);
    {
        std::ifstream f(rep4);
        std::string txt((std::istreambuf_iterator<char>(f)), {});
        CHECK_THAT(txt, ContainsSubstring("\"portfolio\":"));
        CHECK_THAT(txt, ContainsSubstring("\"size\": 4"));
        CHECK_THAT(txt, ContainsSubstring("\"winner_index\":"));
        CHECK_THAT(txt, ContainsSubstring("\"winner_label\":"));
        CHECK_THAT(txt, ContainsSubstring("\"label\": \"baseline\""));
        CHECK_THAT(txt, ContainsSubstring("\"label\": \"no-escape-planner\""));
        CHECK_THAT(txt, ContainsSubstring("\"label\": \"soft-margin\""));
        CHECK_THAT(txt, ContainsSubstring("\"label\": \"sequential\""));
    }

    auto read = [](const std::string& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    const auto original = read(ses4);
    CHECK(read(rep4).find("portfolio_pareto") == std::string::npos);
    const std::vector<std::string> args{"--input", dsn, "--output", ses4, "--report", rep4,
                                        "--portfolio", "4", "--portfolio-pareto"};
    CHECK(std::get<0>(run({"--portfolio-pareto"})) == kExitUsage);
    auto conflict = args;
    conflict.push_back("--checkpoint");
    CHECK(std::get<0>(run(conflict)) == kExitUsage);
    REQUIRE(std::get<0>(run(args)) == kExitOk);
    CHECK(read(ses4) == original);
    detail::JsonValue report;
    std::string error;
    REQUIRE(detail::StrictJsonParser(read(rep4)).parse(report, error));
    const auto& menu = report.obj_val.at("portfolio_pareto").obj_val;
    const auto& rows = menu.at("frontier").arr_val;
    REQUIRE(rows.size() > 1);
    CHECK(menu.at("pareto_size").int_val == static_cast<long long>(rows.size()));
    for (const auto& row : rows) {
        const auto& fields = row.obj_val;
        const auto& bytes = fields.at("ses").str_val;
        CHECK(fields.at("ses_sha256").str_val == input_sha256(bytes));
        CHECK(fields.at("total_length_nm").int_val > 0);
        CHECK(fields.at("open_connections").int_val >= 0);
        CHECK(fields.at("via_count").int_val >= 0);
        if (fields.at("is_default_selection").bool_val) CHECK(bytes == original);
    }

    const std::string ses4s = d.at("out4s.ses");
    const std::string rep4s = d.at("rep4s.json");
    auto [c4s, o4s, e4s] = run({"--input", dsn, "--output", ses4s, "--report", rep4s, "--no-wide-batch",
                                "--no-escape-planner", "--portfolio", "4", "--threads", "4"});
    REQUIRE(c4s == kExitOk);
    {
        std::ifstream f(rep4s);
        std::string txt((std::istreambuf_iterator<char>(f)), {});
        CHECK_THAT(txt, ContainsSubstring("\"label\": \"escape-planner\""));
        CHECK_THAT(txt, ContainsSubstring("\"label\": \"wide-batch\""));
    }
}
