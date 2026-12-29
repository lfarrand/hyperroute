// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/harness_cut_list.hpp"
#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

namespace {
using kr::harness_cut_list;

const std::string report = R"({
  "schema_version":1,"status":"pass","findings":[],
  "terminals":{"A.J1.1":{"instance":"A","net":"P"},"A.J1.2":{"instance":"A","net":"N"},
               "B.1":{},"C.1":{}},
  "wires":{"w2":{"from":"A.J1.2","to":"C.1"},"w1":{"from":"A.J1.1","to":"B.1"}}
})";

const std::string bundle = R"({
  "units":"mm",
  "branches":{"trunk":{"from":"A","to":"fork","length":100},
              "left":{"from":"fork","to":"B","length":20},
              "right":{"from":"C","to":"fork","length":30}},
  "ends":{"A.J1.1":{"node":"A","net":"P","part":"T1"},
          "A.J1.2":{"node":"A","net":"N","part":"T1"},
          "B.1":{"node":"B","net":null,"part":"T2"},
          "C.1":{"node":"C","net":null,"part":"T2"}},
  "wires":{
    "w1":[{"type":"Cu","path":["trunk","left"],"loop":0,"loop_source":"D1",
           "from":{"id":"A.J1.1","strip":2,"crimp":3,"source":"S1"},
           "to":{"id":"B.1","strip":4,"crimp":1,"source":"S2"}}],
    "w2":[{"type":"Cu","path":["trunk","right"],"loop":0,"loop_source":"D1",
           "from":{"id":"A.J1.2","strip":2,"crimp":3,"source":"S1"},
           "to":{"id":"C.1","strip":4,"crimp":1,"source":"S2"}}]}
})";

std::string change(std::string data, const std::string& before, const std::string& after) {
    const auto pos = data.find(before);
    REQUIRE(pos != std::string::npos);
    return data.replace(pos, before.size(), after);
}

kr::detail::JsonValue parsed(const std::string& data) {
    kr::detail::JsonValue result;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(data).parse(result, error));
    return result;
}

TEST_CASE("Shared trunk counts once per conductor in both cut lists", "[item617][golden]") {
    const auto list = harness_cut_list(report, bundle);
    CHECK(list.json == R"({"units":"mm","cuts":[{"wire":"w1","segment":1,"type":"Cu","length":130,"from":{"id":"A.J1.1","part":"T1","strip":2,"crimp":3,"source":"S1"},"to":{"id":"B.1","part":"T2","strip":4,"crimp":1,"source":"S2"},"run":120,"loop":0,"loop_source":"D1","path":["trunk","left"]},{"wire":"w2","segment":1,"type":"Cu","length":140,"from":{"id":"A.J1.2","part":"T1","strip":2,"crimp":3,"source":"S1"},"to":{"id":"C.1","part":"T2","strip":4,"crimp":1,"source":"S2"},"run":130,"loop":0,"loop_source":"D1","path":["trunk","right"]}],"stock":{"Cu":270},"terminals":{"T1":2,"T2":2},"splices":{}}
)");
    CHECK(list.csv == R"(kind,units,item,quantity,wire,segment,from,from_part,from_strip,from_crimp,from_source,to,to_part,to_strip,to_crimp,to_source,run,loop,loop_source,path
cut,mm,"Cu",130,"w1",1,"A.J1.1","T1",2,3,"S1","B.1","T2",4,1,"S2",120,0,"D1","[""trunk"",""left""]"
cut,mm,"Cu",140,"w2",1,"A.J1.2","T1",2,3,"S1","C.1","T2",4,1,"S2",130,0,"D1","[""trunk"",""right""]"
stock,mm,"Cu",270,,,,,,,,,,,,,,,,
terminals,each,"T1",2,,,,,,,,,,,,,,,,
terminals,each,"T2",2,,,,,,,,,,,,,,,,
)");
    const auto reordered = change(bundle, R"("units":"mm",)", "");
    const auto again = harness_cut_list(report, change(reordered, R"("ends":)", R"("units":"mm","ends":)"));
    CHECK(again.json == list.json);
    CHECK(again.csv == list.csv);
}

TEST_CASE("Inline splice cuts two stock types and counts one sleeve", "[item617]") {
    auto data = change(bundle, R"("ends":{)", R"("ends":{"S":{"node":"fork","splice":"SP"},)");
    data = change(data, R"("path":["trunk","left"])",
        R"("path":["trunk"],"loop":6,"loop_source":"D2",
           "from":{"id":"A.J1.1","strip":2,"crimp":3,"source":"S1"},
           "to":{"id":"S","strip":1,"crimp":0,"source":"SP1"}},
          {"type":"Al","path":["left"])");
    data = change(data, R"("from":{"id":"A.J1.1","strip":2,"crimp":3,"source":"S1"},
           "to":{"id":"B.1")", R"("from":{"id":"S","strip":2,"crimp":1,"source":"SP2"},
           "to":{"id":"B.1")");
    const auto result = parsed(harness_cut_list(report, data).json);
    const auto& cuts = result.obj_val.at("cuts").arr_val;
    REQUIRE(cuts.size() == 3);
    CHECK(cuts[0].obj_val.at("length").int_val == 112);
    CHECK(cuts[1].obj_val.at("length").int_val == 28);
    CHECK(cuts[1].obj_val.at("segment").int_val == 2);
    CHECK(result.obj_val.at("stock").obj_val.at("Cu").int_val == 252);
    CHECK(result.obj_val.at("stock").obj_val.at("Al").int_val == 28);
    CHECK(result.obj_val.at("splices").obj_val.at("SP").int_val == 1);
    CHECK(result.obj_val.at("terminals").obj_val.size() == 2);
    CHECK(result.obj_val.at("terminals").obj_val.at("T1").int_val == 2);
    CHECK_THROWS_AS(harness_cut_list(report, change(data, R"("id":"S")", R"("id":"B.1")")), std::invalid_argument);
    CHECK_THROWS_AS(harness_cut_list(report, change(data, R"("id":"S","strip":2)", R"("id":"C.1","strip":2)")), std::invalid_argument);
    CHECK_THROWS_AS(harness_cut_list(report, change(data, R"("strip":1,)", "")), std::invalid_argument);
}

TEST_CASE("A checked module splice can join several wires at one location", "[item617]") {
    const auto cable = R"({"schema_version":1,"status":"pass","findings":[],
        "terminals":{"S.1":{},"B.1":{},"C.1":{},"A.1":{}},
        "wires":{"w1":{"from":"S.1","to":"B.1"},"w2":{"from":"S.1","to":"C.1"},
                 "w3":{"from":"A.1","to":"S.1"}}})";
    auto data = change(bundle, R"("A.J1.1":{"node":"A","net":"P","part":"T1"},
          "A.J1.2":{"node":"A","net":"N","part":"T1"})",
          R"("S.1":{"node":"fork","splice":"Y"},"A.1":{"node":"A","net":null,"part":"T1"})");
    for (const auto* pin : {"A.J1.1", "A.J1.2"}) {
        data = change(data, pin, "S.1");
        data = change(data, R"("trunk",)", "");
    }
    data = change(data, R"("wires":{)", R"("wires":{"w3":[{"type":"Cu","path":["trunk"],"loop":0,"loop_source":"D",
        "from":{"id":"A.1","strip":1,"crimp":0,"source":"A"},
        "to":{"id":"S.1","strip":1,"crimp":0,"source":"Y"}}],)");
    const auto result = harness_cut_list(cable, data);
    CHECK(result.json.find(R"("stock":{"Cu":172},"terminals":{"T1":1,"T2":2},"splices":{"Y":1})") != std::string::npos);
    CHECK(result.csv.find(R"(splices,each,"Y",1,)") != std::string::npos);
    CHECK_THROWS_AS(harness_cut_list(change(cable, R"("S.1":{})", R"("S.1":{"instance":"S"})"), data), std::invalid_argument);
    CHECK_THROWS_AS(harness_cut_list(cable, change(data, R"("splice":"Y")", R"("splice":"Y","net":null)")), std::invalid_argument);
}

TEST_CASE("Unknown dimensions and allowances cannot give a cut list", "[item617]") {
    for (const auto* missing : {R"(,"length":20)", R"(,"strip":2)", R"(,"crimp":1)", R"(,"loop":0)",
                                R"(,"loop_source":"D1")", R"(,"source":"S2")", R"(,"part":"T2")",
                                R"(,"net":"N")", R"("units":"mm",)", R"("type":"Cu",)"}) {
        CAPTURE(missing);
        CHECK_THROWS_AS(harness_cut_list(report, change(bundle, missing, "")), std::invalid_argument);
    }
    for (const auto* wrong : {"null", "-1", "true", "0.5", "1e500", "NaN", R"("0")", "9223372036854775808"}) {
        CAPTURE(wrong);
        CHECK_THROWS_AS(harness_cut_list(report, change(bundle, R"("loop":0)", std::string(R"("loop":)") + wrong)), std::invalid_argument);
    }
    for (const auto* wrong : {R"("")", R"(" ")", R"("x\n")", "null"})
        CHECK_THROWS_AS(harness_cut_list(report, change(bundle, R"("S1")", wrong)), std::invalid_argument);
    CHECK_THROWS_AS(harness_cut_list(report, change(bundle, "100", "9223372036854775807")), std::overflow_error);
    CHECK_THROWS_AS(harness_cut_list(report, change(bundle, "100", "5000000000000000000")), std::overflow_error);
}

TEST_CASE("Reject inconsistent paths and unchecked cable identities", "[item617]") {
    const std::pair<std::string, std::string> errors[] = {
        {R"("mm")", R"("px")"}, {"100", "0"}, {R"("from":"A")", R"("from":"fork")"},
        {R"("trunk","left")", R"("trunk","bogus")"}, {R"("trunk","left")", R"("left")"},
        {R"("trunk","left")", R"("trunk","trunk")"}, {R"("trunk","left")", R"("trunk")"},
        {R"(["trunk","left"])", "[]"}, {R"("id":"B.1")", R"("id":"C.1")"},
        {R"("id":"B.1")", R"("id":"D.1")"}, {R"("w2")", R"("w3")"},
        {R"("w2")", R"("w1")"}, {R"("wires":{)", R"("wires":{"extra":[],)"},
        {R"("net":"P")", R"("net":"N")"}, {R"("net":null)", R"("net":"P")"},
        {R"("ends":{)", R"("ends":{"extra":{"node":"A","splice":"P"},)"},
        {R"("part":"T2")", R"("splice":"S")"}, {R"("path":)", R"("pixels":)"},
        {R"("w1":[)", R"("w1":[],"unused":[)"}, {R"("w1":[)", R"("w1":[null,)"},
    };
    for (const auto& [before, after] : errors) {
        CAPTURE(before, after);
        CHECK_THROWS_AS(harness_cut_list(report, change(bundle, before, after)), std::invalid_argument);
    }
    const std::pair<std::string, std::string> faults[] = {
        {"pass", "fail"}, {"[]", "[{}]"}, {"version\":1", "version\":2"},
        {R"("B.1":{})", R"("B.1":{"absent":"missing_pad"})"}, {R"("B.1":{})", R"("D.1":{})"},
        {R"("instance":"A")", R"("instance":"B")"}, {R"("to":"B.1")", R"("to":"A.J1.1")"},
        {R"("to":"B.1")", R"("to":"missing")"}, {R"("B.1":{})", R"("B.1":null)"}
    };
    for (const auto& [before, after] : faults) {
        CAPTURE(before, after);
        CHECK_THROWS_AS(harness_cut_list(change(report, before, after), bundle), std::invalid_argument);
    }
}

TEST_CASE("Units and quoted part data survive both exports", "[item617]") {
    auto data = change(bundle, "mm", "um");
    data = change(data, "T1", R"(a,\"b\\c)");
    const auto list = harness_cut_list(report, data);
    const auto rows = kr::detail::read_csv(list.csv, "harness");
    for (const auto& row : rows) REQUIRE(row.size() == 20);
    CHECK(rows.at(1)[1] == "um");
    CHECK(rows.at(1)[7] == R"(a,"b\c)");
    CHECK(parsed(list.json).obj_val.at("terminals").obj_val.at(rows.at(1)[7]).int_val == 1);
}

}  // namespace
