// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>

#include "../src/strict_json.hpp"
#include "kr/two_sided_groups.hpp"

namespace {
using namespace kr;
using Side = PlacerSide;

PlacerPart part(std::string ref, double x, double half = 100) {
    PlacerPart p;
    p.ref = ref;
    p.pos_um = {x, 500};
    p.local_courtyard_um = {-half, -half, half, half};
    return p;
}

PlacerBoard fixture() {
    PlacerBoard board;
    board.outline_um = {{0, 0}, {4000, 0}, {4000, 1000}, {0, 1000}};
    board.parts = {part("A", 500), part("B", 1500), part("C", 2500)};
    return board;
}

std::string conflict(PlacerBoard& board, const TwoSidedRules& rules, const std::string& kind) {
    const auto before = board;
    const auto result = solve_two_sided_groups(board, rules);
    CHECK(result.groups.empty());
    const auto& json = result.certificate_json;
    INFO(json);
    REQUIRE(verify_side_certificate(board, rules, json));
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(value, error));
    CHECK(value.obj_val.at("kind").str_val == kind);
    CHECK(value.obj_val.at("scope").str_val == "fixed_poses");
    for (std::size_t i = 0; i < board.parts.size(); ++i) CHECK(board.parts[i].side == before.parts[i].side);
    return json;
}

TEST_CASE("The capacitor group changes side with the BGA", "[item509]") {
    auto board = fixture();
    board.parts = {part("U1", 1200, 450), part("C2", 1450), part("C1", 950)};
    const auto rules = parse_two_sided_groups(R"({"relations":[
        {"id":"host","kind":"under_ic","ref":"C1","target":"U1"},
        {"id":"bypass","kind":"same_side_as","ref":"C1","target":"C2"},
        {"id":"other","kind":"under_ic","ref":"C2","target":"U1"}],"second_pass_cost_um":10000})");
    const auto result = solve_two_sided_groups(board, rules);
    REQUIRE(result.certificate_json.empty());
    REQUIRE(result.groups.size() == 1);
    CHECK(result.groups[0].base.at("U1") == Side::Back);
    CHECK(result.groups[0].base.at("C1") == Side::Front);
    CHECK_FALSE(result.groups[0].mirror);
    CHECK(board.parts[0].side == Side::Back);
    CHECK(board.parts[1].side == Side::Front);
    CHECK(board.parts[2].side == Side::Front);
    REQUIRE(flip_two_sided_group(board, rules, "C2"));
    CHECK(board.parts[0].side == Side::Front);
    CHECK(board.parts[1].side == Side::Back);
    CHECK(board.parts[2].side == Side::Back);
    REQUIRE(flip_two_sided_group(board, rules, "U1"));
    board.parts[1].allow_side_flip = false;
    CHECK_FALSE(flip_two_sided_group(board, rules, "C1"));
    CHECK(board.parts[0].side == Side::Back);
    CHECK(board.parts[2].side == Side::Front);
    CHECK_FALSE(flip_two_sided_group(board, rules, "absent"));
}

TEST_CASE("Under IC needs positive overlap after the mirror", "[item509]") {
    auto board = fixture();
    auto rules = parse_two_sided_groups(R"({"relations":[
        {"id":"u","kind":"under_ic","ref":"A","target":"B"}]})");
    board.parts[0].local_courtyard_um = {100, -50, 300, 50};
    board.parts[1].pos_um.x = 900;
    const auto proof = conflict(board, rules, "under_ic");
    board.parts[1].pos_um.x -= 1;
    CHECK_FALSE(verify_side_certificate(board, rules, proof));
    REQUIRE(solve_two_sided_groups(board, rules).certificate_json.empty());
    CHECK(board.parts[0].side == Side::Front);
    CHECK(board.parts[1].side == Side::Back);
    CHECK_FALSE(flip_two_sided_group(board, rules, "A"));
}

TEST_CASE("The second pass must save more than its cost", "[item509]") {
    auto board = fixture();
    board.parts.resize(2);
    board.parts[0].locked = true;
    for (auto& p : board.parts) {
        PlacerPin pin;
        pin.name = "1";
        pin.net_name = "VCC";
        pin.local_pos_um = {p.locked ? 0.0 : 50.0, 0};
        p.pins.push_back(pin);
    }
    board.nets.push_back({"VCC", 2, 0});
    CHECK(two_sided_score(board, 200) == 2100);
    for (int cost : {201, 200, 199}) {
        TwoSidedRules rules;
        rules.second_pass_cost_um = cost;
        const auto result = solve_two_sided_groups(board, rules);
        REQUIRE(result.groups.size() == 2);
        CHECK(result.groups[1].mirror == (cost < 200));
        CHECK(board.parts[1].side == (cost < 200 ? Side::Back : Side::Front));
        CHECK(two_sided_score(board, cost) == std::min(2100, 1900 + cost));
    }
    CHECK_THROWS_AS(two_sided_score(board, -1), std::invalid_argument);
}

TEST_CASE("An odd cycle gives the same minimal proof in either input order", "[item509]") {
    auto board = fixture();
    auto rules = parse_two_sided_groups(R"({"relations":[
        {"id":"ab","kind":"same_side_as","ref":"A","target":"B"},
        {"id":"bc","kind":"opposite_side_of","ref":"B","target":"C"},
        {"id":"ac","kind":"same_side_as","ref":"A","target":"C"},
        {"id":"redundant","kind":"same_side_as","ref":"A","target":"B"}]})");
    const auto proof = conflict(board, rules, "odd_cycle");
    CHECK(proof.find("redundant") == std::string::npos);
    CHECK(proof.find(R"("refs":["A","B","C"])") != std::string::npos);
    CHECK(proof.find(R"("relaxations":[{"remove":"ab"},{"remove":"ac"},{"remove":"bc"}])") != std::string::npos);
    std::reverse(board.parts.begin(), board.parts.end());
    std::reverse(rules.relations.begin(), rules.relations.end());
    CHECK(conflict(board, rules, "odd_cycle") == proof);
    for (const std::string field : {"ab", "remove", "odd_cycle", "front", "refs"}) {
        auto bad = proof;
        bad.replace(bad.find(field), field.size(), "bad");
        CHECK_FALSE(verify_side_certificate(board, rules, bad));
    }
    CHECK_FALSE(verify_side_certificate(board, rules, "{}"));
    CHECK_FALSE(verify_side_certificate(board, rules, "{"));
    rules.relations.erase(rules.relations.begin());
    for (std::size_t i = 0; i < 3; ++i) {
        auto reduced = rules;
        reduced.relations.erase(reduced.relations.begin() + i);
        CHECK(solve_two_sided_groups(board, reduced).certificate_json.empty());
        CHECK_FALSE(verify_side_certificate(board, reduced, proof));
    }
}

TEST_CASE("A chain cannot put fixed front and back parts on the same side", "[item509]") {
    auto board = fixture();
    board.parts[0].locked = true;
    auto rules = parse_two_sided_groups(R"({"relations":[
        {"id":"ab","kind":"same_side_as","ref":"A","target":"B"},
        {"id":"bc","kind":"same_side_as","ref":"B","target":"C"}],
        "fixed":[{"id":"pin","ref":"C","side":"back"}]})");
    auto proof = conflict(board, rules, "fixed_face");
    for (auto id : {"@fixed/A", "ab", "bc", "pin"}) CHECK(proof.find(id) != std::string::npos);
    CHECK_FALSE(flip_two_sided_group(board, rules, "B"));
    board.parts[0].locked = false;
    auto result = solve_two_sided_groups(board, rules);
    REQUIRE(result.groups.size() == 1);
    CHECK(result.groups[0].mirror);
    for (const auto& p : board.parts) CHECK(p.side == Side::Back);
}

TEST_CASE("Keepouts and height limits block the two assignments", "[item509]") {
    auto board = fixture();
    auto rules = parse_two_sided_groups(R"({
        "relations":[{"id":"link","kind":"opposite_side_of","ref":"A","target":"B"}],
        "keepouts":[{"id":"left","side":"front","rect_um":[0,0,1000,1000]},
                    {"id":"right","side":"front","rect_um":[1000,0,2000,1000]}]})");
    const auto proof = conflict(board, rules, "keepout");
    CHECK(proof.find("left") != std::string::npos);
    CHECK(proof.find("right") != std::string::npos);
    rules.zones.pop_back();
    REQUIRE(solve_two_sided_groups(board, rules).certificate_json.empty());
    CHECK(board.parts[0].side == Side::Back);
    CHECK(board.parts[1].side == Side::Front);
    CHECK_FALSE(flip_two_sided_group(board, rules, "B"));
    rules = parse_two_sided_groups(R"({"heights_um":{"A":51},
        "height_zones":[{"id":"low","side":"front","rect_um":[0,0,1400,1000],"max_height_um":50},
                        {"id":"lid","side":"back","rect_um":[0,0,600,500],"max_height_um":0}]})");
    const auto height = conflict(board, rules, "height");
    CHECK(height.find(R"("refs":["A"])") != std::string::npos);
    rules.heights_um["A"] = 50;
    REQUIRE(solve_two_sided_groups(board, rules).certificate_json.empty());
    CHECK(board.parts[0].side == Side::Front);
    rules.heights_um.clear();
    CHECK_THROWS_AS(solve_two_sided_groups(board, rules), std::invalid_argument);
}

TEST_CASE("Two courtyards exceed the free area on one side", "[item509]") {
    auto board = fixture();
    board.parts = {part("A", 500, 500), part("B", 1400, 500)};
    // Two 1 mm squares cannot fit in the 1.9 mm by 1 mm front strip.
    auto rules = parse_two_sided_groups(R"({"keepouts":[
        {"id":"edge","side":"front","rect_um":[1900,0,4000,1000]},
        {"id":"empty_back","side":"back","rect_um":[0,0,4000,1000]}]})");
    const auto proof = conflict(board, rules, "courtyard");
    CHECK(proof.find("@pair/0/1") != std::string::npos);
    CHECK(proof.find("empty_back") != std::string::npos);
    CHECK(proof.find(R"("edge")") == std::string::npos);
    board.parts[1].pos_um.x = 1500;
    CHECK_FALSE(verify_side_certificate(board, rules, proof));
    conflict(board, rules, "keepout");
    rules.zones[0].rect_um.x0 = 2000;
    CHECK(solve_two_sided_groups(board, rules).certificate_json.empty());
}

TEST_CASE("An empty section preserves the original placement", "[item509]") {
    auto board = fixture();
    board.parts[0].side = Side::Back;
    board.parts[1].angle_deg = 90;
    board.parts[2].pos_um.x = 1500;
    const auto before = board;
    auto result = solve_two_sided_groups(board, parse_two_sided_groups("{}"));
    CHECK(result.groups.empty());
    CHECK(result.certificate_json.empty());
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        CHECK(board.parts[i].side == before.parts[i].side);
        CHECK(board.parts[i].pos_um.x == before.parts[i].pos_um.x);
        CHECK(board.parts[i].angle_deg == before.parts[i].angle_deg);
    }
}

TEST_CASE("An empty section gives the same placement report bytes", "[item509]") {
    auto board = fixture();
    board.outline_um = {{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}};
    const auto baseline = place_board(board);
    REQUIRE(baseline.ok);
    REQUIRE(solve_two_sided_groups(board, {}).certificate_json.empty());
    const auto result = place_board(board);
    REQUIRE(result.ok);
    CHECK(result.report.to_json() == baseline.report.to_json());
}

TEST_CASE("An odd number of opposite links includes the IC link", "[item509]") {
    auto board = fixture();
    board.parts[0] = part("A", 1000, 450);
    board.parts[1] = part("B", 1200);
    auto rules = parse_two_sided_groups(R"({"relations":[
        {"id":"a","kind":"under_ic","ref":"B","target":"A"},
        {"id":"b","kind":"opposite_side_of","ref":"B","target":"C"},
        {"id":"c","kind":"opposite_side_of","ref":"A","target":"C"}]})");
    const auto proof = conflict(board, rules, "odd_cycle");
    CHECK(proof.find("under_ic") != std::string::npos);
}

TEST_CASE("The side schema rejects incomplete or ambiguous input", "[item509]") {
    for (auto bad : {
        R"({"extra":[]})", R"({"fixed":1})", R"({"relations":[],"relations":[]})",
        R"({"heights_um":[]})", R"({"heights_um":{"A":-1}})", R"({"second_pass_cost_um":-1})",
        R"({"fixed":[{"id":"p","ref":"A","side":"both"}]})",
        R"({"relations":[{"id":"r","kind":"wrong"}]})",
        R"({"keepouts":[{"id":"z","side":"front","rect_um":[0,1]}]})",
        R"({"keepouts":[{"id":"z","side":"front","rect_um":[0,1,1,1]}]})",
        R"({"keepouts":[{"id":"z","side":"front","rect_um":[0,0,1,1],"max_height_um":1}]})",
        R"({"height_zones":[{"id":"z","side":"front","rect_um":[0,0,1,1]}]})",
        R"({"fixed":[{"id":"@bad","ref":"A","side":"back"}]})",
        R"({"fixed":[{"id":"p","ref":"A","side":"back"},{"id":"p","ref":"B","side":"front"}]})"}) {
        INFO(bad);
        CHECK_THROWS_AS(parse_two_sided_groups(bad), std::invalid_argument);
    }
    auto board = fixture();
    TwoSidedRules rules;
    rules.heights_um["unknown"] = 1;
    CHECK_THROWS_AS(solve_two_sided_groups(board, rules), std::invalid_argument);
    rules.heights_um.clear();
    rules.fixed.push_back({"pin", "A", Side::Back});
    board.parts[1].ref = "A";
    CHECK_THROWS_AS(solve_two_sided_groups(board, rules), std::invalid_argument);
}

TEST_CASE("The proof preserves special characters in part names and rule IDs", "[item509]") {
    auto board = fixture();
    board.parts[0].ref = "A\"\\\n";
    auto rules = parse_two_sided_groups(R"({"relations":[
        {"id":"\"\\\n","ref":"A\"\\\n","target":"A\"\\\n","kind":"opposite_side_of"}]})");
    const auto proof = conflict(board, rules, "odd_cycle");
    CHECK(proof.find(R"(A\"\\\u000a)") != std::string::npos);
}

// Compare each result with the eight assignments. Include fixed parts and
// missing edges so that the test also checks disconnected groups.
TEST_CASE("All three-part side graphs agree with direct enumeration", "[item509]") {
    for (int graph = 0; graph < 27; ++graph) {
        for (int pins = 0; pins < 27; ++pins) {
            auto board = fixture();
            TwoSidedRules rules;
            int edge = graph, pin = pins;
            for (int i = 0; i < 3; ++i, edge /= 3, pin /= 3) {
                if (edge % 3)
                    rules.relations.push_back({std::string("e") + std::to_string(i), board.parts[i].ref,
                        board.parts[(i + 1) % 3].ref, edge % 3 == 1 ? SideRelationKind::Same : SideRelationKind::Opposite});
                if (pin % 3)
                    rules.fixed.push_back({std::string("p") + std::to_string(i), board.parts[i].ref,
                                           pin % 3 == 1 ? Side::Front : Side::Back});
            }
            auto legal = [&](int mask) {
                int e = graph, f = pins;
                for (int i = 0; i < 3; ++i, e /= 3, f /= 3) {
                    const int x = (mask >> i) & 1;
                    const int y = (mask >> ((i + 1) % 3)) & 1;
                    if (e % 3 && (x ^ y) != e % 3 - 1) return false;
                    if (f % 3 && x != f % 3 - 1) return false;
                }
                return true;
            };
            bool feasible = false;
            for (int m = 0; m < 8; ++m) feasible |= legal(m);
            const auto result = solve_two_sided_groups(board, rules);
            CAPTURE(graph, pins);
            REQUIRE(result.certificate_json.empty() == feasible);
            if (feasible) {
                int mask = 0;
                for (int i = 0; i < 3; ++i)
                    if (board.parts[i].side == Side::Back) mask |= 1 << i;
                REQUIRE(legal(mask));
            } else {
                REQUIRE(verify_side_certificate(board, rules, result.certificate_json));
            }
        }
    }
}

}  // namespace
