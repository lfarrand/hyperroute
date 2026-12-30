// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/physics_revision_diff.hpp"
#include "strict_json.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {

using Engine = kr::PhysicsRevisionDiffEngine;
using Json = kr::detail::JsonValue;
const std::string a(64, 'a'), b(64, 'b'), c(64, 'c');
const std::string settings = R"("settings":{"frequency_MHz":100,"rise_time_ns":1,"delay_ns":0.2,
    "stimulus_V":3.3,"ambient_C":25,"model":"field","extraction_scope":"board"})";

std::string report(const std::string& sha, const std::string& contents,
                   const std::string& conditions = settings) {
    return R"({"schema_version":1,"board_sha256":")" + sha + "\"," + conditions + "," + contents + "}";
}

std::string pair_row(const std::string& victim, const std::string& values) {
    return R"({"aggressor_net":"TX","victim_net":")" + victim + R"(","ref_conductor":"GND",)" + values + "}";
}

std::string pairs(const std::string& rows) {
    return R"("pairs":[)" + rows + "]";
}

const std::string initial = report(a, pairs(pair_row("RX", R"("C_pF":0.07,"L_uH":0.002,"pickup_mV":19.02)")));
const std::string final_report = report(b, pairs(pair_row("RX", R"("C_fF":40,"L_nH":1.25,"pickup_uV":450)")));

Json parsed(const kr::PhysicsRevisionDiff& diff) {
    Json root;
    std::string error;
    const auto json = diff.json();
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    return root;
}

kr::PhysicsRevisionRow single(const kr::PhysicsRevisionDiff& diff) {
    REQUIRE(diff.rows.size() == 1);
    return diff.rows.front();
}

}  // namespace

TEST_CASE("A historical pickup reduction stays tied to the two extracted boards", "[physics_revision_diff]") {
    const auto diff = Engine::compare(initial, final_report, c);
    CHECK(diff.baseline_sha256 == a);
    CHECK(diff.candidate_sha256 == b);
    CHECK(diff.displayed_board_sha256 == c);
    CHECK(diff.displayed_board_needs_extraction);
    CHECK_FALSE(diff.has_individual_regression);
    const auto row = single(diff);
    CHECK(row.status == "IMPROVED");
    CHECK(row.delta.at("C_fF") == -30);
    CHECK(row.delta.at("L_nH") == -0.75);
    CHECK(row.delta.at("pickup_mV") == Catch::Approx(-18.57));
    REQUIRE(row.improvement_ratio.has_value());
    CHECK(*row.improvement_ratio == Catch::Approx(42.27).margin(0.005));
    const auto root = parsed(diff);
    CHECK(root.obj_val.at("displayed_board_needs_extraction").bool_val);
    const auto& obj = root.obj_val.at("rows").arr_val.front().obj_val;
    CHECK(obj.at("improvement_ratio").num_val == *row.improvement_ratio);
    CHECK(obj.at("delta_pickup_mV").num_val == row.delta.at("pickup_mV"));
    CHECK(obj.at("ratio_reason").kind == Json::Kind::Null);
    for (const auto& table : {diff.html(), diff.text()}) {
        CHECK(table.find("Displayed board needs extraction") < table.find("42.27x"));
        CHECK(table.find("42.27x") != std::string::npos);
        for (const auto& sha : {a, b, c}) CHECK(table.find(sha) != std::string::npos);
    }
    const auto current = Engine::compare(initial, final_report, std::string(64, 'B'));
    CHECK_FALSE(current.displayed_board_needs_extraction);
    CHECK(current.text().find("needs extraction") == std::string::npos);
    CHECK(Engine::compare(initial, final_report, a).displayed_board_needs_extraction);
}

TEST_CASE("Solver settings are checked after unit conversion and row overrides", "[physics_revision_diff]") {
    const auto same = report(b, pairs(pair_row("RX", R"("C_fF":70,"L_nH":2,"pickup_V":0.01902)")),
        R"("settings":{"frequency_Hz":100000000,"edge_time_ps":1000,"delay_ps":200,"stimulus_mV":3300,
           "ambient_C":25,"model":"field","extraction_scope":"board"})");
    CHECK(single(Engine::compare(initial, same, b)).status == "UNCHANGED");
    for (const auto& field : {"frequency_Hz", "edge_time_ns", "delay_ns", "stimulus_V", "ambient_C",
                              "model", "extraction_scope"}) {
        const std::string key(field);
        const auto value = key == "model" || key == "extraction_scope" ? "\"other\"" : "42";
        const auto changed = report(b, pairs(pair_row("RX", R"("pickup_mV":1,"settings":{")" + key + "\":" + value + "}")));
        const auto diff = Engine::compare(initial, changed, b);
        const auto row = single(diff);
        CHECK(row.status == "INCOMPARABLE_SETTINGS");
        CHECK(row.differing_parameters == std::vector<std::string>{key});
        CHECK(row.delta.empty());
        CHECK_FALSE(row.improvement_ratio);
        CHECK(diff.text().find(key) != std::string::npos);
        const auto obj = parsed(diff).obj_val.at("rows").arr_val.front().obj_val;
        CHECK(obj.at("ratio").kind == Json::Kind::Null);
        CHECK(obj.at("delta_pickup_mV").kind == Json::Kind::Null);
    }
    const auto missing = report(b, pairs(pair_row("RX", R"("pickup_mV":1)")), R"("settings":{})");
    CHECK(single(Engine::compare(missing, missing, b)).status == "UNASSESSED");
    CHECK(single(Engine::compare(missing, initial, b)).differing_parameters.size() == 7);
    CHECK(single(Engine::compare(initial, missing, b)).differing_parameters.size() == 7);
}

TEST_CASE("A swapped direction or a lost reference cannot earn a ratio", "[physics_revision_diff]") {
    for (const auto& other : {
        R"({"aggressor_net":"RX","victim_net":"TX","ref_conductor":"GND","pickup_mV":1})",
        R"({"aggressor_net":"TX","victim_net":"RX","ref_conductor":"shield","pickup_mV":1})",
        R"({"aggressor_net":"TX","victim_net":"RX","pickup_mV":1})"}) {
        const auto diff = Engine::compare(initial, report(b, pairs(other)), b);
        REQUIRE(diff.rows.size() == 2);
        for (const auto& row : diff.rows) {
            CHECK((row.status == "INCOMPARABLE" || row.status == "UNASSESSED"));
            CHECK_FALSE(row.improvement_ratio);
            CHECK(row.delta.empty());
        }
    }
}

TEST_CASE("Regressed victims sort first even when the sum of pickups falls", "[physics_revision_diff]") {
    const auto p = pair_row("A", R"("pickup_mV":20)");
    const auto q = pair_row("Z", R"("pickup_mV":1)");
    const auto r = pair_row("A", R"("pickup_mV":1)");
    const auto s = pair_row("Z", R"("pickup_mV":2)");
    const auto diff = Engine::compare(report(a, pairs(p + "," + q)), report(b, pairs(r + "," + s)), b);
    const auto reordered = Engine::compare(report(a, pairs(q + "," + p)), report(b, pairs(s + "," + r)), b);
    CHECK(diff.json() == reordered.json());
    CHECK(diff.html() == reordered.html());
    CHECK(diff.text() == reordered.text());
    REQUIRE(diff.rows.size() == 2);
    CHECK(diff.has_individual_regression);
    CHECK(diff.rows.front().identity.at("victim_net") == "Z");
    CHECK(diff.rows.front().status == "REGRESSED");
    CHECK(diff.rows.front().improvement_ratio == 0.5);
    CHECK(diff.rows[1].status == "IMPROVED");
    CHECK(diff.text().find("REGRESSED") < diff.text().find("IMPROVED"));
    CHECK(diff.html().find("#net-Z") < diff.html().find("#net-A"));
}

TEST_CASE("Pickup floors and extreme ratios never emit nonfinite values", "[physics_revision_diff]") {
    auto pickup = [](const std::string& value) {
        return report(b, pairs(pair_row("RX", "\"pickup_mV\":" + value)));
    };
    for (const auto& value : {"0", "0.00009"}) {
        const auto diff = Engine::compare(pickup("1"), pickup(value), b, 0.0001);
        const auto row = single(diff);
        CHECK_FALSE(row.improvement_ratio);
        CHECK(row.ratio_reason == "below_resolution_floor");
        const auto obj = parsed(diff).obj_val.at("rows").arr_val.front().obj_val;
        CHECK(obj.at("ratio").kind == Json::Kind::Null);
        CHECK(obj.at("improvement_ratio").kind == Json::Kind::Null);
        CHECK(obj.at("ratio_reason").str_val == row.ratio_reason);
    }
    CHECK(single(Engine::compare(pickup("0"), pickup("0.0001"), b, 0.0001)).improvement_ratio == 0);
    for (const auto& x : {"1e300", "1e-300"}) {
        const auto diff = Engine::compare(pickup(x), pickup(x[2] == '-' ? "1e300" : "1e-300"), b);
        CHECK(single(diff).ratio_reason == "ratio_out_of_range");
        CHECK(parsed(diff).obj_val.at("rows").arr_val.size() == 1);
    }
    const auto only_c = report(a, pairs(pair_row("RX", R"("C_pF":1e-7)")));
    CHECK(single(Engine::compare(only_c, only_c, a)).ratio_reason == "missing_pickup");
    CHECK(single(Engine::compare(initial, final_report, b, 0.5)).ratio_reason == "below_resolution_floor");
}

TEST_CASE("Load cases keep rail, heat and loss separate and check ambient", "[physics_revision_diff]") {
    const auto before = report(a, R"("load_cases":[
        {"name":"rated","net":"VDD","T_peak_C":60,"joule_W":1,"ir_mV":50},
        {"name":"stress","part":"U1","T_peak_C":90,"joule_mW":2500,"ir_V":0.15}])");
    const auto after = report(b, R"("load_cases":[
        {"name":"stress","part":"U1","T_peak_C":80,"joule_W":2,"ir_uV":151000},
        {"name":"rated","net":"VDD","T_peak_C":55,"joule_mW":900,"ir_mV":40}])");
    const auto diff = Engine::compare(before, after, b);
    REQUIRE(diff.rows.size() == 2);
    CHECK(diff.has_individual_regression);
    const auto& stress = diff.rows.front();
    CHECK(stress.identity.at("name") == "stress");
    CHECK(stress.status == "REGRESSED");
    CHECK(stress.delta.at("T_peak_C") == -10);
    CHECK(stress.delta.at("joule_W") == -0.5);
    CHECK(stress.delta.at("ir_mV") == 1);
    CHECK(diff.rows.back().status == "IMPROVED");
    CHECK(diff.html().find("href=\"#part-U1\"") != std::string::npos);
    CHECK(parsed(diff).obj_val.at("rows").arr_val.front().obj_val.at("delta_ir_mV").num_val == 1);
    const auto changed = report(b, R"("load_cases":[{"name":"rated","net":"VDD","T_peak_C":10,
        "settings":{"ambient_C":-5,"extraction_scope":"cutout"}}])");
    const auto mismatch = Engine::compare(before, changed, c);
    CHECK(mismatch.rows.front().status == "INCOMPARABLE_SETTINGS");
    CHECK(mismatch.rows.front().differing_parameters == std::vector<std::string>{"ambient_C", "extraction_scope"});
    CHECK(mismatch.rows.front().delta.empty());
    CHECK(mismatch.rows.back().status == "REMOVED");
}

TEST_CASE("Audit severities, absent checks and an omitted audit are distinct", "[physics_revision_diff]") {
    const auto before = report(a, R"("findings":[
        {"id":"A","severity":"critical"},{"id":"B","severity":"pass","part":"R1"},
        {"id":"C","severity":"warning"},{"id":"D","severity":"error"},
        {"id":"E","severity":"info"},{"id":"F","severity":"error"}])");
    const auto after = report(b, R"("findings":[
        {"id":"G","severity":"critical"},{"id":"E","severity":"unassessed"},
        {"id":"F","severity":"incomparable"},{"id":"C","severity":"warning"},
        {"id":"B","severity":"error","part":"R1"},{"id":"A","severity":"info"}])");
    const auto diff = Engine::compare(before, after, b);
    REQUIRE(diff.rows.size() == 7);
    CHECK(diff.rows[0].identity.at("id") == "B");
    CHECK(diff.rows[0].status == "REGRESSED");
    CHECK(diff.rows[1].status == "IMPROVED");
    CHECK(diff.rows[2].status == "UNCHANGED");
    CHECK(diff.rows[3].status == "REMOVED");
    CHECK(diff.rows[4].status == "UNASSESSED");
    CHECK(diff.rows[5].status == "INCOMPARABLE");
    CHECK(diff.rows[6].status == "NEWLY_ADDED");
    CHECK(diff.text().find("pass\terror") != std::string::npos);
    CHECK(parsed(diff).obj_val.at("rows").arr_val.size() == 7);
    const auto absent = Engine::compare(before, final_report, c);
    for (const auto& row : absent.rows) CHECK(row.status == "UNASSESSED");
    CHECK_FALSE(absent.has_individual_regression);
}

TEST_CASE("Failed and partial results cannot manufacture a gain", "[physics_revision_diff]") {
    const auto failed = report(b, R"("ok":false,"pairs":[])");
    for (const auto& diff : {Engine::compare(initial, failed, b), Engine::compare(failed, initial, c)}) {
        CHECK(diff.displayed_board_needs_extraction);
        CHECK(diff.html().find("extraction failed") != std::string::npos);
        CHECK(single(diff).status == "UNASSESSED");
        CHECK_FALSE(single(diff).improvement_ratio);
    }
    for (const auto& fields : {R"("ok":false,"pickup_mV":0.5)", R"("ok":true)", R"("C_fF":3)", R"("pickup_mV":1)"}) {
        const auto diff = Engine::compare(initial, report(b, pairs(pair_row("RX", fields))), b);
        CHECK(single(diff).status == "UNASSESSED");
        CHECK_FALSE(single(diff).improvement_ratio);
    }
    const auto failed_row = report(b, pairs(pair_row("RX", R"("ok":false)")));
    const auto partial = Engine::compare(failed_row, failed_row, b);
    CHECK(partial.displayed_board_needs_extraction);
    CHECK(partial.html().find("Displayed board needs extraction") != std::string::npos);
    const auto empty = report(b, pairs(""));
    CHECK(single(Engine::compare(empty, initial, a)).status == "NEWLY_ADDED");
    CHECK(single(Engine::compare(initial, empty, b)).status == "REMOVED");
    CHECK(Engine::compare(empty, empty, b).rows.empty());
}

TEST_CASE("Exports quote labels and use local reversible net and part links", "[physics_revision_diff]") {
    const auto data = report(a, R"("findings":[{"id":"<script>&","net":"a/\"b","part":"U1","severity":"error"},
        {"id":"second","net":"a/\"b","severity":"warning"}])");
    const auto diff = Engine::compare(data, data, a);
    const auto html = diff.html();
    CHECK(html.find("<script>") == std::string::npos);
    CHECK(html.find("&lt;script&gt;&amp;") != std::string::npos);
    CHECK(html.find("href=\"#net-a_2F_22b\"") != std::string::npos);
    CHECK(html.find("id=\"net-a_2F_22b\"") != std::string::npos);
    CHECK(html.find("id=\"part-U1\"") != std::string::npos);
    CHECK(html.find("href=\"#row-2\"") != std::string::npos);
    CHECK(html.find("<caption>") != std::string::npos);
    CHECK(html.find("scope=\"rowgroup\"") != std::string::npos);
    CHECK(html.find("scope=\"row\"") != std::string::npos);
    CHECK(html.find("scope=\"col\"") != std::string::npos);
    CHECK(html.find("forced-colors") != std::string::npos);
    CHECK(parsed(diff).obj_val.at("rows").arr_val.front().obj_val.at("identity").obj_val.at("net").str_val == "a/\"b");
}

TEST_CASE("Reject malformed, ambiguous and out-of-range reports", "[physics_revision_diff]") {
    const auto item = pair_row("Z", R"("pickup_mV":2)");
    for (const auto& input : {report("bad", pairs("")), report(std::string(64, 'z'), pairs("")),
                              report(b, pairs(item + "," + item)),
                              report(b, pairs(pair_row("X", R"("C_fF":1,"C_pF":1)"))),
                              report(b, pairs(pair_row("X", R"("pickup_mV":-1)"))),
                              report(b, pairs(pair_row("X", R"("pickup_V":1e308)"))),
                              report(b, pairs(pair_row("X", R"("pickup_kV":3)"))),
                              report(b, pairs(pair_row("X", R"("pickup_mV":NaN)"))),
                              report(b, pairs(pair_row("X", R"("pickup_mV":1,"pickup_mV":2)"))),
                              report(b, pairs(pair_row("X\\nY", R"("pickup_mV":3)"))),
                              report(b, R"("findings":[{"id":"X","severity":"unknown"}])"),
                              report(b, pairs(""), R"("settings":{"edge_time_ps":5,"rise_time_ns":1})")}) {
        CAPTURE(input);
        CHECK_THROWS_AS(Engine::compare(initial, input, c), std::invalid_argument);
    }
    CHECK_THROWS_AS(Engine::compare(initial, final_report, ""), std::invalid_argument);
    CHECK_THROWS_AS(Engine::compare(initial, final_report, b, -1), std::invalid_argument);
    CHECK_THROWS_AS(Engine::compare(initial, final_report, b, std::numeric_limits<double>::infinity()),
                    std::invalid_argument);
    const auto low = report(a, R"("load_cases":[{"name":"hot","T_peak_C":-1e308}])");
    const auto high = report(b, R"("load_cases":[{"name":"hot","T_peak_C":1e308}])");
    CHECK_THROWS_AS(Engine::compare(low, high, b), std::invalid_argument);
}
