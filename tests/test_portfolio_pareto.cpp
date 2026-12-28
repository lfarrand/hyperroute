// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/portfolio_pareto.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <sstream>

namespace {
using namespace kr;

PortfolioCandidate candidate(int index, int open, int vias, double mm) {
    return {{index, "attempt", 10 - open, 10, 0, vias, mm}, true};
}

TEST_CASE("Pareto comparison minimizes all three figures and lists by via count", "[portfolio][item280]") {
    const std::array attempts{
        candidate(0, 0, 5, 5.0), candidate(1, 0, 4, 5.0),    // fewer vias
        candidate(2, 1, 2, 5.0), candidate(3, 2, 2, 5.0),    // fewer open connections
        candidate(4, 1, 2, 5.000001),                       // one nm longer
        candidate(5, 2, 2, 4.0), candidate(6, 3, 6, 1.0),    // shorter, more open
        candidate(7, 0, 5, 4.5), candidate(8, 0, 4, 5.0)};   // shorter, then a duplicate
    PortfolioPareto menu(attempts);
    const std::vector<PortfolioChoice> expected{
        {2, 1, 2, 5'000'000, false}, {5, 2, 2, 4'000'000, false}, {1, 0, 4, 5'000'000, true},
        {7, 0, 5, 4'500'000, false}, {6, 3, 6, 1'000'000, false}};
    REQUIRE(menu.frontier() == expected);
    CHECK(menu.selected() == expected[2]);
    const auto summary = menu.summary_json();
    REQUIRE(menu.select(0));
    CHECK(menu.selected() == expected[0]);
    CHECK_FALSE(menu.select(expected.size()));
    CHECK_FALSE(menu.select(std::numeric_limits<std::size_t>::max()));
    CHECK(menu.selected() == expected[0]);
    CHECK(menu.summary_json() == summary);
    menu.reset();
    CHECK(menu.selected() == expected[2]);
    REQUIRE(menu.select(expected.size() - 1));
    CHECK(menu.selected() == expected.back());
}

TEST_CASE("Only verified and complete attempt reports can enter the set", "[portfolio][item280]") {
    auto unverified = candidate(0, 0, 0, 0);
    unverified.verified = false;
    auto dirty = candidate(1, 0, 0, 0);
    dirty.attempt.violations = 1;
    auto interrupted = candidate(2, 0, 0, 0);
    interrupted.attempt.stopped_early = true;
    std::vector<PortfolioCandidate> attempts{
        unverified, dirty, interrupted, candidate(3, 0, 0, std::numeric_limits<double>::quiet_NaN()),
        candidate(4, 0, 0, std::numeric_limits<double>::infinity()), candidate(5, 0, 0, -0.1),
        candidate(6, 0, 0, 1e15), candidate(7, -1, 0, 1), candidate(8, 11, 0, 1),
        candidate(9, 0, -1, 1), candidate(-1, 0, 0, 1)};
    PortfolioPareto empty(attempts);
    CHECK(empty.frontier().empty());
    CHECK_FALSE(empty.selected());
    CHECK_FALSE(empty.select(0));
    CHECK(empty.summary_json() == R"({"pareto_size":0,"automatic":null,"frontier":[]})");
    CHECK(PortfolioPareto(PortfolioReport{}).summary_json() == empty.summary_json());
    attempts.push_back(candidate(10, 2, 3, 5000.123456));
    const PortfolioPareto menu(attempts);
    REQUIRE(menu.frontier().size() == 1);
    CHECK(menu.automatic() == PortfolioChoice{10, 2, 3, 5'000'123'456, true});
}

TEST_CASE("The same attempts in any order give the same ties and JSON", "[portfolio][item280]") {
    std::array attempts{candidate(0, 2, 1, 1), candidate(1, 0, 4, 2), candidate(2, 0, 4, 2),
                        candidate(3, 2, 1, 1), candidate(4, 0, 5, 1)};
    const PortfolioPareto original(attempts);
    REQUIRE(original.frontier().size() == 3);
    CHECK(original.frontier()[0].attempt_index == 0);
    CHECK(original.automatic() == PortfolioChoice{1, 0, 4, 2'000'000, true});
    const auto by_id = [](const auto& a, const auto& b) { return a.attempt.index < b.attempt.index; };
    do {
        attempts.front().attempt.seconds += 1.0;
        const PortfolioPareto reordered(attempts);
        CHECK(reordered.frontier() == original.frontier());
        CHECK(reordered.summary_json() == original.summary_json());
    } while (std::next_permutation(attempts.begin(), attempts.end(), by_id));
}

TEST_CASE("The automatic micrometer tie does not enlarge the nanometer frontier", "[portfolio][item280]") {
    const std::array attempts{candidate(8, 0, 3, 1.000001), candidate(3, 0, 3, 1.000499)};
    REQUIRE(portfolio_better(attempts[1].attempt, attempts[0].attempt));
    PortfolioPareto menu(attempts);
    REQUIRE(menu.frontier().size() == 1);
    CHECK(menu.selected() == PortfolioChoice{3, 0, 3, 1'000'499, true});
    REQUIRE(menu.select(0));
    CHECK(menu.selected() == PortfolioChoice{8, 0, 3, 1'000'001, false});
    menu.reset();
    CHECK(menu.selected() == menu.automatic());

    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(menu.summary_json()).parse(json, error));
    CHECK(json.obj_val.at("pareto_size").int_val == 1);
    CHECK(json.obj_val.at("automatic").obj_val.at("is_default_selection").bool_val);
    const auto& rows = json.obj_val.at("frontier").arr_val;
    REQUIRE(rows.size() == 1);
    const auto& row = rows.front().obj_val;
    CHECK(row.at("attempt_index").int_val == 8);
    CHECK(row.at("open_connections").int_val == 0);
    CHECK(row.at("via_count").int_val == 3);
    CHECK(row.at("wirelength_nm").int_val == 1'000'001);
    CHECK_FALSE(row.at("is_default_selection").bool_val);
}

TEST_CASE("One and four threads give the same set and automatic session", "[portfolio][item280]") {
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "L1", 3000, 3000}, {"SMD1", "L2", 3000, 7000},
                  {"SMD1", "R1", 17000, 3000}, {"SMD1", "R2", 17000, 7000}};
    spec.nets = {{"A", {"L1-1", "R2-1"}}, {"B", {"L2-1", "R1-1"}}};
    const auto board = read_dsn(krtest::make_dsn(spec));
    auto run = [&](int threads) {
        RouterOptions opt;
        opt.threads = threads;
        opt.portfolio = 4;
        const auto result = route_board(board, opt);
        REQUIRE(verify_routes(board, result, opt).empty());
        REQUIRE(krtest::copper_connected(board, result, 0));
        REQUIRE(krtest::copper_connected(board, result, 1));
        const auto& report = result.portfolio;
        REQUIRE(report.attempts.size() == 4);
        const auto& winner = report.attempts.at(static_cast<std::size_t>(report.winner_index));
        std::ostringstream before, after;
        write_ses(before, board, result, "out.ses", "in.dsn");
        const PortfolioPareto menu(report);
        REQUIRE(menu.selected());
        CHECK(menu.selected()->attempt_index == winner.index);
        CHECK(menu.selected()->open_connections == result.connections - result.connections_routed);
        CHECK(menu.selected()->via_count == result.audit.vias);
        write_ses(after, board, result, "out.ses", "in.dsn");
        CHECK(after.str() == before.str());
        return std::pair(menu.summary_json(), after.str());
    };
    const auto serial = run(1);
    CHECK(run(4) == serial);
}

}  // namespace
