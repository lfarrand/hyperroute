// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/multiboard_system_matcher.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <future>

namespace {
using namespace kr::system_match;
using kr::pdn::Section;

Design fixture(Kind second = Kind::Connector) {
    return synthesize({{"cpu", 3}, {"io", 2}, {"radio", 2}},
                      {{"tx", 2, {"cpu"}}, {"ctrl", 2, {"io"}}, {"rx", 2, {"radio"}}, {"osc", 1, {}}},
                      {{"P", "tx", "rx"}, {"N", "rx", "tx"}, {"EN", "tx", "ctrl"}, {"CLK", "osc", "tx"}},
                      {{"loom", "cpu", "io", Kind::Cable}, {"stack", "radio", "io", second}});
}

const std::string csv =
    "connector,pin,signal\n"
    "loom/A,1,EN\nloom/A,2,N\nloom/A,3,P\nloom/L,1,EN\nloom/L,2,N\nloom/L,3,P\n"
    "loom/R,1,EN\nloom/R,2,N\nloom/R,3,P\nloom/B,1,EN\nloom/B,2,N\nloom/B,3,P\n"
    "stack/B,1,N\nstack/B,2,P\nstack/A,1,N\nstack/A,2,P\n";

TEST_CASE("Logical nets share a header with a local receiver", "[item900]") {
    auto design = fixture();
    auto& s = design.system;
    REQUIRE(s.connectors.size() == 6);
    CHECK(design.placement.board.at("osc") == "cpu");
    CHECK(design.placement.routes.at("CLK").empty());
    CHECK(design.placement.routes.at("N") == std::vector<std::string>{"stack", "loom"});
    CHECK(s.terminals.contains({"loom/B", 1}));
    CHECK_FALSE(s.terminals.contains({"loom/B", 2}));
    REQUIRE(match(s).empty());
    auto saved = s;
    assign_csv(s, csv);
    CHECK(s == saved);
    s.signals.clear();
    assign_csv(s, csv);
    CHECK(s == saved);
    auto wrong = csv;
    wrong.replace(wrong.find(",P"), 2, ",N");
    CHECK_THROWS(assign_csv(s, wrong));
    auto renamed = csv;
    std::replace(renamed.begin(), renamed.end(), 'P', 'Q');
    CHECK_THROWS(assign_csv(s, renamed));
    CHECK(s == saved);
    CHECK_THROWS(Proposal(s, {"loom/A", 1}, {"loom/A", 3}));
    auto flex = fixture(Kind::Flex);
    CHECK(flex.system.connectors.size() == 8);
    CHECK(match(flex.system).empty());
    CHECK(manifest(flex).sha256 != manifest(design).sha256);
    CHECK_THROWS(synthesize({{"a", 1}}, {{"x", 2, {}}}, {}, {}));
    CHECK_THROWS(synthesize({{"a", 1}, {"b", 1}}, {{"x", 1, {}}, {"y", 1, {}}}, {{"n", "x", "y"}},
                            {{"a", "a", "b", Kind::Cable}}));
    auto local = synthesize({{"a", 1}, {"b", 1}}, {{"x", 1, {}}}, {}, {{"unused", "a", "b", Kind::Cable}});
    CHECK(local.system.connectors.empty());
    CHECK(manifest(local).sha256.size() == 64);
    design.system = {};
    CHECK_THROWS(manifest(design));
}

TEST_CASE("Continuity checks physical conductors independently of labels", "[item900]") {
    auto design = fixture();
    auto& s = design.system;
    Fault fault = Fault::Wiring;
    SECTION("reversed stack header") {
        s.connectors.at("stack/A").pin1_left = false;
        fault = Fault::Reversed;
    }
    SECTION("wrong key polarity") {
        s.connectors.at("loom/L").positive_key = true;
        fault = Fault::KeyMismatch;
    }
    SECTION("open wire") {
        s.connections.erase(s.connections.begin() + 1);
        fault = Fault::Floating;
    }
    SECTION("short") {
        s.connections.push_back({{"loom/L", 2}, {"loom/R", 3}, Kind::Cable});
        fault = Fault::Short;
    }
    SECTION("a header has too few contacts for the contract") {
        s.connectors.at("loom/R").required.insert("EXTRA");
        fault = Fault::Topology;
    }
    SECTION("a consistent rename breaks the logical contract") {
        for (auto& [p, signal] : s.signals)
            if (signal == "P") signal = "OTHER";
        fault = Fault::SignalMismatch;
    }
    SECTION("swapped pins") {
        std::swap(s.connections[4].b, s.connections[7].b);
        fault = Fault::SignalMismatch;
    }
    SECTION("downstream labels also swapped") {
        std::swap(s.connections[4].b, s.connections[7].b);
        for (auto& [p, signal] : s.signals)
            if (p.connector != "loom/A" && p.connector != "loom/L" && signal != "EN")
                signal = signal == "N" ? "P" : "N";
        auto issues = match(s);
        CHECK(std::none_of(issues.begin(), issues.end(), [](auto i) { return i.fault == Fault::SignalMismatch; }));
    }
    SECTION("unapproved crossover") {
        s.conductors.clear();
        REQUIRE(match(s).empty());
        std::swap(s.connections[4].b, s.connections[7].b);
    }
    auto issues = match(s);
    CHECK(std::any_of(issues.begin(), issues.end(), [&](auto i) { return i.fault == fault; }));
    CHECK(std::none_of(issues.begin(), issues.end(), [](const Issue& issue) {
        return issue.fault == Fault::Floating && issue.pin == Pin{"stack/A", 1};
    }));
    CHECK_THROWS(manifest(design));
    CHECK_THROWS(Proposal(s, {"stack/A", 1}, {"stack/A", 2}));
}

TEST_CASE("A reviewed swap follows different pin numbers through the middle board", "[item900]") {
    auto design = fixture();
    auto& s = design.system;
    const auto before = s;
    auto digest = manifest(design);
    Proposal a(s, {"loom/A", 2}, {"loom/A", 3}), b(s, {"stack/B", 2}, {"stack/B", 1}),
        c(s, {"stack/A", 1}, {"stack/A", 2});
    REQUIRE(a.diff() == b.diff());
    REQUIRE(a.diff() == c.diff());
    CHECK(a.diff().size() == 12);
    auto edited = a.diff();
    edited.front().after = "EN";
    CHECK_FALSE(a.approve(s, edited));
    REQUIRE(c.approve(s, c.diff()));
    CHECK_FALSE(a.approve(s, a.diff()));
    CHECK(s.signals.at({"loom/R", 2}) == "P");
    CHECK(s.signals.at({"loom/A", 1}) == "EN");
    CHECK(match(s).empty());
    CHECK(manifest(design).sha256 != digest.sha256);
    auto after = s;
    s.conductors.clear();
    CHECK_FALSE(c.undo(s));
    s = after;
    REQUIRE(c.undo(s));
    CHECK(s == before);
    CHECK(manifest(design).bytes == digest.bytes);
    REQUIRE(a.approve(s, a.diff()));
    CHECK(s == after);
    REQUIRE(a.undo(s));
    CHECK(s == before);
}

TEST_CASE("An extracted lane retains every contact, via, delay and loss through the reach check", "[item900]") {
    auto s = fixture().system;
    Pin source{"loom/A", 3}, dest{"stack/A", 2};
    Extraction models{
        {{source, {"loom/L", 3}}, {{"near", Kind::Connector, .5, 5, 0, 100}}},
        {{{"loom/L", 3}, {"loom/R", 3}}, {{"wire", Kind::Cable, 3, 250, 2, 102}}},
        {{{"loom/R", 3}, {"loom/B", 3}}, {{"far", Kind::Connector, .5, 6, 0, 100}}},
        {{{"stack/B", 2}, {"loom/B", 3}}, {{"barrel", Kind::Via, .25, 2, 0, 96}, {"io", Kind::Trace, 1, 25, 1, 99}}},
        {{dest, {"stack/B", 2}}, {{"mate", Kind::Connector, .5, 7, 0, 98}}},
    };
    const std::vector<Section> tx{{"tx", Kind::Trace, 1, 20, -1, 100}}, rx{{"rx", Kind::Trace, 1, 30, 0, 100}};
    kr::pdn::Budget budget{8, 350, 2, 100, 5};
    auto assemble_lane = [&] { return assemble_extracted(s, source, dest, models, tx, rx, 5, budget); };
    std::reverse(s.connections.begin(), s.connections.end());
    auto ch = assemble_lane();
    REQUIRE(ch.path.size() == 8);
    REQUIRE(ch.contacts.size() == ch.path.size());
    CHECK(ch.trial.delay_ps == 345);
    CHECK(ch.trial.loss_db == 7.75);
    CHECK(ch.trial.signed_skew_ps == 2);
    CHECK(ch.trial.overruns.empty());
    const std::vector<std::string> ids{"tx", "near", "wire", "far", "io", "barrel", "mate", "rx"};
    const std::vector<double> delays{20, 5, 250, 6, 25, 2, 7, 30}, losses{1, .5, 3, .5, 1, .25, .5, 1};
    std::map<std::string, double> jitter;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        CHECK(ch.path[i].id == ids[i]);
        CHECK(ch.path[i].delay_ps == delays[i]);
        CHECK(ch.path[i].loss_db == losses[i]);
        jitter[ids[i]] = .25;
    }
    CHECK(ch.contacts[0].second == source);
    CHECK(ch.contacts[2].first == Pin{"loom/L", 3});
    CHECK(ch.contacts[2].second == Pin{"loom/R", 3});
    CHECK(ch.contacts[4] == ch.contacts[5]);
    CHECK(ch.contacts[4].first == Pin{"loom/B", 3});
    CHECK(ch.contacts.back().first == dest);
    auto reverse = assemble_extracted(s, dest, source, models, rx, tx, 5, budget);
    CHECK(reverse.trial.delay_ps == ch.trial.delay_ps);
    CHECK(reverse.path[2].id == "barrel");
    auto reach = [&](double limit) { return check_reach(ch, "near", {1.5, 1.5}, {limit, 3}, 1, jitter); };
    auto report = reach(8);
    REQUIRE(report.status == "pass");
    REQUIRE(report.eyes.size() == 2);
    CHECK(report.third_mhz == 15000);
    CHECK(report.eyes[0].loss_db == 1.5);
    CHECK(report.eyes[1].loss_db == ch.trial.loss_db);
    CHECK(report.eyes[1].jitter_ps == 3);
    CHECK(reach(7).status == "fail");
    ch.path[2].delay_ps = 0;
    CHECK_THROWS(reach(8));
    ch = assemble_lane();
    jitter.erase("barrel");
    CHECK_THROWS(reach(8));
    jitter["unknown"] = 0;
    CHECK_THROWS(reach(8));
    auto key = std::pair{source, Pin{"loom/L", 3}};
    models[{key.second, key.first}] = models.at(key);
    CHECK_THROWS(assemble_lane());
    models.erase({key.second, key.first});
    models.at(key).clear();
    CHECK_THROWS(assemble_lane());
    models.erase(key);
    CHECK_THROWS(assemble_lane());
}

TEST_CASE("One and four workers reproduce the same system manifest for three runs", "[item900]") {
    auto run = [] {
        auto design = fixture();
        assign_csv(design.system, csv);
        return manifest(design);
    };
    const auto reference = run();
    CHECK(reference.sha256 == kr::input_sha256(reference.bytes));
    auto design = fixture();
    std::reverse(design.system.connections.begin(), design.system.connections.end());
    for (auto& edge : design.system.connections) std::swap(edge.a, edge.b);
    CHECK(manifest(design).bytes == reference.bytes);
    for (int i = 0; i < 3; ++i) {
        CHECK(run().sha256 == reference.sha256);
        std::vector<std::future<Manifest>> jobs;
        for (int t = 0; t < 4; ++t) jobs.push_back(std::async(std::launch::async, run));
        for (auto& job : jobs) {
            auto result = job.get();
            CHECK(result.bytes == reference.bytes);
            CHECK(result.sha256 == reference.sha256);
        }
    }
}
} // namespace
