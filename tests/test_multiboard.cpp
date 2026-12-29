// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/multiboard.hpp"
#include "strict_json.hpp"

#include <cmath>
#include <string>

namespace {
using kr::audit_multiboard;
using kr::detail::JsonValue;
using Text = std::string;

const Text identity = "[[0,0,0],[1,0,0],[0,1,0],[0,0,1]]";
const Text fixed = R"("transform":[[0,0,6],[1,0,0],[0,1,0],[0,0,1]],)";
const Text stack = R"({
 "schema_version":1,"units":"mm","root":"A","clearance_mm":0.25,
 "boards":{
  "A":{"transform":[[0,0,0],[1,0,0],[0,1,0],[0,0,1]],"solids":{
    "pcb":[{"min":[-2,-2,-1],"max":[22,2,0]}],
    "J1":[{"min":[-1,-1,0],"max":[1,1,4],"mating":true}]}},
  "B":{"transform":[[0,0,6],[1,0,0],[0,1,0],[0,0,1]],"solids":{
    "pcb":[{"min":[-2,-2,0],"max":[22,2,1]}],
    "J2":[{"min":[-1,-1,-4],"max":[1,1,0],"mating":true}]}}},
 "mates":{"M":{
  "kind":"mezzanine","mapping":"direct","engagement_mm":[1,3],"lateral_mm":0.1,"angular_deg":1,
  "a":{"board":"A","ref":"J1","origin":[0,0,4],"axis":[0,0,1],"key":[0,1,0],"pin1":[0,1,0],
       "pins":[["1","VCC"],["2","GND"]]},
  "b":{"board":"B","ref":"J2","origin":[0,0,-4],"axis":[0,0,-1],"key":[0,1,0],"pin1":[0,1,0],
       "pins":[["1","VCC"],["2","GND"]]}}}
})";

void change(Text& j, const Text& before, const Text& after) {
    const auto at = j.rfind(before);
    REQUIRE(at != Text::npos);
    j.replace(at, before.size(), after);
}

JsonValue report(const Text& input, const Text& expected) {
    const auto text = audit_multiboard(input);
    INFO(text);
    JsonValue result;
    Text error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(result, error));
    REQUIRE(result.obj_val.at("status").str_val == expected);
    return result;
}

bool has(const JsonValue& j, const Text& code) {
    for (const auto& finding : j.obj_val.at("findings").arr_val)
        if (finding.obj_val.at("code").str_val == code) return true;
    return false;
}

Text derived() {
    Text j = stack;
    change(j, fixed, "");
    change(j, R"("kind":)", R"("seat_mm":2,"kind":)");
    return j;
}

TEST_CASE("Mezzanine reports the same witnesses after propagation and a common motion", "[item614][golden]") {
    const Text golden =
        R"({"schema_version":1,"mates":{"M":{"a":"A.J1","b":"B.J2","engagement_mm":2,)"
        R"("lateral_mm":0,"face_deg":0,"key_deg":0,"pin1_deg":0}},"collisions":[],)"
        R"("closest":{"a":"A.J1.0","b":"B.pcb.0","face_a":1,"face_b":0,"gap_mm":2,"margin_mm":1.75},)"
        R"("connections":[["A.J1.1","B.J2.1"],["A.J1.2","B.J2.2"]],"findings":[],"pose_valid":true,"status":"pass"})";
    CHECK(audit_multiboard(stack) == golden);
    const auto out = report(stack, "pass");
    const auto& closest = out.obj_val.at("closest").obj_val;
    CHECK(closest.at("gap_mm").num_val == 2);
    CHECK(closest.at("margin_mm").num_val == 1.75);
    CHECK(closest.at("a").str_val == "A.J1.0");
    CHECK(closest.at("b").str_val == "B.pcb.0");
    CHECK(out.obj_val.at("mates").obj_val.at("M").obj_val.at("engagement_mm").num_val == 2);
    CHECK(out.obj_val.at("connections").arr_val.at(0).arr_val.at(0).str_val == "A.J1.1");
    auto j = derived();
    CHECK(audit_multiboard(j) == audit_multiboard(stack));
    change(j, identity, "[[40,10,5],[0,1,0],[0,0,1],[1,0,0]]");
    CHECK(audit_multiboard(j) == audit_multiboard(stack));
    change(j, R"("root":"A")", R"("root":"B")");
    change(j, R"("transform":[[40,10,5],[0,1,0],[0,0,1],[1,0,0]],)", "");
    change(j, R"("B":{"solids")", R"("B":{)" + fixed + R"("solids")");
    CHECK(audit_multiboard(j) == audit_multiboard(stack));
}

TEST_CASE("Right angle, card edge and coplanar mates constrain the board planes", "[item614]") {
    Text j = derived();
    change(j, "[0,0,-4]", "[4,0,0]");
    change(j, "[0,0,-1]", "[1,0,0]");
    change(j, "[-1,-1,-4]", "[0,-1,-1]");
    change(j, "[1,1,0]", "[4,1,1]");
    change(j, "[-2,-2,0]", "[-1,-2,-2]");
    change(j, "[22,2,1]", "[0,2,2]");
    CHECK(has(report(j, "fail"), "stack_angle"));
    change(j, "mezzanine", "right_angle");
    report(j, "pass");
    change(j, "right_angle", "card_edge");
    report(j, "pass");
    change(j, "card_edge", "coplanar");
    CHECK(has(report(j, "fail"), "coplanarity"));
    change(j, "[0,0,4]", "[-4,0,0]");
    change(j, R"("axis":[0,0,1])", R"("axis":[-1,0,0])");
    change(j, "[-1,-1,0]", "[-4,-1,-1]");
    change(j, "[1,1,4]", "[0,1,1]");
    change(j, "[-2,-2,-1]", "[0,-2,-2]");
    change(j, "[22,2,0]", "[1,2,2]");
    report(j, "pass");
}

TEST_CASE("Reversed keys and swapped supply pins fail independently of clearance", "[item614]") {
    auto j = stack;
    change(j, R"("key":[0,1,0])", R"("key":[0,-1,0])");
    CHECK(has(report(j, "fail"), "key_polarity"));
    change(j, R"("pin1":[0,1,0])", R"("pin1":[0,-1,0])");
    const auto result = report(j, "fail");
    CHECK(has(result, "pin1"));
    CHECK(has(result, "key_polarity"));
    CHECK(has(result, "net_mismatch"));
    CHECK(result.obj_val.at("connections").arr_val.at(0).arr_val.at(1).str_val == "B.J2.2");
    CHECK_FALSE(result.obj_val.at("pose_valid").bool_val);
}

TEST_CASE("A physical row must map every pin exactly once", "[item614]") {
    auto j = stack;
    change(j, R"(,["2","GND"])", "");
    CHECK(has(report(j, "fail"), "pin_count"));
    j = stack;
    change(j, R"(["1","VCC"],["2","GND"])", R"(["9","GND"],["8","VCC"])");
    CHECK(has(report(j, "fail"), "net_mismatch"));
    change(j, "direct", "mirrored_row");
    report(j, "pass");
    change(j, R"("mirrored_row")", R"("explicit_table","table":{"1":"8","2":"9"})");
    report(j, "pass");
    change(j, R"("2":"9")", R"("2":"8")");
    CHECK(has(report(j, "unassessed"), "invalid_mapping"));
}

TEST_CASE("Spacer height includes both engagement limits and rejects excess tilt or offset", "[item614]") {
    for (int height : {4, 5, 7, 8}) {
        Text j = stack;
        change(j, "[0,0,6]", "[0,0," + std::to_string(height) + "]");
        const bool ok = height == 5 || height == 7;
        CHECK(has(report(j, ok ? "pass" : "fail"), "engagement") == !ok);
    }
    Text j = stack;
    change(j, "[0,0,6]", "[0.1,0,6]");
    report(j, "pass");
    change(j, "[0.1,0,6]", "[0.101,0,6]");
    CHECK(has(report(j, "fail"), "lateral"));
    change(j, R"("axis":[0,0,-1])", R"("axis":[0.6,0,-0.8])");
    CHECK(has(report(j, "fail"), "face_angle"));
}

TEST_CASE("Two connectors must close the same rigid loop", "[item614]") {
    auto j = derived();
    const auto start = j.find(R"("M":)");
    auto second = j.substr(start, j.rfind('}') - start);
    second.erase(second.rfind('}'));
    change(second, R"("M":)", R"("N":)");
    change(second, "J1", "J3");
    change(second, "J2", "J4");
    change(second, "[0,0,4]", "[10,0,4]");
    change(second, "[0,0,-4]", "[10,0,-4]");
    j.insert(start, second + ",");
    change(j, R"("J1":[)", R"("J3":[{"min":[9,-1,0],"max":[11,1,4],"mating":true}],"J1":[)");
    change(j, R"("J2":[)", R"("J4":[{"min":[9,-1,-4],"max":[11,1,0],"mating":true}],"J2":[)");
    report(j, "pass");
    change(j, "[10,0,-4]", "[10.2,0,-4]");
    auto bad = report(j, "fail");
    CHECK(has(bad, "lateral"));
    CHECK_FALSE(bad.obj_val.at("pose_valid").bool_val);
    change(j, "[10.2,0,-4]", "[10,0,-3.8]");
    CHECK(has(report(j, "fail"), "seat"));
}

TEST_CASE("Tall parts, boards, and nonmating connector regions keep exact margins", "[item614]") {
    auto j = stack;
    change(j, R"("J1":[)", R"("U1":[{"min":[5,0,0],"max":[6,1,5]}],"J1":[)");
    change(j, R"("J2":[)", R"("U2":[{"min":[5,0,-2],"max":[6,1,0]}],"J2":[)");
    auto bad = report(j, "fail");
    auto closest = bad.obj_val.at("closest").obj_val;
    CHECK(closest.at("a").str_val == "A.U1.0");
    CHECK(closest.at("b").str_val == "B.U2.0");
    CHECK(closest.at("margin_mm").num_val == -1.25);
    change(j, "[5,0,-2]", "[5,0,-0.9]");
    CHECK(has(report(j, "fail"), "clearance"));
    change(j, "[5,0,-0.9]", "[5,0,-0.75]");
    report(j, "pass");
    change(j, "[6,1,5]", "[6,1,6]");
    CHECK(report(j, "fail").obj_val.at("collisions").arr_val.size() == 2);
    j = stack;
    change(j, R"("mating":true)", R"("mating":false)");
    CHECK(has(report(j, "fail"), "clearance"));
    j = stack;
    change(j, "[22,2,0]", "[22,2,6]");
    change(j, "0.25", "0");
    CHECK(report(j, "fail").obj_val.at("collisions").arr_val.size() >= 2);
}

TEST_CASE("Convex face geometry gives a Euclidean vertex gap and refuses an open shell", "[item614]") {
    auto j = stack;
    change(j, R"("J1":[)", R"("U1":[{"vertices":[[5,0,0],[6,0,0],[5,1,0],[5,0,5]],
        "faces":[[0,2,1],[0,1,3],[1,2,3],[2,0,3]]}],"J1":[)");
    change(j, R"("J2":[)", R"("U2":[{"min":[5.3,0,-0.6],"max":[6,1,0]}],"J2":[)");
    const auto result = report(j, "pass");
    CHECK(std::abs(result.obj_val.at("closest").obj_val.at("gap_mm").num_val - 0.5) < 1e-12);
    change(j, ",[2,0,3]", "");
    CHECK(has(report(j, "unassessed"), "missing_geometry"));
}

TEST_CASE("Missing constraints and geometry never certify a stack", "[item614]") {
    for (const auto& [before, after] :
         std::vector<std::pair<Text, Text>>{{fixed, ""},
                                            {R"("root":"A",)", ""},
                                            {R"("mm")", R"("inch")"},
                                            {"[1,1,0]", "[1,1]"},
                                            {R"("key":[0,1,0],)", ""},
                                            {R"("axis":[0,0,-1])", R"("axis":[0,0,0])"},
                                            {R"("mates":)", R"("unknown":)"},
                                            {identity, "[[0,0,0],[1,0,0],[0,1,0],[0,0,-1]]"},
                                            {R"("schema_version":1)", R"("schema_version":2)"},
                                            {R"("VCC")", R"("")"},
                                            {R"("J2":[)", R"("U1":[)"},
                                            {R"("max":[1,1,0],)", ""}}) {
        auto j = stack;
        change(j, before, after);
        CHECK_FALSE(report(j, "unassessed").obj_val.at("pose_valid").bool_val);
    }
    CHECK(has(report("{", "unassessed"), "invalid_json"));
    auto j = stack;
    change(j, fixed, "");
    CHECK(has(report(j, "unassessed"), "free_translation"));
    change(j, "[1,3]", "[2,2]");
    report(j, "pass");
    change(j, R"("boards":{)", R"("boards":{"C":{"solids":{"pcb":[{"min":[1,1,1],"max":[2,2,2]}]}},)");
    CHECK(has(report(j, "unassessed"), "disconnected_board"));
}
}  // namespace
