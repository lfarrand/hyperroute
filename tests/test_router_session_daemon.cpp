// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <sstream>

#include "aperture_check.hpp"
#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router_session_daemon.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr;
using Json = detail::JsonValue;

std::string board_bytes(double right = 17000, bool wide = false) {
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "U1", 3000, 3000}, {"SMD1", "U2", right, 7000},
                  {"SMD1", "U3", 3000, 7000}, {"SMD1", "U4", 17000, 3000}};
    spec.nets = {{"A", {"U1-1", "U2-1"}}, {"B", {"U3-1", "U4-1"}}};
    if (wide) spec.classes = "    (class power B (rule (width 600) (clearance 300)))\n";
    return krtest::make_dsn(spec);
}

std::string request(const std::string& dsn, const std::string& fields = "") {
    return R"({"cmd":"route","dsn":)" + detail::plot_json_string(dsn) + fields + "}\n";
}

Json reply(std::istream& output) {
    std::string line, error;
    REQUIRE(std::getline(output, line));
    Json value;
    REQUIRE(detail::StrictJsonParser(line).parse(value, error));
    REQUIRE(value.obj_val.at("ok").kind == Json::Kind::Bool);
    return value;
}

std::istringstream run(const std::string& requests, SessionExit reason = SessionExit::EndOfInput) {
    std::istringstream in(requests);
    std::ostringstream out;
    REQUIRE(run_router_session(in, out) == reason);
    return std::istringstream(out.str());
}

TEST_CASE("Editor session matches twenty independent routes across selections and boards", "[session]") {
    std::ostringstream requests;
    std::vector<std::string> expected;
    std::vector<bool> hits;
    std::string previous;
    for (int i = 0; i < 20; ++i) {
        const auto dsn = board_bytes((i / 5) % 2 == 0 ? 17000 : 16000);
        const std::string name = i % 5 < 2 ? "" : i % 5 == 2 ? "A" : "B";
        const auto rule = i % 5 == 4 ? 300 : 0;
        const auto key = dsn + std::to_string(rule);
        hits.push_back(key == previous);
        previous = key;
        std::string fields = R"(,"min_clearance_um":)" + std::to_string(rule);
        RouterOptions opt;
        opt.min_clearance_um = rule;
        if (!name.empty()) {
            opt.only_nets = {name};
            fields += R"(,"only_nets":[")" + name + R"("])";
        }
        requests << request(dsn, fields);
        const auto board = read_dsn(dsn);
        const auto result = route_board(board, opt);
        REQUIRE(verify_routes(board, result, opt).empty());
        REQUIRE(result.connections == (name.empty() ? 2 : 1));
        REQUIRE(result.connections_routed == result.connections);
        REQUIRE(result.expansions > 0);
        for (int n = 0; n < 2; ++n)
            if (name.empty() || name == board.nets[n].name) REQUIRE(krtest::copper_connected(board, result, n));
        std::ostringstream ses, report;
        write_ses(ses, board, result, "board.ses", "board.dsn");
        report << R"("report":{"connections":)" << result.connections
               << R"(,"connections_routed":)" << result.connections_routed
               << R"(,"expansions":)" << result.expansions
               << R"(},"ses":)" << detail::plot_json_string(ses.str()) << '}';
        expected.push_back(report.str());
    }
    auto out = run(requests.str());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CAPTURE(i);
        std::string line;
        REQUIRE(std::getline(out, line));
        CHECK(line.ends_with(expected[i]));
        std::istringstream one(line);
        const auto fields = reply(one).obj_val;
        REQUIRE(fields.at("ok").bool_val);
        CHECK(fields.at("board_hit").bool_val == hits[i]);
        CHECK(fields.at("grid_hit").bool_val == hits[i]);
    }
    CHECK(out.peek() == EOF);
}

TEST_CASE("A different grid replaces the old grid only after a successful route", "[session]") {
    const auto dsn = board_bytes(17000, true);
    const auto narrow = request(dsn, R"(,"only_nets":["A"])");
    const auto wide = request(dsn, R"(,"only_nets":["B"])");
    const auto bad = request(dsn, R"(,"only_nets":["B"],"base_design":"bad\"name")");
    auto out = run(narrow + bad + narrow + wide + wide);
    const auto first = reply(out).obj_val;
    REQUIRE(first.at("ok").bool_val);
    REQUIRE_FALSE(reply(out).obj_val.at("ok").bool_val);
    const auto again = reply(out).obj_val;
    CHECK(again.at("grid_hit").bool_val);
    CHECK(again.at("ses").str_val == first.at("ses").str_val);
    const auto changed = reply(out).obj_val;
    CHECK(changed.at("board_hit").bool_val);
    CHECK_FALSE(changed.at("grid_hit").bool_val);
    CHECK(reply(out).obj_val.at("grid_hit").bool_val);
    auto fresh = run(wide);
    CHECK(changed.at("ses").str_val == reply(fresh).obj_val.at("ses").str_val);
}

TEST_CASE("Cancel interrupts a route and leaves the next request independent", "[session]") {
    const auto job = request(board_bytes());
    auto out = run(job + "{\"cmd\":\"cancel\"}\n" + job);
    const auto stopped = reply(out).obj_val;
    CHECK(stopped.at("error").str_val == "cancelled");
    CHECK_FALSE(stopped.contains("ses"));
    CHECK(reply(out).obj_val.at("cmd").str_val == "cancel");
    const auto next = reply(out).obj_val;
    CHECK_FALSE(next.at("board_hit").bool_val);
    auto fresh = run(job);
    CHECK(next.at("ses").str_val == reply(fresh).obj_val.at("ses").str_val);
}

TEST_CASE("Session uses exact DSN bytes and all four rule floors as cache keys", "[session]") {
    const auto dsn = board_bytes();
    const auto first = request(dsn);
    const auto other = request(dsn + " ");
    std::string batch = first + other + other;
    for (const std::string key : {"min_clearance_um", "edge_clearance_um", "hole_clearance_um", "hole_to_hole_um"})
        batch += request(dsn + " ", ",\"" + key + "\":501");
    auto out = run(batch);
    for (int i = 0; i < 7; ++i) {
        const auto fields = reply(out).obj_val;
        REQUIRE(fields.at("ok").bool_val);
        CHECK(fields.at("board_hit").bool_val == (i == 2));
        CHECK(fields.at("grid_hit").bool_val == (i == 2));
    }
}

TEST_CASE("A bad request cannot change the next route or replace the last board", "[session]") {
    const auto dsn = board_bytes();
    const auto good = request(dsn, R"(,"session_name":"out.ses","base_design":"in.dsn")");
    const std::vector<std::string> bad{
        "\xff", "\xc3", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xc3x", "{\"cmd\":\"\xc3\xa9\"}",
        "{\n", "[]\n", R"({"cmd":"cancel","x":1})", R"({"cmd":"route"})", R"({"cmd":"other"})",
        R"({"cmd":"cancel","cmd":"shutdown"})", request("bad DSN"), request(""),
        request(dsn, R"(,"unknown":1)"), request(dsn, R"(,"min_clearance_um":-1)"),
        request(dsn, R"(,"only_nets":false)"), request(dsn, R"(,"only_nets":[7])"),
        request(dsn, R"(,"only_nets":["missing"])"), request(board_bytes(15000), R"(,"session_name":"bad\"name")")};
    std::string batch = good;
    for (auto line : bad) {
        if (!line.ends_with('\n')) line += '\n';
        batch += line + good;
    }
    auto out = run(batch);
    const auto first = reply(out).obj_val.at("ses").str_val;
    REQUIRE(first.find("out.ses") != std::string::npos);
    REQUIRE(first.find("in.dsn") != std::string::npos);
    for (const auto& line : bad) {
        CAPTURE(line);
        const auto error = reply(out).obj_val;
        CHECK_FALSE(error.at("ok").bool_val);
        CHECK_FALSE(error.at("error").str_val.empty());
        CHECK_FALSE(error.contains("ses"));
        const auto next = reply(out).obj_val;
        REQUIRE(next.at("ok").bool_val);
        CHECK(next.at("grid_hit").bool_val);
        CHECK(next.at("ses").str_val == first);
    }
}

TEST_CASE("Editor session stops on EOF, a broken output, shutdown or idle expiry", "[session]") {
    CHECK(run("").peek() == EOF);
    CHECK(run("{\"cmd\":").peek() == EOF);
    auto out = run("{\"cmd\":\"cancel\"}\r\n{\"cmd\":\"shutdown\"}\n{\n", SessionExit::Shutdown);
    CHECK(reply(out).obj_val.at("cmd").str_val == "cancel");
    CHECK(reply(out).obj_val.at("cmd").str_val == "shutdown");
    CHECK(out.peek() == EOF);
    std::istringstream in("{\"cmd\":\"cancel\"}\n");
    std::ostringstream broken;
    broken.setstate(std::ios::badbit);
    CHECK(run_router_session(in, broken) == SessionExit::BrokenPipe);
    struct BrokenBuffer : std::streambuf {} no_output;
    std::ostream throws(&no_output);
    throws.exceptions(std::ios::badbit);
    std::istringstream more("{\"cmd\":\"cancel\"}\n");
    CHECK(run_router_session(more, throws) == SessionExit::BrokenPipe);
    std::ostringstream sink;
    CHECK(run_router_session(in, sink, 0) == SessionExit::Idle);
    for (const auto& value : {"0", "-1", "2ms", "99999999999999"})
        CHECK(run_editor_session({"session", value}, sink, sink) == kExitUsage);
}
}  // namespace
