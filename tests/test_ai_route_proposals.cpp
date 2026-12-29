// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/ai_route_proposals.hpp"
#include "kr/board_input.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "kr/version.hpp"

#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;

Board escape_board(std::vector<int> sites = {1, 34, 7, 3, 25, 11, 27, 0}, int layers = 2) {
    krtest::BoardSpec s;
    s.w = 16000;
    s.h = 13000;
    s.layers = layers;
    s.with_via = layers > 1;
    for (int site : sites) {
        const auto i = s.comps.size();
        s.comps.push_back({"SMD1", "U" + std::to_string(i), 2000.0 + 2000 * (site % 7), 2000.0 + 2250 * (site / 7)});
        if (i % 2) s.nets.push_back({"line" + std::to_string(i / 2), {s.comps[i - 1].ref + "-1", s.comps[i].ref + "-1"}});
    }
    return read_dsn(krtest::make_dsn(s));
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream out;
    write_ses(out, b, r, "trial.ses", "input.dsn");
    return out.str();
}

void check_copper(const Board& b, const RouterOptions& o, const RouteResult& r) {
    REQUIRE(verify_routes(b, r, o).empty());
    REQUIRE(r.nets.size() == b.nets.size());
    for (std::size_t i = 0; i < r.nets.size(); ++i)
        if (r.nets[i].complete()) CHECK(krtest::copper_connected(b, r, static_cast<int>(i), true));
}

// Test double for the separate certification service. A test can withhold
// any part of the evidence, including the grant for one purpose.
RouteProposalRequest experiment() {
    RouteProposalRequest q;
    q.enabled = true;
    q.revision_sha256 = input_sha256("synthetic revision");
    q.check = [revision = q.revision_sha256](const Board& b, const RouteResult& r, const RouteTrialRecord&) {
        return RouteTrialChecks{revision, input_sha256(session(b, r)), "10.0.9", true, true, true, true, true,
                                true, true, true};
    };
    return q;
}

RouteProposalModel neutral(const Board& b) {
    RouteProposalModel m;
    m.revision_sha256 = experiment().revision_sha256;
    for (std::size_t i = b.nets.size(); i > 0; --i)
        m.rows.push_back({static_cast<int>(i - 1), 0, std::vector<double>(b.layers.size(), 1)});
    return m;
}

RouterOptions options(int threads = 1) {
    RouterOptions o;
    o.threads = threads;
    o.pass_expansions_budget = 1'000'000;
    return o;
}

TEST_CASE("Route proposals keep the control and repeat the verified escape", "[ai_route_proposals][golden]") {
    const auto b = escape_board();
    const auto o = options();
    const auto baseline = route_board(b, o);
    check_copper(b, o, baseline);
    const auto off = run_route_proposals(b, o);
    CHECK(off.trials.empty());
    CHECK(session(b, off.selected) == session(b, baseline));
    CHECK(off.selected.expansions == baseline.expansions);
    CHECK(baseline.expansions == 87175);

    // KiCad 10.0.9 passed all three distinct sessions after refill and reload.
    // Omit only the host version from the golden comparison. The independent
    // check still binds to the full session bytes for this build.
    auto q = experiment();
    q.check = [&, certify = q.check](const Board& board, const RouteResult& r, const RouteTrialRecord& t) {
        check_copper(board, o, r);
        auto text = session(board, r);
        const std::string version = "(host_version \"" KR_VERSION "\")";
        text.replace(text.find(version), version.size(), "(host_version)");
        const auto hash = input_sha256(text);
        CHECK((hash == "4759b024c49b20c4b1754e63f7967bf3412cec78b40b15a1d3e26c48508f8b84" ||
               hash == "eaffd322b376610e2b3eb4ba33fd805d57838893a21804eae19490572d6d7391" ||
               hash == "470f21b2fa1966f9af657dc846dd07df04430601523700395050801350f6b1c9"));
        return certify(board, r, t);
    };
    const auto first = run_route_proposals(b, o, q);
    REQUIRE(first.trials.size() == 4);
    REQUIRE(first.winner == 1);
    const auto base = input_sha256(session(b, baseline));
    const auto order = input_sha256(session(b, first.selected));
    CHECK(first.trials[0].session_sha256 == base);
    CHECK(first.trials[0].expansions == baseline.expansions);
    CHECK(first.trials[0].vias == 2);
    CHECK(first.trials[1].session_sha256 == order);
    CHECK(first.trials[2].session_sha256 != order);
    CHECK(first.trials[3].session_sha256 == first.trials[2].session_sha256);
    for (std::size_t i = 1; i < first.trials.size(); ++i) {
        CHECK(first.trials[i].decision == RouteTrialDecision::Improved);
        CHECK(first.trials[i].routed == 4);
        CHECK(first.trials[i].vias == 0);
    }
    REQUIRE(first.learned);
    q.model = first.learned;
    q.approved_model_sha256 = route_model_digest(b, *q.model);
    auto replay = run_route_proposals(b, o, q);
    REQUIRE(replay.trials.size() == 7);
    CHECK(replay.trials[4].source == RouteTrialSource::Imitation);
    CHECK(replay.trials[4].session_sha256 == order);
    CHECK(replay.trials[4].order == first.trials[1].order);
    CHECK(replay.trials[5].session_sha256 == base);
    CHECK(replay.trials[5].decision == RouteTrialDecision::NoGain);
    CHECK(replay.trials[6].session_sha256 == order);
    for (int threads : {4, 8}) {
        const auto again = run_route_proposals(b, options(threads), q);
        CHECK(again.trials == replay.trials);
        CHECK(again.winner == replay.winner);
        CHECK(again.learned == replay.learned);
        CHECK(session(b, again.selected) == session(b, first.selected));
    }
    CHECK(o.bus_net_order_override.empty());
    CHECK(o.trial_via_prices == nullptr);
}

TEST_CASE("Route proposal manifests reject bad rows and stale approvals", "[ai_route_proposals]") {
    const auto b = escape_board({0, 1, 3, 5});
    auto m = neutral(b);
    const auto digest = route_model_digest(b, m);
    REQUIRE(digest.size() == 64);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (double invalid : {nan, std::numeric_limits<double>::infinity(), 0.99, 4.01}) {
        auto bad = m;
        bad.rows[0].via_multipliers[1] = invalid;
        CHECK(route_model_digest(b, bad).empty());
    }
    SECTION("Nonfinite priority") { m.rows.front().priority = nan; }
    SECTION("Unknown schema") { ++m.version; }
    SECTION("Missing layer") { m.rows.front().via_multipliers.pop_back(); }
    SECTION("Duplicate net") { m.rows[1].net = m.rows[0].net; }
    SECTION("Missing net") { m.rows.pop_back(); }
    SECTION("Negative net") { m.rows[0].net = -1; }
    SECTION("Extra net") { m.rows[0].net = 2; }
    SECTION("Valid but corrupted weight") { m.rows[0].via_multipliers[0] = 1.25; }
    SECTION("Stale revision") { m.revision_sha256 = input_sha256("old board"); }
    SECTION("Unapproved model") {}
    auto q = experiment();
    q.model = m;
    const auto changed = route_model_digest(b, m);
    if (m != neutral(b)) {
        CHECK(changed != digest);
        q.approved_model_sha256 = digest;
    }
    const auto run = run_route_proposals(b, options(), q);
    REQUIRE(run.trials.size() == 1);
    CHECK(run.trials.front().decision == RouteTrialDecision::InvalidModel);
    CHECK(run.winner == 0);
    CHECK_FALSE(run.learned);
}

TEST_CASE("Route proposal blocks keep bus and pair order on equal priorities", "[ai_route_proposals]") {
    const auto b = escape_board();
    auto q = experiment();
    q.model = neutral(b);
    q.model->rows.front().priority = 8;
    q.model->rows.front().via_multipliers = {1, 3.5};
    q.approved_model_sha256 = route_model_digest(b, *q.model);
    q.ordered_groups = {{2, 0}, {1, 3}};
    auto o = options();
    o.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, "line1", {"F.Cu"}});
    o.allow_partial_vias = true;
    q.check = [&, certify = q.check](const Board& board, const RouteResult& r, const RouteTrialRecord& t) {
        check_copper(board, o, r);
        for (const auto& w : r.nets[1].wires) CHECK(w.layer == 0);
        return certify(board, r, t);
    };
    const auto run = run_route_proposals(b, o, q);
    REQUIRE(run.trials.size() == 7);
    CHECK(run.trials[1].order == std::vector<int>{2, 0, 1, 3});
    CHECK(run.trials[4].order == std::vector<int>{1, 3, 2, 0});
    CHECK(run.trials[5].order.empty());
    CHECK(run.trials[6].order == run.trials[4].order);
    for (const auto& group : {std::vector<int>{0, 3}, {1}, {-1, 4}}) {
        q.ordered_groups.back() = group;
        CHECK(run_route_proposals(b, o, q).trials.front().decision == RouteTrialDecision::Incompatible);
    }
}

TEST_CASE("Route proposals reject a lost pad group even with equal counts", "[ai_route_proposals]") {
    auto o = options();
    o.max_iterations = 2;
    o.repair_rounds = 0;
    auto q = experiment();
    const auto b = escape_board({23, 11, 24, 10, 26, 8, 3, 28, 0, 34, 16, 12}, 1);
    const auto run = run_route_proposals(b, o, q);
    REQUIRE(run.trials.size() == 4);
    CHECK(run.trials[0].routed == 5);
    CHECK(run.trials[1].routed == 5);
    CHECK(run.trials[1].decision == RouteTrialDecision::LostConnection);
    CHECK(run.winner == 0);
    check_copper(b, o, run.selected);
    const auto narrow = escape_board({12, 31, 16, 34, 21, 19, 33, 2}, 1);
    const auto gain = run_route_proposals(narrow, o, q);
    REQUIRE(gain.trials.size() == 4);
    CHECK(gain.trials[0].routed == 3);
    CHECK(gain.selected.connections_routed == 4);
    CHECK(gain.winner == 1);
    check_copper(narrow, o, gain.selected);
}

TEST_CASE("Route proposals abstain when checks or permission are absent", "[ai_route_proposals]") {
    const auto b = escape_board();
    auto o = options();
    auto q = experiment();
    SECTION("No checker") { q.check = {}; }
    SECTION("Missing model") { q.approved_model_sha256 = input_sha256("approved"); }
    SECTION("Checker failed") {
        q.check = [](const Board&, const RouteResult&, const RouteTrialRecord&) -> RouteTrialChecks {
            throw std::runtime_error("refill failed");
        };
    }
    SECTION("No budget for the control") { o.max_expansions = 1; }
    SECTION("Reserved bus order") { o.bus_net_order_override = {0}; }
    SECTION("Nested search") { o.parallel_astar = true; }
    SECTION("Missing revision") { q.revision_sha256.clear(); }
    SECTION("No checker evidence for any candidate") {
        q.check = [certify = q.check](const Board& board, const RouteResult& r, const RouteTrialRecord& t) {
            auto checks = certify(board, r, t);
            if (t.change == RouteTrialChange::Order) checks.no_new_violations = false;
            if (t.change == RouteTrialChange::Prices) checks.session_sha256 = "stale";
            if (t.change == RouteTrialChange::Both) checks.use_allowed = false;
            return checks;
        };
    }
    const auto run = run_route_proposals(b, o, q);
    CHECK(run.winner == 0);
    CHECK_FALSE(run.learned);
    CHECK(session(b, run.selected) == session(b, route_board(b, o)));
}

TEST_CASE("Route proposal training needs separate consent", "[ai_route_proposals]") {
    const auto b = escape_board();
    auto q = experiment();
    q.check = [certify = q.check](const Board& board, const RouteResult& r, const RouteTrialRecord& t) {
        auto checks = certify(board, r, t);
        checks.training_allowed = false;
        return checks;
    };
    const auto run = run_route_proposals(b, options(), q);
    CHECK(run.winner == 1);
    CHECK_FALSE(run.learned);
}

TEST_CASE("Route proposals keep locked copper on the input board", "[ai_route_proposals]") {
    auto b = escape_board({0, 1, 3, 5});
    b.fixed_wires.push_back({0, 0, 250, {{2000, 2000}, {4000, 2000}}, true});
    auto q = experiment();
    const auto o = options();
    q.check = [&, certify = q.check](const Board& board, const RouteResult& r, const RouteTrialRecord& t) {
        check_copper(board, o, r);
        CHECK(r.connections_existing == 1);
        CHECK(r.fixed_wire_removed.empty());
        return certify(board, r, t);
    };
    const auto run = run_route_proposals(b, o, q);
    REQUIRE(run.trials.size() == 4);
    CHECK(run.winner == 0);
    CHECK(run.trials[3].decision == RouteTrialDecision::NoGain);
    CHECK(b.fixed_wires.front().locked);
}

TEST_CASE("Route proposals freeze the model and learn the winning price trial", "[ai_route_proposals]") {
    const auto b = escape_board();
    auto q = experiment();
    q.model = neutral(b);
    for (auto& row : q.model->rows) row.via_multipliers = {4, 4};
    q.model->rows.front().via_multipliers = {3.5, 4};
    q.approved_model_sha256 = route_model_digest(b, *q.model);
    auto o = options();
    q.check = [&, certify = q.check](const Board& board, const RouteResult& r, const RouteTrialRecord& t) {
        auto checks = certify(board, r, t);
        if (t.source == RouteTrialSource::Control) {
            q.model->rows.clear();
            o.via_cost = 1;
        }
        // Only the price trial has independent approval for this change.
        if (t.source == RouteTrialSource::Heuristic || t.change == RouteTrialChange::Order)
            checks.locks_and_intent_preserved = false;
        return checks;
    };
    const auto run = run_route_proposals(b, o, q);
    REQUIRE(run.trials.size() == 7);
    CHECK(run.trials[4].order == std::vector<int>{0, 1, 2, 3});
    REQUIRE(run.winner == 5);
    REQUIRE(run.learned);
    CHECK(run.learned->rows.front().via_multipliers == std::vector<double>{4, 4});
    CHECK(run.learned->rows.back().via_multipliers == std::vector<double>{3.5, 4});
    CHECK(run.learned->rows.front().priority == 0);
    check_copper(b, options(), run.selected);
}
}  // namespace
