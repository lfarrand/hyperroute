// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// A recorded wave and its replay (plan item 209): the CPU gives the results of the live run, a
// changed cell or result shows, and recording changes no route.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/wave_replay.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

// 20 nets that cross in a narrow board: they share cells, so later passes have four waves each.
// Every fourth net has a third pad on the back, so a search meets the vias of its own net.
krtest::BoardSpec crossing_spec() {
    krtest::BoardSpec s;
    s.w = 24000;
    s.h = 34000;
    for (int i = 0; i < 20; ++i) {
        const double y = 2000 + i * 1560;
        s.comps.push_back({"SMD1", "L" + std::to_string(i), 3000, y});
        s.comps.push_back({"SMD1", "R" + std::to_string(i), 21000, y});
        s.nets.push_back({"N" + std::to_string(i), {"L" + std::to_string(i) + "-1", "R" + std::to_string(19 - i) + "-1"}});
        if (i % 4 != 0) continue;
        s.comps.push_back({"BACK1", "B" + std::to_string(i), 12000, y});
        s.nets.back().pins.push_back("B" + std::to_string(i) + "-1");
    }
    s.extra_library = "    (image BACK1 (pin BackPad 1 0 0))\n"
                      "    (padstack BackPad (shape (rect B.Cu -400 -500 400 500)) (attach off))\n";
    return s;
}

Board crossing_board() { return read_dsn(krtest::make_dsn(crossing_spec())); }

RouterOptions options(int threads = 2) {
    RouterOptions o;
    o.grid_um = 200.0;
    o.threads = threads;
    return o;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "wave", "wave.dsn");
    return os.str();
}

struct Recorded {
    std::optional<WaveRecord> wave;
    RouteResult result;
    WaveCapture capture;
};

Recorded record(const Board& b, RouterOptions o, int wave) {
    Recorded out;
    out.capture.wave = wave;
    out.capture.sink = [&](const WaveRecord& w) { out.wave = w; };
    o.wave_capture = &out.capture;
    out.result = route_board(b, o);
    return out;
}

// A small record made by hand, with every field in use.
WaveRecord small_record() {
    WaveRecord r;
    r.wave = 3;
    r.pass = 1;
    r.layers = 2;
    r.nx = 4;
    r.ny = 3;
    r.nets = 2;
    r.corridor_cells = 6;
    r.fingerprint = 0x0123456789abcdefULL;
    r.grid_hash = 0xfedcba9876543210ULL;
    r.pressure = 0.5f;
    r.via_cost = 10.25;
    r.soft_margin = true;
    r.count.assign(24, 0);
    r.count[5] = 300;
    r.margin.assign(24, 1);
    r.history.assign(24, 0.0f);
    r.history[7] = -0.0f;
    r.history[8] = 0.1f;
    r.routes = {{1, true, {{{0, 1, 13}, {0, 1, 1}}, {{}, {}}}}};
    WaveSearch s;
    s.net = 1;
    s.window = {0, 0, 3, 2};
    s.no_track_layers = 0x80000001u;
    s.own_stamp = true;
    s.corridor_on = true;
    s.corridor = {0, 5};
    s.sources = {23, 0};
    s.goals = {11};
    s.own_via_sites = {2};
    s.heuristic_sources = {4};
    s.result = {true, {0, 5, 11}, 3.5f, 42};
    r.searches = {s, WaveSearch{}};
    return r;
}

struct Run {
    int code;
    std::string out, err;
};
Run cli(const std::vector<std::string>& args) {
    std::ostringstream o, e;
    const int code = run_cli(args, o, e);
    return {code, o.str(), e.str()};
}

}  // namespace

TEST_CASE("wave replay: the CPU gives the results of the live run for every wave", "[wave_replay]") {
    const Board b = crossing_board();
    const std::string plain = session(b, route_board(b, options()));
    int waves = 0, later = 0, stamped = 0, via_sites = 0;
    for (int w = 1;; ++w) {
        const Recorded rec = record(b, options(), w);
        CHECK(session(b, rec.result) == plain);  // recording changes no route
        CHECK(rec.capture.error.empty());
        if (!rec.wave) {
            CHECK_FALSE(rec.capture.recorded);
            CHECK(rec.capture.waves_seen == w - 1);
            break;
        }
        INFO("wave " << w);
        ++waves;
        CHECK(rec.wave->wave == w);
        REQUIRE_FALSE(rec.wave->searches.empty());
        const std::string bytes = encode_wave(*rec.wave);
        const WaveRecord back = decode_wave(bytes);
        CHECK(encode_wave(back) == bytes);
        for (int threads : {1, 3}) {
            const WaveReplay replay = replay_wave(b, options(threads), back);
            for (const auto& line : replay.differences) UNSCOPED_INFO(line);
            CHECK(replay.ok());
            CHECK(replay.searches == back.searches.size());
            CHECK(replay.expansions > 0);
        }
        later += back.pass > 0;
        for (const WaveSearch& s : back.searches) {
            stamped += s.own_stamp;
            via_sites += !s.own_via_sites.empty();
        }
    }
    // The board uses what a record must keep, so the replays above put it to the test.
    CHECK(waves > 1);
    CHECK(later > 0);
    CHECK(stamped > 0);
    CHECK(via_sites > 0);
}

TEST_CASE("wave replay: a search keeps the backward heuristic of an earlier search", "[wave_replay][item535]") {
    const Board b = crossing_board();
    const RouterOptions o = options();
    auto rec = record(b, o, 1);
    REQUIRE(rec.wave);
    auto& wave = *rec.wave;
    // Replay N10 in penalised mode. A previous search of the same window has already
    // built the backward map. The path and cost stay the same, but the map saves 14 expansions.
    const auto it = std::find_if(wave.searches.begin(), wave.searches.end(),
                                 [&](const WaveSearch& s) { return s.net == b.net_index("N10"); });
    REQUIRE(it != wave.searches.end());
    WaveSearch search = *it;
    REQUIRE_FALSE(search.sources.empty());
    wave.penalised = true;
    wave.searches = {search};
    REQUIRE(replay_wave(b, o, wave).ok());
    search.heuristic_sources = search.sources;
    search.result.expansions -= 14;
    wave.searches = {search};
    const WaveRecord back = decode_wave(encode_wave(wave));
    REQUIRE(back.searches.front().heuristic_sources == search.sources);
    const WaveReplay replay = replay_wave(b, o, back);
    for (const auto& line : replay.differences) UNSCOPED_INFO(line);
    CHECK(replay.ok());
}

TEST_CASE("wave replay: searches in a corridor", "[wave_replay]") {
    const Board b = crossing_board();
    RouterOptions o = options();
    o.global_route = true;
    o.global_min_cells = 1;
    const Recorded rec = record(b, o, 2);
    REQUIRE(rec.wave);
    CHECK(std::any_of(rec.wave->searches.begin(), rec.wave->searches.end(),
                      [](const WaveSearch& s) { return s.corridor_on && !s.corridor.empty(); }));
    const WaveReplay replay = replay_wave(b, o, decode_wave(encode_wave(*rec.wave)));
    for (const auto& line : replay.differences) UNSCOPED_INFO(line);
    CHECK(replay.ok());
}

TEST_CASE("wave capture: a run that stops in the wave gives no record", "[wave_replay]") {
    const Board b = crossing_board();
    RouterOptions o = options(1);
    o.cancel_poll_ms = 0;
    bool stop = false;
    int polls = 0;
    o.progress = [&](const Progress&) { stop = true; };
    o.cancel = [&] { return stop && ++polls > 3; };
    const Recorded rec = record(b, o, 2);
    CHECK_FALSE(rec.wave);
    CHECK_FALSE(rec.capture.recorded);
    CHECK_THAT(rec.capture.error, ContainsSubstring("stopped in the wave"));
}

TEST_CASE("wave replay: a route made while recording is legal and connected", "[wave_replay]") {
    const Board b = crossing_board();
    const Recorded rec = record(b, options(), 2);
    REQUIRE(rec.wave);
    CHECK(verify_routes(b, rec.result, options()).empty());
    for (std::size_t n = 0; n < b.nets.size(); ++n)
        if (rec.result.nets[n].complete()) CHECK(krtest::copper_connected(b, rec.result, static_cast<int>(n)));
}

TEST_CASE("wave replay: the record does not depend on the thread count", "[wave_replay]") {
    const Board b = crossing_board();
    const Recorded one = record(b, options(1), 2), four = record(b, options(4), 2);
    REQUIRE(one.wave);
    REQUIRE(four.wave);
    CHECK(encode_wave(*one.wave) == encode_wave(*four.wave));
}

TEST_CASE("wave replay: the order of the searches does not matter", "[wave_replay]") {
    const Board b = crossing_board();
    Recorded rec = record(b, options(), 2);
    REQUIRE(rec.wave);
    std::reverse(rec.wave->searches.begin(), rec.wave->searches.end());
    CHECK(replay_wave(b, options(1), *rec.wave).ok());
    std::rotate(rec.wave->searches.begin(), rec.wave->searches.begin() + 3, rec.wave->searches.end());
    CHECK(replay_wave(b, options(4), *rec.wave).ok());
}

TEST_CASE("wave replay: a changed cell or result fails the comparison", "[wave_replay]") {
    const Board b = crossing_board();
    const Recorded rec = record(b, options(), 2);
    REQUIRE(rec.wave);
    const auto found = std::find_if(rec.wave->searches.begin(), rec.wave->searches.end(),
                                    [](const WaveSearch& s) { return s.result.found && s.result.path.size() > 6; });
    REQUIRE(found != rec.wave->searches.end());
    const std::size_t k = static_cast<std::size_t>(found - rec.wave->searches.begin());
    const std::size_t cell = static_cast<std::size_t>(found->result.path[found->result.path.size() / 2]);

    SECTION("a cell on a path: its search differs") {
        WaveRecord bad = *rec.wave;
        bad.count[cell] = static_cast<std::uint16_t>(bad.count[cell] + 50);
        const WaveReplay replay = replay_wave(b, options(), bad);
        CHECK_FALSE(replay.ok());
        CHECK_FALSE(replay.grids_match);
        CHECK(replay.mismatched > 0);
        CHECK_FALSE(replay.differences.empty());
    }
    SECTION("any cell of any map: the maps do not match") {
        for (int map = 0; map < 3; ++map) {
            WaveRecord bad = *rec.wave;
            if (map == 0) ++bad.count.back();
            if (map == 1) ++bad.margin.back();
            if (map == 2) bad.history.back() += 0.25f;
            CHECK_FALSE(replay_wave(b, options(), bad).grids_match);
        }
    }
    SECTION("a result") {
        WaveRecord bad = *rec.wave;
        bad.searches[k].result.cost = std::nextafter(bad.searches[k].result.cost, 1e9f);
        ++bad.searches[k].result.expansions;
        const WaveReplay replay = replay_wave(b, options(), bad);
        CHECK(replay.grids_match);
        CHECK(replay.mismatched == 1);
        REQUIRE(replay.differences.size() == 1);
        CHECK_THAT(replay.differences[0], ContainsSubstring("search " + std::to_string(k + 1) + " ") &&
                                              ContainsSubstring("cost ") && ContainsSubstring("expansions "));
    }
}

TEST_CASE("wave replay: a kernel is compared with the record", "[wave_replay]") {
    const Board b = crossing_board();
    const Recorded rec = record(b, options(), 1);
    REQUIRE(rec.wave);
    const std::size_t cells = rec.wave->count.size();
    std::vector<WaveResult> good;
    for (const WaveSearch& s : rec.wave->searches) good.push_back(s.result);
    WaveKernel kernel;
    kernel.run = [&](const WaveRecord& w, const WaveStatics& statics) {
        CHECK(statics.cells.size() == cells);
        CHECK(statics.no_via.size() == static_cast<std::size_t>(w.nx) * static_cast<std::size_t>(w.ny));
        return good;
    };
    CHECK(replay_wave(b, options(), *rec.wave, kernel).ok());
    for (WaveResult& r : good) r.expansions = -1;  // a kernel that does not count them
    CHECK(replay_wave(b, options(), *rec.wave, kernel).ok());
    good[0].found = !good[0].found;
    CHECK(replay_wave(b, options(), *rec.wave, kernel).mismatched == 1);
    good.pop_back();
    CHECK_THROWS_WITH(replay_wave(b, options(), *rec.wave, kernel), ContainsSubstring("results for"));
}

TEST_CASE("wave replay: another board, other options and unsupported modes are refused", "[wave_replay]") {
    const Board b = crossing_board();
    const Recorded rec = record(b, options(), 1);
    REQUIRE(rec.wave);
    RouterOptions finer = options();
    finer.grid_um = 100.0;
    CHECK_THROWS_WITH(replay_wave(b, finer, *rec.wave), ContainsSubstring("not recorded from this board"));
    RouterOptions bends = options();
    bends.bend_cost += 0.5;
    CHECK_THROWS_WITH(replay_wave(b, bends, *rec.wave), ContainsSubstring("not recorded from this board"));
    WaveRecord cut = *rec.wave;
    cut.history.pop_back();
    CHECK_THROWS_WITH(replay_wave(b, options(), cut), ContainsSubstring("does not fit"));

    WaveCapture capture;
    const auto refused = [&](auto change, const char* why) {
        RouterOptions o = options();
        change(o);
        CHECK_THROWS_WITH(replay_wave(b, o, *rec.wave), ContainsSubstring(why));
        o.wave_capture = &capture;
        CHECK_THROWS_WITH(route_board(b, o), ContainsSubstring(why));
    };
    refused([](RouterOptions& o) { o.wide_batch = false; }, "without wide batches");
    refused([](RouterOptions& o) { o.parallel_astar = true; }, "parallel A*");
    refused([](RouterOptions& o) { o.allow_partial_vias = true; }, "partial vias");
    refused([](RouterOptions& o) { o.portfolio = 2; }, "a portfolio");
    refused([](RouterOptions& o) { o.gate_loops.emplace_back(); }, "gate loops");
    refused([](RouterOptions& o) { o.search_contract = SearchContract::Index; }, "a search contract");
    refused([](RouterOptions& o) { o.search_contract = SearchContract::Straight; }, "a search contract");
    CHECK_FALSE(capture.started);
}

TEST_CASE("wave file: every field comes back", "[wave_replay]") {
    const WaveRecord want = small_record();
    const WaveRecord got = decode_wave(encode_wave(want));
    CHECK(got.wave == 3);
    CHECK(got.pass == 1);
    CHECK((got.layers == 2 && got.nx == 4 && got.ny == 3 && got.nets == 2 && got.corridor_cells == 6));
    CHECK(got.fingerprint == want.fingerprint);
    CHECK(got.grid_hash == want.grid_hash);
    CHECK(got.pressure == 0.5f);
    CHECK(got.via_cost == 10.25);
    CHECK((got.soft_margin && !got.penalised));
    CHECK(got.count == want.count);
    CHECK(got.margin == want.margin);
    CHECK(got.history == want.history);
    CHECK(std::signbit(got.history[7]));  // the bits, not only the value
    REQUIRE(got.routes.size() == 1);
    CHECK((got.routes[0].net == 1 && got.routes[0].stamped));
    REQUIRE(got.routes[0].connections.size() == 2);
    CHECK(got.routes[0].connections[0].nodes == want.routes[0].connections[0].nodes);
    CHECK(got.routes[0].connections[0].narrow == want.routes[0].connections[0].narrow);
    REQUIRE(got.searches.size() == 2);
    const WaveSearch &a = got.searches[0], &e = want.searches[0];
    CHECK((a.net == e.net && a.window == e.window && a.no_track_layers == e.no_track_layers));
    CHECK((a.own_stamp && a.corridor_on && a.corridor == e.corridor));
    CHECK((a.sources == e.sources && a.goals == e.goals));
    CHECK((a.own_via_sites == e.own_via_sites && a.heuristic_sources == e.heuristic_sources));
    CHECK(a.result == e.result);
    CHECK(got.searches[1].result == WaveResult{});
}

TEST_CASE("wave file: the bytes are the same on every platform", "[wave_replay]") {
    // The length and the checksum at bytes 12 to 19 cover the payload. A change here needs a new
    // kWaveFormatVersion.
    const std::string bytes = encode_wave(small_record());
    std::uint64_t sum = 0;
    for (int i = 0; i < 8; ++i) sum |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[12 + i])) << (8 * i);
    CHECK(bytes.size() == 154);
    CHECK(sum == 0xb52a00367ddb9ab0ULL);
}

TEST_CASE("wave file: damage and other versions are refused", "[wave_replay]") {
    const std::string good = encode_wave(small_record());
    CHECK_THROWS_WITH(decode_wave(""), ContainsSubstring("not a recorded wave"));
    CHECK_THROWS_WITH(decode_wave("(pcb board.dsn)"), ContainsSubstring("not a recorded wave"));
    std::string other = good;
    other[8] = 9;
    CHECK_THROWS_WITH(decode_wave(other), ContainsSubstring("format version 9"));
    for (std::size_t n = 8; n < good.size(); ++n) CHECK_THROWS_AS(decode_wave(good.substr(0, n)), std::runtime_error);
    for (std::size_t n = 20; n < good.size(); ++n) {
        std::string flipped = good;
        flipped[n] = static_cast<char>(flipped[n] ^ 1);
        CHECK_THROWS_WITH(decode_wave(flipped), ContainsSubstring("damaged"));
    }
    CHECK_THROWS_WITH(decode_wave(good + "x"), ContainsSubstring("damaged"));
}

TEST_CASE("wave file: values out of range are refused", "[wave_replay]") {
    const auto refused = [](auto change, const char* why) {
        WaveRecord r = small_record();
        change(r);
        CHECK_THROWS_WITH(decode_wave(encode_wave(r)), ContainsSubstring(why));
    };
    refused([](WaveRecord& r) { r.searches[0].net = 2; }, "a net");
    refused([](WaveRecord& r) { r.routes[0].net = 2; }, "a net");
    refused([](WaveRecord& r) { r.searches[0].window = {0, 0, 4, 2}; }, "window");
    refused([](WaveRecord& r) { r.searches[0].window = {2, 0, 1, 2}; }, "window");
    refused([](WaveRecord& r) { r.searches[0].goals = {24}; }, "a goal");
    refused([](WaveRecord& r) { r.searches[0].goals = {100}; }, "a goal");
    refused([](WaveRecord& r) { r.searches[0].sources = {-1}; }, "a source");
    refused([](WaveRecord& r) { r.searches[0].corridor = {6}; }, "a corridor cell");
    refused([](WaveRecord& r) { r.searches[0].own_via_sites = {12}; }, "a via site");
    refused([](WaveRecord& r) { r.layers = 0; r.count = r.margin = {}; r.history = {}; }, "grid size");

    WaveRecord r = small_record();
    r.margin.pop_back();
    CHECK_THROWS_AS(encode_wave(r), std::invalid_argument);
    r = small_record();
    r.routes[0].connections[0].narrow.pop_back();
    CHECK_THROWS_AS(encode_wave(r), std::invalid_argument);
}

TEST_CASE("wave comparison: a filter fails only when it misses a route", "[wave_replay]") {
    WaveRecord rec = small_record();
    std::vector<WaveResult> r = {rec.searches[0].result, rec.searches[1].result};
    CHECK(compare_wave(rec, r).ok());
    r[0] = {true, {0}, 9.0f, 1};
    r[1].found = true;
    CHECK(compare_wave(rec, r, true).ok());
    const WaveReplay exact = compare_wave(rec, r);
    CHECK(exact.mismatched == 2);
    CHECK_THAT(exact.differences[0], ContainsSubstring("path nodes 3, replay 1"));
    CHECK_THAT(exact.differences[1], ContainsSubstring("the record has none"));
    r[0] = {};
    CHECK(compare_wave(rec, r, true).mismatched == 1);
    r[0] = rec.searches[0].result;
    r[0].path = {0, 6, 11};
    CHECK_THAT(compare_wave(rec, r).differences[0], ContainsSubstring("other nodes"));

    // assign() must not get a reference to an element of the same vector: libc++ then reads freed memory.
    const auto first = rec.searches[0];
    rec.searches.assign(30, first);
    const WaveReplay many = compare_wave(rec, std::vector<WaveResult>(30));
    CHECK(many.mismatched == 30);
    CHECK(many.differences.size() == 20);
}

TEST_CASE("cli: --record-wave and --replay-wave", "[wave_replay][cli]") {
    const fs::path dir = fs::temp_directory_path() / ("kr_wave_" + std::to_string(reinterpret_cast<std::uintptr_t>(&cli)));
    fs::create_directories(dir);
    const auto at = [&](const char* name) { return (dir / name).string(); };
    const auto read = [](const std::string& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    std::ofstream(at("b.dsn"), std::ios::binary) << krtest::make_dsn(crossing_spec());
    const auto run = [&](std::vector<std::string> more, const char* ses = "b.ses") {
        std::vector<std::string> args = {"--input", at("b.dsn"), "--output", at(ses), "--grid-um", "200", "--threads", "2"};
        args.insert(args.end(), more.begin(), more.end());
        return cli(args);
    };
    const Run plain = run({}, "plain.ses");
    const Run rec = run({"--record-wave", at("w.hrwave"), "--wave-index", "2"}, "plain2.ses");
    INFO(rec.err);
    CHECK(rec.code == plain.code);
    CHECK_THAT(rec.err, ContainsSubstring("wave 2 (pass 2): "));
    std::string a = read(at("plain.ses")), b = read(at("plain2.ses"));
    CHECK_FALSE(a.empty());
    CHECK(a.substr(a.find("(routes")) == b.substr(b.find("(routes")));

    const Run same = run({"--replay-wave", at("w.hrwave")}, "none.ses");
    INFO(same.err);
    CHECK(same.code == kExitOk);
    CHECK_THAT(same.out, ContainsSubstring("wave 2 (pass 2): ") && ContainsSubstring(" 0 searches differ"));
    CHECK_FALSE(fs::exists(at("none.ses")));

    WaveRecord changed = decode_wave(read(at("w.hrwave")));
    for (auto& c : changed.count) c = static_cast<std::uint16_t>(c + 9);
    std::ofstream(at("bad.hrwave"), std::ios::binary) << encode_wave(changed);
    const Run bad = run({"--replay-wave", at("bad.hrwave")}, "none.ses");
    CHECK(bad.code == kExitError);
    CHECK_THAT(bad.out, ContainsSubstring("search 1 (net index ") && ContainsSubstring("not the one of the live run"));

    const Run other = run({"--replay-wave", at("w.hrwave"), "--edge-clearance-um", "900"}, "none.ses");
    CHECK(other.code == kExitError);
    CHECK_THAT(other.err, ContainsSubstring("not recorded from this board with these options"));
    CHECK_THAT(run({"--replay-wave", at("b.dsn")}, "none.ses").err, ContainsSubstring("not a recorded wave"));
    CHECK(run({"--replay-wave", at("missing.hrwave")}, "none.ses").code == kExitError);

    for (const std::string rule : {"index", "straight"}) {
        CAPTURE(rule);
        const Run record = run({"--record-wave", at("contract.hrwave"), "--search-contract", rule}, "none.ses");
        CHECK(record.code == kExitError);
        CHECK_THAT(record.err, ContainsSubstring("cannot be recorded or replayed with a search contract"));
        CHECK_FALSE(fs::exists(at("contract.hrwave")));
        CHECK_FALSE(fs::exists(at("none.ses")));
        const Run replay = run({"--replay-wave", at("w.hrwave"), "--search-contract", rule}, "none.ses");
        CHECK(replay.code == kExitError);
        CHECK_THAT(replay.err, ContainsSubstring("cannot be recorded or replayed with a search contract"));
    }
    CHECK(run({"--replay-wave", at("w.hrwave"), "--search-contract", "off"}, "none.ses").code == kExitOk);

    const Run never = run({"--record-wave", at("never.hrwave"), "--wave-index", "100000"});
    CHECK(never.code == kExitError);
    CHECK_THAT(never.err, ContainsSubstring(" waves, not 100000"));
    CHECK_FALSE(fs::exists(at("never.hrwave")));
    CHECK(fs::exists(at("b.ses")));  // the route is kept

    CHECK(run({"--record-wave", at("b.dsn")}).code == kExitUsage);  // never over an input
    const Run twice = run({"--record-wave", at("x"), "--save-plan", at("x")});
    CHECK(twice.code == kExitUsage);
    CHECK_THAT(twice.err, ContainsSubstring("must not name the same file"));
    CHECK(run({"--record-wave"}).code == kExitUsage);
    CHECK(run({"--wave-index", "2"}).code == kExitUsage);
    CHECK(run({"--wave-index", "0", "--record-wave", at("x")}).code == kExitUsage);
    CHECK(run({"--record-wave", at("x"), "--replay-wave", at("w.hrwave")}).code == kExitUsage);
    CHECK(run({"--record-wave", at("x"), "--autoroute"}).code == kExitUsage);
    CHECK(cli({"--record-wave", at("x"), "--input", at("b.dsn")}).code == kExitUsage);
    CHECK_FALSE(fs::exists(at("x")));
    std::error_code ec;
    fs::remove_all(dir, ec);
    CHECK_FALSE(ec);
}