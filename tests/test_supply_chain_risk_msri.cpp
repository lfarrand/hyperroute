// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/supply_chain_risk_msri.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <catch2/catch_test_macros.hpp>
#ifdef KR_MSRI_SQLITE
#include <sqlite3.h>
#endif
#include <algorithm>
#include <cmath>
#include <memory>
#include <sstream>

namespace {
using namespace kr::msri;
using Catch::Approx;
const std::string fields =
    "date,part,pinout_sha256,supplier,fab,commodity,cost_micros,available,lead_days,nrnd,eol,region,ltb";
const auto pins = kr::input_sha256("1 VCC 2 GND");
const auto swapped = kr::input_sha256("2 VCC 1 GND");
const std::string stamp = "2027-01-01T12:30:45Z";

std::string row(const std::string &id, const std::string &data, const std::string &digest = pins) {
    return stamp + "," + id + "," + digest + "," + data + "\n";
}
const auto market = fields + "\n" + row("A", "S,F,0402 X7R,1000000,20,10|10,,,EU,") +
                    row("B", "T,F,0402 X7R,1500000,8,10|10,,,JP,") +
                    row("C", "U,H,0603 X7R,1800000,20,10|10,,,JP,") +
                    row("D", "W,G,Resistor,100000,10,10|10,,,EU,");
const std::vector<Line> design{{"A", 2, {}, {"B", "C"}, pins}, {"D", 1, {}, {}, pins}};

const Outage &loss(const Assessment &a, std::string_view kind, std::string_view name) {
    const auto it = std::find_if(a.outages.begin(), a.outages.end(),
                                 [&](const auto &o) { return o.kind == kind && o.name == name; });
    REQUIRE(it != a.outages.end());
    return *it;
}

#ifdef KR_MSRI_SQLITE
std::string database(const std::string &sql) {
    sqlite3 *raw = nullptr;
    REQUIRE(sqlite3_open(":memory:", &raw) == SQLITE_OK);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    REQUIRE(sqlite3_exec(raw, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_int64 size{};
    std::unique_ptr<unsigned char, decltype(&sqlite3_free)> image(sqlite3_serialize(raw, "main", &size, 0),
                                                                  sqlite3_free);
    REQUIRE(image);
    return {reinterpret_cast<const char *>(image.get()), static_cast<size_t>(size)};
}
#endif

TEST_CASE("902 UTC age and calendar horizons agree for each local format", "[msri]") {
    auto check = [](const std::string &bytes, Format format) {
        auto run = [&](std::string_view now) { return simulate(bytes, format, now, 1, 1, {{"A", 1}}); };
        const auto r = run("2027-01-02T12:30:45Z");
        CHECK(r.age_seconds == 86400);
        CHECK(r.snapshot_timestamp == stamp);
        CHECK(r.bom.lead_mean_days == 15);
        CHECK(r.bom.lead_variance_days2 == 25);
        CHECK(r.bom.lead_sigma_days == 5);
        CHECK(r.bom.lead_p95_days == 20);
        CHECK(r.bom.index == Approx(50 + 20. / 3));
        const auto &h = r.bom.curve;
        REQUIRE(h.size() == 6);
        CHECK(h[0].active_pct == 100);
        CHECK(h[2].nrnd_pct == 100);
        CHECK(h[4].days == 1096);
        CHECK(h[4].ltb_pct == 100);
        CHECK(h[4].nrnd_pct == 0);
        CHECK(h[5].eol_pct == 100);
        CHECK(h[5].ltb_pct == 0);
        CHECK_THROWS_WITH(run("2027-01-02T12:30:46Z"), "stale or future supply snapshot");
        CHECK_THROWS(run("2027-01-01T12:30:44Z"));
    };
    const auto csv = fields + "\n" + row("A", "S,F,C,10,10,10|20,2028-01-02,2032-01-02,EU,2030-01-02");
    check(csv, Format::csv);
    auto json =
        R"([{"date":")" + stamp + R"(","part":"A","pinout_sha256":")" + pins +
        R"(","supplier":"S","fab":"F","commodity":"C","cost_micros":10,"available":10,)"
        R"("lead_days":"10|20","nrnd":"2028-01-02","eol":"2032-01-02","region":"EU","ltb":"2030-01-02"}])";
    check(json, Format::json);
    json.erase(json.find(stamp), stamp.size());
    CHECK_THROWS(simulate(json, Format::json, stamp, 1, 1, {{"A", 1}}));
#ifdef KR_MSRI_SQLITE
    auto sql = "CREATE TABLE supply_snapshot(" + fields + "); INSERT INTO supply_snapshot VALUES('" + stamp +
               "','A','" + pins + "','S','F','C',10,10,'10|20','2028-01-02','2032-01-02','EU','2030-01-02')";
    check(database(sql), Format::sqlite);
    for (auto suffix : {"; UPDATE supply_snapshot SET date=''", "; UPDATE supply_snapshot SET date=NULL",
                        "; ALTER TABLE supply_snapshot RENAME TO missing"})
        CHECK_THROWS(simulate(database(sql + suffix), Format::sqlite, stamp, 1, 1, {{"A", 1}}));
#endif
    CHECK_THROWS(simulate("file://snapshot", Format::sqlite, stamp, 1, 1, {{"A", 1}}));
}

TEST_CASE("902 allocation removes all sources in a group and keeps existing shortages", "[msri]") {
    const auto r = simulate(market, Format::csv, stamp, 0, 10, {{"A", 2, {"B"}, {}, pins}, {"D", 1}});
    CHECK(r.bom.active_sources == 3);
    CHECK(r.parts.at("A").index == 37.5);
    CHECK(r.bom.index == Approx(125. / 3));
    const auto &s = loss(r, "supplier", "S");
    CHECK(s.halted_boards == 6);
    CHECK(s.build_pct == 60);
    CHECK(s.lines_pct == 50);
    CHECK(s.exposed_placements_pct == Approx(100. / 3));
    CHECK(loss(r, "supplier", "T").build_pct == 0);
    CHECK(loss(r, "fab", "F").build_pct == 100);
    CHECK(loss(r, "commodity", "0402 X7R").lines_pct == 50);
    CHECK(loss(r, "commodity", "0402 X7R").exposed_placements_pct == Approx(200. / 3));
    CHECK(loss(r, "region", "EU").lines_pct == 100);
    CHECK(loss(r, "region", "EU").build_pct == 100);
    CHECK(loss(r, "region", "JP").build_pct == 0);
    auto shortage = simulate(market, Format::csv, stamp, 0, 10, {{"B", 2}, {"D", 1}});
    CHECK(shortage.baseline.build_pct == 60);
    CHECK(shortage.parts.at("B").shortage_pct == 60);
    CHECK(shortage.parts.at("B").index == 56);
    CHECK(loss(shortage, "supplier", "W").short_lines == std::vector<std::string>{"B", "D"});
    CHECK(loss(shortage, "supplier", "T").lines_pct == 50);
    auto shared = simulate(market + row("E", "S,G,C,1,10,10|10,,,US,"), Format::csv, stamp, 0, 10,
                           {{"A", 1}, {"E", 1}});
    CHECK(loss(shared, "supplier", "S").lines_pct == 100);
    CHECK(loss(shared, "fab", "F").lines_pct == 50);
}

TEST_CASE("902 use whole BOM gain per unit price change and report each trial", "[msri]") {
    auto input = design;
    auto r = simulate(market, Format::csv, stamp, 0, 10, input);
    REQUIRE(r.ranking.size() == 2);
    CHECK(r.board_micros == 2100000);
    CHECK(r.bom.index == 50);
    CHECK(r.bom.curve.front().active_pct == 100);
    CHECK(loss(r, "region", "EU").exposed_placements_pct == 100);
    const auto &best = r.ranking.at(0);
    CHECK(best.alternate == "C");
    CHECK(best.after.bom.index == Approx(100. / 3));
    CHECK(best.after.board_micros == 3700000);
    CHECK(best.unit_before_micros == 1000000);
    CHECK(best.unit_after_micros == 1800000);
    CHECK(best.reduction_per_currency == Approx(50. / 3 / .8));
    CHECK(loss(best.after, "supplier", "S").build_pct == 0);
    CHECK(loss(best.after, "region", "EU").lines_pct == 50);
    CHECK(loss(best.after, "commodity", "0402 X7R").build_pct == 0);
    CHECK(loss(r.ranking[1].after, "supplier", "S").build_pct == 60);
    CHECK(loss(r.ranking[1].after, "fab", "F").build_pct == 100);
    CHECK(r.ranking[1].reduction_per_currency == Approx(50. / 3));
    std::reverse(input.begin(), input.end());
    CHECK(simulate(market, Format::csv, stamp, 0, 10, input).ranking.at(0).new_bom_index ==
          best.new_bom_index);
    input.back().approved.push_back("E");
    auto extra =
        simulate(market + row("E", "T,F,0402 X7R,1000000,20,12|12,,,JP,"), Format::csv, stamp, 0, 10, input);
    REQUIRE(extra.ranking.at(0).alternate == "E");
    CHECK(std::isinf(extra.ranking[0].reduction_per_currency));
    CHECK(extra.bom.lead_p95_days == 10);
    CHECK(extra.ranking[0].after.bom.lead_p95_days == 12);
    CHECK(extra.ranking[0].after.bom.lead_variance_days2 == Approx(8. / 9));
}

TEST_CASE("902 refuse missing pin maps and incorrect or obsolete alternates", "[msri]") {
    auto run = [](const std::string &bytes, std::string digest) {
        return simulate(bytes, Format::csv, stamp, 0, 10, {{"A", 2, {}, {"X"}, digest}});
    };
    std::string x = "T,F,C,0,50,1|2,,,JP,";
    CHECK_THROWS(run(market + row("X", x), ""));
    CHECK_THROWS(run(market + row("X", x), swapped));
    CHECK_THROWS(run(market + row("X", x, ""), pins));
    CHECK_THROWS(run(market + row("X", x, "abc"), pins));
    auto bad = market;
    bad.erase(bad.find(pins), pins.size());
    CHECK_THROWS(run(bad + row("X", x), pins));
    auto mismatch = run(market + row("X", x, swapped), pins);
    CHECK(mismatch.ranking.empty());
    CHECK(mismatch.refused.at({"A", "X"}) == "pinout mismatch");
    for (auto data : {"T,F,C,0,0,1|2,,,JP,", "T,F,C,0,50,1|2,,2027-01-01,JP,"}) {
        auto bytes = market + row("X", data);
        CHECK(run(bytes, pins).refused.at({"A", "X"}) == "unavailable");
        const auto unavailable = simulate(bytes, Format::csv, stamp, 0, 1, {{"X", 1}});
        CHECK(unavailable.bom.index == 100);
        CHECK(unavailable.bom.active_sources == 0);
        CHECK(unavailable.baseline.build_pct == 100);
    }
}

TEST_CASE("902 reject invalid times and invalid phase order", "[msri]") {
    for (auto time : {"", "2027-01-01T24:00:00Z", "2027-01-01T10:00:00", "2027-01-01T-0:00:00Z"}) {
        auto bad = market;
        bad.replace(bad.find(stamp), stamp.size(), time);
        CHECK_THROWS(simulate(bad, Format::csv, stamp, 1, 1, design));
    }
    CHECK_THROWS(simulate(market + row("E", "S,F,C,1,5,1|1,2028-01-01,,US,2027-01-01"), Format::csv, stamp, 0,
                          1, design));
    auto leap = fields + "\n" + row("A", "S,F,C,1,1,1|1,,2029-02-28,US,2028-02-29");
    leap.replace(leap.find(stamp), stamp.size(), "2028-02-29");
    auto r = simulate(leap, Format::csv, "2028-02-29", 0, 1, {{"A", 1}});
    CHECK(r.bom.index == 66);
    CHECK(r.bom.curve.at(2).eol_pct == 100);
}

TEST_CASE("902 select, combine and reset sources without a change to the design", "[msri]") {
    const auto bom = "primary,per_board,verified_pinout_sha256,in_use,approved\nA,2," + pins +
                     ",,B|C|unknown\nD,1," + pins + ",,\n";
    auto session = [&](const std::string &text, const std::string &commands) {
        std::istringstream in(commands);
        std::ostringstream out;
        explore(market, Format::csv, stamp, 0, 10, text, in, out);
        return out.str();
    };
    auto start = session(bom, "q");
    CHECK(start.find("Refused A -> unknown") != start.npos);
    CHECK(start.find("1 A -> C") != start.npos);
    auto replay = session(bom, "2\n1\n0\nq");
    CHECK(replay.starts_with(start));
    CHECK(replay.find("Board cost (micros) 3100000") != replay.npos);
    CHECK(replay.find("Board cost (micros) 3700000") != replay.npos);
    CHECK(replay.ends_with(start));
    CHECK_THROWS(session(bom, "3"));
    CHECK_THROWS(session("bad", "q"));
    CHECK_THROWS(session(bom.substr(0, bom.find(pins)), "q"));
}
TEST_CASE("902 P95 uses the first day with at least 95 percent of the weight", "[msri]") {
    const auto history = fields + "\n" +
                         row("A", "S,F,C,1,20,1|1|1|1|1|1|1|1|1|1|1|1|1|1|1|1|1|1|1|99,,,EU,") +
                         row("B", "T,G,D,1,20,99|99,,,US,");
    auto r = simulate(history, Format::csv, stamp, 0, 1, {{"A", 19}, {"B", 1}});
    CHECK(r.parts.at("A").lead_p95_days == 1);
    CHECK(r.bom.lead_p95_days == 99);
    auto pool = simulate(history, Format::csv, stamp, 0, 1, {{"A", 1, {"B"}, {}, pins}});
    CHECK(pool.bom.lead_mean_days == Approx((1 + 98 * .05 + 99) / 2));
    CHECK_THROWS(simulate(history, Format::csv, stamp, 0, 1, {{"A", 1, {"B"}}}));
}
} // namespace
