// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/interval_verify.hpp"
#include "kr/cli.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using Int = std::int64_t;
using Json = kr::detail::JsonValue;

Json check(const std::string& row, bool passed) {
    const auto result = kr::verify_intervals("[" + row + "]");
    REQUIRE(result.passed == passed);
    Json report;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(result.json).parse(report, error));
    REQUIRE(report.obj_val.at("passed").bool_val == passed);
    return report.obj_val.at("checks").arr_val.at(0);
}

// Use small factors to calculate the bounds independently with signed division.
struct Corners {
    Int lo = std::numeric_limits<Int>::max(), hi = std::numeric_limits<Int>::min();

    void include(Int numerator, Int divisor = 1) {
        lo = std::min(lo, numerator / divisor - (numerator % divisor < 0));
        hi = std::max(hi, numerator / divisor + (numerator % divisor > 0));
    }

    void compare(const Json& row, const std::string& key = "bounds") const {
        const auto& bounds = row.obj_val.at(key).arr_val;
        CHECK(bounds.at(0).int_val == lo);
        CHECK(bounds.at(1).int_val == hi);
    }
};
}  // namespace

TEST_CASE("Interval checks include all divider corners and both voltage signs", "[intervals]") {
    check(R"({"kind":"divider","vin":[10,10],"r1":[5,5],"r2":[5,5],"limits":[4,6]})", true);
    const auto result = check(R"({"kind":"divider","vin":[9,11],"r1":[4,6],"r2":[4,6],"limits":[4,6]})", false);
    const auto bipolar = check(R"({"kind":"divider","vin":[-9,11],"r1":[4,6],"r2":[4,6],"limits":[-6,7]})", true);
    Corners positive, signed_input;
    for (int a : {4, 6})
        for (int b : {4, 6}) {
            for (int v : {9, 11}) positive.include(v * b, a + b);
            for (int v : {-9, 11}) signed_input.include(v * b, a + b);
        }
    positive.compare(result);
    signed_input.compare(bipolar);
}

TEST_CASE("Interval checks include impedance extrema inside the etch range", "[intervals]") {
    const std::string table = R"(,"table":[[2,42],[5,55],[8,43],[10,49]],"limits":[46,48]})";
    check(R"({"kind":"impedance","width":7,"etch":0)" + table, true);
    const auto result = check(R"({"kind":"impedance","width":7,"etch":3)" + table, false);
    Corners z;
    for (int w = 4; w <= 10; ++w) {
        if (w <= 5) z.include(42 * (5 - w) + 55 * (w - 2), 3);
        else if (w <= 8) z.include(55 * (8 - w) + 43 * (w - 5), 3);
        else z.include(43 * (10 - w) + 49 * (w - 8), 2);
    }
    z.compare(result);
    Corners{46, 47}.compare(check(
        R"({"kind":"impedance","width":2,"etch":0,"table":[[1,50],[4,40]],"limits":[46,47]})", true));
}

TEST_CASE("Interval checks include independent delay and skew corners", "[intervals]") {
    check(R"({"kind":"timing","a":[[4,4],[5,5]],"b":[[5,5],[4,4]],"limits":[12,30],"skew":[-5,5]})", true);
    const auto result = check(
        R"({"kind":"timing","a":[[3,5],[4,6]],"b":[[4,6],[3,5]],"limits":[12,30],"skew":[-5,5]})", false);
    Corners a, b, skew;
    for (int x : {3, 5})
        for (int y : {4, 6})
            for (int u : {4, 6})
                for (int v : {3, 5}) {
                    a.include(x * y);
                    b.include(u * v);
                    skew.include(x * y - u * v);
                }
    a.compare(result, "a");
    b.compare(result, "b");
    skew.compare(result, "skew");
    check(R"({"kind":"timing","a":[[4,4],[5,6]],"b":[[5,5],[4,4]],"limits":[12,23],"skew":[-5,5]})", false);
}

TEST_CASE("Interval checks include all junction temperature and dimension corners", "[intervals]") {
    check(R"({"kind":"junction","ta":[25000,25000],"vin":[5000,5000],"vout":[3300,3300],"load":[100,100],"theta":[40,40],"max":32000})", true);
    const auto result = check(
        R"({"kind":"junction","ta":[24000,26000],"vin":[4901,5101],"vout":[3200,3400],"load":[91,111],"theta":[39,41],"max":32000})", false);
    Corners tj;
    for (int ta : {24000, 26000})
        for (int vin : {4901, 5101})
            for (int vout : {3200, 3400})
                for (int load : {91, 111})
                    for (int theta : {39, 41})
                        tj.include(ta * 1000 + (vin - vout) * load * theta, 1000);
    tj.compare(result);
    check(R"({"kind":"dimensions","terms":[[10,10],[-3,-3],[2,2]],"limits":[8,10]})", true);
    Corners stack;
    for (int x : {9, 11})
        for (int y : {-4, -2})
            for (int z : {1, 3}) stack.include(x + y + z);
    stack.compare(check(R"({"kind":"dimensions","terms":[[9,11],[-4,-2],[1,3]],"limits":[8,10]})", false));
}

TEST_CASE("Slot bounds allow diagonal travel on a wall", "[intervals]") {
    const std::string slot = R"({"kind":"slot","x":[0,2],"y":[0,10],"a":[-3,4],"b":[5,4],)";
    // The short path has two 3-4-5 vectors and a width of 2. The other end is farther away.
    for (int thickness : {0, 5}) {
        const int expected = thickness ? 13 : 12;
        const auto row = slot + R"("thickness":)" + std::to_string(thickness) + R"(,"minimum":)";
        for (int minimum : {expected, expected + 1}) {
            const auto result = check(row + std::to_string(minimum) + "}", minimum == expected);
            CHECK(result.obj_val.at("lower_bound").int_val == expected);
        }
    }
    for (int a : {1, 4})
        for (int b : {2, 5}) {
            const auto row = R"({"kind":"slot","x":[1,3],"y":[0,6],"a":[1,)" + std::to_string(a) +
                             R"(],"b":[3,)" + std::to_string(b) + R"(],"thickness":0,"minimum":0})";
            CHECK(check(row, true).obj_val.at("lower_bound").int_val == 2 + std::min(a + b, 12 - a - b));
        }
}

TEST_CASE("The rail report gives the cut location and the current shortfall", "[intervals]") {
    const std::string start = R"([{"kind":"rail","source":0,"sink":3,"load":6,"edges":[["track",0,1,1,2,[8,8]],["via",2,1,-7,4,)";
    const std::string end = R"(],["pour",2,3,5,6,[10,10]]]}])";
    REQUIRE(kr::verify_intervals(start + "[6,6]" + end).passed);
    const auto input = start + "[4,8]" + end;
    const auto report = kr::verify_intervals(input);
    CHECK_FALSE(report.passed);
    CHECK(report.json == R"({"checks":[{"kind":"rail","max_flow":4,"flows":[4,-4,4],"cut_capacity":4,"cut":[{"index":1,"kind":"via","x":-7,"y":4,"capacity":4}],"shortfall":2,"passed":false}],"passed":false})" "\n");
    CHECK(kr::verify_intervals(input).json == report.json);
    check(R"({"kind":"rail","source":0,"sink":1,"load":1,"edges":[]})", false);
}

TEST_CASE("All cuts and edge currents agree on small copper networks", "[intervals]") {
    // The middle edge can carry current in either direction. The last two edges are parallel.
    constexpr int from[] = {0, 0, 1, 1, 2, 2}, to[] = {1, 2, 2, 3, 3, 3};
    for (int mask = 0; mask < 64; ++mask) {
        std::array<int, 6> capacities{};
        std::string row = R"({"kind":"rail","source":0,"sink":3,"load":3,"edges":[)";
        for (int i = 0; i < 6; ++i) {
            capacities[i] = (mask & (1 << i)) ? i % 3 + 1 : 0;
            if (i) row += ",";
            row += R"(["track",)" + std::to_string(from[i]) + "," + std::to_string(to[i]) +
                   ",0,0,[" + std::to_string(capacities[i]) + ",3]]";
        }
        int best = 100;
        for (int side : {1, 3, 5, 7}) {
            int cut = 0;
            for (int i = 0; i < 6; ++i)
                if (((side >> from[i]) ^ (side >> to[i])) & 1) cut += capacities[i];
            best = std::min(best, cut);
        }
        const auto result = check(row + "]}", best >= 3);
        CHECK(result.obj_val.at("cut_capacity").int_val == best);
        CHECK(result.obj_val.at("max_flow").int_val == best);
        std::array<Int, 4> balance{};
        for (int i = 0; i < 6; ++i) {
            const auto flow = result.obj_val.at("flows").arr_val.at(i).int_val;
            CHECK(flow >= -capacities[i]);
            CHECK(flow <= capacities[i]);
            balance[from[i]] += flow;
            balance[to[i]] -= flow;
        }
        CHECK(balance == std::array<Int, 4>{best, 0, 0, -best});
    }
}

TEST_CASE("Interval checks retain all integer bits and refuse overflow", "[intervals]") {
    Corners{-4611686018427387904LL, 4611686018427387904LL}.compare(check(
        R"({"kind":"divider","vin":[-9223372036854775808,9223372036854775807],"r1":[9223372036854775807,9223372036854775807],"r2":[9223372036854775807,9223372036854775807],"limits":[-4611686018427387904,4611686018427387904]})", true));
    Corners{9007199254740993LL, 9007199254740993LL}.compare(check(
        R"({"kind":"junction","ta":[0,0],"vin":[9007199254740993,9007199254740993],"vout":[0,0],"load":[100,100],"theta":[10,10],"max":9007199254740993})", true));
    check(R"({"kind":"rail","source":0,"sink":1,"load":9223372036854775807,"edges":[["via",1,0,0,0,[9223372036854775807,9223372036854775807]]]})", true);
    for (auto input : {
         R"([{"kind":"dimensions","terms":[[9223372036854775807,9223372036854775807],[1,1]],"limits":[0,1]}])",
         R"([{"kind":"dimensions","terms":[[-9223372036854775808,0],[-1,0]],"limits":[0,1]}])",
         R"([{"kind":"timing","a":[[1,9223372036854775807],[1,2]],"b":[[1,1],[1,1]],"limits":[0,1],"skew":[0,1]}])",
         R"([{"kind":"junction","ta":[0,1],"vin":[1,9223372036854775807],"vout":[0,0],"load":[1,9223372036854775807],"theta":[1,100],"max":1}])",
         R"([{"kind":"slot","x":[-9223372036854775808,1],"y":[1,2],"a":[-9223372036854775808,1],"b":[1,1],"thickness":0,"minimum":1}])",
         R"([{"kind":"rail","source":0,"sink":1,"load":1,"edges":[["via",0,1,1,1,[9223372036854775807,9223372036854775807]],["track",1,0,1,1,[1,1]]]}])"})
        CHECK_THROWS_AS(kr::verify_intervals(input), std::overflow_error);
}

TEST_CASE("Interval checks reject incomplete inputs and unsupported geometry", "[intervals]") {
    for (auto input : {
        "{", "[]", "[{}]", R"([{"kind":"other"}])", R"([{"kind":"divider"}])",
        R"([{"kind":"dimensions","terms":[],"limits":[0,1]}])",
        R"([{"kind":"dimensions","terms":[[1,2]],"limits":[1,0]}])",
        R"([{"kind":"dimensions","terms":[[1,2]],"limits":[1,9223372036854775808]}])",
        R"([{"kind":"divider","vin":[0,1],"r1":[0,0],"r2":[1,1],"limits":[0,1]}])",
        R"([{"kind":"divider","vin":[0,1.0],"r1":[1,1],"r2":[1,1],"limits":[0,1]}])",
        R"([{"kind":"impedance","width":2,"etch":1,"table":[[2,10],[3,12]],"limits":[0,20]}])",
        R"([{"kind":"impedance","width":2,"etch":1,"table":[[1,10],[2,12]],"limits":[0,20]}])",
        R"([{"kind":"impedance","width":2,"etch":0,"table":[[2,10],[2,12]],"limits":[0,20]}])",
        R"([{"kind":"slot","x":[0,2],"y":[1,4],"a":[1,2],"b":[4,2],"thickness":2,"minimum":1}])",
        R"([{"kind":"rail","source":1,"sink":1,"load":3,"edges":[]}])",
        R"([{"kind":"rail","source":0,"sink":1,"load":3,"edges":[["via",0,1,1,2,[-1,3]]]}])",
        R"([{"kind":"rail","source":0,"sink":1,"load":3,"edges":[["pad",0,1,1,2,[1,3]]]}])"})
        CHECK_THROWS_AS(kr::verify_intervals(input), std::invalid_argument);
}

TEST_CASE("The interval command checks every record without a board", "[intervals]") {
    const auto directory = std::filesystem::temp_directory_path() /
        ("kr-507-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(std::filesystem::create_directory(directory));
    const auto file = (directory / "intervals.json").string();
    std::ostringstream out, err;
    CHECK(kr::run_cli({"--verify-intervals"}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--input", "board", "--verify-intervals", file}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--verify-intervals", "--help"}, out, err) == kr::kExitUsage);
    std::ofstream(file) << "[]";
    CHECK(kr::run_cli({"--verify-intervals", file}, out, err) == kr::kExitError);
    CHECK(out.str().empty());
    CHECK_FALSE(err.str().empty());
    err.str("");
    const std::string ok = R"({"kind":"dimensions","terms":[[2,2]],"limits":[1,2]})";
    const std::string fail = R"({"kind":"dimensions","terms":[[2,3]],"limits":[1,2]})";
    std::ofstream(file) << "[" << ok << "]";
    CHECK(kr::run_cli({"--verify-intervals", file}, out, err) == kr::kExitOk);
    CHECK(out.str() == kr::verify_intervals("[" + ok + "]").json);
    out.str("");
    std::ofstream(file) << "[" << fail << "," << ok << "]";
    CHECK(kr::run_cli({"--verify-intervals", file}, out, err) == kr::kExitDrcFailed);
    CHECK(out.str() == R"({"checks":[{"kind":"dimensions","bounds":[2,3],"passed":false},{"kind":"dimensions","bounds":[2,2],"passed":true}],"passed":false})" "\n");
    CHECK(err.str().empty());
    CHECK(std::filesystem::remove(file));
    CHECK(std::filesystem::remove(directory));
}
