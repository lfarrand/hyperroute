// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "fixtures.hpp"
#include "kr/bypass_reserve.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "kr/via_price_hull.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;

Board two_nets() {
    Board board;
    board.pads.resize(5);
    board.nets.resize(2);
    board.nets[0].pads = {0, 1};
    board.nets[1].pads = {2, 3, 4};
    return board;
}

ViaPriceVariant variant(int id, int vias, double mm) {
    return {{{id, "attempt", 2, 3, 0, vias, mm}, true}, {0, 0, 1, 1, 2}};
}

ViaPriceReport analyze(const Board& board, std::span<const ViaPriceVariant> input) {
    std::vector<PortfolioCandidate> candidates;
    for (const auto& v : input) candidates.push_back(v.candidate);
    return via_price_hull(board, PortfolioPareto(candidates), input);
}

TEST_CASE("A Pareto variant above the lower hull has no optimal via price", "[portfolio][item498]") {
    const std::array input{variant(0, 3, 10), variant(1, 2, 13), variant(2, 1, 14)};
    const auto report = analyze(two_nets(), input);
    REQUIRE(report.groups.size() == 1);
    const auto& group = report.groups.front();
    const auto& rows = group.ranges;
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].has_optimal_price);
    CHECK(rows[0].p_min == ViaPrice{0, 1});
    CHECK(rows[0].p_max == ViaPrice{2, 1});
    CHECK_FALSE(rows[1].has_optimal_price);
    CHECK(rows[2].has_optimal_price);
    CHECK(rows[2].p_min == ViaPrice{2, 1});
    CHECK_FALSE(rows[2].p_max);
    CHECK(rows[2].choice.is_default_selection);
    REQUIRE(group.ties.size() == 1);
    CHECK(group.ties[0].p_min == ViaPrice{2, 1});
    CHECK(group.ties[0].p_max == ViaPrice{2, 1});
    CHECK(group.ties[0].attempts == std::vector<int>{0, 2});

    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(report.summary_json()).parse(root, error));
    const auto& object = root.obj_val.at("groups").arr_val.at(0).obj_val;
    const auto& ranges = object.at("ranges").arr_val;
    CHECK_FALSE(ranges.at(1).obj_val.at("has_optimal_price").bool_val);
    CHECK(ranges.at(2).obj_val.at("p_max").kind == detail::JsonValue::Kind::Null);
    CHECK(object.at("ties").arr_val.at(0).obj_val.at("attempts").arr_val.size() == 2);
    const auto text = report.summary_text();
    CHECK(text.find("Attempt 1 no optimal price") != std::string::npos);
    CHECK(text.find("Attempt 2 (default) [2/1, +inf)") != std::string::npos);
    CHECK(text.find("Tie 0,2 [2/1, 2/1]") != std::string::npos);
}

TEST_CASE("Equal slopes retain exact ties and the original automatic choice", "[portfolio][item498]") {
    const std::array input{variant(0, 2, 1.000499), variant(1, 2, 1.000001), variant(2, 2, 1.000001)};
    const auto report = analyze(two_nets(), input);
    const auto& group = report.groups.at(0);
    REQUIRE(group.ranges.size() == 3);
    CHECK(group.ranges[2].choice.is_default_selection);  // Item 78 ties at one micrometer.
    CHECK_FALSE(group.ranges[2].has_optimal_price);
    REQUIRE(group.ties.size() == 1);
    CHECK(group.ties[0].attempts == std::vector<int>{1, 2});
    CHECK(group.ties[0].p_min == ViaPrice{});
    CHECK_FALSE(group.ties[0].p_max);
    CHECK(report.summary_json().find(R"("attempts":[1,2],"p_min":{"num":0,"den":1},"p_max":null)") != std::string::npos);
}

TEST_CASE("Only identical pad partitions on every net share prices", "[portfolio][item498]") {
    std::array input{variant(0, 1, 2), variant(1, 3, 9), variant(2, 2, 4), variant(3, 2, 3)};
    input[1].pad_groups = {0, 0, 1, 2, 1};  // Same open count, different pad on the second net.
    input[2].pad_groups = {8, 8, 8, 8, 9};  // Component numbers are local to each net.
    input[3].pad_groups = {0, 1, 2, 2, 2};
    const auto board = two_nets();
    const auto report = analyze(board, input);
    REQUIRE(report.groups.size() == 3);
    const auto& first = report.groups[0].ranges;
    REQUIRE(first.size() == 2);
    CHECK(first[0].choice.attempt_index == 2);
    CHECK_FALSE(first[0].has_optimal_price);
    CHECK(first[1].choice.attempt_index == 0);
    for (int i : {1, 2}) {
        const auto& rows = report.groups[i].ranges;
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].has_optimal_price);
        CHECK_FALSE(rows[0].p_max);
    }
    do {
        const auto next = analyze(board, input);
        CHECK(next.summary_json() == report.summary_json());
        CHECK(next.summary_text() == report.summary_text());
    } while (std::next_permutation(input.begin(), input.end(), [](const auto& a, const auto& b) {
        return a.candidate.attempt.index < b.candidate.attempt.index;
    }));
}

TEST_CASE("A subset keeps the portfolio default even when it lies outside the subset", "[portfolio][item498]") {
    const std::array input{variant(0, 2, 10), variant(1, 1, 14)};
    const std::array candidates{input[0].candidate, input[1].candidate};
    PortfolioPareto portfolio(candidates);
    REQUIRE(portfolio.select(1));
    REQUIRE(portfolio.selected()->attempt_index == 0);
    const auto report = via_price_hull(two_nets(), portfolio, std::span(input).first(1));
    CHECK_FALSE(report.groups.at(0).ranges.at(0).choice.is_default_selection);
    CHECK(portfolio.selected()->attempt_index == 0);
    CHECK(portfolio.automatic()->attempt_index == 1);
}

TEST_CASE("Missing connectivity fails closed and Item 280 excludes incomplete attempts", "[portfolio][item498]") {
    const auto board = two_nets();
    std::array input{variant(0, 0, 0), variant(1, 0, 0), variant(2, 0, 0)};
    input[0].candidate.verified = false;
    input[0].pad_groups.clear();
    input[1].candidate.attempt.violations = 1;
    input[2].candidate.attempt.stopped_early = true;
    CHECK(analyze(board, input).summary_json() == R"({"unit":"mm/via","groups":[]})");
    input[0].candidate.verified = true;
    CHECK_THROWS_AS(analyze(board, input), std::invalid_argument);
    input[0].pad_groups = {0, 0, 1, -1, 2};
    CHECK_THROWS_AS(analyze(board, input), std::invalid_argument);
    input[0] = variant(0, 3, 10);
    REQUIRE(analyze(board, input).groups.at(0).ranges.size() == 1);
    input[1] = input[0];
    CHECK_THROWS_AS(analyze(board, input), std::invalid_argument);
}

TEST_CASE("The hull includes zero-width intervals and all ties at a shared limit", "[portfolio][item498]") {
    const std::array input{variant(0, 8, 1), variant(1, 7, 1), variant(2, 4, 2),
                           variant(3, 1, 3), variant(4, 4, 2), variant(5, 7, 1)};
    const auto report = analyze(two_nets(), input);
    const auto& group = report.groups.at(0);
    REQUIRE(group.ties.size() == 3);
    CHECK(group.ties[0].attempts == std::vector<int>{0, 1, 5});
    CHECK(group.ties[0].p_max == ViaPrice{});
    CHECK(group.ties[1].attempts == std::vector<int>{1, 5});
    CHECK(group.ties[1].p_min == ViaPrice{});
    CHECK(group.ties[1].p_max == ViaPrice{1, 3});
    CHECK(group.ties[2].attempts == std::vector<int>{1, 2, 3, 4, 5});
    CHECK(group.ties[2].p_min == ViaPrice{1, 3});
    CHECK(group.ties[2].p_max == ViaPrice{1, 3});
    for (const auto& row : group.ranges) {
        REQUIRE(row.has_optimal_price);
        if (row.choice.via_count == 4) CHECK(row.p_max == row.p_min);
    }
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(report.summary_json()).parse(root, error));
}

TEST_CASE("Direct costs match every limit and both sides of each positive limit", "[portfolio][item498]") {
    // Enumerate all pairwise intersections independently of the reported hull.
    // These small integer-mm fixtures keep the direct cost products within int64.
    const std::array input{variant(0, 11, 6), variant(1, 10, 1), variant(2, 9, 2), variant(3, 7, 2),
                           variant(4, 4, 4), variant(5, 4, 4), variant(6, 3, 8), variant(7, 0, 10)};
    const auto report = analyze(two_nets(), input);
    const auto& group = report.groups.at(0);
    REQUIRE(group.ranges.size() == input.size());
    const auto less = [](ViaPrice a, ViaPrice b) { return a.num * b.den < b.num * a.den; };
    std::vector<ViaPrice> prices{{0, 1}};
    for (const auto& x : input) {
        const auto& a = x.candidate.attempt;
        for (const auto& y : input) {
            const auto& b = y.candidate.attempt;
            if (a.vias > b.vias && a.track_mm < b.track_mm)
                prices.push_back({static_cast<int>(b.track_mm - a.track_mm), a.vias - b.vias});
        }
    }
    std::sort(prices.begin(), prices.end(), less);
    const auto limits = prices.size();
    prices.push_back({prices.back().num + prices.back().den, prices.back().den});
    for (std::size_t i = 1; i < limits; ++i) {
        const auto a = prices[i - 1], b = prices[i];
        if (less(a, b)) prices.push_back({a.num + b.num, a.den + b.den});
    }
    for (const auto p : prices) {
        CAPTURE(p.num, p.den);
        auto cost = [&](const ViaPriceVariant& v) {
            const auto& a = v.candidate.attempt;
            return static_cast<int>(a.track_mm) * p.den + a.vias * p.num;
        };
        auto best = cost(input.front());
        for (const auto& v : input) best = std::min(best, cost(v));
        for (const auto& row : group.ranges) {
            const bool inside = row.has_optimal_price && !less(p, row.p_min) && (!row.p_max || !less(*row.p_max, p));
            CHECK(inside == (cost(input.at(row.choice.attempt_index)) == best));
        }
    }
}

TEST_CASE("Crossing comparison avoids overflow and retains a one-nanometer difference", "[portfolio][item498]") {
    constexpr int many = std::numeric_limits<int>::max();
    const std::array input{variant(0, many, 0), variant(1, many - 3, 0.000001),
                           variant(2, 1, 4'000'000'000'000.0), variant(3, 0, 8'000'000'000'000.0)};
    const auto report = analyze(two_nets(), input);
    const auto& rows = report.groups.at(0).ranges;
    REQUIRE(rows.size() == 4);
    CHECK(rows[0].p_max == ViaPrice{1, 3'000'000});
    CHECK(rows[1].p_max == rows[2].p_min);
    CHECK(rows[2].p_min.num > 0);
    CHECK(rows[3].p_min == ViaPrice{4'000'000'000'000, 1});
}

TEST_CASE("A portfolio gives identical prices and session bytes with one and four threads", "[portfolio][item498]") {
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "L1", 3000, 3000}, {"SMD1", "L2", 3000, 7000},
                  {"SMD1", "R1", 17000, 3000}, {"SMD1", "R2", 17000, 7000}};
    spec.nets = {{"A", {"L1-1", "R2-1"}}, {"B", {"L2-1", "R1-1"}}};
    const auto board = read_dsn(krtest::make_dsn(spec));
    auto run = [&](int threads) {
        RouterOptions opt;
        opt.threads = threads;
        opt.portfolio = 4;
        std::map<int, std::vector<int>> snapshots;
        opt.on_checkpoint = [&](const RouteResult& result, const std::string& stage, int count) {
            if (stage.starts_with("portfolio:")) snapshots.emplace(count - 1, detail::joined_pad_groups(board, result));
        };
        const auto result = route_board(board, opt);
        REQUIRE(verify_routes(board, result, opt).empty());
        REQUIRE(krtest::copper_connected(board, result, 0));
        REQUIRE(krtest::copper_connected(board, result, 1));
        std::ostringstream before, after;
        write_ses(before, board, result, "out.ses", "in.dsn");
        std::vector<ViaPriceVariant> variants;
        for (const auto& [id, groups] : snapshots)
            variants.push_back({{result.portfolio.attempts.at(id), true}, groups});
        const PortfolioPareto portfolio(result.portfolio);
        const auto report = via_price_hull(board, portfolio, variants);
        const auto& automatic = portfolio.automatic();
        REQUIRE(automatic);
        CHECK(automatic->attempt_index == result.portfolio.winner_index);
        const auto& rows = report.groups.at(0).ranges;
        CHECK(std::any_of(rows.begin(), rows.end(), [&](const auto& row) { return row.choice == *automatic; }));
        write_ses(after, board, result, "out.ses", "in.dsn");
        CHECK(before.str() == after.str());
        return std::pair(report.summary_json(), after.str());
    };
    const auto serial = run(1);
    CHECK(run(4) == serial);
}

}  // namespace
