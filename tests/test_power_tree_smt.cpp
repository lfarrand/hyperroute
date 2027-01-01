// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/power_tree_smt.hpp"

#include "kr/input_sha256.hpp"
#include "kr/spice_sim.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

namespace {
using namespace kr::power_tree;
using kr::ai_design::IntentContract;

IntentContract sequence() {
    return IntentContract::parse(R"({"schema_version":1,"requirements":[
        {"id":"startup","metric":"min_sequence_us","object":"CORE:IO","limit":100}]})");
}

Tree fpga() {
    return {100,
            24,
            6,
            {{"PMIC", 1800, {900, 900}, {900, 900}, 1500, 1600, 1900, 2000},
             {"CORE", 1000, {500, 1000}, {500, 500}, 800, 950, 1050, 1100, {{0}}},
             {"IO", 1200, {600, 600}, {600, 1200}, 900, 1100, 1250, 1300, {{1}}}},
            {{2, 1, 300, 100}},
            {{{1, 2}, {0, 1, 2}, {1, 2}, {}, 200}, {{0}, {1, 2}, {1, 1}, 0}},
            {{{Event::Dip, 1, 9, 12, 500}},
             {{Event::Surge, 0, 9, 11, 2200}},
             {{Event::Short, 1, 9, 11}},
             {{Event::Loss, 0, 9, 12}},
             {{Event::Short, 0, 9, 11}},
             {{Event::Short, 2, 9, 11}}}};
}

bool has(const Report& result, Hazard hazard) {
    return result.witness && std::any_of(result.witness->violations.begin(), result.witness->violations.end(),
                                         [hazard](auto v) { return v.hazard == hazard; });
}

void confirmed(const Report& r, Verdict expected) {
    INFO(r.diagnostic);
    REQUIRE(r.verdict == expected);
    REQUIRE(r.spice == Confirmation::Confirmed);
    REQUIRE(r.confirmed == r.traces);
}
} // namespace

TEST_CASE("PMIC brownout drives the FPGA clamp and prevents POR recovery", "[959]") {
    const auto t = fpga();
    const auto contract = sequence();
    auto r = check(t, contract);
    confirmed(r, Verdict::Counterexample);
    REQUIRE(r.traces == 2);
    REQUIRE(r.witness);
    const auto& w = *r.witness;
    REQUIRE(w.scenario == 1);
    REQUIRE(w.rise_mv == std::vector<int>{900, 500, 600});
    REQUIRE(w.fall_mv == std::vector<int>{900, 500, 600});
    REQUIRE(w.hold_ticks == std::vector<int>{1, 1});
    REQUIRE(w.violations.front() == Violation{Hazard::BackPower, 0, 10});
    REQUIRE(w.samples[9].released[0]);
    REQUIRE(w.samples[10].mv == std::vector<int>{1800, 500, 1200});
    REQUIRE(w.samples[24].latched[0]);
    REQUIRE_FALSE(w.samples[24].released[1]);
    REQUIRE(has(r, Hazard::Deadlock));
    REQUIRE(std::abs(w.peak_delta_mv - 700) < 1e-5);
    REQUIRE(std::abs(w.peak_ma - 4) < 1e-5);
    REQUIRE(std::abs(w.peak_us - 1000) < 1e-5);
    REQUIRE(w.waveform.size() == 31);
    REQUIRE(std::abs(w.waveform[10][1] - 500) < 1e-5);
    REQUIRE(w.waveform[24][3] < 0.5);
    auto replay = kr::simulate_transient_record(w.deck);
    REQUIRE(replay.engine == "native");
    REQUIRE(std::abs(replay.volts.at("d0")[40] - 0.7) < 1e-8);
    REQUIRE(check(t, contract) == r);
    REQUIRE(check(t, contract, {100000, 512, 4}) == r);
}

TEST_CASE("Supervisor ECO needs approval and passes every corner and fault", "[959]") {
    const auto t = fpga();
    const auto contract = sequence();
    const auto bytes = contract.json();
    const kr::ai_design::Revision rev{"board", "(kicad_sch (wire))", "firmware"};
    const auto original = rev;
    auto proposal = synthesize(t, contract, rev);
    REQUIRE(proposal);
    REQUIRE(proposal->requires_approval);
    REQUIRE(proposal->revision_sha256 == original.digest());
    REQUIRE(proposal->intent_sha256 == kr::input_sha256(bytes));
    REQUIRE(rev.schematic == original.schematic);
    REQUIRE(rev.board == original.board);
    REQUIRE(contract.json() == bytes);
    REQUIRE_FALSE(t.clamps[0].isolate_below_uv);
    REQUIRE(t.resets[0].rearm_mv == 200);
    REQUIRE(proposal->candidate.clamps[0].isolate_below_uv);
    REQUIRE(proposal->candidate.rails[1].uv_off_mv == 900);
    REQUIRE_FALSE(proposal->candidate.resets[0].rearm_mv);
    REQUIRE(proposal->delay_nf == std::vector<int>{100, 100});
    confirmed(proposal->proof, Verdict::VerifiedSafe);
    REQUIRE(proposal->proof.traces == 8 * 7);
    REQUIRE(proposal->proof.nodes == 8 * 7 * 30);
    REQUIRE(check(proposal->candidate, contract, {100000, 512, 4}) == proposal->proof);
    REQUIRE_FALSE(synthesize(proposal->candidate, contract, rev));
    REQUIRE_FALSE(synthesize(t, contract, rev, {100000, 512, 1, 1}));
    REQUIRE_FALSE(synthesize(t, contract, rev, {60}));
}

TEST_CASE("The checker cannot certify an incomplete corner search", "[959]") {
    auto t = fpga();
    t.scenarios.clear();
    auto contract = sequence();
    for (auto limits : {Limits{0}, Limits{239}, Limits{240, 29}, Limits{240, 30, 0}}) {
        auto r = check(t, contract, limits);
        REQUIRE(r.verdict == Verdict::Unknown);
        REQUIRE(r.spice == Confirmation::Inapplicable);
        REQUIRE_FALSE(r.diagnostic.empty());
    }
    REQUIRE(check(t, contract, {239}).traces == 7);
    const auto proof = check(t, contract, {240, 30});
    confirmed(proof, Verdict::VerifiedSafe);
    REQUIRE(proof.traces == 8);
}

TEST_CASE("PGOOD order, early reset, and incomplete discharge give distinct witnesses", "[959]") {
    auto t = fpga();
    t.scenarios.clear();
    t.rails[2].enable.clear();
    t.resets[0] = {{0}, {1, 2}, {0, 0}};
    t.off_ticks = 1;
    auto r = check(t, sequence());
    confirmed(r, Verdict::Counterexample);
    REQUIRE(has(r, Hazard::Order));
    REQUIRE(has(r, Hazard::EarlyReset));
    REQUIRE(has(r, Hazard::Shutdown));

    t = fpga();
    t.scenarios.clear();
    t.rails[2].fall_mv = {100, 100};
    t.off_ticks = 4;
    auto proposal = synthesize(t, sequence(), {"board", "sheet", "program"});
    REQUIRE(proposal);
    REQUIRE(proposal->candidate.rails[2].bleed_ohm > 0);
    confirmed(proposal->proof, Verdict::VerifiedSafe);
}

TEST_CASE("The real clock catches a clamp peak before isolation between edges", "[959]") {
    auto t = fpga();
    t.resets[0].rearm_mv.reset();
    t.scenarios = {{{Event::Short, 1, 9, 11}}};
    t.clamps[0].isolate_below_uv = true;
    auto r = check(t, sequence());
    confirmed(r, Verdict::Counterexample);
    REQUIRE(has(r, Hazard::BackPower));
    REQUIRE(std::abs(r.witness->peak_us - 920) < 1e-5);
    REQUIRE(std::abs(r.witness->peak_delta_mv - 400) < 1e-5);
    t.rails[1].uv_off_mv = 900;
    confirmed(check(t, sequence()), Verdict::VerifiedSafe);
}

TEST_CASE("Missing nets, overlapping events and invalid corners fail closed", "[959]") {
    const auto invalid = [](Tree t) { REQUIRE(check(t, sequence()).verdict == Verdict::Unknown); };
    auto t = fpga();
    t.rails[1].net = "UNKNOWN";
    invalid(t);
    t = fpga();
    t.scenarios[0].push_back({Event::Loss, 1, 10, 14});
    invalid(t);
    t = fpga();
    t.resets[0].parent = 1;
    invalid(t);
    t = fpga();
    t.rails[0].rise_mv = {2, 1};
    invalid(t);
    t = fpga();
    t.rails[1].enable = {{3}};
    invalid(t);
    t = fpga();
    t.clamps[0].series_ohm = 0;
    invalid(t);
    t = fpga();
    t.scenarios[0][0].target_mv = 1200;
    invalid(t);
    t = fpga();
    t.scenarios[1][0].target_mv = 100;
    invalid(t);
    t = fpga();
    t.scenarios[2][0].target_mv = 1;
    invalid(t);
    t = fpga();
    t.rails.clear();
    invalid(t);
}

TEST_CASE("Only a matching private copy can enter schematic review", "[959]") {
    const auto t = fpga();
    const auto contract = sequence();
    const kr::ai_design::Revision rev{"board", "original", "firmware"};
    const kr::GhostDesign live{rev.board, rev.schematic, "box"};
    auto proposal = synthesize(t, contract, rev);
    REQUIRE(proposal);
    const auto extract = [&](std::string_view copy) { return copy == "fixed" ? proposal->candidate : t; };
    const auto edit = for_review(*proposal, rev, live, contract, "fixed", extract);
    REQUIRE(edit);
    REQUIRE(edit->domain == kr::GhostDomain::Schematic);
    REQUIRE(edit->base_sha256 == live.sha256());
    REQUIRE(edit->replacement == "fixed");
    REQUIRE_FALSE(for_review(*proposal, rev, live, contract, "other", extract));
    REQUIRE_FALSE(for_review(*proposal, rev, live, contract, "fixed", extract, {1}));
    auto changed = rev;
    changed.firmware = "different";
    REQUIRE_FALSE(for_review(*proposal, changed, live, contract, "fixed", extract));
    REQUIRE_FALSE(for_review(*proposal, rev, live, contract, live.schematic, extract));
    REQUIRE(live.schematic == rev.schematic);
}

TEST_CASE("A PGOOD chain enforces the contract on a later tolerance corner", "[959]") {
    auto t = fpga();
    t.scenarios.clear();
    t.clamps.clear();
    t.rails[2].enable = {{0}};
    t.rails[2].rise_mv = {300, 1200};
    t.rails[2].fall_mv = {1200, 1200};
    t.rails[1].rise_mv = {500, 500};
    const auto contract = sequence();
    auto result = check(t, contract);
    confirmed(result, Verdict::Counterexample);
    REQUIRE(has(result, Hazard::Order));
    REQUIRE(result.traces == 3);
    REQUIRE(result.witness->rise_mv[2] == 1200);
    auto proposal = synthesize(t, contract, {"board", "sheet", "program"});
    REQUIRE(proposal);
    REQUIRE(proposal->candidate.rails[2].enable.back() == Gate{1, 100});
    confirmed(proposal->proof, Verdict::VerifiedSafe);
}

TEST_CASE("The checker keeps rail labels out of the offline native deck", "[959]") {
    auto t = fpga();
    t.rails[0].net = "remote\n.include https" + std::string(2, '/') + "example.invalid/model";
    auto r = check(t, sequence());
    confirmed(r, Verdict::Counterexample);
    REQUIRE(r.witness->deck.find(".include") == std::string::npos);
    REQUIRE(r.witness->deck.find("example.invalid") == std::string::npos);
    REQUIRE(r.witness->events == t.scenarios[0]);
}
