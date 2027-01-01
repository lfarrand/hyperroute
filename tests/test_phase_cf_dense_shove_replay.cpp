// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dense_shove_replay.hpp"
#include "kr/input_sha256.hpp"
#include "kicad_drc.hpp"
#include "route_checks.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Gesture = DenseGesture;
using Outcome = DenseOutcome;

void connected(const Board& board) {
    RouteResult routes;
    routes.nets.resize(board.nets.size());
    for (int i = 0; i < int(board.nets.size()); ++i) {
        REQUIRE(board.nets[i].pads.size() >= 2);
        REQUIRE(krtest::copper_connected(board, routes, i, true));
    }
}

TEST_CASE("The ten-layer escape fixture has routed loads, two classes and stitched references", "[dense-shove]") {
    const auto board = dense_shove_board();
    CHECK(board.layers.size() == 10);
    CHECK(board.nets.size() == 82);
    REQUIRE(board.planes.size() == 2);
    CHECK(board.planes[0].layer == 1);
    CHECK(board.planes[1].layer == 8);
    std::set<std::string> refs;
    for (const auto& p : board.pads) refs.insert(p.ref);
    CHECK(refs.size() == 1128);
    CHECK(board.fixed_vias.size() == 91);
    std::set<int> layers;
    for (const auto& w : board.fixed_wires) layers.insert(w.layer);
    CHECK(layers == std::set<int>{0, 2, 3, 4, 5, 6, 7, 9});
    CHECK(board.nets.front().clearance == 200);
    CHECK(board.nets.back().clearance == 250);
    connected(board);
}

// Set KR_DENSE_SHOVE_BENCH=1 for a discarded warm-up and three AB/BA
// rounds. A is sequential dispatch, B is queued input. Both must produce
// exactly the same copper. CI runs just the functional pair.
std::array<DenseReplay, 2> traces(const std::vector<DenseEvent>& events) {
    const bool bench = krtest::environment("KR_DENSE_SHOVE_BENCH") == "1";
    const int rounds = bench ? 3 : 1;
    std::array<DenseReplay, 2> arms;
    std::array<std::vector<DenseSample>, 2> raw;
    std::ostringstream log;
    log << "Descriptive only, headless, milliseconds. Speed claims require exclusive StudyPC M2.\n"
        << "round arm gesture queue frame markers total copper_sha256\n";
    for (int round = bench ? -1 : 0; round < rounds; ++round) {
        for (int order : {0, 1}) {
            const int arm = order ^ (round % 2 != 0);
            auto run = replay_dense_shove(events, {}, arm ? DenseDispatch::Burst : DenseDispatch::Sequential);
            REQUIRE(run.verified);
            REQUIRE(run.samples.size() == events.size());
            if (round < 0) continue;
            for (std::size_t i = 0; i < events.size(); ++i) {
                const auto& row = run.samples[i];
                if (round > 0) {
                    const auto& reference = arms[arm].samples[i];
                    REQUIRE(row.work == reference.work);
                    REQUIRE(row.copper_sha256 == reference.copper_sha256);
                    REQUIRE((row.board_bytes == reference.board_bytes));
                }
                log << round << ' ' << arm << ' ' << int(row.gesture) << ' ' << row.queue_ms << ' '
                    << row.frame_ms << ' ' << row.markers_ms << ' ' << row.total_ms << ' ' << row.copper_sha256 << '\n';
                raw[arm].push_back(row);
            }
            arms[arm] = std::move(run);
        }
    }
    log << "fixture " << arms[0].fixture_sha256 << " events " << arms[0].events_sha256
        << "\narm gesture metric min p50 p95 p99 max spread\n";
    for (int arm : {0, 1}) {
        const auto summary = dense_latency(raw[arm]);
        REQUIRE(summary.size() == events.size());
        for (const auto& s : summary) {
            const auto print = [&](const char* name, DenseDistribution d) {
                log << arm << ' ' << int(s.gesture) << ' ' << name << ' ' << d.min_ms << ' ' << d.p50_ms
                    << ' ' << d.p95_ms << ' ' << d.p99_ms << ' ' << d.max_ms << ' ' << d.spread << '\n';
            };
            print("queue", s.queue);
            print("frame", s.frame);
            print("markers", s.markers);
            print("total", s.total);
        }
    }
    if (bench) std::cout << log.str() << std::flush;
    return arms;
}

TEST_CASE("Every settled revision reproduces exact work, bytes, markers and connectivity", "[dense-shove]") {
    const auto events = dense_shove_events();
    const auto [a, b] = traces(events);
    REQUIRE(a.samples.size() == 8);
    REQUIRE(b.samples.size() == 8);
    CHECK(a.fixture_sha256 == "6d360898b467e622482b43b1ec5e8790bc31148f2e6fab75069c48b563a91b37");
    CHECK(a.events_sha256 == "c155c2fc6ccd6458afd6914189b0b820b4af565180c50bcbd22d0c35bfba7637");
    CHECK(a.project_bytes == b.project_bytes);
    CHECK((a.fixture_bytes == b.fixture_bytes));
    CHECK(b.samples.back().queue_ms >= b.samples.front().total_ms - b.samples.front().queue_ms);
    const std::array<DenseWork, 8> work{{
        {8376, 1, 0, 0, 0, 18}, {607088, 9, 16, 0, 143, 225}, {1947070, 81, 40, 0, 16, 60},
        {8688, 1, 0, 0, 0, 0}, {0, 0, 0, 1, 0, 5}, {0, 0, 0, 1, 0, 12},
        {8670, 1, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 12}}};
    const std::array expected{Outcome::Applied, Outcome::Applied, Outcome::Applied, Outcome::Blocked,
                              Outcome::Applied, Outcome::Applied, Outcome::Cancelled, Outcome::Undone};
    for (std::size_t i = 0; i < work.size(); ++i) {
        CAPTURE(i);
        const auto& s = a.samples[i];
        CHECK(s.gesture == events[i].gesture);
        CHECK(s.revision == i + 2);
        CHECK(s.outcome == expected[i]);
        CHECK(s.work == work[i]);
        CHECK(s.work == b.samples[i].work);
        CHECK(s.copper_sha256 == b.samples[i].copper_sha256);
        CHECK((s.board_bytes == b.samples[i].board_bytes));
        CHECK(s.marker_parity);
        CHECK(s.clearance_fallback == ClearanceFallback::none);
        CHECK(s.process_fallback == ProcessFallback::none);
        CHECK(s.full_clearance_pairs > 1700000);
        CHECK(s.full_process_pairs > 6300000);
        CHECK(s.stale_frames == 0);
        CHECK(s.violations == 0);
        CHECK(s.connected_nets == a.board.nets.size());
        CHECK(s.queue_ms >= 0);
        CHECK(s.frame_ms >= s.queue_ms);
        CHECK(s.markers_ms >= s.frame_ms);
        CHECK(s.total_ms >= s.markers_ms);
    }
    const auto& s = a.samples;
    CHECK(s[0].moved_tracks == 1);
    CHECK(s[1].moved_tracks == 18);
    CHECK(s[1].moved_vias == 9);
    for (int i = 0; i < 9; ++i) CHECK(a.board.fixed_vias[i].pos.y == 4000 + 700 * i);
    CHECK(s[2].moved_tracks == 3);
    CHECK(s[2].applied_um.y == 600);
    auto wire = [&](const std::string& name) -> const FixedWire& {
        const auto it = std::ranges::find(a.board.fixed_wires, a.board.net_index(name), &FixedWire::net);
        REQUIRE(it != a.board.fixed_wires.end());
        return *it;
    };
    const auto& p = wire("LINK_P").pts;
    const auto& n = wire("LINK_N").pts;
    REQUIRE(p.size() == 6);
    REQUIRE(n.size() == p.size());
    for (std::size_t i = 1; i < p.size(); ++i) {
        const auto pitch = dist_segment_segment(p[i - 1], p[i], n[i - 1], n[i]);
        CHECK(pitch >= 500);
        CHECK(pitch <= 500.001);
    }
    REQUIRE(s[3].blocker);
    CHECK(s[3].blocker->kind == PnsReason::Clearance);
    CHECK(s[3].blocker->blocker_id.kind == PnsKind::Pad);
    CHECK(s[3].blocker->deficit_nm == 250000);
    CHECK(s[3].copper_sha256 == s[2].copper_sha256);
    CHECK(wire("CLEAN").pts.size() == 3);
    CHECK(s[4].copper_sha256 != s[3].copper_sha256);
    CHECK(s[5].copper_sha256 != s[4].copper_sha256);
    CHECK(s[6].copper_sha256 == s[5].copper_sha256);
    CHECK(s[7].copper_sha256 == s[4].copper_sha256);
    CHECK(s[7].copper_sha256 == "91a695d79680a714ccd2538cb0b79ecb19a5f85591fa8a0281b278527de4ae14");
    CHECK(wire("RESIZE").width == 250);
    CHECK(dense_latency(s).size() == 8);
    connected(a.board);

    if (!krtest::find_kicad_cli().empty() || krtest::require_live_kicad()) {
        namespace fs = std::filesystem;
        const auto dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-dense-replay");
        const auto pcb = dir / "dense.kicad_pcb";
        std::ofstream(dir / "dense.kicad_pro", std::ios::binary) << a.project_bytes;
        for (std::size_t i = 0; i <= s.size(); ++i) {
            CAPTURE(i);
            std::ofstream(pcb, std::ios::binary) << (i ? s[i - 1].board_bytes : a.fixture_bytes);
            krtest::check_kicad_drc(pcb);
        }
        fs::remove_all(dir);
    }
}

TEST_CASE("Exhausted work cannot publish a partial ripple or a prior legal hug", "[dense-shove]") {
    const auto events = dense_shove_events();
    DenseBudget budget;
    std::size_t index = 1;
    SECTION("Exact gap queries") { budget.per_event.exact_queries = 5; }
    SECTION("Victim segments") { budget.per_event.pushed_segments = 1; }
    SECTION("Iterations") { budget.per_event.iterations = 8; }
    SECTION("Hug refinement after a legal midpoint") {
        index = 2;
        budget.per_event.iterations = 12;
    }
    SECTION("Gloss changes") {
        index = 4;
        budget.per_event.gloss_adjustments = 0;
    }
    SECTION("Live work checked before publication") { budget.per_event.process_pairs = 0; }
    const auto result = replay_dense_shove(std::span(events).subspan(index, 1), budget);
    CHECK_FALSE(result.verified);
    REQUIRE(result.samples.size() == 1);
    const auto& s = result.samples.front();
    CHECK(s.outcome == Outcome::Budget);
    CHECK(s.revision == 1);
    CHECK(input_sha256(s.board_bytes) == result.fixture_sha256);
    CHECK(result.board.fixed_vias.front().pos.y == 3500);
    CHECK(s.work.exact_queries <= budget.per_event.exact_queries);
    CHECK(s.work.iterations <= budget.per_event.iterations);
    CHECK(s.work.pushed_segments <= budget.per_event.pushed_segments);
}

TEST_CASE("Undo without history and missed pointer events cannot edit copper", "[dense-shove]") {
    DenseEvent event{Gesture::Undo};
    SECTION("Outside canvas") { event = {Gesture::Single, {-100000, -100000}, {0, 1}}; }
    SECTION("No undo history") {}
    const auto result = replay_dense_shove({&event, 1});
    REQUIRE_FALSE(result.verified);
    REQUIRE(result.samples.size() == 1);
    CHECK(result.samples[0].outcome == Outcome::Invalid);
    CHECK(input_sha256(result.samples[0].board_bytes) == result.fixture_sha256);
}

TEST_CASE("A frozen repeatability gate detects a seeded slowdown without timing assertions", "[dense-shove]") {
    const std::array baseline{10., 11., 9.};
    const auto gate = dense_latency_gate(baseline);
    CHECK(gate.p95_limit_ms == 13);
    std::vector<DenseSample> raw(100);
    for (std::size_t i = 0; i < raw.size(); ++i) {
        raw[i].gesture = Gesture::Pair;
        raw[i].frame_ms = static_cast<double>(i + 1);
        raw[i].markers_ms = 20 + baseline[i % 3];
        raw[i].total_ms = baseline[i % 3];
    }
    const auto report = dense_latency(raw);
    REQUIRE(report.size() == 1);
    const auto& frame = report[0].frame;
    CHECK(frame.min_ms == 1);
    CHECK(frame.p50_ms == 50);
    CHECK(frame.p95_ms == 95);
    CHECK(frame.p99_ms == 99);
    CHECK(frame.max_ms == 100);
    CHECK(frame.spread == 1.98);
    CHECK(gate.regression(report[0].markers));
    CHECK_FALSE(gate.regression(report[0].total));
    CHECK_FALSE(gate.regression(frame));  // Overlapping ranges are unresolved.
    CHECK_THROWS_AS(dense_latency_gate(std::array{1., 2.}), std::invalid_argument);
    CHECK_THROWS_AS(dense_latency_gate(std::array{1., 2., std::numeric_limits<double>::infinity()}),
                    std::invalid_argument);
}
}  // namespace
