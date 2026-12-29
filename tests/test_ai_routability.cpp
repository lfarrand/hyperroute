// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <future>
#include <sstream>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/ai_routability.hpp"
#include "kr/board_input.hpp"
#include "kr/conflict_replay.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"

namespace {
using namespace kr;
using namespace kr::routability;
using Catch::Approx;

constexpr long long budget = 500000;
constexpr int plane = side * side;

krtest::BoardSpec pairs(int count, bool wall = false) {
    krtest::BoardSpec s;
    s.layers = 1;
    s.with_via = false;
    s.w = 16000;
    s.h = 16000;
    for (int i = 0; i < count; ++i) {
        const auto id = std::to_string(i);
        const double y = 2000 + 3000 * i;
        s.comps.push_back({"SMD1", "A" + id, 2000, y});
        s.comps.push_back({"SMD1", "B" + id, 14000, y});
        s.nets.push_back({"N" + id, {"A" + id + "-1", "B" + id + "-1"}});
    }
    if (wall)
        s.extra_structure = "(keepout \"\" (polygon F.Cu 0 8000 -10 10000 -10 10000 16010 8000 16010))\n";
    return s;
}

Example measured(const krtest::BoardSpec& s, const std::string& family, bool training) {
    const auto dsn = krtest::make_dsn(s);
    Example e;
    e.family = family;
    e.allow_training = training;
    e.allow_evaluation = !training;
    e.board = read_dsn(dsn);
    auto& o = e.outcome;
    o.input_sha256 = e.input_sha256 = input_sha256(dsn);
    o.budget = budget;
    o.feature_sha256 = predict(e.board, budget).feature_sha256;
    RouterOptions options;
    options.grid_um = 100;
    options.max_expansions = budget;
    options.max_iterations = 2;
    options.threads = 1;
    grid_router::ConflictReplay replay(e.input_sha256, input_sha256("grid100-pass2"));
    const auto result = replay.route(e.board, options);
    REQUIRE_FALSE(result.stopped_early);
    REQUIRE(result.expansions < budget);
    REQUIRE(result.grid_um == 100);
    REQUIRE(replay.complete(result.iterations));
    o.open_connections = result.connections - result.connections_routed;
    o.new_drc = static_cast<int>(verify_routes(e.board, result, options).size());
    for (int i = 0; i < static_cast<int>(result.nets.size()); ++i)
        if (result.nets[i].complete()) REQUIRE(krtest::copper_connected(e.board, result, i));
    // Fixture pads are grid aligned. The grid has a two-cell border at the origin.
    const auto cells = replay.cells(result.iterations);
    // Measure residual overlap on the final copper. A conflict that the endgame
    // resolved is a hotspot label only. These boards have no vias or arcs.
    o.overflow = 0;
    for (std::size_t i = 0; i < result.nets.size(); ++i) {
        REQUIRE(result.nets[i].vias.empty());
        REQUIRE(result.nets[i].arcs.empty());
        for (std::size_t j = 0; j < i; ++j)
            for (const auto& a : result.nets[i].wires)
                for (const auto& b : result.nets[j].wires)
                    for (std::size_t u = 1; u < a.pts.size(); ++u)
                        for (std::size_t v = 1; v < b.pts.size(); ++v)
                            if (a.layer == b.layer && dist_segment_segment(a.pts[u - 1], a.pts[u],
                                    b.pts[v - 1], b.pts[v]) < (a.width + b.width) / 2)
                                ++*o.overflow;
    }
    o.hotspots.assign(plane * e.board.layers.size(), false);
    for (const auto& c : cells) {
        const int x = (c.x - 2) / 20, y = (c.y - 2) / 20;
        o.hotspots.at(c.layer * plane + y * side + x) = true;
    }
    return e;
}

std::vector<Example> training_set() {
    auto cross = pairs(5);
    for (int i = 0; i < 5; ++i) cross.comps[2 * i + 1].y = 14000 - 3000 * i;
    auto short_pair = pairs(2);
    for (auto& c : short_pair.comps)
        if (c.x == 14000) c.x = 3000;
    std::vector<Example> rows{measured(short_pair, "links", true), measured(pairs(5), "bus", true),
                              measured(pairs(2, true), "bus", true), measured(cross, "cross", true)};
    REQUIRE(rows[0].outcome.open_connections == 0);
    REQUIRE(rows[2].outcome.open_connections == 2);
    REQUIRE(std::count(rows[3].outcome.hotspots.begin(), rows[3].outcome.hotspots.end(), true) > 0);
    return rows;
}

std::vector<Example> verification_set() {
    std::vector<Example> rows;
    for (bool wall : {false, true}) {
        auto fork = pairs(2, wall);
        fork.comps.push_back({"SMD1", "C", 6000, 10000});
        fork.nets.back().pins.push_back("C-1");
        rows.push_back(measured(fork, "branch", false));
        auto elbow = pairs(3, wall);
        elbow.comps[5].y = 12000;
        elbow.comps[3].x = 12000;
        rows.push_back(measured(elbow, "elbow", false));
    }
    auto orthogonal = pairs(2);
    orthogonal.comps[0].y = orthogonal.comps[1].y = 8000;
    orthogonal.comps[2].x = orthogonal.comps[3].x = 8000;
    orthogonal.comps[2].y = 2000;
    orthogonal.comps[3].y = 14000;
    rows.push_back(measured(orthogonal, "orthogonal", false));
    const auto& observed = rows.back().outcome;
    REQUIRE(std::count(observed.hotspots.begin(), observed.hotspots.end(), true) > 0);
    REQUIRE(observed.open_connections == 0);
    REQUIRE(observed.overflow == 0);
    return rows;
}

TEST_CASE("Pre-route demand locates a blocked escape on its layer", "[ai-routability][golden]") {
    auto s = pairs(1);
    const auto sparse = predict(read_dsn(krtest::make_dsn(s)), budget);
    CHECK(sparse.status == Status::UnknownModel);
    CHECK_FALSE(sparse.clean_probability);
    s = pairs(4, true);
    s.layers = 2;
    auto b = read_dsn(krtest::make_dsn(s));
    const auto blocked = predict(b, budget);
    CHECK(blocked.risk > sparse.risk);
    REQUIRE(blocked.congestion.size() == 2 * plane);
    constexpr int wall = side + 4;
    CHECK(blocked.congestion[wall] > blocked.congestion[wall - 1]);
    CHECK(blocked.congestion[wall] > blocked.congestion[wall + plane]);
    CHECK(blocked.congestion[wall] == Approx(39. / 53.));
    b.nets[0].width *= 2;
    b.nets[0].clearance *= 2;
    const auto wide = predict(b, budget);
    CHECK(wide.risk > blocked.risk);
    b.vias.push_back({"via", 800, 300});
    b.fixed_vias.push_back({0, 0, {7000, 3000}});
    const auto via = predict(b, budget);
    CHECK(via.congestion[wall - 1] > wide.congestion[wall - 1]);
    b.fixed_wires.push_back({0, 0, 500, {{6200, 2800}, {7800, 2800}}});
    CHECK(predict(b, budget).congestion[wall - 1] > via.congestion[wall - 1]);
    // A tight two by two array of four pads shares one tile.
    for (int i = 0; i < 4; ++i) {
        auto& p = b.pads[i];
        const int row = i / 2;
        p.pos = {4100. + 500 * (i % 2), 4100. + 500 * row};
        p.ref = "U1";
    }
    const auto bga = predict(b, budget);
    CHECK(bga.risk > sparse.risk);
    CHECK(bga.congestion[2 * side + 2] > bga.congestion[2 * side + 1]);
    const auto svg = floorplan_svg(b, bga, 0);
    CHECK(svg.find("unknown") != std::string::npos);
    CHECK(svg.find("<circle") != std::string::npos);
    CHECK_THROWS_AS(floorplan_svg(b, blocked, 0), std::invalid_argument);
    CHECK_THROWS_AS(floorplan_svg(b, bga, 2), std::invalid_argument);
    CHECK_THROWS_AS(predict(Board{}, budget), std::invalid_argument);
    b.pads.front().pos.x = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(predict(b, budget), std::invalid_argument);
}

TEST_CASE("Calibration masks missing measurements and handles ties and endpoints", "[ai-routability]") {
    const std::vector<Observation> rows{{0., false}, {.2, false}, {.2, true}, {1., true}, {{}, false}, {1., {}}};
    const auto m = calibration(rows);
    CHECK(m.scored == 4);
    CHECK(m.masked == 1);
    CHECK(m.abstention_rate == Approx(.2));
    REQUIRE(m.brier);
    CHECK(*m.brier == Approx(.17));
    CHECK(*m.ece == Approx(.15));
    CHECK(*m.spearman == Approx(std::sqrt(.5)));
    CHECK_FALSE(calibration({}).brier);
    CHECK_FALSE(calibration(std::vector<Observation>{{.1, true}}).spearman);
    CHECK_THROWS_AS(calibration(std::vector<Observation>{{1.1, false}}), std::invalid_argument);
}

TEST_CASE("Local candidates use routed labels on independent families", "[ai-routability]") {
    const auto training = training_set();
    const auto test = verification_set();
    const auto report = compare(training, test, budget);
    REQUIRE(report.trials.size() == 7);
    CHECK(report.control == Arm::Demand);
    CHECK(report.improvements.empty());
    CHECK(report.trials.at(Arm::Gbdt).losses.size() == test.size());
    CHECK(*report.trials.at(Arm::Demand).primary_brier == Approx(.0696182).margin(1e-6));
    for (const auto& [arm, trial] : report.trials) {
        CAPTURE(static_cast<int>(arm));
        REQUIRE(trial.by_size.size() == 1);
        CHECK(trial.by_family.size() == 3);
        CHECK(trial.overall.recall.has_value());
        REQUIRE(trial.primary_brier);
        CHECK(trial.overall.masked == 0);
        CHECK(trial.overall.scored > 0);
        if (arm == Arm::Pins || arm == Arm::Demand) continue;
        REQUIRE_FALSE(trial.weights.empty());
        const auto digest = input_sha256(trial.weights);
        for (const auto& e : test) {
            const auto f = predict(e.board, budget, trial.weights, digest);
            if (!f.clean_probability) {
                CHECK(f.risk == predict(e.board, budget).risk);
                continue;
            }
            CHECK(f.learned_map);
            CHECK(*f.clean_probability == 1 - f.risk);
            CHECK(floorplan_svg(e.board, f, 0).find("unknown") == std::string::npos);
        }
    }
    const auto& weights = report.trials.at(Arm::Gbdt).weights;
    const auto digest = input_sha256(weights);
    const auto& b = training.front().board;
    CHECK(predict(b, budget, weights, digest).status == Status::Estimated);
    CHECK(predict(b, budget, weights, "").status == Status::UnknownModel);
    CHECK(predict(b, budget + 1, weights, digest).status == Status::UnknownModel);
    CHECK(predict(b, budget, weights + "x", digest).status == Status::UnknownModel);
    for (const auto& bad : {weights + "x", "x" + weights.substr(1), weights.substr(0, 85),
                            weights.substr(0, weights.size() / 2)}) {
        CHECK(predict(b, budget, bad, input_sha256(bad)).status == Status::UnknownModel);
    }
    const auto sparse = read_dsn(krtest::make_dsn(pairs(1)));
    CHECK(predict(sparse, budget, weights, digest).status == Status::Sparse);
    auto other = b;
    other.layers.push_back({"B.Cu"});
    const auto outside = predict(other, budget, weights, digest);
    CHECK(outside.status == Status::OutsideRange);
    CHECK_FALSE(outside.clean_probability);
    CHECK(outside.congestion == predict(other, budget).congestion);
    auto many = b;
    for (int i = 0; i < 6; ++i) many.nets.push_back(b.nets.front());
    CHECK(predict(many, budget, weights, digest).status == Status::OutsideRange);
    const auto& neural = report.trials.at(Arm::Cnn).weights;
    for (const auto& artifact : {weights, neural}) {
        for (auto length : {artifact.find('\n'), artifact.size() - 12}) {
            const auto part = artifact.substr(0, length);
            CHECK(predict(b, budget, part, input_sha256(part)).status == Status::UnknownModel);
        }
    }
    auto reversed = training;
    std::reverse(reversed.begin(), reversed.end());
    const auto repeat = compare(reversed, test, budget);
    for (const auto& [arm, trial] : report.trials)
        CHECK(repeat.trials.at(arm).weights == trial.weights);
}

TEST_CASE("Blocked channels transfer from pairs to multi-pin layouts", "[ai-routability]") {
    // A separate synthetic task. Freeze two channel lengths and two to five
    // parallel pairs, each with and without the full-height barrier.
    std::vector<Example> training, test;
    for (bool wall : {false, true}) {
        for (int count = 2; count <= 5; ++count)
            for (int inset : {0, 2000}) {
                auto bus = pairs(count, wall);
                for (auto& c : bus.comps) c.x += c.x < 8000 ? inset : -inset;
                training.push_back(measured(bus, "parallel", true));
            }

        auto chain = pairs(3, wall);
        for (int i = 0; i < 3; ++i)
            for (int x : {6000, 12000}) {
                const auto ref = "J" + std::to_string(x) + std::to_string(i);
                chain.comps.push_back({"SMD1", ref, double(x), 2000. + 3000 * i});
                chain.nets[i].pins.push_back(ref + "-1");
            }
        test.push_back(measured(chain, "chain", false));

        auto fan = pairs(2, wall);
        fan.comps[2].y = fan.comps[3].y = 14000;
        fan.comps.push_back({"SMD1", "C", 4000, 6000});
        fan.comps.push_back({"SMD1", "D", 12000, 10000});
        fan.nets[0].pins.push_back("C-1");
        fan.nets[1].pins.push_back("D-1");
        test.push_back(measured(fan, "fan", false));
    }
    const auto report = compare(training, test, budget);
    REQUIRE(report.trials.size() == 7);
    CHECK(report.control == Arm::Demand);
    const auto& trees = report.trials.at(Arm::Gbdt);
    CHECK(trees.overall.scored == 2);
    CHECK_FALSE(predict(test.front().board, budget, trees.weights, input_sha256(trees.weights)).learned_map);
    CHECK(trees.by_family.at("fan").abstention_rate == 1);
    CHECK(trees.by_family.at("chain").abstention_rate == 0);
    CHECK(trees.primary_brier < report.trials.at(report.control).primary_brier);
    // A better aggregate with only one covered family is insufficient.
    CHECK(report.improvements.empty());

    // Exercise the positive gate separately. Add slanted training pairs to
    // cover the missing range. Reusing this split cannot qualify a model.
    for (bool wall : {false, true}) {
        auto tilted = pairs(2, wall);
        tilted.comps[1].y = 6000;
        tilted.comps[2].y = 10000;
        tilted.comps[3].y = 14000;
        training.push_back(measured(tilted, "tilted", true));
    }
    const auto extended = compare(training, test, budget);
    CHECK(extended.trials.at(Arm::Gbdt).overall.scored == 4);
    CHECK(std::count(extended.improvements.begin(), extended.improvements.end(), Arm::Gbdt) == 1);

    // Freeze the enlarged fit. Check two further layouts once, separate from
    // the range exercise above. Each has a clear and a blocked channel.
    std::vector<Example> unseen;
    for (bool wall : {false, true}) {
        auto tapped = pairs(4, wall);
        for (int x : {4000, 6000, 12000}) {
            const auto ref = "J" + std::to_string(x);
            tapped.comps.push_back({"SMD1", ref, double(x), 2000});
            tapped.nets[0].pins.push_back(ref + "-1");
        }
        unseen.push_back(measured(tapped, "tapped rail", false));
        auto staggered = pairs(3, wall);
        staggered.comps[0].x = 4000;
        staggered.comps[3].x = 12000;
        staggered.comps[4].y = 12000;
        staggered.comps[5].y = 10000;
        unseen.push_back(measured(staggered, "staggered connectors", false));
    }
    const auto independent = compare(training, unseen, budget);
    CHECK(independent.trials.at(Arm::Gbdt).weights == extended.trials.at(Arm::Gbdt).weights);
    CHECK(independent.trials.at(Arm::Gbdt).overall.scored == 4);
    CHECK(std::count(independent.improvements.begin(), independent.improvements.end(), Arm::Gbdt) == 1);
}

TEST_CASE("Reject unapproved examples and ambiguous joins before training", "[ai-routability]") {
    static const auto fit = training_set();
    static const auto held = verification_set();
    auto train = fit;
    auto test = held;
    auto& e = test.front();
    auto& o = e.outcome;
    SECTION("training permission") { train.front().allow_training = false; }
    SECTION("evaluation permission") { e.allow_evaluation = false; }
    SECTION("family") { e.family = train.front().family; }
    SECTION("duplicate") { o.input_sha256 = e.input_sha256 = train.front().input_sha256; }
    SECTION("budget") { ++o.budget; }
    SECTION("outcome") { o.input_sha256 = test.back().input_sha256; }
    SECTION("stale placement") { e.board.pads.front().pos.x += 1; }
    SECTION("negative") { o.new_drc = -1; }
    SECTION("map shape") { o.hotspots.pop_back(); }
    SECTION("no failures") { train.resize(2); }
    CHECK_THROWS_AS(compare(train, test, budget), std::invalid_argument);
}

TEST_CASE("Unobserved labels stay unknown and future changes cannot affect weights", "[ai-routability]") {
    auto train = training_set();
    auto test = verification_set();
    for (auto& e : train) e.outcome.hotspots.clear();
    const auto before = compare(train, test, budget);
    const auto clean = compare(train, std::span(test).first(2), budget);
    CHECK(clean.control == Arm::Pins);
    test.front().outcome.overflow = 1;
    const auto overflow = compare(train, test, budget);
    CHECK(overflow.trials.at(Arm::Pins).overall.brier != before.trials.at(Arm::Pins).overall.brier);
    test.front().outcome.overflow = 0;
    test.front().outcome.new_drc = 1;
    test.back().outcome.open_connections.reset();
    const auto after = compare(train, test, budget);
    for (const auto& [arm, trial] : after.trials) {
        CHECK(trial.overall.masked == 1);
        CHECK(before.trials.at(arm).weights == trial.weights);
    }
    CHECK(before.trials.at(Arm::Demand).overall.brier != after.trials.at(Arm::Demand).overall.brier);
    const auto& w = after.trials.at(Arm::Gbdt).weights;
    CHECK_FALSE(predict(train[0].board, budget, w, input_sha256(w)).learned_map);
    for (auto& e : test) e.outcome.overflow.reset();
    const auto masked = compare(train, test, budget);
    CHECK(masked.improvements.empty());
    CHECK_FALSE(masked.trials.at(Arm::Gbdt).primary_brier);
}

TEST_CASE("Local forecasts repeat with one four and eight workers and preserve default copper",
          "[ai-routability][golden]") {
    const auto train = training_set();
    const auto held = verification_set();
    const auto report = compare(train, held, budget);
    const auto& weights = report.trials.at(Arm::Gbdt).weights;
    const auto digest = input_sha256(weights);
    const auto& b = held.front().board;
    auto session = [&] {
        RouterOptions options;
        const auto result = route_board(b, options);
        REQUIRE(verify_routes(b, result, options).empty());
        REQUIRE(krtest::copper_connected(b, result, 0));
        std::ostringstream out;
        write_ses(out, b, result, "risk", "board.dsn");
        return std::pair{out.str(), result.expansions};
    };
    const auto before = session();
    auto forecast = [&] { return predict(b, budget, weights, digest); };
    const auto reference = forecast();
    REQUIRE(reference.status == Status::Estimated);
    for (int workers : {1, 4, 8}) {
        std::vector<std::future<Forecast>> jobs;
        for (int i = 0; i < workers; ++i) jobs.push_back(std::async(std::launch::async, forecast));
        for (auto& job : jobs) CHECK(job.get() == reference);
    }
    CHECK(session() == before);
}

}  // namespace
