// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <type_traits>

#include "fixtures.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/conflict_replay.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gui_options.hpp"
#include "kr/ses_writer.hpp"
#include "kr/wave_replay.hpp"
#include "native_checkpoint.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"
#include "strict_json.hpp"

namespace kr::grid_router {
namespace {

const std::string board_id(64, 'a'), rules_id(64, 'b');

std::string crossing_dsn(int layers = 2) {
    krtest::BoardSpec s;
    s.layers = layers;
    s.w = layers == 12 ? 120000 : 20000;
    s.h = layers == 12 ? 60000 : 10000;
    for (int i = 0; i < 3; ++i) {
        const auto id = std::to_string(i);
        s.comps.push_back({"SMD1", "L" + id, 2000, 2000.0 + 3000 * i});
        s.comps.push_back({"SMD1", "R" + id, s.w - 2000, 8000.0 - 3000 * i});
        s.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1"}});
    }
    return krtest::make_dsn(s);
}

std::string json(const ConflictReplay& replay) {
    std::ostringstream out;
    replay.write_json(out);
    return out.str();
}

std::string session(const Board& board, const RouteResult& result) {
    std::ostringstream out;
    write_ses(out, board, result, "test", "board.dsn");
    return out.str();
}

}  // namespace

struct ConflictReplayTest {
    // Stamp two tracks and one through via at the same position. The second branch
    // of net 1 visits the same node. It must not increase the count for net 0.
    static void stamp(GridRouter& r) {
        RouteResult res;
        REQUIRE(r.prepare(res));
        REQUIRE(r.states_.size() == 3);
        const int start = static_cast<int>(r.idx(0, 20, 20));
        const int other = static_cast<int>(r.idx(r.nl_ - 1, 20, 20));
        r.states_[0].conns.push_back({{start, other}, {0, 0}});
        r.states_[1].conns.push_back({{start, start + 1}, {0, 0}});
        r.states_[1].conns.push_back({{start, start - 1}, {0, 0}});
        r.states_[2].conns.push_back({{start, start + r.nx_}, {0, 0}});
        for (int i = 0; i < 3; ++i) r.stamp_net(i, 1);
    }

    static void compare(const GridRouter& r, std::span<const ConflictCell> cells) {
        for (int i = 0; i < 3; ++i) {
            std::vector<int> nodes;
            REQUIRE(r.conflicts(i, &nodes) > 0);
            std::set<int> shown;
            for (const auto& cell : cells)
                if (cell.net == i) shown.insert(static_cast<int>(r.idx(cell.layer, cell.x, cell.y)));
            CHECK(shown == std::set<int>(nodes.begin(), nodes.end()));
        }
    }
};

TEST_CASE("Conflict locations agree with the router for tracks and vias", "[conflict-replay][conflict_replay]") {
    const auto b = read_dsn(crossing_dsn());
    RouterOptions o;
    o.threads = 1;
    o.grid_um = 200;
    GridRouter r(b, detail::with_margin(o), o);
    ConflictReplayTest::stamp(r);
    ConflictReplay rec(board_id, rules_id);
    rec.observe(r, {"negotiate", 1, 3});
    REQUIRE(rec.complete(1));
    const auto cells = rec.cells(1);
    ConflictReplayTest::compare(r, cells);
    CHECK(std::is_sorted(cells.begin(), cells.end()));
    for (int net = 0; net < 3; ++net) {
        const ConflictCell expected{0, 20, 20, net, net == 0, 2};
        CHECK(std::count(cells.begin(), cells.end(), expected) == 1);
    }
    rec.observe(r, {"negotiate", 3, 3});
    CHECK_FALSE(rec.complete(2));
    CHECK(rec.cells(2).empty());
    CHECK(std::ranges::equal(cells, rec.cells(3)));
    CHECK_THROWS_AS(rec.observe(r, {"negotiate", 3, 3}), std::invalid_argument);
    const auto saved = json(rec);
    CHECK(saved == json(rec));
    for (const auto& text : {board_id, rules_id, std::string("missing_data"), std::string("\"via\",2"),
                             std::string("\"track\",2")})
        CHECK(saved.find(text) != std::string::npos);
}

TEST_CASE("A 12-layer board cannot increase the record capacity", "[conflict-replay][conflict_replay]") {
    const auto b = read_dsn(crossing_dsn(12));
    RouterOptions o;
    o.threads = 1;
    o.grid_um = 300;
    GridRouter r(b, detail::with_margin(o), o);
    ConflictReplayTest::stamp(r);
    ConflictReplay rec(board_id, rules_id, 2);
    const auto bytes = rec.storage_bytes();
    rec.observe(r, {"negotiate", 1, 3});
    CHECK(rec.cells(1).size() == 2);
    CHECK_FALSE(rec.complete(1));
    CHECK(json(rec).find("\"status\":\"truncated\"") != std::string::npos);
    for (int i = 2; i < ConflictReplay::max_passes + 20; ++i) rec.observe(r, {"negotiate", i, 3});
    CHECK_FALSE(rec.complete(ConflictReplay::max_passes + 1));
    CHECK(rec.cells(ConflictReplay::max_passes + 1).empty());
    CHECK(json(rec).find("\"truncated\":true") != std::string::npos);
    CHECK(rec.storage_bytes() == bytes);
    CHECK(bytes < 128 * 1024);
}

TEST_CASE("Conflict capture leaves session bytes and expansions unchanged", "[conflict-replay][conflict_replay]") {
    static_assert(!std::is_convertible_v<ConflictReplay, RouteResult>);
    const auto b = read_dsn(crossing_dsn());
    RouterOptions o;
    o.threads = 1;
    o.grid_um = 200;
    o.profile_nets = true;
    const auto plain = route_board(b, o);
    ConflictReplay rec(board_id, rules_id);
    const GridRouter* active = nullptr;
    o.progress = [&](const Progress& p) { rec.observe(*active, p); };
    GridRouter router(b, detail::with_margin(o), o);
    active = &router;
    const auto observed = router.run();
    CHECK(session(b, plain) == session(b, observed));
    CHECK(plain.expansions == observed.expansions);
    CHECK(verify_routes(b, observed, o).empty());
    for (std::size_t n = 0; n < observed.nets.size(); ++n)
        if (observed.nets[n].complete()) CHECK(krtest::copper_connected(b, observed, static_cast<int>(n)));
    int pass = 0;
    for (const auto& phase : plain.phases) {
        if (!phase.name.starts_with("negotiate ")) continue;
        ++pass;
        REQUIRE(rec.complete(pass));
        std::set<int> nets;
        for (const auto& cell : rec.cells(pass)) nets.insert(cell.net);
        CHECK(nets.size() == phase.conflicts.size());
    }
    CHECK(pass > 0);
}

TEST_CASE("The conflict record distinguishes an empty pass from a missing pass", "[conflict-replay][conflict_replay]") {
    Board board;
    RouterOptions o;
    GridRouter r(board, o, o);
    ConflictReplay rec(board_id, rules_id, 0);
    rec.observe(r, {"negotiate", 1, 0});
    CHECK(rec.complete(1));
    CHECK(rec.cells(1).empty());
    CHECK_FALSE(rec.complete(2));
    CHECK(json(rec).find("\"status\":\"complete\",\"cells\":[]") != std::string::npos);
    CHECK_THROWS_AS(ConflictReplay("abc", rules_id), std::invalid_argument);
    CHECK_THROWS_AS(ConflictReplay(board_id, rules_id, ConflictReplay::max_cells + 1), std::invalid_argument);
    std::ostringstream failed;
    failed.setstate(std::ios::badbit);
    CHECK_THROWS_AS(rec.write_json(failed), std::runtime_error);
}

TEST_CASE("The GUI saves conflict diagnostics to an output file", "[gui_options][conflict_replay]") {
    const auto* spec = gui_find_option_by_flag("--conflict-replay");
    REQUIRE(spec);
    CHECK(spec->type == GuiOptionType::FilePath);
    CHECK(spec->is_output_path);
}

TEST_CASE("A single-grid recording cannot substitute the first mask claim attempt", "[conflict_replay]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 3000, 2000}, {"SMD1", "U2", 17000, 2000},
               {"SMD1", "U3", 3000, 3000}, {"SMD1", "U4", 17000, 3000}};
    s.nets = {{"A", {"U1-1", "U2-1"}}, {"B", {"U3-1", "U4-1"}}};
    s.extra_structure =
        R"((keepout "kr_graphic|mask|LOGO1|F.Mask|claim" (polygon F.Cu 0 9000 -500 11000 -500 11000 4000 9000 4000 9000 -500) (rule (clearance 0))))";
    const auto board = read_dsn(krtest::make_dsn(s));
    RouterOptions options;
    options.threads = 1;
    ConflictReplay replay(board_id, rules_id);
    CHECK_THROWS_WITH(replay.route(board, options), "Conflict replay cannot capture a mask aperture retry.");
}

TEST_CASE("CLI conflict capture preserves the session and the wave identity", "[cli][conflict_replay]") {
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = fs::temp_directory_path() / ("kr-conflicts-" + std::to_string(stamp));
    REQUIRE(fs::create_directory(dir));
    const auto path = [&](const char* name) { return (dir / name).string(); };
    const auto bytes = [&](const char* name) {
        std::ifstream in(dir / name, std::ios::binary);
        REQUIRE(in.good());
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto parse = [&](const char* name) {
        detail::JsonValue value;
        std::string error;
        const auto text = bytes(name);
        REQUIRE(detail::StrictJsonParser(text).parse(value, error));
        return value.obj_val;
    };
    const auto dsn = crossing_dsn();
    std::ofstream(path("board.dsn"), std::ios::binary) << dsn;
    const auto run = [&](std::vector<std::string> flags) {
        std::vector<std::string> args{"--input", path("board.dsn"), "--output", path("board.ses"),
                                      "--report", path("report.json"), "--grid-um", "200", "--threads", "1"};
        args.insert(args.end(), flags.begin(), flags.end());
        std::ostringstream out, err;
        const int code = run_cli(args, out, err);
        return std::pair{code, err.str()};
    };
    const auto plain = run({});
    REQUIRE((plain.first == kExitOk || plain.first == kExitPartial));
    CHECK(plain.second.find("conflict replay storage") == std::string::npos);
    const auto ses = bytes("board.ses");
    const auto expansions = parse("report.json").at("expansions").int_val;
    const auto file = path("conflicts.json");
    const auto recorded = run({"--conflict-replay", file, "--progress", "--record-wave", path("wave.bin")});
    INFO(recorded.second);
    REQUIRE(recorded.first == plain.first);
    CHECK(recorded.second.find("\"progress\": \"negotiate\"") != std::string::npos);
    CHECK(recorded.second.find("conflict replay storage") != std::string::npos);
    CHECK(bytes("board.ses") == ses);
    CHECK(parse("report.json").at("expansions").int_val == expansions);
    const auto record = parse("conflicts.json");
    CHECK(record.at("schema").str_val == "kr.conflicts.v1");
    CHECK(record.at("board_sha256").str_val == input_sha256(dsn));
    CHECK_FALSE(record.at("passes").arr_val.empty());
    const auto wave = decode_wave(bytes("wave.bin"));
    RouterOptions options;
    options.grid_um = 200;
    options.threads = 1;
    const auto options_hash = input_sha256(build_native_checkpoint_options_json(options, {}));
    CHECK(record.at("rules_sha256").str_val == input_sha256(options_hash + ":" + std::to_string(wave.fingerprint)));
    CHECK(run({"--conflict-replay", file, "--checkpoint"}).first == plain.first);
    CHECK(bytes("board.ses") == ses);
    const auto changed = run({"--conflict-replay", file, "--min-clearance-um", "320"});
    REQUIRE((changed.first == kExitOk || changed.first == kExitPartial));
    CHECK(parse("conflicts.json").at("rules_sha256").str_val != record.at("rules_sha256").str_val);
    for (const auto& target : {"board.dsn", "board.ses", "other.kicad_pcb", "report.json"})
        CHECK(run({"--conflict-replay", path(target)}).first == kExitUsage);
    CHECK(run({"--conflict-replay"}).first == kExitUsage);
    CHECK(run({"--conflict-replay", file, "--record-wave", file}).first == kExitUsage);
    CHECK(run({"--conflict-replay", file, "--time-limit-s", "1"}).first == kExitUsage);
    CHECK(run({"--conflict-replay", file, "--autoroute"}).first == kExitUsage);
    CHECK(run({"--conflict-replay", file, "--conflict-replay", file}).first == kExitUsage);
    CHECK(run({"--conflict-replay", path("absent/out.json")}).first == kExitError);
    CHECK(bytes("board.dsn") == dsn);
    fs::remove_all(dir);
}

}  // namespace kr::grid_router
