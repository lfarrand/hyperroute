// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <set>
#include <sstream>
#include <string_view>

#include "../tools/pin_permutation.hpp"
#include "route_checks.hpp"

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;

// A keepout separates the two sides. The default nets cross it. After the swap,
// both ends of each net are on the same side.
constexpr auto board_text = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 20 12) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
 (zone (net 0) (layers "F.Cu" "B.Cu") (name "barrier")
  (keepout (tracks not_allowed) (vias not_allowed))
  (polygon (pts (xy 9 0) (xy 11 0) (xy 11 12) (xy 9 12))))
 (footprint "Test:Part" (layer "F.Cu") (at 4 3)
  (property "Reference" "U1" (at 0 -2) (layer "F.SilkS"))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "A"))
  (pad "2" smd rect (at 12 0) (size 1 1) (layers "F.Cu") (net "B"))
  (pad "3" smd rect (at 3 0) (size 1 1) (layers "F.Cu") (net "C")))
 (footprint "Test:Part" (layer "F.Cu") (at 4 9)
  (property "Reference" "J1" (at 0 -2) (layer "F.SilkS"))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "B"))
  (pad "2" smd rect (at 12 0) (size 1 1) (layers "F.Cu") (net "A"))
  (pad "3" smd rect (at 3 0) (size 1 1) (layers "F.Cu") (net "C")))))";

constexpr auto contract_text = R"({"schema_version":1,"groups":[
 {"type":"pins","name":"data","ref":"U1","pins":["2","1","3"]},
 {"type":"pins","name":"connector","ref":"J1","pins":["1","2"]}]})";

TEST_CASE("Pin permutations close two opens and leave the other group fixed", "[pin_permutation]") {
    const auto pcb = read_kicad_pcb(board_text);
    const auto contract = parse_swap_contract_json(contract_text);
    const auto& group = contract.groups.front();
    std::set<std::vector<std::size_t>> seen;
    bool exchanged = false;
    const auto result = pin_permutation::measure(pcb, contract, group, {}, {}, 1'000'000,
        [&](const auto& trial, const Board& board, const RouteResult& route) {
            REQUIRE(seen.insert(trial.destinations).second);
            const auto moves = pin_permutation::moves(group, trial.destinations);
            REQUIRE(verify_swap_permutation(pcb, contract, moves).accepted);
            for (const auto& move : moves) CHECK(move.from.first == "U1");
            CHECK(trial.connections == 3);
            CHECK(trial.opens == 2 - trial.closed + trial.lost);
            if (trial.opens == 2 && trial.closed == 1 && trial.lost == 1) exchanged = true;
            CHECK_FALSE(trial.stopped_early);
            CHECK(trial.expansions > 0);
            CHECK(trial.track_um > 0);
            CHECK(trial.vias == 0);
            REQUIRE(route.nets.size() == board.nets.size());
            for (std::size_t i = 0; i < route.nets.size(); ++i)
                CHECK(krtest::copper_connected(board, route, static_cast<int>(i)) == route.nets[i].complete());
        });
    CHECK(seen.size() == 6);
    CHECK(exchanged);
    CHECK(result.original.destinations == std::vector<std::size_t>{0, 1, 2});
    CHECK(result.original.opens == 2);
    CHECK(result.best.destinations == std::vector<std::size_t>{1, 0, 2});
    CHECK(result.best.opens == 0);
    CHECK(result.best.closed == 2);
    CHECK(result.best.lost == 0);
    CHECK(result.best.track_um > result.original.track_um);
    CHECK(pcb.raw_text == board_text);
}

TEST_CASE("An exact pin trial tie keeps the original assignment", "[pin_permutation]") {
    std::string text = board_text;
    constexpr std::string_view old_net = R"((net "A"))";
    text.replace(text.rfind(old_net), old_net.size(), R"((net "B"))");
    const auto pcb = read_kicad_pcb(text);
    const auto contract = parse_swap_contract_json(contract_text);
    int count = 0;
    const auto result = pin_permutation::measure(pcb, contract, contract.groups.back(), {}, {}, 1'000'000,
        [&](const auto& trial, const auto&, const auto&) {
            CHECK(trial.closed == 0);
            CHECK(trial.lost == 0);
            ++count;
        });
    CHECK(count == 2);
    CHECK(result.best.destinations == result.original.destinations);
}

TEST_CASE("A pin off the board cannot remove a connection from the comparison", "[pin_permutation]") {
    std::string text = board_text;
    constexpr std::string_view position = "(at 3 0)";
    text.replace(text.find(position), position.size(), "(at 30 0)");
    const auto pcb = read_kicad_pcb(text);
    const auto contract = parse_swap_contract_json(contract_text);
    CHECK_THROWS_WITH(pin_permutation::measure(pcb, contract, contract.groups.front(), {}, {}, 1'000'000,
                          [](const auto&, const auto&, const auto&) {}),
                      ContainsSubstring("number of connections changed"));
}

TEST_CASE("Pin trials repeat at a fixed expansion limit", "[pin_permutation]") {
    const auto pcb = read_kicad_pcb(board_text);
    const auto contract = parse_swap_contract_json(contract_text);
    auto run = [&] {
        std::vector<std::pair<long long, int>> rows;
        pin_permutation::measure(pcb, contract, contract.groups.back(), {}, {}, 1,
            [&](const auto& trial, const auto&, const auto&) {
                CHECK(trial.stopped_early);
                rows.emplace_back(trial.expansions, trial.opens);
            });
        return rows;
    };
    const auto first = run();
    REQUIRE(first.size() == 2);
    CHECK(first == run());
    pin_permutation::SearchOptions opt;
    opt.max_expansions = 1;
    const auto bounded = pin_permutation::select(pcb, contract, "connector", {}, {}, opt);
    CHECK(bounded.original.stopped_early);
    CHECK(bounded.best.opens == std::min(first[0].second, first[1].second));
}

TEST_CASE("Pin trials reject invalid scope, budget, board or permission before a row", "[pin_permutation]") {
    auto pcb = read_kicad_pcb(board_text);
    auto contract = parse_swap_contract_json(contract_text);
    auto& group = contract.groups.front();
    const auto run = [&](long long limit) {
        pin_permutation::measure(pcb, contract, group, {}, {}, limit,
            [](const auto&, const auto&, const auto&) { FAIL("Invalid trial"); });
    };
    CHECK_THROWS_WITH(run(0), ContainsSubstring("positive"));
    pcb.vias.emplace_back();
    CHECK_THROWS_WITH(run(100), ContainsSubstring("unrouted"));
    pcb.vias.clear();
    group.type = SwapUnitType::Pairs;
    CHECK_THROWS_WITH(run(100), ContainsSubstring("single pins"));
    group.type = SwapUnitType::Pins;
    group.units.resize(9);
    CHECK_THROWS_WITH(run(100), ContainsSubstring("eight"));
    group.units.resize(3);
    group.units.front().terminals.at("pin") = "missing";
    CHECK_THROWS_WITH(run(100), ContainsSubstring("swap.pad_missing"));
}

// Synthetic buses. Vertical keepouts disconnect the regions even when a
// terminal across a boundary is much nearer than one in the same region.
using Position = std::pair<int, int>;
using pin_permutation::Order;

struct Bus {
    KiCadPcb pcb;
    SwapContract contract;
};

Bus bus(const std::vector<Position>& pins, const std::vector<Position>& targets,
        const std::vector<int>& barriers = {10}, bool extra_c = false) {
    std::ostringstream text, contract;
    text << R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")))";
    for (const int x : barriers) {
        text << R"((zone (net 0) (layers "F.Cu" "B.Cu")
 (keepout (tracks not_allowed) (vias not_allowed))
 (polygon (pts (xy )" << x - 1 << " 0) (xy " << x + 1 << " 0) (xy " << x + 1
             << " 20) (xy " << x - 1 << " 20))))";
    }
    contract << R"({"schema_version":1,"groups":[{"type":"pins","name":"bus","ref":"U1","pins":[)";
    for (std::size_t i = 0; i < pins.size(); ++i) contract << (i ? "," : "") << '"' << i + 1 << '"';
    contract << "]}]}";
    auto part = [&](const char* ref, const std::vector<Position>& pads) {
        text << R"((footprint "Test:Part" (layer "F.Cu") (at 0 0) (property "Reference" ")"
             << ref << R"(" (at 0 -2) (layer "F.SilkS")))";
        for (std::size_t i = 0; i < pads.size(); ++i) {
            text << "(pad \"" << i + 1 << "\" smd rect (at " << pads[i].first << ' ' << pads[i].second
                 << ") (size 0.8 0.8) (layers \"F.Cu\") (net \"D" << i << "\"))";
        }
        text << ')';
    };
    part("U1", pins);
    part("X1", targets);
    if (extra_c)
        text << R"((footprint "Test:Tap" (layer "F.Cu") (at 7 6)
 (property "Reference" "X2" (at 0 -2) (layer "F.SilkS"))
 (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net "D2"))))";
    text << ')';
    return {read_kicad_pcb(text.str()), parse_swap_contract_json(contract.str())};
}

void check_trial(const Board& board, const RouteResult& route) {
    REQUIRE(verify_routes(board, route, {}).empty());
    for (std::size_t i = 0; i < board.nets.size(); ++i)
        CHECK(krtest::copper_connected(board, route, static_cast<int>(i)) == route.nets[i].complete());
}

TEST_CASE("Bus matching has exact integer cost and a fixed lowest-column tie break", "[pin_assignment]") {
    const std::vector<std::vector<std::int64_t>> costs{{7, 4, 7, 2}, {4, 5, 1, 8}, {8, 2, 6, 5}, {3, 9, 1, 3}};
    const auto found = solve_hungarian(costs);
    std::vector<int> order{0, 1, 2, 3};
    std::int64_t best = 100;
    do {
        std::int64_t sum = 0;
        for (std::size_t i = 0; i < order.size(); ++i) sum += costs[i][order[i]];
        best = std::min(best, sum);
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(found.total_cost == best);
    CHECK(found.assignment == std::vector<int>{3, 2, 1, 0});
    CHECK(solve_hungarian({{4, 4, 4}, {4, 4, 4}, {4, 4, 4}}).assignment == std::vector<int>{0, 1, 2});

    // All four distances are equal. Only exchanging the pins closes the opens.
    const auto b = bus({{7, 3}, {13, 9}}, {{13, 3}, {7, 9}});
    const auto result = pin_permutation::select(b.pcb, b.contract, "bus");
    CHECK(result.matching == Order{0, 1});
    CHECK(result.best.destinations == Order{1, 0});
    CHECK(result.best.opens == 0);
}

TEST_CASE("Exchanges are charged before routing and reduced in the same order at 1, 4 and 8 threads",
          "[pin_assignment]") {
    const auto b = bus({{7, 3}, {13, 16}, {3, 3}, {17, 16}, {21, 16}},
                       {{13, 3}, {7, 16}, {3, 5}, {17, 14}, {21, 14}});
    pin_permutation::SearchOptions opt;
    opt.max_connections = 4;
    const auto declared = pin_permutation::select(b.pcb, b.contract, "bus", {}, {}, opt);
    CHECK(declared.matching == Order{0, 1, 2, 3, 4});
    CHECK(declared.trials == 0);
    CHECK(declared.best.opens == 2);
    CHECK(declared.selected.moves.empty());
    opt.max_connections = 9;
    const auto one = pin_permutation::select(b.pcb, b.contract, "bus", {}, {}, opt);
    CHECK(one.trials == 1);
    CHECK(one.connections_tried == 5);
    CHECK(one.best.destinations == Order{1, 0, 2, 3, 4});
    CHECK(one.best.closed == 2);
    CHECK(one.best.lost == 0);
    opt.max_connections = 50;
    for (int threads : {1, 4, 8}) {
        CAPTURE(threads);
        opt.threads = threads;
        const auto result = pin_permutation::select(b.pcb, b.contract, "bus", {}, {}, opt);
        CHECK(result.trials == 10);
        CHECK(result.connections_tried == 50);
        CHECK(result.best.score() == one.best.score());
        CHECK(result.best.expansions == one.best.expansions);
        CHECK(format_swap_record_json(result.selected) == format_swap_record_json(one.selected));
    }
}

TEST_CASE("A bus gain cannot trade away a net or split a partial pad component", "[pin_assignment]") {
    for (bool partial : {false, true}) {
        CAPTURE(partial);
        const auto b = bus({{7, 3}, {13, 14}, {23, 14}}, {{13, 16}, {23, 16}, {23, 3}}, {10, 20}, partial);
        const auto& group = b.contract.groups.front();
        pin_permutation::SearchOptions opt;
        opt.max_connections = partial ? 4 : 3;
        const auto result = pin_permutation::select(b.pcb, b.contract, "bus", {}, {}, opt);
        REQUIRE(result.matching == Order{1, 2, 0});
        const auto original = pin_permutation::route_trial(b.pcb, b.contract, group, {}, {}, opt.max_expansions,
                                                           {0, 1, 2}, nullptr);
        const auto swap = pin_permutation::route_trial(b.pcb, b.contract, group, {}, {}, opt.max_expansions,
                                                       result.matching, &original.route);
        check_trial(original.board, original.route);
        check_trial(swap.board, swap.route);
        CHECK(swap.trial.opens < original.trial.opens);
        CHECK(swap.trial.closed == 2);
        CHECK(swap.trial.lost == (partial ? 0 : 1));
        CHECK(result.trials == 1);
        CHECK(result.selected.moves.empty());
        CHECK(result.best.destinations == result.original.destinations);
    }
}

TEST_CASE("Bounded bus selection matches the full item 257 permutation table", "[pin_assignment][pin_permutation]") {
    int groups = 0, misses = 0, permutations = 0;
    auto compare = [&](const Bus& b, bool protect_third = false) {
        for (const auto& group : b.contract.groups) {
            CAPTURE(groups, group.name);
            int rows = 0;
            pin_permutation::Trial eligible{};
            int original_opens = 0;
            const auto exact = pin_permutation::measure(b.pcb, b.contract, group, {}, {}, 1'000'000,
                [&](const auto& trial, const Board& board, const RouteResult& route) {
                    // In the two loss fixtures, the third source is the only pin in
                    // its region. Moving it breaks its connection to the right tap.
                    if (rows == 0) original_opens = trial.opens;
                    if (rows == 0 || (trial.opens < original_opens && !trial.lost &&
                                      (!protect_third || trial.destinations.at(2) == 2) &&
                                      trial.score() < eligible.score()))
                        eligible = trial;
                    ++rows;
                    check_trial(board, route);
                });
            int expected = 1;
            for (int i = 2; i <= static_cast<int>(group.units.size()); ++i) expected *= i;
            REQUIRE(rows == expected);
            permutations += rows;
            const auto result = pin_permutation::select(b.pcb, b.contract, group.name);
            REQUIRE(result.selected.accepted);
            CHECK(result.original.score() == exact.original.score());
            const auto selected = pin_permutation::route_trial(b.pcb, b.contract, group, {}, {}, 1'000'000,
                                                               result.best.destinations, nullptr);
            check_trial(selected.board, selected.route);
            CHECK(selected.trial.score() == result.best.score());
            CHECK(result.best.score() == eligible.score());
            if (result.best.score() != exact.best.score()) {
                REQUIRE(protect_third);
                CHECK(exact.best.destinations[2] != 2);
                ++misses;
            }
            ++groups;
        }
    };
    compare({read_kicad_pcb(board_text), parse_swap_contract_json(contract_text)});
    std::string tie = board_text;
    constexpr std::string_view old_net = R"((net "A"))";
    tie.replace(tie.rfind(old_net), old_net.size(), R"((net "B"))");
    auto connector = parse_swap_contract_json(contract_text);
    connector.groups.erase(connector.groups.begin());
    compare({read_kicad_pcb(tie), connector});
    compare(bus({{7, 3}, {13, 9}}, {{13, 3}, {7, 9}}));
    compare(bus({{7, 3}, {13, 16}, {3, 3}}, {{13, 3}, {7, 16}, {3, 5}}));
    compare(bus({{7, 3}, {13, 16}, {3, 3}, {17, 16}}, {{13, 3}, {7, 16}, {3, 5}, {17, 14}}));
    compare(bus({{7, 3}, {13, 16}, {3, 3}, {17, 16}, {21, 16}},
                {{13, 3}, {7, 16}, {3, 5}, {17, 14}, {21, 14}}));
    const auto two_rounds = bus({{6, 3}, {10, 16}, {20, 3}, {24, 16}},
                                {{10, 3}, {6, 16}, {24, 3}, {20, 16}}, {8, 22});
    compare(two_rounds);
    const auto result = pin_permutation::select(two_rounds.pcb, two_rounds.contract, "bus");
    CHECK(result.matching == Order{0, 1, 2, 3});
    CHECK(result.trials > 6);
    CHECK(result.best.opens == 0);
    for (bool partial : {false, true})
        compare(bus({{7, 3}, {13, 14}, {23, 14}}, {{13, 16}, {23, 16}, {23, 3}}, {10, 20}, partial), true);
    CHECK(groups == 10);
    CHECK(permutations == 198);
    CHECK(5 * misses <= groups);
    CHECK(misses == 2);
}

TEST_CASE("A crossed 32-pin bus is solved in one additional route", "[pin_assignment]") {
    std::vector<Position> pins, targets;
    for (int i = 0; i < 16; ++i) {
        pins.emplace_back(3, i + 2);
        pins.emplace_back(17, i + 2);
        targets.emplace_back(19, i + 2);
        targets.emplace_back(5, i + 2);
    }
    const auto b = bus(pins, targets);
    const auto result = pin_permutation::select(b.pcb, b.contract, "bus");
    REQUIRE(result.selected.accepted);
    REQUIRE(result.matching.size() == 32);
    for (std::size_t i = 0; i < 32; ++i) CHECK(result.matching[i] == (i ^ 1u));
    CHECK(result.original.opens == 32);
    CHECK(result.trials == 1);
    CHECK(result.connections_tried == 32);
    CHECK(result.best.opens == 0);
    const auto row = pin_permutation::route_trial(b.pcb, b.contract, b.contract.groups.front(), {}, {}, 1'000'000,
                                                  result.best.destinations, nullptr);
    check_trial(row.board, row.route);
}

TEST_CASE("Bus search refuses invalid groups and budgets", "[pin_assignment]") {
    auto b = bus({{7, 3}, {13, 9}}, {{13, 3}, {7, 9}});
    pin_permutation::SearchOptions opt;
    const auto run = [&] { return pin_permutation::select(b.pcb, b.contract, "bus", {}, {}, opt); };
    auto& group = b.contract.groups.front();
    CHECK_THROWS_AS(pin_permutation::moves(group, {1}), std::invalid_argument);
    RouteResult empty;
    CHECK_THROWS_WITH(pin_permutation::route_trial(b.pcb, b.contract, group, {}, {}, 1'000'000, {0, 1}, &empty),
                      ContainsSubstring("incorrect net count"));
    const auto outside = bus({{7, 3}, {13, 9}}, {{40, 3}, {7, 9}});
    CHECK_THROWS_WITH(pin_permutation::select(outside.pcb, outside.contract, "bus"),
                      ContainsSubstring("copper does not confirm"));
    std::string repeated = b.pcb.raw_text;
    repeated.insert(repeated.find("(pad "), R"((pad "1" smd rect (at 3 3) (size 0.8 0.8) (layers "F.Cu") (net "D0")))");
    CHECK_THROWS_WITH(pin_permutation::select(read_kicad_pcb(repeated), b.contract, "bus"),
                      ContainsSubstring("one copper pad"));
    opt.max_connections = -1;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    opt.max_connections = 5;
    opt.threads = 0;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    opt.threads = 1;
    group.type = SwapUnitType::Channels;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    group.type = SwapUnitType::Pins;
    group.units.resize(513);
    CHECK_THROWS_AS(run(), std::invalid_argument);
    b.contract.groups.clear();
    CHECK_THROWS_AS(run(), std::invalid_argument);
}

}  // namespace
