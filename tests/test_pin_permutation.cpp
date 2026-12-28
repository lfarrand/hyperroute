// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <set>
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

}  // namespace
