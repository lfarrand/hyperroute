// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 205: reserve both paths of a local bypass capacitor before signal routing.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "kr/bypass_reserve.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using Catch::Approx;
using namespace kr;

namespace {

int add_net(Board& b, const std::string& name) {
    Net n;
    n.name = name;
    n.width = 250.0;
    n.clearance = 200.0;
    n.via = 0;
    b.nets.push_back(std::move(n));
    return static_cast<int>(b.nets.size()) - 1;
}

void add_pad(Board& b, const std::string& ref, const std::string& pin, int net, Vec2 pos, bool through = false) {
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos;
    for (int layer = 0; layer < (through ? 2 : 1); ++layer)
        p.copper.push_back({layer, Shape::rect(pos.x - 400, pos.y - 400, pos.x + 400, pos.y + 400)});
    b.pads.push_back(std::move(p));
    b.nets[static_cast<std::size_t>(net)].pads.push_back(static_cast<int>(b.pads.size()) - 1);
}

enum Nets { kVcc, kGnd, kSig };

// The supply load J1 is nearer to U1 and C1 than they are to each other. The ordinary
// route thus joins them through J1, and the loop misses its limit. S2 lies between the
// two paths. It can use the back layer to reach S1.
Board bypass_board(bool through = false) {
    Board b;
    b.name = "bypass";
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0, 0}, {26000, 0}, {26000, 20000}, {0, 20000}}};
    b.default_width = 250;
    b.default_clearance = 200;
    b.vias.push_back({"via", 600, 300, 0, 1});
    add_net(b, "/VCC");
    add_net(b, "/GND");
    add_net(b, "/SIG");
    add_pad(b, "U1", "1", kVcc, {10000, 10000}, through);
    add_pad(b, "C1", "1", kVcc, {16000, 10000}, through);
    add_pad(b, "J1", "1", kVcc, {13000, 14000}, through);
    add_pad(b, "U1", "2", kGnd, {10000, 7000}, through);
    add_pad(b, "C1", "2", kGnd, {16000, 7000}, through);
    add_pad(b, "S1", "1", kSig, {13000, 3000});
    add_pad(b, "S2", "1", kSig, {13000, 8500});
    return b;
}

// The loop has the same pads, but a wall on each layer closes the short return.
// The signal pads are on the right of the wall.
Board blocked_board() {
    Board b = bypass_board();
    Keepout wall;
    wall.shape = Shape::rect(12500, 1000, 13500, 9800);
    b.keepouts.push_back(std::move(wall));
    for (const std::size_t pad : {5U, 6U}) {
        auto& p = b.pads[pad];
        p.pos.x = 20000;
        p.copper[0].shape = Shape::rect(p.pos.x - 400, p.pos.y - 400, p.pos.x + 400, p.pos.y + 400);
    }
    return b;
}

constexpr double kLimitMm = 12.5;  // The direct loop is 11 mm. The control is 13.8 mm or more.

DecouplingLoopSpec bypass_loop(double limit_mm = kLimitMm) {
    DecouplingLoopSpec loop;
    loop.name = "u1_c1";
    loop.ic_supply_pin = "U1:1";
    loop.cap_supply_pad = "C1:1";
    loop.cap_return_pad = "C1:2";
    loop.ic_return_pin = "U1:2";
    loop.max_loop_mm = limit_mm;
    loop.reserve_before_routing = true;
    return loop;
}

RouterOptions options(int threads = 1) {
    RouterOptions o;
    o.grid_um = 250;
    o.threads = threads;
    return o;
}

RoutingPlan bypass_plan(const DecouplingLoopSpec& loop) {
    RoutingPlan plan = make_default_autoroute_plan();
    plan.decoupling_loops = {loop};
    return plan;
}

PlanExecutionReport run_plan(const Board& b, const RoutingPlan& plan, int threads = 1) {
    RoutingPlanRunnerOptions o;
    o.base_options = options(threads);
    o.threads_override = threads;
    return RoutingPlanRunner(o).run(b, plan);
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "bypass", "bypass");
    return os.str();
}

void check_complete(const Board& b, const RouteResult& r, bool existing = false) {
    CHECK(verify_routes(b, r, options()).empty());
    CHECK(r.connections_routed == r.connections);
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        CAPTURE(b.nets[static_cast<std::size_t>(ni)].name);
        CHECK(krtest::copper_connected(b, r, ni, existing));
    }
}

// Route the control and run the trials with the usual hook. `change` can damage a trial.
struct TrialRun {
    RouteResult result;
    std::string control;
    std::vector<BypassTrial> trials;
    int kept = 0;
};

TrialRun run_trials(const Board& b, const std::vector<DecouplingLoopSpec>& loops,
                    const std::function<std::string(RouteResult&)>& change = {},
                    const RouterOptions& opt = options()) {
    TrialRun run;
    run.result = route_board(b, opt);
    run.control = session(b, run.result);
    BypassHooks hooks;
    hooks.route = [&](const BypassCopper& held, RouteResult& out) {
        out = route_board(detail::board_with_held(b, held), opt);
        auto error = detail::adopt_held(b, held, out);
        return error.empty() && change ? change(out) : error;
    };
    hooks.keep = [&] { ++run.kept; };
    run.trials = run_bypass_trials(b, opt, loops, run.result, hooks);
    return run;
}

}  // namespace

TEST_CASE("Bypass reservation recovers a loop that the ordinary route misses", "[bypass_reserve]") {
    const Board b = bypass_board();
    auto plain = bypass_loop();
    plain.reserve_before_routing = false;
    const auto control = run_plan(b, bypass_plan(plain));
    REQUIRE(control.sense_tap_audit.decoupling_loops.size() == 1);
    CHECK_FALSE(control.sense_tap_audit.decoupling_loops[0].passed);
    CHECK(control.bypass_trials.empty());
    CHECK(format_plan_report_json(control, false).find("bypass_trials") == std::string::npos);
    check_complete(b, control.result);

    const auto report = run_plan(b, bypass_plan(bypass_loop()));
    REQUIRE(report.bypass_trials.size() == 1);
    const auto& trial = report.bypass_trials[0];
    INFO(trial.reason);
    CHECK(trial.outcome == BypassOutcome::Kept);
    CHECK(trial.loop == "u1_c1");
    CHECK(trial.before_mm > kLimitMm);
    CHECK(trial.reserved_mm == Approx(11.0).margin(0.5));
    CHECK(trial.after_mm <= kLimitMm);
    CHECK(trial.reserve_expansions > 0);
    CHECK(trial.trial_expansions > 0);
    CHECK(report.verdict == PlanVerdict::CompleteClean);
    CHECK(report.sense_tap_audit.decoupling_loops[0].passed);
    CHECK(report.violations.empty());
    CHECK(report.result.connections_existing == control.result.connections_existing);
    CHECK(report.result.fixed_wire_removed.empty());
    check_complete(b, report.result);

    // The thread count must not change the session or the report.
    const auto four = run_plan(b, bypass_plan(bypass_loop()), 4);
    CHECK(session(b, four.result) == session(b, report.result));
    CHECK(format_plan_report_json(four, false) == format_plan_report_json(report, false));
    CHECK(format_plan_report_json(report, false).find("\"outcome\": \"kept\"") != std::string::npos);
}

TEST_CASE("Bypass reservation keeps the control if the short return is closed", "[bypass_reserve]") {
    const Board b = blocked_board();
    auto plain = bypass_loop();
    plain.reserve_before_routing = false;
    const auto control = run_plan(b, bypass_plan(plain));
    check_complete(b, control.result);
    for (const int threads : {1, 4}) {
        auto report = run_plan(b, bypass_plan(bypass_loop()), threads);
        REQUIRE(report.bypass_trials.size() == 1);
        CHECK(report.bypass_trials[0].outcome == BypassOutcome::ReserveFailed);
        CHECK(report.bypass_trials[0].reason.starts_with("The reserved paths miss the limit"));
        CHECK(report.bypass_trials[0].after_mm == 0.0);
        CHECK(session(b, report.result) == session(b, control.result));
        // Without the trial record, the report is the report of the control.
        report.bypass_trials.clear();
        CHECK(format_plan_report_json(report, false) == format_plan_report_json(control, false));
    }
}

TEST_CASE("Bypass reservation leaves a compliant loop and an unmarked loop alone", "[bypass_reserve]") {
    const Board b = bypass_board();
    const auto run = run_trials(b, {bypass_loop(40.0)});
    REQUIRE(run.trials.size() == 1);
    CHECK(run.trials[0].outcome == BypassOutcome::Compliant);
    CHECK(run.trials[0].reason.empty());
    CHECK(run.trials[0].before_mm > kLimitMm);
    CHECK(session(b, run.result) == run.control);

    auto unmarked = bypass_loop();
    unmarked.reserve_before_routing = false;
    CHECK_FALSE(wants_bypass_reserve({unmarked}));
    CHECK(run_trials(b, {unmarked}).trials.empty());
}

TEST_CASE("Bypass reservation crosses a slot in the return plane", "[bypass_reserve]") {
    Board b = bypass_board(true);
    Plane plane;
    plane.net = kGnd;
    plane.layer = 1;
    plane.outline = {{1000, 1000}, {25000, 1000}, {25000, 19000}, {1000, 19000}};
    plane.windows = {{{12700, 1500}, {13300, 1500}, {13300, 17000}, {12700, 17000}}};
    b.planes.push_back(plane);
    const auto run = run_trials(b, {bypass_loop()});
    REQUIRE(run.trials.size() == 1);
    INFO(run.trials[0].reason);
    CHECK(run.trials[0].outcome == BypassOutcome::Kept);
    CHECK(run.trials[0].before_mm > kLimitMm);
    CHECK(run.kept == 1);
    CHECK(verify_routes(b, run.result, options()).empty());
    CHECK(krtest::copper_connected(b, run.result, kVcc));
    CHECK(krtest::copper_connected(b, run.result, kGnd));
    CHECK(krtest::copper_connected(b, run.result, kSig));
}

TEST_CASE("A failed bypass trial restores the control", "[bypass_reserve]") {
    const Board b = bypass_board();
    struct Case {
        const char* reason;
        std::function<std::string(RouteResult&)> change;
    };
    const std::vector<Case> cases = {
        {"The router failed", [](RouteResult&) { return std::string("The router failed"); }},
        {"The trial stopped early", [](RouteResult& r) { r.stopped_early = true; return std::string(); }},
        {"The trial adds ", [](RouteResult& r) {
             r.nets[kSig].wires.push_back({0, 250, {{10000, 10000}, {10000, 7000}}});
             return std::string();
         }},
        {"The trial loses the connection of ", [](RouteResult& r) {
             r.nets[kSig].wires.clear();
             r.nets[kSig].vias.clear();
             return std::string();
         }},
        // Replace the short return with a long one.
        {"The loop misses the limit after routing", [](RouteResult& r) {
             r.nets[kGnd].wires = {{0, 250, {{10000, 7000}, {10000, 1000}, {16000, 1000}, {16000, 7000}}}};
             r.nets[kSig].wires.clear();
             r.nets[kSig].vias = {{0, {13000, 8500}}, {0, {13000, 3000}}};
             r.nets[kSig].wires = {{1, 250, {{13000, 8500}, {13000, 3000}}}};
             return std::string();
         }},
    };
    for (const auto& c : cases) {
        CAPTURE(c.reason);
        const auto run = run_trials(b, {bypass_loop()}, c.change);
        REQUIRE(run.trials.size() == 1);
        CHECK(run.trials[0].outcome == BypassOutcome::Rejected);
        INFO(run.trials[0].reason);
        CHECK(run.trials[0].reason.starts_with(c.reason));
        CHECK(run.kept == 0);
        CHECK(session(b, run.result) == run.control);
    }
}

TEST_CASE("A bypass trial must keep the other loops compliant", "[bypass_reserve]") {
    Board b = bypass_board();
    add_pad(b, "U2", "1", kVcc, {21000, 14000});
    add_pad(b, "U2", "2", kGnd, {21000, 12000});
    add_pad(b, "C2", "1", kVcc, {24000, 14000});
    add_pad(b, "C2", "2", kGnd, {24000, 12000});
    DecouplingLoopSpec other = bypass_loop(9.0);
    other.name.clear();
    other.ic_supply_pin = "U2:1";
    other.cap_supply_pad = "C2:1";
    other.cap_return_pad = "C2:2";
    other.ic_return_pin = "U2:2";
    other.reserve_before_routing = false;
    const auto good = run_trials(b, {bypass_loop(), other});
    REQUIRE(good.trials.size() == 1);
    INFO(good.trials[0].reason);
    CHECK(good.trials[0].outcome == BypassOutcome::Kept);

    // The link between U2 and C2 stays, but it becomes long.
    const auto bad = run_trials(b, {bypass_loop(), other}, [](RouteResult& r) {
        auto& wires = r.nets[kVcc].wires;
        std::erase_if(wires, [](const RoutedWire& w) {
            return std::any_of(w.pts.begin(), w.pts.end(), [](Vec2 p) { return p.x > 23000 && p.y > 13000; });
        });
        wires.push_back({0, 250, {{21000, 14000}, {21000, 19000}, {24000, 19000}, {24000, 14000}}});
        return std::string();
    });
    REQUIRE(bad.trials.size() == 1);
    CHECK(bad.trials[0].outcome == BypassOutcome::Rejected);
    INFO(bad.trials[0].reason);
    CHECK(bad.trials[0].reason.starts_with("The trial breaks loop U2:1->C2:1"));
    CHECK(session(b, bad.result) == bad.control);
}

TEST_CASE("Bypass trials run in order and hold the copper of each kept loop", "[bypass_reserve]") {
    // Two copies of the same circuit share the supply and the return.
    Board b = bypass_board();
    b.boundaries = {{{0, 0}, {52000, 0}, {52000, 20000}, {0, 20000}}};
    add_pad(b, "U2", "1", kVcc, {36000, 10000});
    add_pad(b, "C2", "1", kVcc, {42000, 10000});
    add_pad(b, "J2", "1", kVcc, {39000, 14000});
    add_pad(b, "U2", "2", kGnd, {36000, 7000});
    add_pad(b, "C2", "2", kGnd, {42000, 7000});
    DecouplingLoopSpec second = bypass_loop();
    second.name = "u2_c2";
    second.ic_supply_pin = "U2:1";
    second.cap_supply_pad = "C2:1";
    second.cap_return_pad = "C2:2";
    second.ic_return_pin = "U2:2";
    const auto run = run_trials(b, {bypass_loop(), second});
    REQUIRE(run.trials.size() == 2);
    for (const auto& t : run.trials) {
        INFO(t.loop << ": " << t.reason);
        CHECK(t.outcome == BypassOutcome::Kept);
    }
    CHECK(run.kept == 2);
    check_complete(b, run.result);
    for (const auto& loop : audit_sense_taps_board(b, run.result, {}, {bypass_loop(), second}).decoupling_loops)
        CHECK(loop.passed);
}

TEST_CASE("A bypass trial needs a complete control and keeps locked copper", "[bypass_reserve]") {
    const Board b = bypass_board();
    RouteResult stopped = route_board(b, options());
    stopped.stopped_early = true;
    const auto trials = run_bypass_trials(b, options(), {bypass_loop()}, stopped, {});
    REQUIRE(trials.size() == 1);
    CHECK(trials[0].outcome == BypassOutcome::Rejected);
    CHECK(trials[0].reason == "The control stopped early");

    Board locked = bypass_board();
    locked.fixed_wires.push_back({kVcc, 0, 250, {{13000, 14000}, {13000, 16000}}, true});
    locked.fixed_vias.push_back({kVcc, 0, {13000, 16000}, ViaKind::Through, -1, -1, true});
    const auto good = run_trials(locked, {bypass_loop()});
    REQUIRE(good.trials.size() == 1);
    INFO(good.trials[0].reason);
    CHECK(good.trials[0].outcome == BypassOutcome::Kept);
    check_complete(locked, good.result, true);
    for (const bool via : {false, true}) {
        const auto bad = run_trials(locked, {bypass_loop()}, [&](RouteResult& r) {
            (via ? r.fixed_via_removed : r.fixed_wire_removed).assign(1, 1);
            return std::string();
        });
        REQUIRE(bad.trials.size() == 1);
        CHECK(bad.trials[0].reason == "The trial changed locked copper");
        CHECK(session(locked, bad.result) == bad.control);
    }
}

TEST_CASE("Bypass reservation reports why it reserved no copper", "[bypass_reserve]") {
    const Board b = bypass_board();
    const auto reason = [&](const DecouplingLoopSpec& loop, const RouterOptions& opt = options()) {
        const auto r = reserve_bypass_paths(b, opt, loop);
        CHECK_FALSE(r.ok);
        CHECK(r.copper.wires.empty());
        CHECK(r.copper.vias.empty());
        return r.reason;
    };
    auto loop = bypass_loop();
    loop.cap_return_pad = "C9:2";
    CHECK(reason(loop) == "A pad of the loop is not on the board");
    loop = bypass_loop();
    loop.cap_supply_pad = "S1:1";
    CHECK(reason(loop) == "The two supply pads do not share a net");
    loop = bypass_loop();
    loop.cap_return_pad = "S1:1";
    CHECK(reason(loop) == "The two return pads do not share a net");
    loop = bypass_loop();
    loop.cap_return_pad = "J1:1";
    loop.ic_return_pin = "U1:1";
    CHECK(reason(loop) == "The supply and the return share a net");
    loop = bypass_loop();
    loop.cap_supply_pad = loop.ic_supply_pin;
    CHECK(reason(loop) == "A path needs two different pads");

    auto opt = options();
    opt.protected_nets = {"/GND"};
    CHECK(reason(bypass_loop(), opt) == "Net /GND is protected");
    opt = options();
    opt.skip_nets = {"/VCC"};
    CHECK(reason(bypass_loop(), opt) == "Net /VCC is skipped");
    opt = options();
    opt.reroute_nets = {"/VCC"};
    CHECK(reason(bypass_loop(), opt) == "Net /VCC is set to reroute");
    opt = options();
    opt.only_nets = {"/VCC"};
    CHECK(reason(bypass_loop(), opt) == "Net /GND is not selected");
    opt.only_parts = {"C1"};
    CHECK(reserve_bypass_paths(b, opt, bypass_loop()).ok);

    // These options must not change the reserved copper or its fixed budget.
    opt = options();
    opt.bus_lane_orders = true;
    WidenKeptTarget wide;
    std::string why;
    REQUIRE(parse_widen_kept_spec("/VCC=500", wide, why));
    opt.widen_kept = {wide};
    const auto plain = reserve_bypass_paths(b, options(), bypass_loop());
    const auto same = reserve_bypass_paths(b, opt, bypass_loop());
    REQUIRE(same.ok);
    CHECK(same.expansions == plain.expansions);
    REQUIRE(same.copper.wires.size() == plain.copper.wires.size());
    for (std::size_t i = 0; i < same.copper.wires.size(); ++i)
        CHECK(same.copper.wires[i].width == plain.copper.wires[i].width);

    Board closed = bypass_board();
    Keepout wall;
    wall.shape = Shape::rect(12500, 0, 13500, 20000);
    closed.keepouts.push_back(std::move(wall));
    const auto none = reserve_bypass_paths(closed, options(), bypass_loop());
    CHECK_FALSE(none.ok);
    CHECK(none.reason.starts_with("No supply path"));
    CHECK(none.copper.wires.empty());
}

// With a search contract, the budget counts charges, not cells. The order of expansion must
// not change the reserved copper, the charge or the outcome of the trial.
TEST_CASE("Bypass reservation operates with a search contract", "[bypass_reserve][search_contract]") {
    for (const SearchContract rule : {SearchContract::Index, SearchContract::Straight}) {
        CAPTURE(static_cast<int>(rule));
        const Board b = bypass_board();
        auto opt = options();
        opt.search_contract = rule;
        const auto run = run_trials(b, {bypass_loop()}, {}, opt);
        REQUIRE(run.trials.size() == 1);
        INFO(run.trials[0].reason);
        CHECK(run.trials[0].outcome == BypassOutcome::Kept);
        CHECK(run.trials[0].after_mm <= kLimitMm);
        CHECK(run.trials[0].reserve_expansions > 0);
        CHECK(run.trials[0].reserve_expansions < kBypassReserveExpansions);
        check_complete(b, run.result);

        auto reversed = opt;
        reversed.contract_reverse_heap = true;
        auto no_bound = opt;
        no_bound.contract_no_bound = true;
        auto four = opt;
        four.threads = 4;
        for (const RouterOptions& other : {reversed, no_bound, four}) {
            const auto again = run_trials(b, {bypass_loop()}, {}, other);
            CHECK(session(b, again.result) == session(b, run.result));
            CHECK(format_bypass_trials_json(again.trials) == format_bypass_trials_json(run.trials));
        }

        // A budget that ends too early stops the run at the same place each time.
        auto small = opt;
        small.max_expansions = 1;
        const auto cut = route_board(b, small);
        CHECK(cut.stopped_early);
        CHECK(cut.connections_routed < cut.connections);
        small.contract_reverse_heap = true;
        const auto cut_again = route_board(b, small);
        CHECK(session(b, cut_again) == session(b, cut));
        CHECK(cut_again.expansions == cut.expansions);

        const auto none = reserve_bypass_paths(blocked_board(), opt, bypass_loop());
        CHECK_FALSE(none.ok);
        CHECK(none.copper.wires.empty());
    }
}

TEST_CASE("A reserved path can change layer", "[bypass_reserve]") {
    // The wall is on the front layer only. Both paths must cross it on the back layer.
    Board b = bypass_board();
    Keepout wall;
    wall.layer = 0;
    wall.shape = Shape::rect(11200, 0, 12000, 20000);
    b.keepouts.push_back(std::move(wall));
    const auto loop = bypass_loop(30.0);
    const auto reservation = reserve_bypass_paths(b, options(), loop);
    INFO(reservation.reason);
    REQUIRE(reservation.ok);
    CHECK(reservation.copper.vias.size() == 4);
    for (const auto& via : reservation.copper.vias) CHECK(via.locked);

    auto opt = options();
    auto result = route_board(detail::board_with_held(b, reservation.copper), opt);
    REQUIRE(detail::adopt_held(b, reservation.copper, result).empty());
    check_complete(b, result);
    CHECK(audit_sense_taps_board(b, result, {}, {loop}).passed());
}

TEST_CASE("Held bypass copper moves to the routed copper of the input", "[bypass_reserve]") {
    Board b = bypass_board();
    b.fixed_wires.push_back({kVcc, 0, 250, {{13000, 14000}, {13000, 16000}}});
    BypassCopper held;
    held.wires.push_back({kGnd, 0, 250, {{10000, 7000}, {16000, 7000}}, true});
    held.vias.push_back({kGnd, 0, {13000, 7000}});
    const Board work = detail::board_with_held(b, held);
    CHECK(work.fixed_wires.size() == 2);
    CHECK(work.fixed_vias.size() == 1);

    RouteResult r;
    r.fixed_wire_removed = {1, 0};
    r.fixed_via_removed = {0};
    REQUIRE(detail::adopt_held(b, held, r).empty());
    CHECK(r.fixed_wire_removed.size() == 1);
    CHECK(r.fixed_via_removed.empty());
    CHECK(r.nets[kGnd].wires.size() == 1);
    CHECK(r.nets[kGnd].vias.size() == 1);

    r = {};
    r.fixed_wire_removed = {0, 1};
    CHECK(detail::adopt_held(b, held, r) == "The router removed reserved copper");
    r = {};
    r.fixed_via_removed = {1};
    CHECK(detail::adopt_held(b, held, r) == "The router removed reserved copper");
}

TEST_CASE("Bypass trial names and JSON", "[bypass_reserve]") {
    CHECK(std::string(bypass_outcome_name(BypassOutcome::Compliant)) == "compliant");
    CHECK(std::string(bypass_outcome_name(BypassOutcome::Kept)) == "kept");
    CHECK(std::string(bypass_outcome_name(BypassOutcome::ReserveFailed)) == "reserve_failed");
    CHECK(std::string(bypass_outcome_name(BypassOutcome::Rejected)) == "rejected");
    CHECK(format_bypass_trials_json({}) == "[]");
    BypassTrial t;
    t.loop = "a\"\\\n\x1f";
    t.limit_mm = 2.5;
    CHECK(format_bypass_trials_json({t, t}).starts_with(
        "[{\"loop\": \"a\\\"\\\\\\u000a\\u001f\", \"outcome\": \"compliant\", \"reason\": \"\", \"limit_mm\": 2.5000"));
}

TEST_CASE("Plan rules for bypass reservation", "[bypass_reserve][routing_plan]") {
    const auto plan = bypass_plan(bypass_loop());
    const auto json = serialize_routing_plan_json(plan);
    CHECK(json.find("\"reserve_before_routing\": true") != std::string::npos);
    const auto parsed = parse_routing_plan_json(json);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);
    auto plain = plan;
    plain.decoupling_loops[0].reserve_before_routing = false;
    CHECK(serialize_routing_plan_json(plain).find("reserve_before_routing") == std::string::npos);

    const Board b = bypass_board();
    SECTION("Route stage filters") {
        auto filtered = plan;
        for (auto& stage : filtered.stages)
            if (auto* route = std::get_if<RouteStageParams>(&stage.params)) route->protect_nets = {"/GN*"};
        const auto report = run_plan(b, filtered);
        REQUIRE(report.bypass_trials.size() == 1);
        CHECK(report.bypass_trials[0].reason == "Net /GND is protected");
        filtered = plan;
        for (auto& stage : filtered.stages)
            if (auto* route = std::get_if<RouteStageParams>(&stage.params)) route->net_patterns = {"/VCC", "/SIG"};
        const auto selected = run_plan(b, filtered);
        REQUIRE(selected.bypass_trials.size() == 1);
        CHECK(selected.bypass_trials[0].reason == "Net /GND is not selected");
    }
    SECTION("Checkpoint and native stages") {
        RoutingPlanRunnerOptions o;
        o.base_options = options();
        o.base_options.checkpoint = true;
        auto report = RoutingPlanRunner(o).run(b, plan);
        REQUIRE(report.validation_errors.size() == 1);
        CHECK(report.validation_errors[0].message == "reserve_before_routing cannot run with a checkpoint.");
        auto native = plan;
        native.stages.insert(native.stages.begin(), PlanStage{});
        native.stages.front().id = "pairs";
        native.stages.front().kind = PlanStageKind::DiffPairs;
        native.stages.front().params = DiffPairsStageParams{};
        report = run_plan(b, native);
        CHECK(std::any_of(report.validation_errors.begin(), report.validation_errors.end(), [](const auto& e) {
            return e.message == "reserve_before_routing cannot run with a native stage.";
        }));
    }
    SECTION("A stage that fails only in the trial") {
        RoutingPlanRunnerOptions o;
        o.base_options = options();
        RoutingPlanRunner runner(o);
        // Only the trial board has fixed copper.
        runner.set_stage_handler(PlanStageKind::Verify, [](const PlanStage&, PlanStageContext& ctx) {
            PlanStageOutcome out;
            out.ok = ctx.board.fixed_wires.empty();
            return out;
        });
        const auto report = runner.run(b, plan);
        REQUIRE(report.bypass_trials.size() == 1);
        CHECK(report.bypass_trials[0].outcome == BypassOutcome::Rejected);
        CHECK(report.bypass_trials[0].reason.ends_with("fails in the trial"));
        auto plain_runner = RoutingPlanRunner(o);
        CHECK(session(b, report.result) == session(b, plain_runner.run(b, plain).result));
    }
    SECTION("A stage that removes the reserved copper") {
        RoutingPlanRunnerOptions o;
        o.base_options = options();
        RoutingPlanRunner runner(o);
        runner.set_stage_handler(PlanStageKind::Verify, [](const PlanStage&, PlanStageContext& ctx) {
            ctx.result.fixed_wire_removed.assign(ctx.board.fixed_wires.size(), 1);
            return PlanStageOutcome{};
        });
        const auto report = runner.run(b, plan);
        REQUIRE(report.bypass_trials.size() == 1);
        CHECK(report.bypass_trials[0].outcome == BypassOutcome::Rejected);
        CHECK(report.validation_errors.empty());
    }
}

TEST_CASE("Read decoupling loops from a loop file or a plan", "[bypass_reserve][routing_plan]") {
    std::vector<DecouplingLoopSpec> loops;
    std::vector<std::string> errors;
    REQUIRE(parse_decoupling_loops_json(serialize_routing_plan_json(bypass_plan(bypass_loop())), loops, errors));
    CHECK(loops == std::vector<DecouplingLoopSpec>{bypass_loop()});
    const std::string body = R"("decoupling_loops": [{"name": "u1_c1", "ic_supply_pin": "U1:1",
        "cap_supply_pad": "C1:1", "cap_return_pad": "C1:2", "ic_return_pin": "U1:2", "max_loop_mm": 12.5,
        "reserve_before_routing": true}])";
    REQUIRE(parse_decoupling_loops_json("{\"schema_version\": 1, " + body + "}", loops, errors));
    CHECK(loops == std::vector<DecouplingLoopSpec>{bypass_loop()});
    CHECK(errors.empty());

    const std::vector<std::pair<std::string, std::string>> bad = {
        {"{", ""},
        {"[]", "expected an object"},
        {"{" + body + "}", "expected an object"},
        {"{\"schema_version\": 2, " + body + "}", "unsupported schema_version 2"},
        {"{\"schema_version\": 1, \"extra\": 1, " + body + "}", "extra"},
        {"{\"schema_version\": 1, \"decoupling_loops\": [{\"reserve_before_routing\": 1}]}", "reserve_before_routing"},
        {"{\"schema_version\": 1, \"decoupling_loops\": [{\"ic_supply_pin\": \"U1\"}]}", "ic_supply_pin"},
        {"{\"kind\": \"other\"}", ""},
    };
    for (const auto& [text, expected] : bad) {
        CAPTURE(text);
        CHECK_FALSE(parse_decoupling_loops_json(text, loops, errors));
        CHECK(loops.empty());
        REQUIRE_FALSE(errors.empty());
        CHECK(std::any_of(errors.begin(), errors.end(),
                          [&](const auto& e) { return e.find(expected) != std::string::npos; }));
    }
}

namespace {

std::string fixture(const std::string& name) { return std::string(KR_SOURCE_DIR) + "/tests/fixtures/bypass/" + name; }

std::string read_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}

struct CliRun {
    int code;
    std::string out, err;
};

CliRun cli(const std::vector<std::string>& args) {
    std::ostringstream out, err;
    const int code = run_cli(args, out, err);
    return {code, out.str(), err.str()};
}

}  // namespace

TEST_CASE("The placement loop tries the reservation on a legal placement", "[bypass_reserve][place_route_loop]") {
    PlaceRouteLoopOptions o;
    o.max_rounds = 1;
    auto loop = bypass_loop();
    for (const std::string name : {"alternate", "blocked", "slot"}) {
        CAPTURE(name);
        const auto text = read_text(fixture(name + ".kicad_pcb"));
        o.decoupling_loops.clear();
        const auto control = run_place_route_verify_loop_from_text(text, o);
        CHECK(format_place_route_loop_json(control).find("bypass_trials") == std::string::npos);
        o.decoupling_loops = {loop};
        o.threads = 1;
        const auto one = run_place_route_verify_loop_from_text(text, o);
        o.threads = 4;
        const auto four = run_place_route_verify_loop_from_text(text, o);
        o.threads = 1;
        REQUIRE(one.rounds.size() == 1);
        REQUIRE(one.rounds[0].bypass_trials.size() == 1);
        const auto& trial = one.rounds[0].bypass_trials[0];
        INFO(trial.reason);
        CHECK(four.final_pcb_text == one.final_pcb_text);
        CHECK(format_place_route_loop_json(four) == format_place_route_loop_json(one));
        CHECK(one.rounds[0].verifier_violations == 0);
        CHECK(one.rounds[0].connections_routed == one.rounds[0].connections);
        const auto after = audit_sense_taps_kicad(read_kicad_pcb(one.final_pcb_text), {}, {loop});
        if (name == "blocked") {
            CHECK(trial.outcome == BypassOutcome::ReserveFailed);
            CHECK(one.final_pcb_text == control.final_pcb_text);
        } else {
            CHECK(trial.outcome == BypassOutcome::Kept);
            CHECK(after.passed());
        }
    }

    // Two parts at one position are not a legal placement, so no trial runs.
    auto text = read_text(fixture("alternate.kicad_pcb"));
    const auto at = text.find("(at 16 8.5)");
    REQUIRE(at != std::string::npos);
    text.replace(at, 11, "(at 10 8.5)");
    o.placement_mode = PlacementMode::Off;
    const auto illegal = run_place_route_verify_loop_from_text(text, o);
    REQUIRE(illegal.rounds.size() == 1);
    CHECK_FALSE(illegal.rounds[0].placement_legal);
    CHECK(illegal.rounds[0].bypass_trials.empty());
}

TEST_CASE("The command line reads the loops and prints each trial", "[bypass_reserve][cli]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() /
                     ("kr_bypass_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const auto at = [&](const char* name) { return (dir / name).string(); };
    const auto write = [&](const char* name, const std::string& text) {
        std::ofstream(dir / name, std::ios::binary) << text;
        return at(name);
    };
    const auto board = fixture("alternate.kicad_pcb");
    const auto plan = fixture("plan.json");

    auto run = cli({"--pcb-in", board, "--place", "missing", "--bypass-loops", plan, "--pcb-out", at("out.kicad_pcb"),
                    "--place-report", at("out.json")});
    INFO(run.err);
    CHECK(run.code == kExitOk);
    CHECK(run.err.find("bypass loop u1_c1: kept\n") != std::string::npos);
    CHECK(read_text(at("out.json")).find("\"bypass_trials\":[{\"loop\": \"u1_c1\"") != std::string::npos);
    // The audit of a finished board measures the loops of the plan.
    run = cli({"--pcb-in", at("out.kicad_pcb"), "--audit-board", "--plan", plan, "--audit-json", at("audit.json")});
    CHECK(read_text(at("audit.json")).find("\"name\":\"u1_c1\"") != std::string::npos);

    CHECK(cli({"--pcb-in", board, "--bypass-loops", plan}).code == kExitUsage);
    CHECK(cli({"--pcb-in", board, "--place", "missing", "--bypass-loops"}).code == kExitUsage);
    CHECK(cli({"--pcb-in", board, "--place", "missing", "--place-only", "--bypass-loops", plan}).code == kExitUsage);
    CHECK(cli({"--pcb-in", board, "--place", "missing", "--bypass-loops", at("none.json")}).code == kExitError);
    const auto bad = write("bad.json", "{\"schema_version\": 1}");
    run = cli({"--pcb-in", board, "--place", "missing", "--bypass-loops", bad});
    CHECK(run.code == kExitUsage);
    CHECK(run.err.find("expected an object with schema_version and decoupling_loops") != std::string::npos);
    // The loop file is an input. An output must not replace it.
    const auto copy = write("copy.json", read_text(plan));
    CHECK(cli({"--pcb-in", board, "--place", "missing", "--bypass-loops", copy, "--place-report", copy}).code ==
          kExitUsage);
    CHECK(read_text(copy) == read_text(plan));

    // A routing plan runs the same trial on a DSN.
    const auto dsn = fixture("alternate.dsn");
    std::string sessions[2];
    for (int i = 0; i < 2; ++i) {
        run = cli({"--input", dsn, "--plan", plan, "--output", at("out.ses"), "--threads", i ? "4" : "1"});
        INFO(run.err);
        CHECK(run.code == kExitOk);
        CHECK(run.err.find("bypass loop u1_c1: kept\n") != std::string::npos);
        sessions[i] = read_text(at("out.ses"));
    }
    CHECK(sessions[0] == sessions[1]);
    fs::remove_all(dir);
}
