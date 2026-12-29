// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <stdexcept>

#include "fixtures.hpp"
#include "kr/ai_route_trace.hpp"
#include "kr/board_input.hpp"
#include "kr/conflict_replay.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "kr/wave_replay.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr;
using namespace kr::grid_router;

TEST_CASE("Route trace records dispatch order without changing copper or work", "[ai_route_trace][golden]") {
    krtest::BoardSpec spec;
    for (int i = 0; i < 3; ++i) {
        const auto id = std::to_string(i);
        spec.comps.push_back({"SMD1", "L" + id, 2000, 2000.0 + 3000 * i});
        spec.comps.push_back({"SMD1", "R" + id, 18000, 8000.0 - 3000 * i});
        spec.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1"}});
    }
    const auto dsn = krtest::make_dsn(spec);
    const auto board = read_dsn(dsn);
    const auto session = [&](const RouteResult& result) {
        std::ostringstream out;
        write_ses(out, board, result, "route.ses", "board.dsn");
        return out.str();
    };
    for (const bool wide : {true, false}) {
        RouterOptions options;
        options.threads = 1;
        options.grid_um = 200;
        options.wide_batch = wide;
        options.first_pass_at_once = true;
        const auto control = route_board(board, options);
        std::string reference;
        for (int threads : {1, 4, 8}) {
            CAPTURE(wide, threads);
            WaveCapture capture;
            options.threads = threads;
            options.profile_nets = true;
            options.wave_capture = wide ? &capture : nullptr;
            ConflictReplay replay(input_sha256(dsn), std::string(64, 'a'));
            AiRouteTrace trace;
            const auto result = replay.route(board, options, &trace);
            REQUIRE(session(result) == session(control));
            CHECK(result.expansions == control.expansions);
            CHECK(verify_routes(board, result, options).empty());
            for (std::size_t n = 0; n < result.nets.size(); ++n)
                if (result.nets[n].complete()) CHECK(krtest::copper_connected(board, result, static_cast<int>(n)));
            const auto bytes = trace.json(session(result));
            if (threads == 1) reference = bytes;
            CHECK(bytes == reference);
            detail::JsonValue value;
            std::string error;
            REQUIRE(detail::StrictJsonParser(bytes).parse(value, error));
            const auto& root = value.obj_val;
            CHECK(root.at("session_sha256").str_val == input_sha256(session(control)));
            const auto& passes = root.at("passes").arr_val;
            REQUIRE_FALSE(passes.empty());
            const auto& waves = passes.front().obj_val.at("waves").arr_val;
            REQUIRE(waves.size() == 1);
            CHECK(waves.front().obj_val.at("actions").arr_val.size() == spec.nets.size());
            CHECK(capture.recorded == wide);
            if (wide) {
                const auto& recorded = root.at("detail").obj_val;
                CHECK(recorded.at("wave").int_val == 1);
                CHECK_FALSE(recorded.at("searches").arr_val.empty());
            } else {
                CHECK(root.at("detail").kind == detail::JsonValue::Kind::Null);
            }
            CHECK_THROWS_AS(replay.route(board, options, &trace), std::invalid_argument);
        }
    }
}

TEST_CASE("A trace requires net profiles and a negotiation pass", "[ai_route_trace]") {
    AiRouteTrace trace;
    CHECK(trace.json("") == "null");
    const auto board = read_dsn(krtest::make_dsn(krtest::reverse_conflict_board(1000)));
    ConflictReplay replay(std::string(64, 'a'), std::string(64, 'b'));
    CHECK_THROWS_AS(replay.route(board, RouterOptions{}, &trace), std::invalid_argument);
}
}  // namespace
