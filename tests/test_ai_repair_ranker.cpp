// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <stdexcept>

#include "fixtures.hpp"
#include "kr/ai_repair_ranker.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

namespace kr::ai_repair {
namespace {

const Fault open{"open", "U1.1 U2.1", "F.Cu", 8000000, -3000000};
const Region busy{0, 40, 15, 0};
const Region quiet{0, 41, 15, 0};

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream stream;
    write_ses(stream, b, r, "test", "repair.dsn");
    return stream.str();
}

struct Case {
    Board board;
    RouteResult live;
    RouterOptions router;
    Options opt;
    std::vector<Pass> past{
        {1, true, {{0, 40, 15, 0, true, 2}, {0, 40, 15, 0, false, 1}}},
        {2, false, {{0, 41, 15, 0, true, 99}}},
        {3, true, {{0, 40, 15, 0, false, 3}}},
        {4, true, {{0, 41, 15, 0, false, 42}}}};
    Case() {
        board.name = "repair";
        board.layers = {{"F.Cu", false}, {"B.Cu", false}};
        board.boundaries = {{{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}}};
        board.vias.push_back({"V", 600, 300, 0, 1});
        board.nets.resize(2);
        board.nets[0].name = "SIG";
        board.nets[1].name = "LOCK";
        for (auto& n : board.nets) {
            n.width = 200;
            n.clearance = 200;
            n.via = 0;
        }
        for (double x : {2000., 8000.}) {
            Pad pad;
            pad.pos = {x, 3000};
            pad.net = 0;
            pad.ref = x == 2000 ? "U1" : "U2";
            pad.pin = "1";
            pad.copper.push_back({0, Shape::circle(pad.pos, 250)});
            board.nets[0].pads.push_back(static_cast<int>(board.pads.size()));
            board.pads.push_back(pad);
        }
        board.fixed_wires.push_back({1, 0, 200, {{1500, 6000}, {8500, 6000}}, true});
        live.nets.resize(2);
        live.connections = live.nets[0].connections = 1;
        opt.enabled = true;
        opt.decision_pass = 4;
        opt.rules_revision = "r1";
        opt.max_expansions = 12;
        opt.max_trials = 2;
    }

    Action wire(bool good) const {
        CandidateRoute choice;
        choice.wires.push_back({0, 200, {{2000, 3000}, {good ? 8000. : 5000., 3000}}});
        Reroute r;
        r.zone.nets.push_back({0, {choice}, 1});
        r.expansions = good ? 5 : 7;
        return {good ? busy : quiet, open, "local", r};
    }

    // Test the checker contract. Use the independent test pad graph for
    // the open fault. No test callback runs the external PCB application.
    Checker checker() const {
        return [this](const Board& b, const RouteResult& r) {
            CHECK(&b != &board);
            CHECK(&r != &live);
            CHECK(b.fixed_wires.data() != board.fixed_wires.data());
            CHECK(r.nets.data() != live.nets.data());
            Evidence evidence{"r1", true, true, true, {}};
            if (!krtest::copper_connected(b, r, 0, true)) evidence.faults.insert(open);
            return evidence;
        };
    }

    Report run() const {
        return replay(board, live, router, {wire(false), wire(true)}, past, opt, checker());
    }

    void train(Policy policy) {
        opt.policy = policy;
        opt.training = {{{"local", false, 0, 0, 0}, true, true, 0, 7},
                        {{"local", false, 2, 3, 1}, true, true, 1, 5}};
    }
};

TEST_CASE("A contested via changes the order only after a complete pass", "[ai-repair][router]") {
    Case c;
    const auto saved = session(c.board, c.live);
    const auto fixed = c.run();
    REQUIRE(fixed.accepted);
    CHECK(fixed.first_success_rank == 2);
    CHECK(fixed.passes == 2);
    CHECK(fixed.expansions == 12);
    CHECK(fixed.trials == 2);
    CHECK(fixed.clean_connections == 1);
    REQUIRE(fixed.rejections.size() == 1);
    CHECK(fixed.queue.front().features.passes == 0);
    for (const auto policy : {Policy::Imitation, Policy::OfflineRL}) {
        c.train(policy);
        const auto ranked = c.run();
        REQUIRE(ranked.accepted);
        REQUIRE(ranked.queue.size() == 2);
        CHECK(ranked.queue.front().features == c.opt.training.back().state_action);
        CHECK(ranked.queue.front().index == 1);
        CHECK(ranked.passes == fixed.passes);
        CHECK(ranked.first_success_rank == 1);
        CHECK(ranked.expansions == 5);
        CHECK(ranked.trials == 1);
        CHECK(ranked.cleared == 1);
        CHECK(ranked.clean_connections == fixed.clean_connections);
        CHECK(verify_routes(c.board, *ranked.accepted, c.router).empty());
        CHECK(krtest::copper_connected(c.board, *ranked.accepted, 0, true));
        CHECK(session(c.board, *ranked.accepted) == session(c.board, *fixed.accepted));
    }
    CHECK(session(c.board, c.live) == saved);
}

TEST_CASE("Incomplete training and ties retain the fixed queue", "[ai-repair]") {
    Case c;
    c.train(Policy::OfflineRL);
    SECTION("Missing model") { c.opt.training.clear(); }
    SECTION("Untried action") { c.opt.training.erase(c.opt.training.begin()); }
    SECTION("Interrupted action") { c.opt.training.front().terminal = false; }
    SECTION("No verification") { c.opt.training.front().verified = false; }
    SECTION("No measured cost") { c.opt.training.back().expansions = 0; }
    SECTION("Ambiguous pass") { c.past.push_back(c.past.front()); }
    SECTION("No complete earlier pass") {
        c.past.clear();
        c.opt.training.back().state_action = {"other", false, 0, 0, 0};
        auto good = c.wire(true);
        good.move = "other";
        const auto r = replay(c.board, c.live, c.router, {c.wire(false), good}, c.past, c.opt, c.checker());
        REQUIRE_FALSE(r.queue.front().score);
    }
    SECTION("Ambiguous action coverage") {
        const auto r = replay(c.board, c.live, c.router, {c.wire(false), c.wire(true), c.wire(true)},
                              c.past, c.opt, c.checker());
        REQUIRE_FALSE(r.queue.front().score);
        CHECK(r.queue.front().index == 0);
        CHECK(r.first_success_rank == 2);
        return;
    }
    SECTION("Tie") { c.opt.training.back().faults_cleared = 0; }
    SECTION("Unknown action") { c.opt.training.back().state_action.move = "other"; }
    const auto r = c.run();
    REQUIRE(r.accepted);
    CHECK(r.queue.front().index == 0);
    CHECK(r.first_success_rank == 2);
}

TEST_CASE("A replay cannot spend a trial or an expansion past its limit", "[ai-repair]") {
    Case c;
    SECTION("Last expansion") { c.opt.max_expansions = 11; }
    SECTION("Last trial") { c.opt.max_trials = 1; }
    SECTION("Zero work") { c.opt.max_expansions = 0; }
    SECTION("No attempts") { c.opt.max_trials = 0; }
    const auto r = c.run();
    CHECK_FALSE(r.accepted);
    CHECK(r.expansions <= c.opt.max_expansions);
    CHECK(r.trials <= c.opt.max_trials);
    CHECK(r.trials == (c.opt.max_trials && c.opt.max_expansions ? 1 : 0));
    CHECK(c.live.nets.front().wires.empty());
}

TEST_CASE("A rejected repair cannot change live copper", "[ai-repair][router]") {
    Case c;
    auto action = c.wire(true);
    auto& n = std::get<Reroute>(action.proposal).zone.nets.front();
    auto& choice = n.candidates.front();
    const auto saved = session(c.board, c.live);
    SECTION("Open despite full reported count") {
        choice.connections_routed = 1;
        choice.wires.front().pts.back().x = 4000;
    }
    SECTION("Contact with a protected trace") {
        choice.wires.front().pts = {{2000, 3000}, {2000, 6000}, {8000, 6000}, {8000, 3000}};
    }
    SECTION("A protected target") { c.router.protected_nets = {"SIG"}; }
    SECTION("A protected second net") {
        c.router.protected_nets = {"LOCK"};
        std::get<Reroute>(action.proposal).zone.nets.push_back({1, {choice}, -1});
    }
    SECTION("Invalid layer") { choice.wires.front().layer = 42; }
    SECTION("Invalid via") { choice.vias.push_back({77, {2000, 3000}}); }
    SECTION("False connection requirement") { n.required_connections = 0; }
    SECTION("No target fault") { action.target.x_nm += 1; }
    SECTION("No search record") { std::get<Reroute>(action.proposal).expansions = 0; }
    const auto r = replay(c.board, c.live, c.router, {action}, c.past, c.opt, c.checker());
    CHECK_FALSE(r.accepted);
    CHECK_FALSE(r.rejections.empty());
    CHECK(session(c.board, c.live) == saved);
    CHECK(c.board.fixed_wires.front().locked);
    CHECK(c.board.fixed_wires.front().pts.front().y == 6000);
    CHECK(c.live.nets.front().wires.empty());
}

TEST_CASE("The independent check must clear the target without a new fault", "[ai-repair]") {
    Case c;
    const auto saved = session(c.board, c.live);
    Checker check = [&](const Board& b, const RouteResult& r) {
        auto evidence = c.checker()(b, r);
        if (r.nets[0].wires.empty()) return evidence;
        SECTION("A changed pour moves the fault") {
            auto moved = open;
            ++moved.y_nm;
            evidence.faults.insert(moved);
        }
        SECTION("A stale rule") { evidence.rules_revision = "r0"; }
        SECTION("No refill") { evidence.refilled_and_reloaded = false; }
        SECTION("Missing check") { evidence.applicable_checks_passed = false; }
        SECTION("A lock changed") { evidence.locks_preserved = false; }
        SECTION("The old fault remains") { evidence.faults.insert(open); }
        return evidence;
    };
    const auto r = replay(c.board, c.live, c.router, {c.wire(true)}, c.past, c.opt, check);
    CHECK_FALSE(r.accepted);
    CHECK(r.cleared == 0);
    CHECK(session(c.board, c.live) == saved);
}

TEST_CASE("An item 548 trial uses the original tracks and a private refill", "[ai-repair][refill]") {
    Case c;
    c.live.nets.front().wires.push_back({0, 200, {{2000, 3000}, {8000, 3000}}});
    c.live.connections_routed = c.live.nets.front().connections_routed = 1;
    const auto saved = session(c.board, c.live);
    refill::Copper trace{"a", "SIG", "F.Cu", "F.Cu", {2000000, -3000000},
                         {8000000, -3000000}, 200000, 0, true, true, 0, 3};
    const Fault pour{"clearance", "a zone", "F.Cu", 5000000, -3000000};
    Refill move{{trace}, {{{trace.id, trace.net, trace.layer, trace.a}}}, {4, 1000000, 1, 8}};
    bool success = false;
    SECTION("The second detour clears the pour") { success = true; }
    SECTION("One trial") { c.opt.max_trials = 1; }
    SECTION("One expansion") { c.opt.max_expansions = 1; }
    SECTION("The original object moved") { ++move.tracks.front().a.x; }
    SECTION("The original object is locked") { move.tracks.front().movable = false; }
    int checks = 0;
    const auto r = replay(c.board, c.live, c.router, {{busy, pour, "refill", move}}, c.past, c.opt,
        [&](const Board& b, const RouteResult& route) {
            ++checks;
            auto report = c.checker()(b, route);
            // The keepout covers the original line and the first offset.
            for (const auto& w : route.nets[0].wires)
                if (w.pts.front().x != w.pts.back().x && w.pts.front().y <= 3000)
                    report.faults.insert(pour);
            CHECK(session(c.board, c.live) == saved);
            return report;
        });
    CHECK(r.accepted.has_value() == success);
    CHECK(r.expansions <= c.opt.max_expansions);
    CHECK(r.trials <= c.opt.max_trials);
    CHECK(session(c.board, c.live) == saved);
    if (success) {
        REQUIRE(r.accepted);
        CHECK(checks == 3);
        CHECK(r.trials == 2);
        CHECK(r.expansions == 2);
        CHECK(r.clean_connections == 1);
        CHECK(r.cleared == 1);
        CHECK(krtest::copper_connected(c.board, *r.accepted, 0, true));
        CHECK(verify_routes(c.board, *r.accepted, c.router).empty());
    }
}

TEST_CASE("A frozen refill queue clears more faults at the same one-expansion limit", "[ai-repair][refill]") {
    Case c;
    c.live.nets.front().wires.push_back({0, 200, {{2000, 3000}, {8000, 3000}}});
    c.live.connections_routed = c.live.nets.front().connections_routed = 1;
    const Fault pour{"clearance", "a zone", "F.Cu", 5000000, -3000000};
    const refill::Copper trace{"a", "SIG", "F.Cu", "F.Cu", {2000000, -3000000},
                               {8000000, -3000000}, 200000, 0, true, true, 0, 3};
    const Refill small{{trace}, {{{trace.id, trace.net, trace.layer, trace.a}}}, {4, 200000, 1, 8}};
    Refill large = small;
    large.limits.radius = 1000000;
    std::vector<Action> actions{{busy, pour, "small", small}, {busy, pour, "large", large}};
    c.opt.max_trials = 1;
    c.opt.max_expansions = 1;
    auto compare = [&](Policy policy, double minimum_offset, const std::vector<Action>& queue) {
        c.opt.policy = policy;
        return replay(c.board, c.live, c.router, queue, c.past, c.opt,
            [&](const Board& board, const RouteResult& route) {
                auto e = c.checker()(board, route);
                for (const auto& w : route.nets.front().wires)
                    if (w.pts.front().x != w.pts.back().x && w.pts.front().y > 3000 - minimum_offset)
                        e.faults.insert(pour);
                return e;
            });
    };
    // Measure both terminal actions with a different pour before the replay.
    for (const auto& action : actions) {
        const auto trial = compare(Policy::Fixed, 200, {action});
        REQUIRE(trial.trials == 1);
        c.opt.training.push_back({trial.queue.front().features, true, true, trial.cleared, trial.expansions});
    }
    const auto fixed = compare(Policy::Fixed, 300, actions);
    REQUIRE_FALSE(fixed.accepted);
    CHECK(fixed.cleared == 0);
    CHECK(fixed.expansions == 1);
    for (const auto policy : {Policy::Imitation, Policy::OfflineRL}) {
        const auto r = compare(policy, 300, actions);
        REQUIRE(r.accepted);
        CHECK(r.cleared == 1);
        CHECK(r.expansions == fixed.expansions);
        CHECK(r.trials == fixed.trials);
        CHECK(r.clean_connections == fixed.clean_connections);
        CHECK(r.first_success_rank == 1);
        CHECK(r.passes == fixed.passes);
    }
}

TEST_CASE("A missing or failed checker cannot publish a candidate", "[ai-repair]") {
    Case c;
    auto actions = std::vector<Action>{c.wire(true)};
    CHECK_FALSE(replay(c.board, c.live, c.router, actions, c.past, c.opt, {}).accepted);
    auto fail = [&](const Board& b, const RouteResult& r) {
        if (!r.nets.front().wires.empty()) throw std::runtime_error("refill failed");
        return c.checker()(b, r);
    };
    CHECK_THROWS_AS(replay(c.board, c.live, c.router, actions, c.past, c.opt, fail), std::runtime_error);
    CHECK(c.live.nets.front().wires.empty());
    c.opt.rules_revision = "r2";
    CHECK_FALSE(c.run().accepted);
}

TEST_CASE("Default sessions and ranked repairs repeat at one four and eight threads", "[ai-repair][router][golden]") {
    krtest::BoardSpec spec;
    spec.h = 20000;
    for (int i = 0; i < 8; ++i) {
        const auto id = std::to_string(i);
        spec.comps.push_back({"SMD1", "L" + id, 2000, 2000.0 + 2000 * i});
        spec.comps.push_back({"SMD1", "R" + id, 18000, 2000.0 + 2000 * i});
        spec.nets.push_back({"SIG" + id, {"L" + id + "-1", "R" + id + "-1"}});
    }
    const auto b = read_dsn(krtest::make_dsn(spec));
    std::string baseline, ranked;
    for (int threads : {1, 4, 8}) {
        Case c;
        c.router.threads = threads;
        grid_router::ConflictReplay rec(std::string(64, 'a'), std::string(64, 'b'));
        auto actual = rec.route(b, c.router);
        REQUIRE(actual.workers == threads);
        for (int i = 0; i < 8; ++i) REQUIRE(krtest::copper_connected(b, actual, i));
        REQUIRE(verify_routes(b, actual, c.router).empty());
        const auto before = session(b, actual);
        if (baseline.empty()) baseline = before;
        CHECK(before == baseline);
        CHECK(before == session(b, route_board(b, c.router)));
        const auto off = replay(b, actual, c.router, {c.wire(true)}, history(rec, 3), {},
            [](const Board&, const RouteResult&) -> Evidence { throw std::logic_error("Disabled"); });
        CHECK(off.queue.empty());
        CHECK(off.trials == 0);
        CHECK(session(b, actual) == before);
        c.train(Policy::OfflineRL);
        auto r = c.run();
        REQUIRE(r.accepted);
        if (ranked.empty()) ranked = session(c.board, *r.accepted);
        CHECK(session(c.board, *r.accepted) == ranked);
        CHECK(r.expansions == 5);
    }
}

}  // namespace
}  // namespace kr::ai_repair
